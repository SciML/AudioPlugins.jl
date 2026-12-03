#ifndef CLAP_ISOLATION_H
#define CLAP_ISOLATION_H

#include "clap_host.h"

#include <stdint.h>
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#include <sys/types.h>
#endif

#define CLAP_ISOLATION_MAX_DESCRIPTORS 4096
#define ISOLATION_MAX_PARAMS 256
#define CLAP_ISOLATION_ERROR_BYTES 512
#define CLAP_ISOLATION_CONTROL_FD 3
#define CLAP_ISOLATION_MEMORY_FD 4

enum operation { SCAN, OPEN, PROCESS, CLOSE };

struct request {
    uint32_t operation;
    uint32_t frames;
    uint32_t channels;
    uint32_t n_updates;
    double sample_rate;
};

struct parameter_update {
    double id;
    double value;
};

struct descriptor {
    char id[CLAP_HOST_DESC_STR];
    char name[CLAP_HOST_DESC_STR];
    char category[CLAP_HOST_DESC_STR];
};

struct isolation_buffers {
    double input[CLAP_HOST_MAX_BLOCK * CLAP_HOST_MAX_CHAN];
    double output[CLAP_HOST_MAX_BLOCK * CLAP_HOST_MAX_CHAN];
    struct descriptor descriptors[CLAP_ISOLATION_MAX_DESCRIPTORS];
    uint32_t parameter_ids[ISOLATION_MAX_PARAMS];
    struct parameter_update updates[ISOLATION_MAX_PARAMS];
    char error[CLAP_ISOLATION_ERROR_BYTES];
};

struct worker {
#ifdef _WIN32
    HANDLE process;
    HANDLE job;
    HANDLE bootstrap_mapping;
    HANDLE request_ready;
    HANDLE result_ready;
    struct isolation_windows_mapping *mapping;
#else
    pid_t pid;
    int pidfd;
    int control;
#endif
    struct isolation_buffers *audio;
    uint32_t samples;
};

enum outcome { REPLY, WORKER_EXIT, DEADLINE, IPC_ERROR, HOST_ERROR };

struct result {
    enum outcome outcome;
    int64_t value;
#ifdef _WIN32
    int64_t exit_code;
    int transport_error;
    const char *transport_operation;
#else
    int wait_status;
#endif
    int cleanup_error;
};

int start_worker(struct worker *worker, const char *executable, const char *bundle, const char *plugin_id);
struct result exchange(struct worker *worker, struct request request, int timeout_ms);
int64_t monotonic_ms(void);

struct isolation_status {
    int32_t outcome;
    int32_t signal;
    int64_t exit_code;
};

#ifdef _WIN32
#  define CLAP_ISOLATION_API __declspec(dllexport)
#else
#  define CLAP_ISOLATION_API __attribute__((visibility("default")))
#endif

CLAP_ISOLATION_API struct worker *clap_isolation_start(const char *executable, const char *bundle, const char *plugin_id,
                                    char *error);
#ifdef _WIN32
CLAP_ISOLATION_API struct worker *clap_isolation_start_with_library_path(const char *executable, const char *bundle,
                                    const char *plugin_id, const char *library_path, char *error);
#endif
CLAP_ISOLATION_API int clap_isolation_scan(struct worker *worker, int timeout_ms, struct descriptor *descriptors,
                        struct isolation_status *status, char *error);
CLAP_ISOLATION_API int clap_isolation_open(struct worker *worker, double sample_rate, uint32_t frames, uint32_t channels,
                        int timeout_ms, uint32_t *ids, struct isolation_status *status, char *error);
CLAP_ISOLATION_API int clap_isolation_process(struct worker *worker, const double *input, double *output, uint32_t samples,
                           const struct parameter_update *updates, uint32_t n_updates, int timeout_ms,
                           struct isolation_status *status, char *error);
CLAP_ISOLATION_API int clap_isolation_close(struct worker *worker, int timeout_ms, struct isolation_status *status, char *error);
CLAP_ISOLATION_API int clap_isolation_dispose(struct worker *worker);

#endif
