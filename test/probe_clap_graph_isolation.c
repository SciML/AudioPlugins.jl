#include "../csrc/clap_host.h"
#include "../contrib/clap-isolation/resources.h"

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

static double gain(double handle, double token, double id, double value) {
    return clap_process_for(handle, token, id, value, -1, 0, -1, 0, -1, 0);
}

static void check_chain(const char *worker, const char *bundle) {
    double local = clap_host_open_instance(bundle, "ap.gain", 48000, 4, 2);
    double remote = clap_host_open_isolated_instance(worker, bundle, "ap.onepole", 48000, 4, 2, 2000);
    assert(isfinite(local) && isfinite(remote) && local != remote);
    assert(strcmp(clap_host_plugin_id_for(remote), "ap.onepole") == 0);
    assert(clap_host_open_index_for(remote) == 1);
    assert(clap_host_n_audio_in_for(remote) == 2);
    assert(clap_host_n_audio_out_for(remote) == 2);
    assert(clap_host_latency_for(remote) == 0);
    assert(clap_host_n_params_for(remote) == 1);
    assert(clap_host_param_id_for(remote, 0) == 0);
    assert(clap_host_param_min_for(remote, 0) == 0);
    assert(clap_host_param_max_for(remote, 0) == 1);
    assert(clap_host_param_default_for(remote, 0) == 0.25);
    assert(clap_host_param_value_for(remote, 0) == 0.25);
    assert(strcmp(clap_host_param_name_for(remote, 0), "Coefficient") == 0);

    double signal[] = {1, -1, 0, 0, 0, 0, 0, 0};
    double local_in = clap_in_fill_for(local, signal, 4, 2);
    double local_out = gain(local, local_in, 0, 0.5);
    assert(isnan(gain(remote, local_in, 0, 0.5)));
    double remote_in = clap_in_copy_for(remote, local, local_out);
    assert(clap_in_sample_for(remote, remote_in, 0, 1) == -0.5);
    assert(isnan(clap_expect_id_for(remote, remote_in, 1, clap_host_id_fingerprint("ap.gain"))));
    assert(clap_expect_for(remote, remote_in, 1) == remote_in);
    assert(clap_expect_id_for(remote, remote_in, 1, clap_host_id_fingerprint("ap.onepole")) == remote_in);
    remote_in = clap_set_param_for(remote, remote_in, 0, 0.25);
    double remote_out = gain(remote, remote_in, 0, 0.5);
    assert(clap_host_param_value_for(remote, 0) == 0.5);
    assert(clap_out_count_for(remote, remote_out) == 4);
    assert(clap_out_peak_for(remote, remote_out) == 0.25);
    assert(clap_out_rms_for(remote, remote_out) > 0);
    for (long frame = 0; frame < 4; frame++) {
        double sample = ldexp(0.25, -(int)frame);
        assert(clap_out_sample_for(remote, remote_out, (double)frame, 0) == sample);
        assert(clap_out_sample_for(remote, remote_out, (double)frame, 1) == -sample);
    }

    const double silence[] = {0, 0};
    remote_in = clap_in_fill_for(remote, silence, 1, 2);
    remote_out = gain(remote, remote_in, -1, 0);
    assert(clap_out_sample_for(remote, remote_out, 0, 0) == 0.015625);
    assert(clap_host_n_process_for(remote) == 2);
    clap_host_reset_counters_for(remote);
    assert(clap_host_n_process_for(remote) == 0);
    clap_host_close_instance(remote);
    clap_host_close_instance(local);
}

static void check_resources(int descriptors, int mappings) {
    assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    assert(descriptors >= 0 && descriptor_count() == descriptors);
    assert(mappings >= 0 && mapping_count() == mappings);
}

static void check_failure(const char *worker, const char *bundle, const char *fault, const char *diagnostic) {
    int descriptors = descriptor_count();
    int mappings = mapping_count();
    assert(setenv("AP_CLAP_TEST_FAULT", fault, 1) == 0);
    double handle = clap_host_open_isolated_instance(worker, bundle, "", 48000, 4, 1, 500);
    if (strcmp(fault, "initialization") == 0) {
        assert(isnan(handle));
        assert(strstr(clap_host_last_error(), diagnostic));
        check_resources(descriptors, mappings);
        return;
    }
    assert(isfinite(handle));
    if (strcmp(fault, "teardown") == 0) {
        clap_host_close_instance(handle);
        assert(strstr(clap_host_last_error(), diagnostic));
        check_resources(descriptors, mappings);
        return;
    }
    const double input[] = {1, 0, 0, 0};
    double token = clap_in_fill_for(handle, input, 4, 1);
    double previous = NAN;
    if (strcmp(fault, "processing-second") == 0) {
        previous = gain(handle, token, 0, 0.5);
        assert(clap_out_valid_for(handle, previous));
        token = clap_in_fill_for(handle, input, 4, 1);
    }
    double output = gain(handle, token, 0, 0.5);
    assert(isnan(output));
    assert(strstr(clap_host_last_error(), diagnostic));
    assert(!clap_host_is_open_for(handle));
    assert(!*clap_host_plugin_name_for(handle));
    assert(!*clap_host_plugin_id_for(handle));
    assert(!*clap_host_plugin_path_for(handle));
    assert(clap_host_n_params_for(handle) == 0);
    assert(!clap_out_valid_for(handle, output));
    assert(!clap_out_valid_for(handle, previous));
    clap_host_close_instance(handle);
    check_resources(descriptors, mappings);
}

static void check_parameter_events(const char *worker, const char *bundle) {
    assert(setenv("AP_CLAP_TEST_FAULT", "event-count", 1) == 0);
    double local = clap_host_open_instance(bundle, "ap.gain", 48000, 4, 1);
    double remote = clap_host_open_isolated_instance(worker, bundle, "ap.gain", 48000, 4, 1, 2000);
    assert(isfinite(local) && isfinite(remote));
    const double input[] = {0, 0, 0, 0};
    const double handles[] = {local, remote};
    for (size_t i = 0; i < sizeof handles / sizeof *handles; i++) {
        double handle = handles[i];
        double token = clap_in_fill_for(handle, input, 4, 1);
        token = clap_set_param_for(handle, token, 0, 0.5);
        double output = gain(handle, token, 0, 0.5);
        assert(clap_out_sample_for(handle, output, 0, 0) == 2);

        token = clap_in_fill_for(handle, input, 4, 1);
        output = gain(handle, token, -1, 0);
        assert(clap_out_sample_for(handle, output, 0, 0) == 0);
        token = clap_in_fill_for(handle, input, 4, 1);
        output = gain(handle, token, 0, 0.5);
        assert(clap_out_sample_for(handle, output, 0, 0) == 1);

        token = clap_in_fill_for(handle, input, 4, 1);
        token = clap_set_param_for(handle, token, 0, 0.25);
        output = gain(handle, token, 0, 0.75);
        assert(clap_out_sample_for(handle, output, 0, 0) == 2);
        assert(clap_out_sample_for(handle, output, 1, 0) == 0.25);
        assert(clap_out_sample_for(handle, output, 2, 0) == 0.75);

        token = clap_in_fill_for(handle, input, 4, 1);
        token = clap_set_param_for(handle, token, 0, 0.25);
        output = gain(handle, token, 0, 0.75);
        assert(clap_out_sample_for(handle, output, 0, 0) == 0);
        clap_host_close_instance(handle);
    }
}

static void check_parameter_refill(const char *worker, const char *bundle) {
    double local = clap_host_open_instance(bundle, "ap.gain", 48000, 4, 1);
    double remote = clap_host_open_isolated_instance(worker, bundle, "ap.gain", 48000, 4, 1, 2000);
    assert(isfinite(local) && isfinite(remote));
    const double input[] = {1, 0, 0, 0};
    const double handles[] = {local, remote};
    for (size_t i = 0; i < sizeof handles / sizeof *handles; i++) {
        double handle = handles[i];
        double token = clap_in_fill_for(handle, input, 4, 1);
        assert(isfinite(clap_set_param_for(handle, token, 0, 0.5)));
        token = clap_in_fill_for(handle, input, 4, 1);
        token = clap_set_param_for(handle, token, 0, 0.5);
        double output = gain(handle, token, -1, 0);
        assert(clap_out_sample_for(handle, output, 0, 0) == 0.5);

        token = clap_in_fill_for(handle, input, 4, 1);
        assert(isfinite(clap_set_param_for(handle, token, 0, 0.75)));
        token = clap_in_tone_for(handle, 4.0 / 48000, CLAP_WAVE_IMPULSE, 0, 1);
        token = clap_set_param_for(handle, token, 0, 0.75);
        output = gain(handle, token, -1, 0);
        assert(clap_out_sample_for(handle, output, 0, 0) == 0.75);

        token = clap_in_fill_for(handle, input, 4, 1);
        assert(isfinite(clap_set_param_for(handle, token, 0, 0.5)));
        token = clap_in_copy_for(handle, handle, output);
        token = clap_set_param_for(handle, token, 0, 0.5);
        output = gain(handle, token, -1, 0);
        assert(clap_out_sample_for(handle, output, 0, 0) == 0.375);
        clap_host_close_instance(handle);
    }
}

static void check_sample_clock(const char *worker, const char *fixture) {
    assert(setenv("AP_CLAP_TEST_FAULT", "steady-time", 1) == 0);
    const double input[] = {0, 0, 0, 0};
    const double handles[] = {
        clap_host_open_isolated_instance(worker, fixture, "ap.gain", 48000, 4, 1, 2000),
        clap_host_open_instance(fixture, "ap.gain", 48000, 4, 1),
    };
    for (size_t i = 0; i < sizeof handles / sizeof *handles; i++) {
        double handle = handles[i];
        assert(isfinite(handle));
        for (int block = 0; block < 3; block++) {
            double token = clap_in_fill_for(handle, input, 4, 1);
            double output = gain(handle, token, -1, 0);
            assert(clap_out_sample_for(handle, output, 0, 0) == 4 * block);
            assert(clap_host_n_process_for(handle) == (block < 2 ? block + 1 : 1));
            if (block == 1) {
                clap_host_reset_counters_for(handle);
                assert(clap_host_n_process_for(handle) == 0);
            }
        }
        clap_host_close_instance(handle);
    }
}

static void check_full_queue(const char *worker, const char *bundle) {
    const double input[] = {1, 0, 0, 0};
    const double handles[] = {
        clap_host_open_isolated_instance(worker, bundle, "ap.gain", 48000, 4, 1, 2000),
        clap_host_open_instance(bundle, "ap.gain", 48000, 4, 1),
    };
    for (size_t i = 0; i < sizeof handles / sizeof *handles; i++) {
        double handle = handles[i];
        assert(isfinite(handle));
        double token = clap_in_fill_for(handle, input, 4, 1);
        int queued = 0;
        for (; queued < CLAP_HOST_MAX_PARAMS + CLAP_HOST_PARAM_SLOTS; queued++) {
            double value = queued % 2 == 0 ? 0.25 : 0.5;
            if (isnan(clap_set_param_for(handle, token, 0, value))) break;
        }
        double output = gain(handle, token, 0, 0.75);
        assert(clap_out_sample_for(handle, output, 0, 0) == 0.75);
        assert(queued == CLAP_HOST_MAX_PARAMS);
        clap_host_close_instance(handle);
    }
}

static void check_local_process_error(const char *fixture) {
    assert(setenv("AP_CLAP_TEST_FAULT", "process-error-second", 1) == 0);
    const double input[] = {1, 0, 0, 0};
    for (int slot = 0; slot < 2; slot++) {
        double handle = clap_host_open_instance(fixture, "ap.gain", 48000, 4, 1);
        assert(isfinite(handle));
        double token = clap_in_fill_for(handle, input, 4, 1);
        double previous = gain(handle, token, -1, 0);
        assert(clap_out_valid_for(handle, previous));

        for (int attempt = 0; attempt < 2; attempt++) {
            token = clap_in_fill_for(handle, input, 4, 1);
            if (!slot) token = clap_set_param_for(handle, token, 0, 0.25);
            double output = gain(handle, token, slot ? 0 : -1, 0.25);
            if (attempt == 0) {
                assert(isnan(output));
                assert(strstr(clap_host_last_error(), "CLAP_PROCESS_ERROR"));
                assert(clap_host_is_open_for(handle));
                assert(!clap_out_valid_for(handle, previous));
                assert(isnan(clap_in_copy_for(handle, handle, previous)));
            } else {
                assert(clap_out_sample_for(handle, output, 0, 0) == 0.25);
            }
        }
        clap_host_close_instance(handle);
    }
}

int main(int argc, char **argv) {
    if (argc != 4) return EXIT_FAILURE;
    const char *worker = argv[1], *bundle = argv[2], *fixture = argv[3];
    check_chain(worker, bundle);
    check_parameter_events(worker, fixture);
    check_parameter_refill(worker, bundle);
    check_sample_clock(worker, fixture);
    check_full_queue(worker, bundle);
    check_local_process_error(fixture);
    check_failure(worker, fixture, "initialization", "worker exit 86");
    check_failure(worker, fixture, "processing", "worker exit 86");
    check_failure(worker, fixture, "processing-signal", "worker signal 11");
    check_failure(worker, fixture, "processing-second", "worker exit 86");
    check_failure(worker, fixture, "hang", "timed out");
    check_failure(worker, fixture, "process-error", "CLAP_PROCESS_ERROR");
    check_failure(worker, fixture, "teardown", "worker exit 86");
    check_chain(worker, bundle);
    puts("standalone CLAP graph passed");
    return EXIT_SUCCESS;
}
