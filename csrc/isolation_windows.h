#ifndef AUDIOPLUGINS_ISOLATION_WINDOWS_H
#define AUDIOPLUGINS_ISOLATION_WINDOWS_H

#include "clap_isolation.h"

struct isolation_windows_mapping {
    struct isolation_buffers audio;
    struct request request;
    int64_t result;
    uintptr_t request_ready;
    uintptr_t result_ready;
    size_t plugin_id_offset;
    char arguments[];
};

#endif
