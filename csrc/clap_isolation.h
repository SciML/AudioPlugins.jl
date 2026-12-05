#ifndef CLAP_ISOLATION_H
#define CLAP_ISOLATION_H

#include "clap_host.h"

#include <stdint.h>
#include <sys/types.h>

#define CLAP_ISOLATION_MAX_DESCRIPTORS 4096
#define ISOLATION_MAX_PARAMS 256
#define CLAP_ISOLATION_ERROR_BYTES 512
#define CLAP_ISOLATION_CONTROL_FD 3
#define CLAP_ISOLATION_MEMORY_FD 4
#define CLAP_ISOLATION_MAX_EVENTS (CLAP_HOST_MAX_PARAMS + CLAP_HOST_PARAM_SLOTS)

enum operation { SCAN, OPEN, PROCESS, CLOSE, GRAPH_PROCESS, GRAPH_PARAM, GRAPH_LATENCY };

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

struct isolation_buffers {
    double input[CLAP_HOST_MAX_BLOCK * CLAP_HOST_MAX_CHAN];
    double output[CLAP_HOST_MAX_BLOCK * CLAP_HOST_MAX_CHAN];
    struct descriptor descriptors[CLAP_ISOLATION_MAX_DESCRIPTORS];
    uint32_t parameter_ids[ISOLATION_MAX_PARAMS];
    struct parameter_update updates[ISOLATION_MAX_PARAMS];
    char error[CLAP_ISOLATION_ERROR_BYTES];
    struct graph_metadata graph;
    double query_value;
};

struct worker {
    pid_t pid;
    int pidfd;
    int control;
    struct isolation_buffers *audio;
    uint32_t samples;
};

enum outcome { REPLY, WORKER_EXIT, DEADLINE, IPC_ERROR, HOST_ERROR };

struct result {
    enum outcome outcome;
    int64_t value;
    int wait_status;
    int cleanup_error;
};

int start_worker(struct worker *worker, const char *executable, const char *bundle, const char *plugin_id);
struct result exchange(struct worker *worker, struct request request, int timeout_ms);
int64_t monotonic_ms(void);

struct isolation_status {
    int32_t outcome;
    int32_t exit_code;
    int32_t signal;
};

int isolation_command(struct worker *worker, struct request request, int timeout_ms, int maximum,
                      struct isolation_status *status, char *error);
double clap_host_process_graph_events(double token, const struct parameter_update *updates, uint32_t count);

#define CLAP_ISOLATION_API __attribute__((visibility("default")))

CLAP_ISOLATION_API struct worker *clap_isolation_start(const char *executable, const char *bundle, const char *plugin_id,
                                    char *error);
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
