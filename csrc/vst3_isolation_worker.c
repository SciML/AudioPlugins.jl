#include "isolation_worker.h"
#include "vst3_host.h"

#include <math.h>
#include <string.h>

_Static_assert(VST3_HOST_MAX_BLOCK <= CLAP_HOST_MAX_BLOCK, "VST3 block exceeds isolation IPC capacity");
_Static_assert(VST3_HOST_MAX_CHAN <= CLAP_HOST_MAX_CHAN, "VST3 channels exceed isolation IPC capacity");
_Static_assert(VST3_HOST_MAX_PARAMS <= ISOLATION_MAX_PARAMS, "VST3 parameters exceed isolation IPC capacity");

static const char *scan_error;

static const char *last_error(void) {
    return scan_error ? scan_error : vst3_host_last_error();
}

static int copy_descriptor_field(char *target, const char *source) {
    size_t length = strnlen(source, CLAP_HOST_DESC_STR);
    if (length == CLAP_HOST_DESC_STR) return -1;
    memcpy(target, source, length + 1);
    return 0;
}

static long scan(struct isolation_buffers *audio, const char *path) {
    scan_error = NULL;
    long count = vst3_host_scan(path);
    if (count > CLAP_ISOLATION_MAX_DESCRIPTORS) {
        scan_error = "VST3 class count exceeds isolation IPC capacity";
        return -1;
    }
    for (long i = 0; i < count; i++) {
        struct descriptor *entry = &audio->descriptors[i];
        if (copy_descriptor_field(entry->id, vst3_host_scan_id(i)) < 0 ||
            copy_descriptor_field(entry->name, vst3_host_scan_name(i)) < 0 ||
            copy_descriptor_field(entry->category, vst3_host_scan_category(i)) < 0) {
            scan_error = "VST3 metadata field exceeds isolation IPC capacity";
            return -1;
        }
    }
    return count;
}

static long open_plugin(struct isolation_buffers *audio, const struct request *request,
                        const char *path, const char *id) {
    scan_error = NULL;
    if (vst3_host_open(path, id, request->sample_rate, request->frames, request->channels) != 0)
        return -1;

    long count = vst3_host_n_params();
    if (count < 0 || count > VST3_HOST_MAX_PARAMS) return -1;
    long writable = 0;
    for (long i = 0; i < count; i++) {
        if (vst3_host_param_is_readonly(i)) continue;
        double param_id = vst3_host_param_id(i);
        if (!(param_id >= 0 && param_id < UINT32_MAX) || trunc(param_id) != param_id) return -1;
        audio->parameter_ids[writable++] = (uint32_t)param_id;
    }
    return writable;
}

static int process_block(struct isolation_buffers *audio, const struct request *request) {
    long frames = (long)vst3_host_block_size();
    long channels = (long)vst3_host_channels();
    if (request->n_updates > VST3_HOST_MAX_PARAMS) return -1;

    double token = vst3_in_fill(audio->input, frames, channels);
    for (uint32_t i = 0; i < request->n_updates && !isnan(token); i++) {
        struct parameter_update update = audio->updates[i];
        if (!(update.value >= 0 && update.value <= 1)) return -1;
        token = vst3_set_param(token, update.id, update.value);
    }
    if (isnan(token)) return -1;
    double output = vst3_process(token, -1, 0, -1, 0, -1, 0, -1, 0);
    if (!vst3_out_valid(output)) return -1;
    for (long frame = 0; frame < frames; frame++) {
        for (long ch = 0; ch < channels; ch++) {
            audio->output[frame * channels + ch] = vst3_out_sample(output, (double)frame, (double)ch);
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    const struct isolation_host host = { scan, open_plugin, process_block, vst3_host_close, last_error, NULL };
    return isolation_worker_main(argc, argv, &host);
}
