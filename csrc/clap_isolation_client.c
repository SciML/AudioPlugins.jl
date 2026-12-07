#define _GNU_SOURCE
#include "clap_isolation.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include "isolation_windows_client.h"
#else
#include "isolation_socket.h"
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef __APPLE__
#include <sys/syscall.h>
#if !defined(__GLIBC__)
#  error CLAP isolation requires glibc 2.34 or newer
#elif !__GLIBC_PREREQ(2, 34)
#  error CLAP isolation requires glibc 2.34 or newer
#endif

extern char **environ;
#endif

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

#ifdef __APPLE__
#include "isolation_client_macos.h"
#else
static int retire_worker(struct worker *worker, int terminate, struct result *result) {
    int error = 0;
    if (terminate && syscall(SYS_pidfd_send_signal, worker->observer, SIGKILL, NULL, 0) < 0 && errno != ESRCH)
        error = errno;

    close(worker->control);
    int status;
    pid_t reaped;
    do {
        reaped = waitpid(worker->pid, &status, error ? WNOHANG : 0);
    } while (reaped < 0 && errno == EINTR);
    result->wait_status = reaped > 0 ? status : -1;
    if (!error && reaped < 0 && errno != ECHILD) error = errno;

    if (worker->observer >= 0) close(worker->observer);
    munmap(worker->audio, sizeof *worker->audio);
    *worker = (struct worker){0};
    return error;
}

static int spawn_worker(pid_t *pid, const char *executable, int control, int memory,
                        const char *bundle, const char *plugin_id) {
    int control_copy = fcntl(control, F_DUPFD_CLOEXEC, CLAP_ISOLATION_MEMORY_FD + 1);
    if (control_copy < 0) return errno;
    int memory_copy = fcntl(memory, F_DUPFD_CLOEXEC, CLAP_ISOLATION_MEMORY_FD + 1);
    if (memory_copy < 0) {
        int error = errno;
        close(control_copy);
        return error;
    }

    char *const args[] = { (char *)executable, (char *)bundle, (char *)plugin_id, NULL };
    posix_spawnattr_t attributes;
    int error = posix_spawnattr_init(&attributes);
    if (!error) {
        posix_spawn_file_actions_t actions;
        error = posix_spawn_file_actions_init(&actions);
        if (!error) {
            sigset_t mask;
            sigemptyset(&mask);
            error = posix_spawnattr_setsigmask(&attributes, &mask);
            if (!error) error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK);
            if (!error) error = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
            if (!error) error = posix_spawn_file_actions_adddup2(&actions, control_copy, CLAP_ISOLATION_CONTROL_FD);
            if (!error) error = posix_spawn_file_actions_adddup2(&actions, memory_copy, CLAP_ISOLATION_MEMORY_FD);
            if (!error) error = posix_spawn_file_actions_addclosefrom_np(&actions, CLAP_ISOLATION_MEMORY_FD + 1);
            if (!error) error = posix_spawn(pid, executable, &actions, &attributes, args, environ);
            posix_spawn_file_actions_destroy(&actions);
        }
        posix_spawnattr_destroy(&attributes);
    }
    close(memory_copy);
    close(control_copy);
    return error;
}

int start_worker(struct worker *worker, const char *executable, const char *bundle, const char *plugin_id) {
    int memory = memfd_create("clap-isolation", MFD_CLOEXEC);
    if (memory < 0) return -1;

    int error = 0;
    struct isolation_buffers *audio = MAP_FAILED;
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
    *worker = (struct worker){ .pid = pid, .observer = pidfd, .control = sockets[0], .audio = audio };
    if (pidfd < 0) {
        error = errno;
        struct result result;
        retire_worker(worker, 0, &result);
        errno = error;
        return -1;
    }
    return 0;
}
#endif

struct result exchange(struct worker *worker, struct request request, int timeout_ms) {
    struct result result = { .outcome = IPC_ERROR, .wait_status = -1 };
    if (!worker->pid) return result;
    int64_t deadline = monotonic_ms() + timeout_ms;
    struct pollfd child = { .fd = worker->observer, .events = POLLIN };
    ssize_t sent = send(worker->control, &request, sizeof request, MSG_DONTWAIT | ISOLATION_NO_SIGNAL);
    if (sent == sizeof request) {
        struct pollfd fds[] = { { .fd = worker->control, .events = POLLIN }, child };
        int ready = wait_until(fds, 2, deadline);
        if (ready == 0) {
            result.outcome = DEADLINE;
        } else if (ready > 0) {
            child.revents = fds[1].revents;
            ssize_t received = isolation_receive(worker->control, &result.value, sizeof result.value, MSG_DONTWAIT);
            if (received == sizeof result.value) {
                result.outcome = REPLY;
            } else if ((child.revents & (POLLIN | POLLHUP)) || received == 0 ||
                       (received < 0 && isolation_peer_closed(errno))) {
                result.outcome = WORKER_EXIT;
            }
        }
    } else if (sent < 0 && isolation_peer_closed(errno)) {
        result.outcome = WORKER_EXIT;
    }

    if (result.outcome == REPLY && request.operation != CLOSE) return result;
    if (result.outcome == REPLY || result.outcome == WORKER_EXIT) {
        int ready = child.revents ? 1 : wait_until(&child, 1, deadline);
        if (ready == 0) result.outcome = DEADLINE;
        if (ready < 0 || (ready > 0 && !(child.revents & (POLLIN | POLLHUP)))) result.outcome = IPC_ERROR;
    }
    result.cleanup_error = retire_worker(worker, result.outcome == DEADLINE || result.outcome == IPC_ERROR, &result);
    if (result.cleanup_error) result.outcome = IPC_ERROR;
    if (result.outcome == REPLY && result.wait_status > 0) result.outcome = WORKER_EXIT;
    return result;
}
#endif

static int worker_active(const struct worker *worker) {
    return worker->audio != NULL;
}

static void describe_error(char *message, const char *operation, int code) {
#ifdef _WIN32
    snprintf(message, CLAP_ISOLATION_ERROR_BYTES, "%s (Windows error %u)", operation, (unsigned int)code);
#else
    snprintf(message, CLAP_ISOLATION_ERROR_BYTES, "%s: %s", operation, strerror(code));
#endif
}

void isolation_graph_error(char *buffer, size_t size, const char *format,
                           const char *operation, struct isolation_status status, const char *detail) {
    char reason[80];
    switch (status.outcome) {
    case WORKER_EXIT:
        if (status.signal) snprintf(reason, sizeof reason, "worker signal %d", status.signal);
        else if (status.exit_code >= 0) snprintf(reason, sizeof reason, "worker exit %" PRId64, status.exit_code);
        else snprintf(reason, sizeof reason, "worker exited");
        break;
    case DEADLINE:
        snprintf(reason, sizeof reason, "timed out");
        break;
    case HOST_ERROR:
        snprintf(reason, sizeof reason, "host error");
        break;
    default:
        snprintf(reason, sizeof reason, "IPC error");
    }
    snprintf(buffer, size, "isolated %s %s: %s%s%s", format, operation, reason, *detail ? ": " : "", detail);
}

int isolation_command(struct worker *worker, struct request request, int timeout_ms, int maximum,
                      struct isolation_status *status, char *error) {
    struct result result = exchange(worker, request, timeout_ms);
    *status = (struct isolation_status){ .outcome = result.outcome, .exit_code = -1 };
    error[0] = '\0';
#ifdef _WIN32
    status->exit_code = result.exit_code;
#else
    if (result.wait_status >= 0) {
        if (WIFEXITED(result.wait_status)) status->exit_code = WEXITSTATUS(result.wait_status);
        if (WIFSIGNALED(result.wait_status)) status->signal = WTERMSIG(result.wait_status);
    }
#endif
    if (result.cleanup_error) {
#ifdef _WIN32
        describe_error(error, "worker cleanup failed", result.cleanup_error);
        if (result.transport_operation) {
            snprintf(error, CLAP_ISOLATION_ERROR_BYTES, "%s (Windows error %u), cleanup (Windows error %u)",
                     result.transport_operation, (unsigned int)result.transport_error,
                     (unsigned int)result.cleanup_error);
        }
    } else if (result.transport_operation) {
        describe_error(error, result.transport_operation, result.transport_error);
#else
        const char *phase = result.failure_phase ? result.failure_phase : "worker cleanup failed";
        describe_error(error, phase, result.cleanup_error);
#endif
    } else if (result.outcome == REPLY) {
        if (result.value >= 0 && result.value <= maximum) return (int)result.value;
        if (result.value == -1 && worker_active(worker)) {
            status->outcome = HOST_ERROR;
            memcpy(error, worker->audio->error, CLAP_ISOLATION_ERROR_BYTES);
            error[CLAP_ISOLATION_ERROR_BYTES - 1] = '\0';
        } else {
            status->outcome = IPC_ERROR;
            snprintf(error, CLAP_ISOLATION_ERROR_BYTES, "invalid worker reply");
        }
    }
    return -1;
}

static struct worker *create_isolation(const char *executable, const char *bundle, const char *plugin_id,
                                       const char *library_path, char *error) {
    struct worker *worker = malloc(sizeof *worker);
    if (!worker) {
        snprintf(error, CLAP_ISOLATION_ERROR_BYTES, "allocate isolation worker");
        return NULL;
    }
#ifdef _WIN32
    int result = start_worker_with_library_path(worker, executable, bundle, plugin_id, library_path);
#else
    (void)library_path;
    int result = start_worker(worker, executable, bundle, plugin_id);
#endif
    if (result != 0) {
#ifdef _WIN32
        describe_error(error, "launch worker (process, shared IPC, job)", (int)GetLastError());
#elif defined(__APPLE__)
        describe_error(error, "launch worker (exec, shared IPC, supervision)", errno);
#else
        describe_error(error, "launch worker (exec, shared IPC, pidfd)", errno);
#endif
        free(worker);
        return NULL;
    }
    return worker;
}

struct worker *clap_isolation_start(const char *executable, const char *bundle, const char *plugin_id,
                                   char *error) {
    return create_isolation(executable, bundle, plugin_id, NULL, error);
}

#ifdef _WIN32
struct worker *clap_isolation_start_with_library_path(const char *executable, const char *bundle,
                                                      const char *plugin_id, const char *library_path, char *error) {
    return create_isolation(executable, bundle, plugin_id, library_path, error);
}
#endif

int clap_isolation_scan(struct worker *worker, int timeout_ms, struct descriptor *descriptors,
                        struct isolation_status *status, char *error) {
    int count = isolation_command(worker, (struct request){ .operation = SCAN }, timeout_ms,
                                  CLAP_ISOLATION_MAX_DESCRIPTORS, status, error);
    if (count > 0) memcpy(descriptors, worker->audio->descriptors, (size_t)count * sizeof *descriptors);
    return count;
}

int clap_isolation_open(struct worker *worker, double sample_rate, uint32_t frames, uint32_t channels,
                        int timeout_ms, uint32_t *ids, struct isolation_status *status, char *error) {
    struct request request = { .operation = OPEN, .frames = frames, .channels = channels,
                               .sample_rate = sample_rate };
    int count = isolation_command(worker, request, timeout_ms, ISOLATION_MAX_PARAMS, status, error);
    if (count >= 0) {
        worker->samples = frames * channels;
        memcpy(ids, worker->audio->parameter_ids, (size_t)count * sizeof *ids);
    }
    return count;
}

int clap_isolation_lv2_parameter(struct worker *worker, uint32_t index, uint32_t *id, double *minimum, double *maximum,
                                 double *initial, char *name, size_t name_size, char *symbol, size_t symbol_size) {
    if (!worker || !worker_active(worker) || index >= CLAP_HOST_MAX_PARAMS) return -1;
    const struct isolation_buffers *audio = worker->audio;
    const struct graph_parameter *parameter = &audio->lv2_graph.parameters[index];
    *id = audio->parameter_ids[index];
    *minimum = parameter->min;
    *maximum = parameter->max;
    *initial = parameter->initial;
    /* The fields are written by the worker, so read at most their size even if a NUL is missing. */
    snprintf(name, name_size, "%.*s", (int)sizeof parameter->name, parameter->name);
    snprintf(symbol, symbol_size, "%.*s", (int)sizeof audio->lv2_graph.symbols[index], audio->lv2_graph.symbols[index]);
    return 0;
}

int clap_isolation_process(struct worker *worker, const double *input, double *output, uint32_t samples,
                           const struct parameter_update *updates, uint32_t n_updates, int timeout_ms,
                           struct isolation_status *status, char *error) {
    if (!worker || !worker_active(worker) || samples != worker->samples || samples == 0 ||
        samples > CLAP_HOST_MAX_BLOCK * CLAP_HOST_MAX_CHAN || n_updates > ISOLATION_MAX_PARAMS) {
        *status = (struct isolation_status){ .outcome = IPC_ERROR, .exit_code = -1 };
        snprintf(error, CLAP_ISOLATION_ERROR_BYTES, "invalid processing buffer size");
        return -1;
    }
    memcpy(worker->audio->input, input, samples * sizeof *input);
    if (n_updates) memcpy(worker->audio->updates, updates, n_updates * sizeof *updates);
    struct request request = { .operation = PROCESS, .n_updates = n_updates };
    int result = isolation_command(worker, request, timeout_ms, 0, status, error);
    if (result == 0) memcpy(output, worker->audio->output, samples * sizeof *output);
    return result;
}

int clap_isolation_close(struct worker *worker, int timeout_ms, struct isolation_status *status, char *error) {
    return isolation_command(worker, (struct request){ .operation = CLOSE }, timeout_ms, 0, status, error);
}

int clap_isolation_dispose(struct worker *worker) {
#ifdef _WIN32
    int64_t status;
#else
    struct result status;
#endif
    int error = worker_active(worker) ? retire_worker(worker, 1, &status) : 0;
    free(worker);
    return error;
}
