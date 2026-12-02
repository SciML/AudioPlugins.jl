#define clap_entry fixture_entry
#include "../../test/plugins/ap_test_plugins.c"
#undef clap_entry

#include <unistd.h>

static void trigger_fault(const char *stage) {
    const char *fault = getenv("AP_CLAP_TEST_FAULT");
    if (!fault || strcmp(fault, stage) != 0) return;

    printf("fixture reached %s callback\n", stage);
    fflush(stdout);
    if (strcmp(stage, "hang") == 0) {
        for (;;) pause();
    }
    _Exit(86);
}

static bool fault_entry_init(const char *path) {
    trigger_fault("discovery");
    return entry_init(path);
}

static bool fault_plugin_init(const clap_plugin_t *plugin) {
    trigger_fault("initialization");
    return plug_init(plugin);
}

static clap_process_status fault_process(const clap_plugin_t *plugin, const clap_process_t *process) {
    trigger_fault("processing");
    trigger_fault("hang");
    puts("fixture wrote to stdout during processing");
    fflush(stdout);
    return plug_process(plugin, process);
}

static const clap_plugin_t *fault_create(const clap_plugin_factory_t *factory,
                                         const clap_host_t *host, const char *id) {
    const clap_plugin_t *plugin = factory_create(factory, host, id);
    if (plugin) {
        inst_t *instance = plugin->plugin_data;
        instance->plugin.init = fault_plugin_init;
        instance->plugin.process = fault_process;
    }
    return plugin;
}

static const clap_plugin_factory_t FAULT_FACTORY = {
    .get_plugin_count = factory_count,
    .get_plugin_descriptor = factory_desc,
    .create_plugin = fault_create,
};

static const void *fault_get_factory(const char *id) {
    return entry_get_factory(id) ? &FAULT_FACTORY : NULL;
}

CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    .clap_version = CLAP_VERSION_INIT,
    .init = fault_entry_init,
    .deinit = entry_deinit,
    .get_factory = fault_get_factory,
};
