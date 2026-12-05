#include "../csrc/lv2_host.h"
#include "../contrib/clap-isolation/resources.h"

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>

#define GAIN "urn:audioplugins:test:gain"
#define POLE "urn:audioplugins:test:onepole"
#define LOOK "urn:audioplugins:test:lookahead"
#define NOTE "urn:audioplugins:test:notegain"

static double gain(double handle, double token, double id, double value) {
    return lv2_process_for(handle, token, id, value, -1, 0, -1, 0, -1, 0);
}

static void check_chain(const char *worker, const char *path) {
    assert(lv2_host_scan(path) > 0);
    double local = lv2_host_open_instance(path, GAIN, 48000, 4, 1);
    double remote = lv2_host_open_isolated_instance(worker, path, POLE, 48000, 4, 1, 2000);
    assert(isfinite(local) && isfinite(remote) && local != remote);
    assert(strcmp(lv2_host_plugin_uri_for(remote), POLE) == 0);
    long index = lv2_host_open_index_for(remote);
    assert(strcmp(lv2_host_scan_uri(index), POLE) == 0);
    assert(lv2_host_n_audio_in_for(remote) == 1 && lv2_host_n_audio_out_for(remote) == 1);
    assert(lv2_host_n_params_for(remote) == 1 && lv2_host_param_id_for(remote, 0) == 0);
    assert(strcmp(lv2_host_param_symbol_for(remote, 0), "a") == 0);
    assert(lv2_host_param_min_for(remote, 0) == 0 && lv2_host_param_max_for(remote, 0) == 1);
    assert(lv2_host_param_default_for(remote, 0) == 0.5);
    assert(lv2_host_param_value_for(remote, 0) == 0.5);

    const double input[] = {1, 0, 0, 0};
    double token = lv2_in_fill_for(local, input, 4, 1);
    double local_out = gain(local, token, 0, 0.5);
    assert(isnan(gain(remote, token, 0, 0.5)));
    token = lv2_in_copy_for(remote, local, local_out);
    assert(lv2_in_sample_for(remote, token, 0, 0) == 0.5);
    assert(lv2_expect_for(remote, token, index) == token);
    token = lv2_set_param_for(remote, token, 0, 0.25);
    double output = gain(remote, token, 0, 0.5);
    assert(lv2_host_param_value_for(remote, 0) == 0.5);
    assert(lv2_out_count_for(remote, output) == 4);
    assert(lv2_out_peak_for(remote, output) == 0.25);
    assert(lv2_out_rms_for(remote, output) > 0);
    for (long i = 0; i < 4; i++)
        assert(lv2_out_sample_for(remote, output, i, 0) == ldexp(0.25, -(int)i));
    assert(isnan(gain(remote, token, 0, 0.5)));

    const double silence[] = {0, 0};
    token = lv2_in_fill_for(remote, silence, 2, 1);
    double dropped = lv2_set_param_for(remote, token, 0, 0.75);
    assert(isfinite(dropped));
    token = lv2_in_fill_for(remote, silence, 2, 1);
    output = gain(remote, token, -1, 0);
    assert(lv2_out_sample_for(remote, output, 0, 0) == 0.015625);
    assert(lv2_host_param_value_for(remote, 0) == 0.5);
    assert(lv2_host_n_process_for(remote) == 2);
    lv2_host_reset_counters_for(remote);
    assert(lv2_host_n_process_for(remote) == 0);

    token = lv2_in_copy_for(local, remote, output);
    output = gain(local, token, -1, 0);
    assert(lv2_out_sample_for(local, output, 0, 0) == 0.0078125);
    lv2_host_close_instance(remote);
    lv2_host_close_instance(local);

    remote = lv2_host_open_isolated_instance(worker, path, LOOK, 48000, 4, 1, 2000);
    assert(isfinite(remote));
    assert(lv2_host_latency_for(remote) == 16);
    assert(lv2_host_port_value_for(remote, 2) == 16);
    assert(isnan(lv2_host_param_value_for(remote, 2)));
    lv2_host_close_instance(remote);
}

static void check_resources(int descriptors, int mappings) {
    assert(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    assert(descriptors >= 0 && descriptor_count() == descriptors);
    assert(mappings >= 0 && mapping_count() == mappings);
}

static void check_diagnostic(const char *mode, const char *expected) {
    const char *actual = lv2_host_last_error();
    if (!strstr(actual, expected)) fprintf(stderr, "%s: expected '%s', got '%s'\n", mode, expected, actual);
    assert(strstr(actual, expected));
}

static void check_fault(const char *worker, const char *path, const char *mode, const char *diagnostic) {
    int descriptors = descriptor_count();
    int mappings = mapping_count();
    assert(setenv("AP_LV2_TEST_FAULT", mode, 1) == 0);
    double remote = lv2_host_open_isolated_instance(worker, path, GAIN, 48000, 4, 1, 500);
    if (strcmp(mode, "open") == 0) {
        assert(isnan(remote));
        check_diagnostic(mode, diagnostic);
    } else if (strcmp(mode, "close") == 0) {
        assert(isfinite(remote));
        lv2_host_close_instance(remote);
        check_diagnostic(mode, diagnostic);
    } else {
        assert(isfinite(remote));
        const double input[] = {1, 0, 0, 0};
        double token = lv2_in_fill_for(remote, input, 4, 1);
        double previous = NAN;
        if (strcmp(mode, "process-second") == 0) {
            previous = gain(remote, token, 0, 0.5);
            assert(lv2_out_valid_for(remote, previous));
            token = lv2_in_fill_for(remote, input, 4, 1);
        }
        assert(isnan(gain(remote, token, 0, 0.5)));
        check_diagnostic(mode, diagnostic);
        assert(!lv2_host_is_open_for(remote) && !lv2_out_valid_for(remote, previous));
        assert(!*lv2_host_plugin_uri_for(remote) && !*lv2_host_plugin_name_for(remote));
        lv2_host_close_instance(remote);
    }
    check_resources(descriptors, mappings);
}

static void check_atom_ports(const char *worker, const char *path, const char *marker) {
    int descriptors = descriptor_count();
    int mappings = mapping_count();
    assert(setenv("AP_LV2_TEST_ATOM_TEARDOWN", marker, 1) == 0);
    double remote = lv2_host_open_isolated_instance(worker, path, NOTE, 48000, 4, 1, 2000);
    assert(isnan(remote));
    assert(strstr(lv2_host_last_error(), "audio and control ports"));
    check_resources(descriptors, mappings);
    assert(unsetenv("AP_LV2_TEST_ATOM_TEARDOWN") == 0);
    FILE *teardown = fopen(marker, "rb");
    assert(teardown);
    assert(fgetc(teardown) == 'D' && fgetc(teardown) == 'C' && fgetc(teardown) == EOF);
    fclose(teardown);

    double local = lv2_host_open_instance(path, NOTE, 48000, 4, 1);
    assert(isfinite(local) && lv2_host_n_atom_ports_for(local) > 0);
    lv2_host_close_instance(local);
}

int main(int argc, char **argv) {
    if (argc != 6) return EXIT_FAILURE;
    const char *worker = argv[1], *path = argv[2], *fault = argv[3], *midi = argv[4];
    check_chain(worker, path);
    check_atom_ports(worker, midi, argv[5]);
    check_fault(worker, fault, "open", "worker exit 86");
    char signal_status[32];
    snprintf(signal_status, sizeof signal_status, "worker signal %d", SIGTERM);
    check_fault(worker, fault, "process-second", signal_status);
    check_fault(worker, fault, "timeout", "timed out");
    check_fault(worker, fault, "close", "worker exit 86");
    check_chain(worker, path);
    puts("standalone LV2 graph passed");
    return EXIT_SUCCESS;
}
