#include "protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

static int process_block(struct audio_buffers *audio, const struct request *request) {
    long frames = (long)clap_host_block_size();
    long channels = (long)clap_host_channels();
    double input = clap_in_fill(audio->input, frames, channels);
    double output = clap_process(input, request->param_id, request->param_value, -1, 0, -1, 0, -1, 0);
    if (!clap_out_valid(output)) return -1;
    for (long i = 0; i < frames; i++) {
        for (long ch = 0; ch < channels; ch++) {
            audio->output[i * channels + ch] = clap_out_sample(output, (double)i, (double)ch);
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 5) return EXIT_FAILURE;
    int control = atoi(argv[1]);
    int memory = atoi(argv[2]);
    struct audio_buffers *audio = mmap(NULL, sizeof *audio, PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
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
            value = clap_host_scan(argv[3]);
            break;
        case OPEN:
            value = clap_host_open(argv[3], argv[4], request.sample_rate, request.frames, request.channels);
            break;
        case PROCESS:
            value = process_block(audio, &request);
            break;
        case CLOSE:
            clap_host_close();
            value = 0;
            break;
        default:
            return EXIT_FAILURE;
        }
        if (send(control, &value, sizeof value, MSG_NOSIGNAL) != sizeof value) return EXIT_FAILURE;
        if (request.operation == CLOSE) return EXIT_SUCCESS;
    }
}
