#ifndef AUDIOPLUGINS_ISOLATION_WORKER_H
#define AUDIOPLUGINS_ISOLATION_WORKER_H

#include "clap_isolation.h"

#include <stdio.h>
#include <stdlib.h>

#ifndef _WIN32
#include "isolation_socket.h"
#endif

#ifdef __APPLE__
#include "isolation_monitor_macos.h"
#endif

struct isolation_host {
    long (*scan)(struct isolation_buffers *, const char *);
    long (*open)(struct isolation_buffers *, const struct request *, const char *, const char *);
    int (*process)(struct isolation_buffers *, const struct request *);
    void (*close)(void);
    const char *(*last_error)(void);
    int (*graph_command)(struct isolation_buffers *, const struct request *);
};

static int isolation_dispatch(struct isolation_buffers *audio, const struct isolation_host *host,
                              const struct request *request, const char *path, const char *id,
                              int64_t *value) {
    switch (request->operation) {
    case SCAN:
        if (!host->scan) return -1;
        *value = host->scan(audio, path);
        break;
    case OPEN:
        *value = host->open(audio, request, path, id);
        break;
    case PROCESS:
        *value = host->process(audio, request);
        break;
    case CLOSE:
        host->close();
        *value = 0;
        break;
    default:
        if (!host->graph_command) return -1;
        *value = host->graph_command(audio, request);
        break;
    }
    if (*value < 0) snprintf(audio->error, sizeof audio->error, "%s", host->last_error());
    return 0;
}

#ifdef _WIN32
#include "isolation_windows.h"

static int isolation_worker_main(int argc, char **argv, const struct isolation_host *host) {
    if (argc != 2) return EXIT_FAILURE;
    HANDLE memory = OpenFileMappingA(FILE_MAP_WRITE, FALSE, argv[1]);
    if (!memory) return EXIT_FAILURE;
    struct isolation_windows_mapping *mapping = MapViewOfFile(memory, FILE_MAP_WRITE, 0, 0, 0);
    CloseHandle(memory);
    if (!mapping) return EXIT_FAILURE;
    HANDLE request_ready = (HANDLE)mapping->request_ready, result_ready = (HANDLE)mapping->result_ready;
    for (;;) {
        if (WaitForSingleObject(request_ready, INFINITE) != WAIT_OBJECT_0) return EXIT_FAILURE;
        const struct request request = mapping->request;
        if (isolation_dispatch(&mapping->audio, host, &request, mapping->arguments,
                               mapping->arguments + mapping->plugin_id_offset, &mapping->result) != 0)
            return EXIT_FAILURE;
        if (!SetEvent(result_ready)) return EXIT_FAILURE;
        if (request.operation == CLOSE) return EXIT_SUCCESS;
    }
}
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

static int isolation_worker_main(int argc, char **argv, const struct isolation_host *host) {
#ifdef __APPLE__
    if (argc == 4) return isolation_monitor(argv);
    if (argc != 5 || start_worker_watchdog(isolation_pid(argv[3]), isolation_pid(argv[4])) != 0) return EXIT_FAILURE;
#else
    if (argc != 3) return EXIT_FAILURE;
#endif
    int control = CLAP_ISOLATION_CONTROL_FD;
    int memory = CLAP_ISOLATION_MEMORY_FD;
    struct isolation_buffers *audio = mmap(NULL, sizeof *audio, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
    close(memory);
    if (audio == MAP_FAILED || fcntl(control, F_SETFD, FD_CLOEXEC) < 0) return EXIT_FAILURE;

    for (;;) {
        struct request request;
        ssize_t received = isolation_receive(control, &request, sizeof request, 0);
        if (received < 0 && errno == EINTR) continue;
        if (received != sizeof request) return EXIT_FAILURE;

        int64_t value;
        if (isolation_dispatch(audio, host, &request, argv[1], argv[2], &value) != 0) return EXIT_FAILURE;
        if (send(control, &value, sizeof value, ISOLATION_NO_SIGNAL) != sizeof value) return EXIT_FAILURE;
        if (request.operation == CLOSE) return EXIT_SUCCESS;
    }
}
#endif

#endif
