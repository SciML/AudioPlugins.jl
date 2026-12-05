#include "clap_isolation.h"
#include "isolation_worker.h"

#include <assert.h>
#include <stdio.h>
#include <wchar.h>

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
