#define VST3_GRAPH_ISOLATION 1
#include "vst3_host.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static double gain_step(double handle) {
    double input = vst3_in_tone_for(handle, 4.0 / 48000, VST3_WAVE_IMPULSE, 0, 1);
    input = vst3_expect_for(handle, input, 0);
    input = vst3_set_param_for(handle, input, 0, 0.125);
    return vst3_process_for(handle, input, -1, 0, -1, 0, -1, 0, -1, 0);
}

int main(int argc, char **argv) {
    assert(argc == 4);
    const char *worker = argv[1], *bundle = argv[2], *gain = argv[3];
    double ordinary = vst3_host_open_instance(bundle, gain, 48000, 4, 1);
    assert(isfinite(ordinary));
    double isolated = vst3_host_open_isolated_instance(worker, bundle, gain, 48000, 4, 1, 3000);
    if (!isfinite(isolated)) {
        fprintf(stderr, "%s\n", vst3_host_last_error());
        return 1;
    }

    assert(vst3_host_open_index_for(isolated) == 0);
    assert(strcmp(vst3_host_plugin_id_for(isolated), gain) == 0);
    assert(vst3_host_n_audio_in_for(isolated) == 1 && vst3_host_n_audio_out_for(isolated) == 1);
    assert(vst3_host_n_params_for(isolated) == 1);
    assert(strcmp(vst3_host_param_name_for(isolated, 0), "Gain") == 0);
    assert(vst3_host_param_default_normalized_for(isolated, 0) == 0.25);
    assert(vst3_host_param_plain_for(isolated, 0, 0.5) == 2);
    assert(vst3_host_param_normalized_for(isolated, 0, 2) == 0.5);
    assert(vst3_host_latency_for(isolated) == 0);

    double remote_output = gain_step(isolated);
    double local_output = gain_step(ordinary);
    assert(vst3_out_valid_for(isolated, remote_output) == 1);
    assert(vst3_out_valid_for(ordinary, local_output) == 1);
    assert(vst3_out_sample_for(isolated, remote_output, 0, 0) == 0.5);
    assert(vst3_out_sample_for(ordinary, local_output, 0, 0) == 0.5);
    assert(vst3_host_param_value_for(isolated, 0) == 0.125);

    double copy = vst3_in_copy_for(isolated, ordinary, local_output);
    assert(vst3_in_sample_for(isolated, copy, 0, 0) == 0.5);
    assert(isnan(vst3_expect_for(isolated, copy, 1)));
    copy = vst3_set_param_for(isolated, copy, 0, 0.125);
    double output = vst3_process_for(isolated, copy, 0, 0.5, -1, 0, -1, 0, -1, 0);
    assert(!vst3_out_valid_for(isolated, remote_output));
    assert(vst3_out_sample_for(isolated, output, 0, 0) == 1);
    assert(vst3_host_param_value_for(isolated, 0) == 0.5);
    assert(vst3_host_n_process_for(isolated) == 2);
    vst3_host_reset_counters_for(isolated);
    assert(vst3_host_n_process_for(isolated) == 0);

    copy = vst3_in_copy_for(ordinary, isolated, output);
    assert(vst3_in_sample_for(ordinary, copy, 0, 0) == 1);
    vst3_host_close_instance(isolated);
    assert(!vst3_host_is_open_for(isolated));
    assert(vst3_host_is_open_for(ordinary));
    vst3_host_close_instance(ordinary);
    return 0;
}
