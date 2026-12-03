#ifndef AUDIOPLUGINS_ISOLATION_WORKER_H
#define AUDIOPLUGINS_ISOLATION_WORKER_H

#include "clap_isolation.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

struct isolation_host {
    long (*scan)(struct isolation_buffers *, const char *);
    long (*open)(struct isolation_buffers *, const struct request *, const char *, const char *);
    int (*process)(struct isolation_buffers *, const struct request *);
    void (*close)(void);
    const char *(*last_error)(void);
    int (*vst3_graph_query)(struct vst3_graph_data *, uint32_t);
};

static int isolation_worker_main(int argc, char **argv, const struct isolation_host *host) {
    if (argc != 3) return EXIT_FAILURE;
    int control = CLAP_ISOLATION_CONTROL_FD;
    int memory = CLAP_ISOLATION_MEMORY_FD;
    struct isolation_buffers *audio = mmap(NULL, sizeof *audio, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
    close(memory);
    if (audio == MAP_FAILED || fcntl(control, F_SETFD, FD_CLOEXEC) < 0) return EXIT_FAILURE;

    for (;;) {
        struct request request;
        ssize_t received = recv(control, &request, sizeof request, MSG_TRUNC);
        if (received < 0 && errno == EINTR) continue;
        if (received != sizeof request) return EXIT_FAILURE;

        int64_t value;
        switch (request.operation) {
        case SCAN:
            if (!host->scan) return EXIT_FAILURE;
            value = host->scan(audio, argv[1]);
            break;
        case OPEN:
            value = host->open(audio, &request, argv[1], argv[2]);
            break;
        case PROCESS:
            value = host->process(audio, &request);
            break;
        case VST3_GRAPH_QUERY:
            if (!host->vst3_graph_query) return EXIT_FAILURE;
            value = host->vst3_graph_query(&audio->vst3, request.vst3_query);
            break;
        case CLOSE:
            host->close();
            value = 0;
            break;
        default:
            return EXIT_FAILURE;
        }
        if (value < 0) snprintf(audio->error, sizeof audio->error, "%s", host->last_error());
        if (send(control, &value, sizeof value, MSG_NOSIGNAL) != sizeof value) return EXIT_FAILURE;
        if (request.operation == CLOSE) return EXIT_SUCCESS;
    }
}

#endif
