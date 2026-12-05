#ifndef AUDIOPLUGINS_ISOLATION_SPAWN_MACOS_H
#define AUDIOPLUGINS_ISOLATION_SPAWN_MACOS_H

#include <crt_externs.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <unistd.h>

#define ISOLATION_STOP_FD 5
#define ISOLATION_REPORT_FD 6

enum monitor_phase { MONITOR_SETUP, WORKER_SPAWN, WORKER_RETIRE };

struct monitor_report {
    int wait_status;
    int error;
    enum monitor_phase phase;
};

static int isolation_spawn(pid_t *pid, char *const args[], int control, int memory, int stop, int report) {
    const int sources[] = { control, memory, stop, report };
    const int targets[] = { CLAP_ISOLATION_CONTROL_FD, CLAP_ISOLATION_MEMORY_FD, ISOLATION_STOP_FD, ISOLATION_REPORT_FD };
    int copies[] = { -1, -1, -1, -1 };
    int error = 0;
    for (size_t i = 0; i < sizeof sources / sizeof sources[0] && !error; i++) {
        if (sources[i] < 0) continue;
        copies[i] = fcntl(sources[i], F_DUPFD_CLOEXEC, ISOLATION_REPORT_FD + 1);
        if (copies[i] < 0) error = errno;
    }
    posix_spawnattr_t attributes;
    if (!error) error = posix_spawnattr_init(&attributes);
    if (!error) {
        sigset_t mask;
        sigemptyset(&mask);
        error = posix_spawnattr_setsigmask(&attributes, &mask);
        if (!error) error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_CLOEXEC_DEFAULT);
        posix_spawn_file_actions_t actions;
        if (!error) error = posix_spawn_file_actions_init(&actions);
        if (!error) {
            error = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
            for (int fd = STDOUT_FILENO; fd <= STDERR_FILENO && !error; fd++) {
                int flags = fcntl(fd, F_GETFD);
                if (flags >= 0 && !(flags & FD_CLOEXEC)) error = posix_spawn_file_actions_addinherit_np(&actions, fd);
            }
            for (size_t i = 0; i < sizeof copies / sizeof copies[0] && !error; i++) {
                if (copies[i] >= 0) error = posix_spawn_file_actions_adddup2(&actions, copies[i], targets[i]);
            }
            if (!error) error = posix_spawn(pid, args[0], &actions, &attributes, args, *_NSGetEnviron());
            posix_spawn_file_actions_destroy(&actions);
        }
        posix_spawnattr_destroy(&attributes);
    }
    for (size_t i = 0; i < sizeof copies / sizeof copies[0]; i++) {
        if (copies[i] >= 0) close(copies[i]);
    }
    return error;
}

static int isolation_detach(void *(*entry)(void *), void *argument) {
    pthread_attr_t attributes;
    int error = pthread_attr_init(&attributes);
    if (error) return error;
    error = pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    if (!error) error = pthread_create(&thread, &attributes, entry, argument);
    pthread_attr_destroy(&attributes);
    return error;
}

#endif
