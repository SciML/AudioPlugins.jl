#ifndef CLAP_ISOLATION_PROTOCOL_H
#define CLAP_ISOLATION_PROTOCOL_H

#include "../../csrc/clap_host.h"

#include <stdint.h>
#include <sys/types.h>

enum operation { SCAN, OPEN, PROCESS, CLOSE };

struct request {
    uint64_t operation;
    uint32_t frames;
    uint32_t channels;
    double sample_rate;
    double param_id;
    double param_value;
};

struct audio_buffers {
    double input[CLAP_HOST_MAX_BLOCK * CLAP_HOST_MAX_CHAN];
    double output[CLAP_HOST_MAX_BLOCK * CLAP_HOST_MAX_CHAN];
};

struct worker {
    pid_t pid;
    int pidfd;
    int control;
    struct audio_buffers *audio;
};

enum outcome { REPLY, WORKER_EXIT, DEADLINE, IPC_ERROR };

struct result {
    enum outcome outcome;
    int64_t value;
    int wait_status;
};

int start_worker(struct worker *worker, const char *executable, const char *bundle, const char *plugin_id);
struct result exchange(struct worker *worker, struct request request, int timeout_ms);
int64_t monotonic_ms(void);

#endif
