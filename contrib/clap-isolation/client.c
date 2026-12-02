#define _GNU_SOURCE
#include "protocol.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

int64_t monotonic_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return 1000 * (int64_t)now.tv_sec + now.tv_nsec / 1000000;
}

static int wait_until(struct pollfd *fds, nfds_t count, int64_t deadline) {
    for (;;) {
        int64_t remaining = deadline - monotonic_ms();
        if (remaining <= 0) return 0;
        int ready = poll(fds, count, (int)remaining);
        if (ready < 0 && errno == EINTR) continue;
        return ready;
    }
}

static int reap_worker(struct worker *worker, int terminate) {
    if (terminate) kill(worker->pid, SIGKILL);
    int status;
    pid_t reaped;
    do {
        reaped = waitpid(worker->pid, &status, 0);
    } while (reaped < 0 && errno == EINTR);

    if (worker->pidfd >= 0) close(worker->pidfd);
    close(worker->control);
    munmap(worker->audio, sizeof *worker->audio);
    *worker = (struct worker){0};
    return reaped < 0 ? -1 : status;
}

static int spawn_worker(pid_t *pid, const char *executable, int control, int memory,
                        const char *bundle, const char *plugin_id) {
    char control_arg[24], memory_arg[24];
    snprintf(control_arg, sizeof control_arg, "%d", control);
    snprintf(memory_arg, sizeof memory_arg, "%d", memory);
    char *const args[] = {
        (char *)executable, control_arg, memory_arg, (char *)bundle, (char *)plugin_id, NULL,
    };

    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    if (error) return error;
    /* Same-descriptor dup2 actions clear close-on-exec on the two worker descriptors. */
    error = posix_spawn_file_actions_adddup2(&actions, control, control);
    if (!error) error = posix_spawn_file_actions_adddup2(&actions, memory, memory);
    if (!error) error = posix_spawn(pid, executable, &actions, NULL, args, environ);
    posix_spawn_file_actions_destroy(&actions);
    return error;
}

int start_worker(struct worker *worker, const char *executable, const char *bundle, const char *plugin_id) {
    int memory = memfd_create("clap-isolation", MFD_CLOEXEC);
    if (memory < 0) return -1;

    int error = 0;
    struct audio_buffers *audio = MAP_FAILED;
    int sockets[2];
    pid_t pid;
    if (ftruncate(memory, sizeof *audio) != 0 ||
        (audio = mmap(NULL, sizeof *audio, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0)) == MAP_FAILED ||
        socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) != 0) {
        error = errno;
    } else {
        error = spawn_worker(&pid, executable, sockets[1], memory, bundle, plugin_id);
        close(sockets[1]);
        if (error) close(sockets[0]);
    }
    close(memory);
    if (error) {
        if (audio != MAP_FAILED) munmap(audio, sizeof *audio);
        errno = error;
        return -1;
    }

    int pidfd = (int)syscall(SYS_pidfd_open, pid, 0);
    *worker = (struct worker){ .pid = pid, .pidfd = pidfd, .control = sockets[0], .audio = audio };
    if (pidfd < 0) {
        error = errno;
        reap_worker(worker, 1);
        errno = error;
        return -1;
    }
    return 0;
}

struct result exchange(struct worker *worker, struct request request, int timeout_ms) {
    struct result result = { .outcome = IPC_ERROR, .wait_status = -1 };
    if (!worker->pid) return result;
    int64_t deadline = monotonic_ms() + timeout_ms;
    struct pollfd child = { .fd = worker->pidfd, .events = POLLIN };
    ssize_t sent = send(worker->control, &request, sizeof request, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (sent == sizeof request) {
        struct pollfd fds[] = { { .fd = worker->control, .events = POLLIN }, child };
        int ready = wait_until(fds, 2, deadline);
        if (ready == 0) {
            result.outcome = DEADLINE;
        } else if (ready > 0) {
            ssize_t received = recv(worker->control, &result.value, sizeof result.value,
                                    MSG_DONTWAIT | MSG_TRUNC);
            if (received == sizeof result.value) {
                result.outcome = REPLY;
            } else if ((fds[1].revents & POLLIN) || received == 0 ||
                       (received < 0 && errno == ECONNRESET)) {
                result.outcome = WORKER_EXIT;
            }
        }
    } else if (sent < 0 && (errno == EPIPE || errno == ECONNRESET)) {
        result.outcome = WORKER_EXIT;
    }

    if (result.outcome == REPLY && request.operation != CLOSE) return result;
    if (result.outcome == REPLY || result.outcome == WORKER_EXIT) {
        int ready = wait_until(&child, 1, deadline);
        if (ready == 0) result.outcome = DEADLINE;
        if (ready < 0 || (child.revents & POLLNVAL)) result.outcome = IPC_ERROR;
    }
    result.wait_status = reap_worker(worker, result.outcome == DEADLINE || result.outcome == IPC_ERROR);
    if (result.wait_status < 0) result.outcome = IPC_ERROR;
    if (result.outcome == REPLY && result.wait_status != 0) result.outcome = WORKER_EXIT;
    return result;
}
