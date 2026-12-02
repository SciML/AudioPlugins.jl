#include "../../csrc/clap_isolation.h"

#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

enum { FRAMES = 8, CHANNELS = 2, COMMAND_MS = 5000, HANG_MS = 300 };

static const struct request OPEN_GAIN = {
    .operation = OPEN, .frames = FRAMES, .channels = CHANNELS, .sample_rate = 48000,
};

static int failures;

static void check(int ok, const char *description) {
    printf("  %s: %s\n", description, ok ? "ok" : "FAIL");
    if (!ok) failures++;
}

static int descriptor_count(void) {
    DIR *directory = opendir("/proc/self/fd");
    if (!directory) return -1;
    int count = 0;
    while (readdir(directory)) count++;
    closedir(directory);
    return count;
}

static int mapping_count(void) {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps) return -1;
    char line[512];
    int count = 0;
    while (fgets(line, sizeof line, maps)) {
        if (strstr(line, "/memfd:clap-isolation")) count++;
    }
    int error = ferror(maps);
    fclose(maps);
    return error ? -1 : count;
}

static double sample(int i) { return (i - 7) / 8.0; }

static struct result process(struct worker *worker, double gain, int timeout_ms) {
    for (int i = 0; i < FRAMES * CHANNELS; i++) worker->audio->input[i] = sample(i);
    worker->audio->updates[0] = (struct parameter_update){ .id = 0, .value = gain };
    return exchange(worker, (struct request){ .operation = PROCESS, .n_updates = 1 }, timeout_ms);
}

static int exact_gain(const struct isolation_buffers *audio, double gain) {
    for (int i = 0; i < FRAMES * CHANNELS; i++) {
        if (audio->output[i] != sample(i) * gain) return 0;
    }
    return 1;
}

static int expect_reply(struct result result, int64_t value) {
    return result.outcome == REPLY && result.value == value;
}

static void exercise(const char *executable, const char *bundle, const char *fault,
                     enum operation failed_at, enum outcome expected) {
    printf("worker case: %s\n", fault ? fault : "clean gain");

    int descriptors = descriptor_count();
    int mappings = mapping_count();
    struct worker worker;
    if ((fault ? setenv("AP_CLAP_TEST_FAULT", fault, 1) : unsetenv("AP_CLAP_TEST_FAULT")) != 0 ||
        start_worker(&worker, executable, bundle, "ap.gain") != 0) {
        perror("start_worker");
        check(0, "launch");
        return;
    }
    pid_t pid = worker.pid;

    for (enum operation operation = SCAN; operation <= CLOSE; operation++) {
        int timeout = expected == DEADLINE && operation == failed_at ? HANG_MS : COMMAND_MS;
        int64_t start = monotonic_ms();
        struct request request = operation == OPEN ? OPEN_GAIN : (struct request){ .operation = operation };
        struct result result = operation == PROCESS
            ? process(&worker, 0.5, timeout)
            : exchange(&worker, request, timeout);

        if (expected != REPLY && operation == failed_at) {
            int64_t elapsed = monotonic_ms() - start;
            printf("  failure result %d, wait status %#x, elapsed %lld ms\n",
                   result.outcome, (unsigned)result.wait_status, (long long)elapsed);
            check(result.outcome == expected, "parent observed the expected failure");
            if (expected == DEADLINE) {
                check(elapsed >= HANG_MS && elapsed < COMMAND_MS, "test-controlled deadline bounded the hang");
                check(result.wait_status >= 0 && WIFSIGNALED(result.wait_status) &&
                      WTERMSIG(result.wait_status) == SIGKILL, "hung worker was killed");
            } else {
                check(elapsed < COMMAND_MS, "parent observed the exit before the deadline");
                check(result.wait_status >= 0 && WIFEXITED(result.wait_status) &&
                      WEXITSTATUS(result.wait_status) == 86, "worker exited with fixture status 86");
            }
            break;
        }

        const char *stage[] = { "discover three descriptors", "open ap.gain", "process gain block", "close and exit" };
        int replied = expect_reply(result, operation == SCAN ? 3 : operation == OPEN ? 1 : 0);
        check(replied, stage[operation]);
        if (!replied) break;
        if (operation == PROCESS) {
            check(exact_gain(worker.audio, 0.5), "every stereo sample matches gain 0.5");
            result = process(&worker, 0.25, COMMAND_MS);
            check(expect_reply(result, 0) && exact_gain(worker.audio, 0.25),
                  "next stereo block matches gain 0.25");
            if (!worker.pid) break;
        }
    }

    check(!worker.pid, "worker retired");
    if (worker.pid) exchange(&worker, (struct request){ .operation = CLOSE }, COMMAND_MS);
    check(waitpid(pid, NULL, WNOHANG) == -1 && errno == ECHILD, "child reaped");
    check(descriptors >= 0 && descriptor_count() == descriptors, "parent descriptors released");
    check(mappings >= 0 && mapping_count() == mappings, "parent shared mapping released");
}

static int in_process(const char *bundle) {
    const double samples[FRAMES * CHANNELS] = {0};
    if (clap_host_scan(bundle) != 3 ||
        clap_host_open(bundle, "ap.gain", OPEN_GAIN.sample_rate, FRAMES, CHANNELS) != 0) {
        fprintf(stderr, "%s\n", clap_host_last_error());
        return EXIT_FAILURE;
    }

    double input = clap_in_fill(samples, FRAMES, CHANNELS);
    double output = clap_process(input, 0, 0.5, -1, 0, -1, 0, -1, 0);
    int valid = clap_out_valid(output) == 1;
    clap_host_close();
    puts("in-process call returned");
    return valid ? EXIT_SUCCESS : EXIT_FAILURE;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc == 3 && strcmp(argv[1], "--in-process") == 0) return in_process(argv[2]);
    if (argc != 4) return EXIT_FAILURE;
    const char *executable = argv[1], *clean = argv[2], *faulty = argv[3];

    exercise(executable, faulty, NULL, CLOSE, REPLY);
    exercise(executable, faulty, "discovery", SCAN, WORKER_EXIT);
    exercise(executable, clean, NULL, CLOSE, REPLY);
    exercise(executable, faulty, "initialization", OPEN, WORKER_EXIT);
    exercise(executable, clean, NULL, CLOSE, REPLY);
    exercise(executable, faulty, "processing", PROCESS, WORKER_EXIT);
    exercise(executable, clean, NULL, CLOSE, REPLY);
    exercise(executable, faulty, "hang", PROCESS, DEADLINE);
    exercise(executable, clean, NULL, CLOSE, REPLY);
    if (failures) fprintf(stderr, "%d checks failed\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
