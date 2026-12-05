#include "isolation_worker.h"
#include "lv2_host.h"

#include <math.h>

_Static_assert(LV2_HOST_MAX_BLOCK <= CLAP_HOST_MAX_BLOCK, "LV2 block exceeds isolation IPC capacity");
_Static_assert(LV2_HOST_MAX_CHAN <= CLAP_HOST_MAX_CHAN, "LV2 channels exceed isolation IPC capacity");
_Static_assert(LV2_HOST_MAX_PARAMS <= ISOLATION_MAX_PARAMS, "LV2 parameters exceed isolation IPC capacity");

static long open_plugin(struct isolation_buffers *audio, const struct request *request,
                        const char *path, const char *uri) {
    if (lv2_host_open(path, uri, request->sample_rate, request->frames, request->channels) != 0)
        return -1;

    long count = lv2_host_n_params();
    if (count < 0 || count > LV2_HOST_MAX_PARAMS) return -1;
    for (long i = 0; i < count; i++) {
        double id = lv2_host_param_id(i);
        if (!(id >= 0 && id < LV2_HOST_MAX_PORTS) || trunc(id) != id) return -1;
        audio->parameter_ids[i] = (uint32_t)id;
    }
    return count;
}

static int process_block(struct isolation_buffers *audio, const struct request *request) {
    long frames = (long)lv2_host_block_size();
    long channels = (long)lv2_host_channels();
    if (request->n_updates > LV2_HOST_MAX_PARAMS) return -1;

    double token = lv2_in_fill(audio->input, frames, channels);
    for (uint32_t i = 0; i < request->n_updates && !isnan(token); i++) {
        struct parameter_update update = audio->updates[i];
        token = lv2_set_param(token, update.id, update.value);
    }
    if (isnan(token)) return -1;
    double output = lv2_process(token, -1, 0, -1, 0, -1, 0, -1, 0);
    if (!lv2_out_valid(output)) return -1;
    for (long i = 0; i < frames; i++) {
        for (long ch = 0; ch < channels; ch++) {
            audio->output[i * channels + ch] = lv2_out_sample(output, (double)i, (double)ch);
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    const struct isolation_host host = { NULL, open_plugin, process_block, lv2_host_close, lv2_host_last_error, NULL };
    return isolation_worker_main(argc, argv, &host);
}
