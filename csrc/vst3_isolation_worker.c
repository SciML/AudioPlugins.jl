#include "isolation_worker.h"
#include "vst3_host.h"

#include <math.h>
#include <string.h>

_Static_assert(VST3_HOST_MAX_BLOCK <= CLAP_HOST_MAX_BLOCK, "VST3 block exceeds isolation IPC capacity");
_Static_assert(VST3_HOST_MAX_CHAN <= CLAP_HOST_MAX_CHAN, "VST3 channels exceed isolation IPC capacity");
_Static_assert(VST3_HOST_MAX_PARAMS <= ISOLATION_MAX_PARAMS, "VST3 parameters exceed isolation IPC capacity");

static const char *worker_error;

static const char *last_error(void) {
    return worker_error ? worker_error : vst3_host_last_error();
}

static int copy_text(char *target, size_t capacity, const char *source) {
    size_t length = strnlen(source, capacity);
    if (length == capacity) return -1;
    memcpy(target, source, length + 1);
    return 0;
}

static long scan(struct isolation_buffers *audio, const char *path) {
    worker_error = NULL;
    long count = vst3_host_scan(path);
    if (count > CLAP_ISOLATION_MAX_DESCRIPTORS) {
        worker_error = "VST3 class count exceeds isolation IPC capacity";
        return -1;
    }
    for (long i = 0; i < count; i++) {
        struct descriptor *entry = &audio->descriptors[i];
        if (copy_text(entry->id, sizeof entry->id, vst3_host_scan_id(i)) < 0 ||
            copy_text(entry->name, sizeof entry->name, vst3_host_scan_name(i)) < 0 ||
            copy_text(entry->category, sizeof entry->category, vst3_host_scan_category(i)) < 0) {
            worker_error = "VST3 metadata field exceeds isolation IPC capacity";
            return -1;
        }
    }
    return count;
}

#ifdef VST3_GRAPH_WORKER
static double graph_handle;
static long restart_baseline, edit_baseline;
#define HOST_CALL(function, ...) function##_for(graph_handle, ##__VA_ARGS__)

static long open_graph(struct isolation_buffers *audio, const struct request *request,
                       const char *path, const char *id) {
    graph_handle = vst3_host_open_instance(path, id, request->sample_rate, request->frames, request->channels);
    if (isnan(graph_handle)) return -1;
    restart_baseline = edit_baseline = 0;
    struct vst3_graph_data *graph = &audio->vst3;
    struct descriptor *entry = &graph->descriptor;
    graph->index = HOST_CALL(vst3_host_open_index);
    graph->audio_inputs = (uint32_t)HOST_CALL(vst3_host_n_audio_in);
    graph->audio_outputs = (uint32_t)HOST_CALL(vst3_host_n_audio_out);
    long count = HOST_CALL(vst3_host_n_params);
    if (count < 0 || count > VST3_HOST_MAX_PARAMS ||
        copy_text(entry->id, sizeof entry->id, HOST_CALL(vst3_host_plugin_id)) < 0 ||
        copy_text(entry->name, sizeof entry->name, HOST_CALL(vst3_host_plugin_name)) < 0) {
        worker_error = "VST3 graph metadata exceeds isolation IPC capacity";
        return -1;
    }
    for (long i = 0; i < count; i++) {
        double id_value = HOST_CALL(vst3_host_param_id, i);
        if (!(id_value >= 0 && id_value < UINT32_MAX) || trunc(id_value) != id_value) {
            worker_error = "invalid VST3 graph parameter id";
            return -1;
        }
        audio->parameter_ids[i] = (uint32_t)id_value;
        struct vst3_graph_parameter *param = &graph->parameters[i];
        param->min = HOST_CALL(vst3_host_param_min, i);
        param->max = HOST_CALL(vst3_host_param_max, i);
        param->initial = HOST_CALL(vst3_host_param_default, i);
        param->initial_normalized = HOST_CALL(vst3_host_param_default_normalized, i);
        param->steps = HOST_CALL(vst3_host_param_steps, i);
        param->readonly = HOST_CALL(vst3_host_param_is_readonly, i) != 0;
        param->bypass = HOST_CALL(vst3_host_param_is_bypass, i) != 0;
        if (copy_text(param->name, sizeof param->name, HOST_CALL(vst3_host_param_name, i)) < 0 ||
            copy_text(param->units, sizeof param->units, HOST_CALL(vst3_host_param_units, i)) < 0) {
            worker_error = "VST3 graph parameter text exceeds isolation IPC capacity";
            return -1;
        }
    }
    return count;
}

static int graph_command(struct isolation_buffers *audio, const struct request *request) {
    if (request->operation != VST3_GRAPH_QUERY) {
        worker_error = "invalid VST3 graph operation";
        return -1;
    }
    struct vst3_graph_data *graph = &audio->vst3;
    switch (request->vst3_query) {
    case VST3_GRAPH_VALUE: graph->result = HOST_CALL(vst3_host_param_value, graph->id); break;
    case VST3_GRAPH_PLAIN: graph->result = HOST_CALL(vst3_host_param_plain, graph->id, graph->value); break;
    case VST3_GRAPH_NORMALIZED: graph->result = HOST_CALL(vst3_host_param_normalized, graph->id, graph->value); break;
    case VST3_GRAPH_LATENCY: graph->result = HOST_CALL(vst3_host_latency); break;
    case VST3_GRAPH_RESTARTS: graph->result = (double)(HOST_CALL(vst3_host_n_restart_requests) - restart_baseline); break;
    case VST3_GRAPH_EDITS: graph->result = (double)(HOST_CALL(vst3_host_n_plugin_edits) - edit_baseline); break;
    case VST3_GRAPH_RESET_COUNTERS:
        restart_baseline = HOST_CALL(vst3_host_n_restart_requests);
        edit_baseline = HOST_CALL(vst3_host_n_plugin_edits);
        break;
    default: worker_error = "invalid VST3 graph query"; return -1;
    }
    return 0;
}

static void close_plugin(void) {
    vst3_host_close_instance(graph_handle);
}
#else
#define HOST_CALL(function, ...) function(__VA_ARGS__)
#define close_plugin vst3_host_close
#define graph_command NULL
#endif

static long open_plugin(struct isolation_buffers *audio, const struct request *request,
                        const char *path, const char *id) {
    worker_error = NULL;
#ifdef VST3_GRAPH_WORKER
    return open_graph(audio, request, path, id);
#else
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
#endif
}

static int process_block(struct isolation_buffers *audio, const struct request *request) {
    long frames = (long)HOST_CALL(vst3_host_block_size);
    long channels = (long)HOST_CALL(vst3_host_channels);
    if (request->n_updates > VST3_HOST_MAX_PARAMS) return -1;

    double token = HOST_CALL(vst3_in_fill, audio->input, frames, channels);
    for (uint32_t i = 0; i < request->n_updates && !isnan(token); i++) {
        struct parameter_update update = audio->updates[i];
        if (!(update.value >= 0 && update.value <= 1)) return -1;
        token = HOST_CALL(vst3_set_param, token, update.id, update.value);
    }
    if (isnan(token)) return -1;
    double output = HOST_CALL(vst3_process, token, -1, 0, -1, 0, -1, 0, -1, 0);
    if (!HOST_CALL(vst3_out_valid, output)) return -1;
    for (long frame = 0; frame < frames; frame++) {
        for (long ch = 0; ch < channels; ch++) {
            audio->output[frame * channels + ch] = HOST_CALL(vst3_out_sample, output, (double)frame, (double)ch);
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    const struct isolation_host host = { scan, open_plugin, process_block, close_plugin, last_error, graph_command };
    return isolation_worker_main(argc, argv, &host);
}
