/* The LV2 parameter accessor reads worker-written text. A field the worker fills
 * without a terminating NUL must not be read past its size. */
#include "../csrc/clap_isolation_client.c"

#include <assert.h>
#include <string.h>

int main(void) {
    /* Zeroed padding after the buffer stands in for whatever follows the mapping. */
    size_t size = sizeof(struct isolation_buffers);
    unsigned char *memory = calloc(1, size + 4096);
    assert(memory);
    memset(memory, 'A', size);
    struct worker worker = { 0 };
    worker.audio = (struct isolation_buffers *)memory;

    struct lv2_graph_metadata *metadata = &worker.audio->lv2_graph;
    uint32_t id;
    double minimum, maximum, initial;
    char name[1024], symbol[1024];
    assert(clap_isolation_lv2_parameter(&worker, CLAP_HOST_MAX_PARAMS - 1, &id, &minimum, &maximum, &initial,
                                        name, sizeof name, symbol, sizeof symbol) == 0);
    assert(strlen(name) == sizeof metadata->parameters[0].name);
    assert(strlen(symbol) == sizeof metadata->symbols[0]);

    /* A destination smaller than the field truncates and terminates. */
    char small[8], small_symbol[8];
    assert(clap_isolation_lv2_parameter(&worker, 0, &id, &minimum, &maximum, &initial, small, sizeof small,
                                        small_symbol, sizeof small_symbol) == 0);
    assert(strlen(small) == sizeof small - 1 && strlen(small_symbol) == sizeof small_symbol - 1);

    /* Out-of-range indices and inactive workers are refused. */
    assert(clap_isolation_lv2_parameter(&worker, CLAP_HOST_MAX_PARAMS, &id, &minimum, &maximum, &initial, name,
                                        sizeof name, symbol, sizeof symbol) == -1);
    worker.audio = NULL;
    assert(clap_isolation_lv2_parameter(&worker, 0, &id, &minimum, &maximum, &initial, name, sizeof name, symbol,
                                        sizeof symbol) == -1);
    free(memory);
    puts("bounded LV2 parameter text passed");
    return 0;
}
