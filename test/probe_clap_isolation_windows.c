#include "clap_isolation.h"
#include "isolation_worker.h"

#include <assert.h>
#include <stdio.h>
#include <wchar.h>

struct wait_step {
    DWORD count, timeout;
    int64_t elapsed_us;
    BOOL times_out;
};

static const struct wait_step *next_wait, *end_waits;
static int64_t elapsed_us;

static inline BOOL probe_counter(LARGE_INTEGER *counter) {
    if (!next_wait) return QueryPerformanceCounter(counter);
    counter->QuadPart = 10 * elapsed_us;
    return TRUE;
}

static inline BOOL probe_frequency(LARGE_INTEGER *frequency) {
    if (!next_wait) return QueryPerformanceFrequency(frequency);
    frequency->QuadPart = 10000000;
    return TRUE;
}

static ULONGLONG __attribute__((unused)) probe_tick_count(void) {
    if (!next_wait) return GetTickCount64();
    /* A coarse clock ticks 0.1 ms after the command starts. */
    return elapsed_us ? 16 : 0;
}

static BOOL probe_signal(HANDLE event) {
    if (next_wait) elapsed_us = 100;
    return SetEvent(event);
}

static DWORD probe_wait(DWORD count, const HANDLE *handles, BOOL all, DWORD timeout) {
    if (!next_wait) return WaitForMultipleObjects(count, handles, all, timeout);
    assert(next_wait != end_waits);
    const struct wait_step *step = next_wait++;
    if (timeout != step->timeout) {
        fprintf(stderr, "worker wait budget: expected %lu ms, got %lu ms\n", step->timeout, timeout);
    }
    assert(count == step->count && !all && timeout == step->timeout);
    elapsed_us = step->elapsed_us;
    if (step->times_out) return WAIT_TIMEOUT;
    return WaitForMultipleObjects(count, handles, all, 5000);
}

#define QueryPerformanceCounter probe_counter
#define QueryPerformanceFrequency probe_frequency
#define GetTickCount64 probe_tick_count
#define SetEvent probe_signal
#define WaitForMultipleObjects probe_wait
#include "clap_isolation_client.c"
#undef QueryPerformanceCounter
#undef QueryPerformanceFrequency
#undef GetTickCount64
#undef SetEvent
#undef WaitForMultipleObjects

static struct result scripted_exchange(struct worker *worker, enum operation operation,
                                       const struct wait_step *steps, size_t count) {
    next_wait = steps;
    end_waits = steps + count;
    elapsed_us = 0;
    struct result result = exchange(worker, (struct request){ .operation = operation }, 5);
    assert(next_wait == end_waits);
    next_wait = NULL;
    return result;
}

static long open_idle(struct isolation_buffers *audio, const struct request *request,
                      const char *path, const char *id) {
    (void)audio;
    (void)request;
    (void)path;
    (void)id;
    return 0;
}

static int process_idle(struct isolation_buffers *audio, const struct request *request) {
    (void)audio;
    (void)request;
    Sleep(30000);
    return 0;
}

static void close_idle(void) {}
static const char *last_error_idle(void) { return ""; }
static void stall_exit(void) { Sleep(30000); }

static char *utf8(const wchar_t *path) {
    int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, NULL, 0, NULL, NULL);
    assert(bytes > 0);
    char *result = malloc((size_t)bytes);
    assert(result);
    assert(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, result, bytes, NULL, NULL) == bytes);
    return result;
}

static HANDLE observe_worker(const struct worker *worker) {
    HANDLE observer;
    HANDLE self = GetCurrentProcess();
    assert(DuplicateHandle(self, worker->process, self, &observer, SYNCHRONIZE, FALSE, 0));
    return observer;
}

static struct worker *open_gain(const char *executable, const char *path) {
    char error[CLAP_ISOLATION_ERROR_BYTES];
    struct worker *worker = clap_isolation_start(executable, path, "ap.gain", error);
    if (!worker) {
        fprintf(stderr, "%s\n", error);
        return NULL;
    }
    struct isolation_status status;
    uint32_t ids[ISOLATION_MAX_PARAMS];
    int configured = clap_isolation_open(worker, 48000, 2, 2, 5000, ids, &status, error);
    if (configured != 1 || ids[0] != 0) {
        fprintf(stderr, "open: %d %d %s\n", configured, status.outcome, error);
        clap_isolation_dispose(worker);
        return NULL;
    }
    return worker;
}

static void check_deadline(const char *probe, const char *executable, const char *bundle) {
    struct worker worker;
    assert(start_worker(&worker, probe, "", "") == 0);
    const struct wait_step reply[] = { {2, 5, 1200, TRUE}, {2, 4, 2400, FALSE} };
    assert(scripted_exchange(&worker, OPEN, reply, 2).outcome == REPLY);

    HANDLE observer = observe_worker(&worker);
    const struct wait_step stall[] = { {2, 5, 5000, TRUE} };
    assert(scripted_exchange(&worker, PROCESS, stall, 1).outcome == DEADLINE);
    assert(!worker.process);
    assert(WaitForSingleObject(observer, 5000) == WAIT_OBJECT_0);
    CloseHandle(observer);

    struct worker *gain = open_gain(executable, bundle);
    assert(gain);
    const struct wait_step close[] = { {2, 5, 2200, FALSE}, {1, 3, 3400, TRUE}, {1, 2, 4100, FALSE} };
    assert(scripted_exchange(gain, CLOSE, close, 3).outcome == REPLY);
    assert(!gain->process);
    assert(clap_isolation_dispose(gain) == 0);
    puts("Windows controlled deadline passed at a coarse tick boundary, including close and retirement");
}

int wmain(int argc, wchar_t **argv) {
    if (argc == 2 && wcscmp(argv[0], L"worker") == 0) {
        const struct isolation_host host = { NULL, open_idle, process_idle, close_idle, last_error_idle, NULL };
        char *mapping = utf8(argv[1]);
        char *arguments[] = { "worker", mapping, NULL };
        assert(atexit(stall_exit) == 0);
        int result = isolation_worker_main(argc, arguments, &host);
        free(mapping);
        return result;
    }
    assert(argc == 4);
    char *executor = utf8(argv[1]), *bundle = utf8(argv[2]), *probe = utf8(argv[3]);
    check_deadline(probe, executor, bundle);
    struct worker *worker = open_gain(executor, bundle);
    assert(worker);
    DWORD flags;
    assert(GetHandleInformation(worker->request_ready, &flags) && !(flags & HANDLE_FLAG_INHERIT));
    assert(GetHandleInformation(worker->result_ready, &flags) && !(flags & HANDLE_FLAG_INHERIT));
    const double input[] = {1, -2, 0.25, 0.5};
    double output[4];
    const struct parameter_update gain = { .id = 0, .value = 0.5 };
    struct isolation_status status;
    char error[CLAP_ISOLATION_ERROR_BYTES];
    assert(clap_isolation_process(worker, input, output, 4, &gain, 1, 5000, &status, error) == 0);
    for (int i = 0; i < 4; i++) assert(output[i] == 0.5 * input[i]);
    assert(clap_isolation_close(worker, 5000, &status, error) == 0);
    assert(clap_isolation_dispose(worker) == 0);

    worker = open_gain(executor, bundle);
    assert(worker);
    assert(TerminateProcess(worker->process, UINT32_MAX));
    assert(WaitForSingleObject(worker->process, 5000) == WAIT_OBJECT_0);
    assert(clap_isolation_process(worker, input, output, 4, NULL, 0, 5000, &status, error) < 0);
    assert(status.outcome == WORKER_EXIT && status.exit_code == UINT32_MAX && status.signal == 0);
    assert(clap_isolation_dispose(worker) == 0);

    worker = clap_isolation_start(probe, "", "", error);
    assert(worker);
    uint32_t ids[ISOLATION_MAX_PARAMS];
    assert(clap_isolation_open(worker, 48000, 2, 2, 5000, ids, &status, error) == 0);
    HANDLE observer = observe_worker(worker);
    int64_t start = monotonic_ms();
    assert(clap_isolation_process(worker, input, output, 4, NULL, 0, 100, &status, error) < 0);
    assert(status.outcome == DEADLINE && monotonic_ms() - start < 10000);
    assert(clap_isolation_dispose(worker) == 0);
    assert(WaitForSingleObject(observer, 5000) == WAIT_OBJECT_0);
    CloseHandle(observer);

    worker = clap_isolation_start(probe, "", "", error);
    assert(worker);
    assert(clap_isolation_open(worker, 48000, 2, 2, 5000, ids, &status, error) == 0);
    observer = observe_worker(worker);
    assert(clap_isolation_close(worker, 100, &status, error) < 0 && status.outcome == DEADLINE);
    assert(clap_isolation_dispose(worker) == 0);
    assert(WaitForSingleObject(observer, 5000) == WAIT_OBJECT_0);
    CloseHandle(observer);

    worker = open_gain(executor, bundle);
    assert(worker);
    assert(clap_isolation_close(worker, 5000, &status, error) == 0);
    assert(clap_isolation_dispose(worker) == 0);
    free(executor);
    free(bundle);
    free(probe);
    puts("Windows CLAP isolation process, shutdown, timeout, and restart passed");
    return 0;
}
