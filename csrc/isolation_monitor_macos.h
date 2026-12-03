#ifndef AUDIOPLUGINS_ISOLATION_MONITOR_MACOS_H
#define AUDIOPLUGINS_ISOLATION_MONITOR_MACOS_H

#include "isolation_spawn_macos.h"

#include <limits.h>
#include <sys/event.h>
#include <sys/wait.h>

static pid_t isolation_pid(const char *text) {
    char *end;
    long value = strtol(text, &end, 10);
    return *end == '\0' && value > 1 && value <= INT_MAX ? (pid_t)value : -1;
}

static int watch_process(int queue, pid_t pid) {
    struct kevent filter;
    EV_SET(&filter, pid, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, NULL);
    return kevent(queue, &filter, 1, NULL, 0, NULL) < 0 ? errno : 0;
}

static int watch_stop(int queue) {
    struct kevent filter;
    EV_SET(&filter, ISOLATION_STOP_FD, EVFILT_READ, EV_ADD | EV_ONESHOT, 0, 0, NULL);
    return kevent(queue, &filter, 1, NULL, 0, NULL) < 0 ? errno : 0;
}

static int monitor_wait(int queue, pid_t pid, int *terminate) {
    struct kevent event;
    int error = watch_process(queue, pid);
    if (error) return error;
    int ready;
    do {
        ready = kevent(queue, NULL, 0, &event, 1, NULL);
    } while (ready < 0 && errno == EINTR);
    if (ready != 1) return ready < 0 ? errno : EIO;
    if (event.flags & EV_ERROR) return (int)event.data;
    *terminate = event.filter != EVFILT_PROC || event.ident != (uintptr_t)pid;
    return 0;
}

static void *terminate_on_isolation_loss(void *argument) {
    int queue = (int)(intptr_t)argument;
    struct kevent event;
    int ready;
    do {
        ready = kevent(queue, NULL, 0, &event, 1, NULL);
    } while (ready < 0 && errno == EINTR);
    if (kill(getpid(), SIGKILL) == 0) {
        for (;;) pause();
    }
    _Exit(EXIT_FAILURE);
}

static int start_worker_watchdog(pid_t parent, pid_t monitor) {
    if (getppid() != monitor || parent < 0) return ECHILD;
    int queue = kqueue();
    if (queue < 0) return errno;
    int error = 0;
    if (fcntl(queue, F_SETFD, FD_CLOEXEC) < 0 || fcntl(ISOLATION_STOP_FD, F_SETFD, FD_CLOEXEC) < 0) error = errno;
    if (!error) error = watch_process(queue, monitor);
    if (!error) error = watch_process(queue, parent);
    if (!error) error = watch_stop(queue);
    if (!error && getppid() != monitor) error = ECHILD;
    if (!error) error = isolation_detach(terminate_on_isolation_loss, (void *)(intptr_t)queue);
    if (error) close(queue);
    return error;
}

static struct monitor_report monitor_run(char **argv) {
    struct monitor_report report = { .wait_status = -1, .phase = MONITOR_SETUP };
    pid_t parent = isolation_pid(argv[3]);
    if (getppid() != parent) {
        report.error = ECHILD;
        return report;
    }
    struct sigaction action = { .sa_handler = SIG_DFL };
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGCHLD, &action, NULL) < 0) {
        report.error = errno;
        return report;
    }
    int queue = kqueue();
    if (queue < 0) {
        report.error = errno;
        return report;
    }
    if (fcntl(queue, F_SETFD, FD_CLOEXEC) < 0) {
        report.error = errno;
        close(queue);
        return report;
    }

    report.error = watch_process(queue, parent);
    if (!report.error) report.error = watch_stop(queue);
    struct kevent pending;
    struct timespec now = {0};
    if (!report.error) {
        int ready = kevent(queue, NULL, 0, &pending, 1, &now);
        if (ready != 0 || getppid() != parent) report.error = ready < 0 ? errno : ECANCELED;
    }
    if (report.error) {
        close(queue);
        return report;
    }

    char monitor_pid[16];
    snprintf(monitor_pid, sizeof monitor_pid, "%d", getpid());
    char *args[] = { argv[0], argv[1], argv[2], argv[3], monitor_pid, NULL };
    pid_t pid;
    report.phase = WORKER_SPAWN;
    report.error = isolation_spawn(&pid, args, CLAP_ISOLATION_CONTROL_FD, CLAP_ISOLATION_MEMORY_FD,
                                   ISOLATION_STOP_FD, -1);
    close(CLAP_ISOLATION_CONTROL_FD);
    close(CLAP_ISOLATION_MEMORY_FD);
    if (!report.error) {
        report.phase = WORKER_RETIRE;
        int terminate = 0;
        report.error = monitor_wait(queue, pid, &terminate);
        int status;
        if (report.error == ESRCH && waitpid(pid, &status, WNOHANG) == pid) {
            report.error = 0;
            report.wait_status = status;
        } else {
            int kill_error = 0;
            /* The monitor is the sole parent and keeps the PID reserved until waitpid. */
            if ((terminate || report.error) && kill(pid, SIGKILL) < 0 && errno != ESRCH) kill_error = errno;
            pid_t reaped;
            do {
                reaped = waitpid(pid, &status, kill_error ? WNOHANG : 0);
            } while (reaped < 0 && errno == EINTR);
            if (!report.error) report.error = kill_error ? kill_error : (reaped < 0 ? errno : 0);
            if (reaped > 0) report.wait_status = status;
        }
    }
    close(queue);
    return report;
}

static int isolation_monitor(char **argv) {
    struct monitor_report report = monitor_run(argv);
    const char *bytes = (const char *)&report;
    size_t sent = 0;
    while (sent < sizeof report) {
        ssize_t count = send(ISOLATION_REPORT_FD, bytes + sent, sizeof report - sent, MSG_DONTWAIT);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return EXIT_FAILURE;
        sent += (size_t)count;
    }
    return report.error ? EXIT_FAILURE : EXIT_SUCCESS;
}

#endif
