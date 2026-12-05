#include "isolation_worker.h"

#include <math.h>
#include <string.h>

_Static_assert(CLAP_ISOLATION_MAX_EVENTS <= ISOLATION_MAX_PARAMS, "CLAP events exceed isolation IPC capacity");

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
    struct graph_metadata *graph = &audio->graph;
    snprintf(graph->plugin.id, sizeof graph->plugin.id, "%s", clap_host_plugin_id());
    snprintf(graph->plugin.name, sizeof graph->plugin.name, "%s", clap_host_plugin_name());
    graph->index = clap_host_open_index();
    graph->audio_in = (long)clap_host_n_audio_in();
    graph->audio_out = (long)clap_host_n_audio_out();
    for (long i = 0; i < count; i++) {
        audio->parameter_ids[i] = (uint32_t)clap_host_param_id(i);
        struct graph_parameter *param = &graph->parameters[i];
        param->min = clap_host_param_min(i);
        param->max = clap_host_param_max(i);
        param->initial = clap_host_param_default(i);
        snprintf(param->name, sizeof param->name, "%s", clap_host_param_name(i));
    }
    return count;
}

static int process_block(struct isolation_buffers *audio, const struct request *request) {
    long frames = (long)clap_host_block_size();
    long channels = (long)clap_host_channels();
    int graph = request->operation == GRAPH_PROCESS;
    if (request->n_updates > (graph ? CLAP_ISOLATION_MAX_EVENTS : CLAP_HOST_MAX_PARAMS)) return -1;

    double token = clap_in_fill(audio->input, frames, channels);
    double output;
    if (graph) {
        output = clap_host_process_graph_events(token, audio->updates, request->n_updates);
    } else {
        for (uint32_t i = 0; i < request->n_updates && !isnan(token); i++) {
            struct parameter_update update = audio->updates[i];
            token = clap_set_param(token, update.id, update.value);
        }
        if (isnan(token)) return -1;
        output = clap_process(token, -1, 0, -1, 0, -1, 0, -1, 0);
    }
    if (!clap_out_valid(output)) return -1;
    for (long i = 0; i < frames; i++) {
        for (long ch = 0; ch < channels; ch++) {
            audio->output[i * channels + ch] = clap_out_sample(output, (double)i, (double)ch);
        }
    }
    return 0;
}

static int graph_command(struct isolation_buffers *audio, const struct request *request) {
    switch (request->operation) {
    case GRAPH_PROCESS:
        return process_block(audio, request);
    case GRAPH_PARAM:
        audio->query_value = clap_host_param_value(request->parameter_id);
        return 0;
    case GRAPH_LATENCY:
        audio->query_value = clap_host_latency();
        return 0;
    default:
        return -1;
    }
}

int main(int argc, char **argv) {
    const struct isolation_host host = {
        scan, open_plugin, process_block, clap_host_close, clap_host_last_error, graph_command,
    };
    return isolation_worker_main(argc, argv, &host);
}
