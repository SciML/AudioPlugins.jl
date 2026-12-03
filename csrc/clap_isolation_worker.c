#include "isolation_worker.h"

#include <math.h>
#include <string.h>

_Static_assert(CLAP_HOST_MAX_PARAMS <= ISOLATION_MAX_PARAMS, "CLAP parameters exceed isolation IPC capacity");

static long scan(struct isolation_buffers *audio, const char *path) {
    long count = clap_host_scan(path);
    for (long i = 0; i < count; i++) {
        const char *id = clap_host_scan_id(i);
        const char *name = clap_host_scan_name(i);
        memcpy(audio->descriptors[i].id, id, strlen(id) + 1);
        memcpy(audio->descriptors[i].name, name, strlen(name) + 1);
    }
    return count;
}

static long open_plugin(struct isolation_buffers *audio, const struct request *request,
                        const char *path, const char *id) {
    if (clap_host_open(path, id, request->sample_rate, request->frames, request->channels) != 0)
        return -1;
    long count = clap_host_n_params();
    for (long i = 0; i < count; i++) audio->parameter_ids[i] = (uint32_t)clap_host_param_id(i);
    return count;
}

static int process_block(struct isolation_buffers *audio, const struct request *request) {
    long frames = (long)clap_host_block_size();
    long channels = (long)clap_host_channels();
    if (request->n_updates > CLAP_HOST_MAX_PARAMS) return -1;

    double token = clap_in_fill(audio->input, frames, channels);
    for (uint32_t i = 0; i < request->n_updates && !isnan(token); i++) {
        struct parameter_update update = audio->updates[i];
        token = clap_set_param(token, update.id, update.value);
    }
    if (isnan(token)) return -1;
    double output = clap_process(token, -1, 0, -1, 0, -1, 0, -1, 0);
    if (!clap_out_valid(output)) return -1;
    for (long i = 0; i < frames; i++) {
        for (long ch = 0; ch < channels; ch++) {
            audio->output[i * channels + ch] = clap_out_sample(output, (double)i, (double)ch);
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    const struct isolation_host host = { scan, open_plugin, process_block, clap_host_close, clap_host_last_error, NULL };
    return isolation_worker_main(argc, argv, &host);
}
