#define _GNU_SOURCE
#include "../../csrc/clap_isolation.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static int failures;
static int deny_open, deny_signal, unavailable_status;
static int numeric_signals, wait_options, collected_status;
static int saved_pidfd = -1;

long __real_syscall(long number, ...);
pid_t __real_waitpid(pid_t pid, int *status, int options);

long __wrap_syscall(long number, ...) {
    va_list args;
    va_start(args, number);
    if (number == SYS_pidfd_open) {
        int pid = va_arg(args, int);
        int flags = va_arg(args, int);
        va_end(args);
        if (deny_open) {
            errno = ENOSYS;
            return -1;
        }
        long fd = __real_syscall(number, pid, flags);
        if (deny_signal && fd >= 0) saved_pidfd = fcntl((int)fd, F_DUPFD_CLOEXEC, 0);
        return fd;
    }
    if (number == SYS_pidfd_send_signal) {
        int fd = va_arg(args, int);
        int signal = va_arg(args, int);
        void *info = va_arg(args, void *);
        int flags = va_arg(args, int);
        va_end(args);
        if (deny_signal) {
            errno = EPERM;
            return -1;
        }
        return __real_syscall(number, fd, signal, info, flags);
    }
    va_end(args);
    abort();
}

int __real_kill(pid_t pid, int signal);

int __wrap_kill(pid_t pid, int signal) {
    numeric_signals++;
    return __real_kill(pid, signal);
}

pid_t __wrap_waitpid(pid_t pid, int *status, int options) {
    wait_options = options;
    pid_t reaped = __real_waitpid(pid, status, options);
    if (reaped > 0) {
        collected_status = *status;
        if (unavailable_status) {
            errno = ECHILD;
            return -1;
        }
    }
    return reaped;
}

static void check(int ok, const char *description) {
    printf("%s: %s\n", description, ok ? "ok" : "FAIL");
    if (!ok) failures++;
}

static struct worker *open_fixture(const char *executable, const char *bundle, const char *fault) {
    if (setenv("AP_CLAP_TEST_FAULT", fault, 1) != 0) abort();
    char error[CLAP_ISOLATION_ERROR_BYTES];
    struct isolation_status status;
    uint32_t ids[CLAP_HOST_MAX_PARAMS];
    struct worker *worker = clap_isolation_start(executable, bundle, "ap.gain", error);
    if (!worker || clap_isolation_open(worker, 48000, 4, 1, 5000, ids, &status, error) != 1) {
        fprintf(stderr, "fixture open failed: %s\n", error);
        exit(EXIT_FAILURE);
    }
    return worker;
}

int main(int argc, char **argv) {
    if (argc != 3) return EXIT_FAILURE;
    const char *executable = argv[1], *bundle = argv[2];

    deny_open = 1;
    if (setenv("AP_CLAP_TEST_FAULT", "discovery", 1) != 0) abort();
    struct worker unadmitted;
    int result = start_worker(&unadmitted, executable, bundle, "ap.gain");
    check(result < 0 && errno == ENOSYS, "pidfd acquisition failure is reported");
    check(numeric_signals == 0 && WIFEXITED(collected_status) && WEXITSTATUS(collected_status) == 1,
          "unadmitted worker exits on EOF without a numeric signal");
    deny_open = 0;
    numeric_signals = 0;

    const struct request process = { .operation = PROCESS };
    const struct request close_request = { .operation = CLOSE };
    unavailable_status = 1;
    struct worker *worker = open_fixture(executable, bundle, "processing");
    struct result exited = exchange(worker, process, 5000);
    check(exited.outcome == WORKER_EXIT && exited.wait_status == -1, "ECHILD preserves the worker-exit reason");
    clap_isolation_dispose(worker);

    worker = open_fixture(executable, bundle, "hang");
    struct result deadline = exchange(worker, process, 300);
    check(deadline.outcome == DEADLINE && deadline.wait_status == -1, "ECHILD preserves the timeout reason");
    clap_isolation_dispose(worker);

    worker = open_fixture(executable, bundle, "");
    struct result closed = exchange(worker, close_request, 5000);
    check(closed.outcome == REPLY && closed.value == 0 && closed.wait_status == -1,
          "a CLOSE reply and pidfd exit are sufficient when wait status is unavailable");
    clap_isolation_dispose(worker);
    unavailable_status = 0;

    deny_signal = 1;
    worker = open_fixture(executable, bundle, "hang");
    pid_t pid = worker->pid;
    if (saved_pidfd < 0) abort();
    const double input[4] = {0};
    double output[4];
    char error[CLAP_ISOLATION_ERROR_BYTES];
    struct isolation_status status;
    result = clap_isolation_process(worker, input, output, 4, NULL, 0, 300, &status, error);
    check(result < 0 && status.outcome == IPC_ERROR && strstr(error, "cleanup"),
          "denied pidfd signal reports a cleanup failure");
    check(numeric_signals == 0 && wait_options == WNOHANG,
          "denied pidfd signal uses no numeric signal or blocking wait");
    __real_syscall(SYS_pidfd_send_signal, saved_pidfd, SIGKILL, NULL, 0);
    close(saved_pidfd);
    __real_waitpid(pid, NULL, 0);
    clap_isolation_dispose(worker);

    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
