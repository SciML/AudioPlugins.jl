#ifndef CLAP_ISOLATION_H
#define CLAP_ISOLATION_H

#if defined(_WIN32) && !defined(_WIN32_WINNT)
#define _WIN32_WINNT 0x0A00
#endif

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
#define CLAP_ISOLATION_MAX_EVENTS (CLAP_HOST_MAX_PARAMS + CLAP_HOST_PARAM_SLOTS)

enum operation { SCAN, OPEN, PROCESS, CLOSE, GRAPH_PROCESS, GRAPH_PARAM, GRAPH_LATENCY, GRAPH_PORT };

struct request {
    uint32_t operation;
    uint32_t frames;
    uint32_t channels;
    uint32_t n_updates;
    union {
        double sample_rate;
        double parameter_id;
    };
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

struct graph_parameter {
    double min, max, initial;
    char name[CLAP_HOST_DESC_STR];
};

struct graph_metadata {
    struct descriptor plugin;
    long index, audio_in, audio_out;
    struct graph_parameter parameters[CLAP_HOST_MAX_PARAMS];
};

struct lv2_graph_metadata {
    char uri[512];
    char name[256];
    long index, audio_in, audio_out, atom_ports;
    struct graph_parameter parameters[CLAP_HOST_MAX_PARAMS];
    char symbols[CLAP_HOST_MAX_PARAMS][128];
};

struct isolation_buffers {
    double input[CLAP_HOST_MAX_BLOCK * CLAP_HOST_MAX_CHAN];
    double output[CLAP_HOST_MAX_BLOCK * CLAP_HOST_MAX_CHAN];
    struct descriptor descriptors[CLAP_ISOLATION_MAX_DESCRIPTORS];
    uint32_t parameter_ids[ISOLATION_MAX_PARAMS];
    struct parameter_update updates[ISOLATION_MAX_PARAMS];
    char error[CLAP_ISOLATION_ERROR_BYTES];
    union {
        struct graph_metadata graph;
        struct lv2_graph_metadata lv2_graph;
    };
    double query_value;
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

#ifdef _WIN32
#define CLAP_ISOLATION_PRIVATE
#else
#define CLAP_ISOLATION_PRIVATE __attribute__((visibility("hidden")))
#endif

CLAP_ISOLATION_PRIVATE int start_worker(struct worker *worker, const char *executable, const char *bundle, const char *plugin_id);
CLAP_ISOLATION_PRIVATE struct result exchange(struct worker *worker, struct request request, int timeout_ms);
CLAP_ISOLATION_PRIVATE int64_t monotonic_ms(void);

struct isolation_status {
    int32_t outcome;
    int32_t signal;
    int64_t exit_code;
};

CLAP_ISOLATION_PRIVATE int isolation_command(struct worker *worker, struct request request, int timeout_ms, int maximum,
                      struct isolation_status *status, char *error);
CLAP_ISOLATION_PRIVATE void isolation_graph_error(char *buffer, size_t size, const char *format,
                           const char *operation, struct isolation_status status, const char *detail);
CLAP_ISOLATION_PRIVATE double clap_host_process_graph_events(double token, const struct parameter_update *updates, uint32_t count);

#if defined(_WIN32)
#define CLAP_ISOLATION_API __declspec(dllexport)
#elif defined(CLAP_GRAPH_ISOLATION) || defined(LV2_GRAPH_ISOLATION)
#define CLAP_ISOLATION_API CLAP_ISOLATION_PRIVATE
#else
#define CLAP_ISOLATION_API __attribute__((visibility("default")))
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
