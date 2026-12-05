#define clap_entry fixture_entry
#include "../../test/plugins/ap_test_plugins.c"
#undef clap_entry

#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

static bool fault_is(const char *stage) {
    const char *fault = getenv("AP_CLAP_TEST_FAULT");
    return fault && strcmp(fault, stage) == 0;
}

static void trigger_fault(const char *stage) {
    if (!fault_is(stage)) return;

    printf("fixture reached %s callback\n", stage);
    fflush(stdout);
    if (strcmp(stage, "hang") == 0) {
        for (;;) pause();
    }
    if (strcmp(stage, "descendant") == 0) {
        pid_t child = fork();
        if (child < 0) _Exit(89);
        if (child == 0) {
            struct timespec span = { .tv_sec = 3 };
            nanosleep(&span, NULL);
            _Exit(0);
        }
    }
    _Exit(86);
}

static bool fault_entry_init(const char *path) {
    trigger_fault("discovery");
    const char *parent_fd = getenv("AP_CLAP_TEST_PARENT_FD");
    if (parent_fd && fcntl(atoi(parent_fd), F_GETFD) >= 0) _Exit(87);
    return entry_init(path);
}

static bool fault_plugin_init(const clap_plugin_t *plugin) {
    trigger_fault("initialization");
    return plug_init(plugin);
}

static clap_process_status fault_process(const clap_plugin_t *plugin, const clap_process_t *process) {
    trigger_fault("processing");
    trigger_fault("hang");
    trigger_fault("descendant");
    if (fault_is("processing-signal")) {
#ifdef __linux__
        /* Keep the deliberate fault independent of the system core-dump helper. */
        if (prctl(PR_SET_DUMPABLE, 0L, 0L, 0L, 0L) != 0) {
            perror("prctl(PR_SET_DUMPABLE)");
            _Exit(89);
        }
#endif
        raise(SIGSEGV);
    }
    if (fault_is("processing-second") && process->steady_time > 0) _Exit(86);
    if (fault_is("process-error")) return CLAP_PROCESS_ERROR;
    if (fault_is("process-error-second") && process->steady_time == 4) return CLAP_PROCESS_ERROR;
    if (fault_is("steady-time")) {
        clap_process_status status = plug_process(plugin, process);
        if (status != CLAP_PROCESS_ERROR)
            process->audio_outputs[0].data32[0][0] = (float)process->steady_time;
        return status;
    }
    if (fault_is("event-count")) {
        clap_process_status status = plug_process(plugin, process);
        if (status == CLAP_PROCESS_ERROR) return status;
        const clap_input_events_t *events = process->in_events;
        float *samples = process->audio_outputs[0].data32[0];
        uint32_t count = events->size(events);
        samples[0] = (float)count;
        for (uint32_t i = 0; i < count && i + 1 < process->frames_count; i++) {
            const clap_event_param_value_t *event = (const clap_event_param_value_t *)events->get(events, i);
            samples[i + 1] = (float)event->value;
        }
        return status;
    }
    puts("fixture wrote to stdout during processing");
    fflush(stdout);
    return plug_process(plugin, process);
}

static void fault_destroy(const clap_plugin_t *plugin) {
    trigger_fault("teardown");
    plug_destroy(plugin);
}

static const clap_plugin_t *fault_create(const clap_plugin_factory_t *factory,
                                         const clap_host_t *host, const char *id) {
    if (getenv("AP_CLAP_TEST_REFUSE_CREATE")) {
        puts("fixture reached create callback");
        fflush(stdout);
        _Exit(88);
    }
    const clap_plugin_t *plugin = factory_create(factory, host, id);
    if (plugin) {
        inst_t *instance = plugin->plugin_data;
        instance->plugin.init = fault_plugin_init;
        instance->plugin.destroy = fault_destroy;
        instance->plugin.process = fault_process;
    }
    return plugin;
}

static uint32_t fault_count(const clap_plugin_factory_t *factory) {
    return fault_is("large-count") ? 4097u : factory_count(factory);
}

static const clap_plugin_descriptor_t *fault_descriptor(const clap_plugin_factory_t *factory, uint32_t index) {
    const clap_plugin_descriptor_t *desc = factory_desc(factory, index);
    if (index != 0 || !desc) return desc;
    static clap_plugin_descriptor_t changed;
    static char long_name[257];
    changed = *desc;
    if (fault_is("large-name") || fault_is("max-name")) {
        size_t size = fault_is("large-name") ? 256 : 255;
        memset(long_name, 'x', size);
        long_name[size] = '\0';
        changed.name = long_name;
    }
    if (fault_is("invalid-name")) changed.name = "\xff";
    if (fault_is("duplicate-id")) changed.id = DESC_ONEPOLE.id;
    return &changed;
}

static const clap_plugin_factory_t FAULT_FACTORY = {
    .get_plugin_count = fault_count,
    .get_plugin_descriptor = fault_descriptor,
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
