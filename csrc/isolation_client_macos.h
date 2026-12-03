#ifndef AUDIOPLUGINS_ISOLATION_CLIENT_MACOS_H
#define AUDIOPLUGINS_ISOLATION_CLIENT_MACOS_H

#include "isolation_spawn_macos.h"

#include <dlfcn.h>
#include <mach/mach.h>
#include <sys/event.h>

static int retire_worker(struct worker *worker, int terminate, struct result *result);

static int monitor_is_child(pid_t pid) {
    siginfo_t info = {0};
    return waitid(P_PID, (id_t)pid, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && !info.si_pid;
}

static void capture_monitor_identity(struct worker *worker) {
    int (*signal_token)(audit_token_t *, int) = dlsym(RTLD_DEFAULT, "proc_signal_with_audittoken");
    /* A live direct child reserves its PID until the client reaps it. */
    if (!signal_token || !monitor_is_child(worker->pid)) return;
    mach_port_name_t name = MACH_PORT_NULL;
    if (task_name_for_pid(mach_task_self(), worker->pid, &name) != KERN_SUCCESS) return;
    mach_msg_type_number_t count = TASK_AUDIT_TOKEN_COUNT;
    kern_return_t result = task_info(name, TASK_AUDIT_TOKEN, (task_info_t)&worker->monitor_token, &count);
    mach_port_deallocate(mach_task_self(), name);
    if (result == KERN_SUCCESS && count == TASK_AUDIT_TOKEN_COUNT && monitor_is_child(worker->pid))
        worker->signal_monitor = signal_token;
}

static int observe_monitor(struct worker *worker) {
    struct kevent event;
    EV_SET(&event, worker->report, EVFILT_READ, EV_ADD, 0, 0, NULL);
    if (kevent(worker->observer, &event, 1, NULL, 0, NULL) < 0) return errno;
    EV_SET(&event, worker->pid, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, NULL);
    if (kevent(worker->observer, &event, 1, NULL, 0, NULL) == 0) return 0;
    if (errno != ESRCH) return errno;
    EV_SET(&event, 0, EVFILT_USER, EV_ADD | EV_ONESHOT, NOTE_TRIGGER, 0, NULL);
    return kevent(worker->observer, &event, 1, NULL, 0, NULL) < 0 ? errno : 0;
}

static int isolation_shared_memory(void) {
    char name[24];
    int fd;
    do {
        snprintf(name, sizeof name, "/ap-isolation-%08x", arc4random());
        fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    } while (fd < 0 && errno == EEXIST);
    if (fd >= 0 && shm_unlink(name) < 0) {
        int error = errno;
        close(fd);
        errno = error;
        return -1;
    }
    return fd;
}

static int isolation_socket_pair(int type, int pair[2]) {
    if (socketpair(AF_UNIX, type, 0, pair) != 0) return -1;
    for (int i = 0; i < 2; i++) {
        int enable = 1;
        if (fcntl(pair[i], F_SETFD, FD_CLOEXEC) < 0 ||
                setsockopt(pair[i], SOL_SOCKET, SO_NOSIGPIPE, &enable, sizeof enable) < 0) {
            int error = errno;
            close(pair[0]);
            close(pair[1]);
            pair[0] = pair[1] = -1;
            errno = error;
            return -1;
        }
    }
    return 0;
}

int start_worker(struct worker *worker, const char *executable, const char *bundle, const char *plugin_id) {
    int memory = isolation_shared_memory();
    if (memory < 0) return -1;
    int control[2] = { -1, -1 }, stop[2] = { -1, -1 }, report[2] = { -1, -1 };
    int observer = -1;
    struct isolation_buffers *audio = MAP_FAILED;
    char parent_pid[16];
    snprintf(parent_pid, sizeof parent_pid, "%d", getpid());
    char *args[] = { (char *)executable, (char *)bundle, (char *)plugin_id, parent_pid, NULL };
    pid_t pid;
    int error;
    if (ftruncate(memory, sizeof *audio) != 0 ||
        (audio = mmap(NULL, sizeof *audio, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0)) == MAP_FAILED ||
        isolation_socket_pair(SOCK_DGRAM, control) != 0 || isolation_socket_pair(SOCK_STREAM, stop) != 0 ||
        isolation_socket_pair(SOCK_STREAM, report) != 0 || (observer = kqueue()) < 0 ||
        fcntl(observer, F_SETFD, FD_CLOEXEC) < 0) {
        error = errno;
    } else {
        error = isolation_spawn(&pid, args, control[1], memory, stop[1], report[1]);
    }
    close(memory);
    if (control[1] >= 0) close(control[1]);
    if (stop[1] >= 0) close(stop[1]);
    if (report[1] >= 0) close(report[1]);
    if (error) {
        if (control[0] >= 0) close(control[0]);
        if (stop[0] >= 0) close(stop[0]);
        if (report[0] >= 0) close(report[0]);
        if (observer >= 0) close(observer);
        if (audio != MAP_FAILED) munmap(audio, sizeof *audio);
        errno = error;
        return -1;
    }
    *worker = (struct worker){ .pid = pid, .observer = observer, .stop = stop[0], .report = report[0],
                               .control = control[0], .audio = audio };
    capture_monitor_identity(worker);
    error = observe_monitor(worker);
    if (error) {
        struct result result;
        retire_worker(worker, 1, &result);
        errno = error;
        return -1;
    }
    return 0;
}

static int read_monitor_report(struct worker *worker, int64_t deadline, struct monitor_report *report) {
    char *bytes = (char *)report;
    size_t read = 0;
    int monitor_exited = 0;
    while (read < sizeof *report) {
        ssize_t count = recv(worker->report, bytes + read, sizeof *report - read, MSG_DONTWAIT);
        if (count > 0) {
            read += (size_t)count;
        } else if (count == 0) {
            return EPIPE;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (monitor_exited) return EPIPE;
            struct pollfd ready = { .fd = worker->observer, .events = POLLIN };
            int result = wait_until(&ready, 1, deadline);
            if (result <= 0) return result == 0 ? ETIMEDOUT : errno;
            struct kevent events[2];
            const struct timespec now = {0};
            result = kevent(worker->observer, NULL, 0, events, 2, &now);
            if (result < 0 && errno != EINTR) return errno;
            for (int i = 0; i < result; i++) {
                if (events[i].flags & EV_ERROR) return (int)events[i].data;
                if (events[i].filter != EVFILT_READ) monitor_exited = 1;
            }
        } else if (errno != EINTR) {
            return errno;
        }
        if (read < sizeof *report && monotonic_ms() >= deadline) return ETIMEDOUT;
    }
    return 0;
}

static void *reap_monitor_later(void *argument) {
    pid_t pid = (pid_t)(intptr_t)argument;
    pid_t reaped;
    do {
        reaped = waitpid(pid, NULL, 0);
    } while (reaped < 0 && errno == EINTR);
    return NULL;
}

static int reap_monitor(struct worker *worker, int64_t signal_at, int64_t deadline, struct result *result) {
    const struct timespec delay = { .tv_nsec = 1000000 };
    int signal_error = 0;
    int tried_signal = 0;
    for (;;) {
        pid_t reaped = waitpid(worker->pid, NULL, WNOHANG);
        if (reaped > 0 || (reaped < 0 && errno == ECHILD)) return 0;
        if (reaped < 0 && errno != EINTR) {
            result->failure_phase = "reap worker monitor";
            return errno;
        }
        int64_t now = monotonic_ms();
        if (now >= signal_at && !tried_signal) {
            tried_signal = 1;
            if (worker->signal_monitor) {
                int error = worker->signal_monitor(&worker->monitor_token, SIGKILL);
                if (error != ESRCH) signal_error = error;
            }
        }
        if (now >= deadline) {
            int error = isolation_detach(reap_monitor_later, (void *)(intptr_t)worker->pid);
            if (error) {
                result->failure_phase = "start deferred worker monitor reaper";
                return error;
            }
            if (signal_error) result->failure_phase = "signal worker monitor by audit token";
            else if (!worker->signal_monitor) result->failure_phase = "retire worker monitor without an audit token";
            else result->failure_phase = "retire worker monitor";
            return signal_error ? signal_error : ETIMEDOUT;
        }
        nanosleep(&delay, NULL);
    }
}

static int retire_worker(struct worker *worker, int terminate, struct result *result) {
    int64_t signal_at = monotonic_ms() + 900;
    int64_t deadline = signal_at + 100;
    int error = 0;
    if (terminate && shutdown(worker->stop, SHUT_WR) < 0 && errno != ENOTCONN) error = errno;
    close(worker->stop);
    close(worker->control);
    struct monitor_report report;
    int report_error = read_monitor_report(worker, signal_at, &report);
    close(worker->observer);
    close(worker->report);
    result->failure_phase = NULL;
    int reap_error = reap_monitor(worker, signal_at, deadline, result);
    result->wait_status = report_error ? -1 : report.wait_status;
    if (reap_error) {
        error = reap_error;
    } else if (report_error) {
        result->failure_phase = "collect worker monitor status";
        error = report_error;
    } else if (report.error) {
        error = report.error;
        switch (report.phase) {
        case MONITOR_SETUP: result->failure_phase = "start worker monitor"; break;
        case WORKER_SPAWN: result->failure_phase = "launch plugin worker"; break;
        case WORKER_RETIRE: result->failure_phase = "retire plugin worker"; break;
        default:
            result->failure_phase = "decode worker monitor status";
            error = EPROTO;
        }
    }

    munmap(worker->audio, sizeof *worker->audio);
    *worker = (struct worker){0};
    return error;
}

#endif
