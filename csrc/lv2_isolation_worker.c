#include "isolation_worker.h"
#include "lv2_host.h"

#include <math.h>
#include <string.h>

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
    struct lv2_graph_metadata *metadata = &audio->lv2_graph;
    for (long i = 0; i < count; i++) {
        struct graph_parameter *param = &metadata->parameters[i];
        param->min = lv2_host_param_min(i);
        param->max = lv2_host_param_max(i);
        param->initial = lv2_host_param_default(i);
        snprintf(param->name, sizeof param->name, "%s", lv2_host_param_name(i));
        snprintf(metadata->symbols[i], sizeof metadata->symbols[i], "%s", lv2_host_param_symbol(i));
    }
#ifdef LV2_GRAPH_WORKER
    struct lv2_graph_metadata *graph = metadata;
    snprintf(graph->uri, sizeof graph->uri, "%s", lv2_host_plugin_uri());
    snprintf(graph->name, sizeof graph->name, "%s", lv2_host_plugin_name());
    graph->index = -1;
    for (long i = 0; ; i++) {
        const char *candidate = lv2_host_scan_uri(i);
        if (!*candidate) break;
        if (strcmp(candidate, graph->uri) == 0) {
            graph->index = i;
            break;
        }
    }
    graph->audio_in = (long)lv2_host_n_audio_in();
    graph->audio_out = (long)lv2_host_n_audio_out();
    graph->atom_ports = (long)lv2_host_n_atom_ports();
#endif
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

#ifdef LV2_GRAPH_WORKER
static int graph_command(struct isolation_buffers *audio, const struct request *request) {
    switch (request->operation) {
    case GRAPH_PARAM:
        audio->query_value = lv2_host_param_value(request->parameter_id);
        return 0;
    case GRAPH_PORT:
        audio->query_value = lv2_host_port_value(request->parameter_id);
        return 0;
    case GRAPH_LATENCY:
        audio->query_value = lv2_host_latency();
        return 0;
    default:
        return -1;
    }
}
#endif

int main(int argc, char **argv) {
    const struct isolation_host host = {
        .open = open_plugin, .process = process_block, .close = lv2_host_close, .last_error = lv2_host_last_error,
#ifdef LV2_GRAPH_WORKER
        .graph_command = graph_command,
#endif
    };
    return isolation_worker_main(argc, argv, &host);
}
