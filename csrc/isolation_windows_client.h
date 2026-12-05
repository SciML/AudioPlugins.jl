#ifndef AUDIOPLUGINS_ISOLATION_WINDOWS_CLIENT_H
#define AUDIOPLUGINS_ISOLATION_WINDOWS_CLIENT_H

#include "isolation_windows.h"

#include <limits.h>
#include <objbase.h>
#include <wchar.h>

#ifndef PROC_THREAD_ATTRIBUTE_JOB_LIST
#define PROC_THREAD_ATTRIBUTE_JOB_LIST ProcThreadAttributeValue(ProcThreadAttributeJobList, FALSE, TRUE, FALSE)
#endif

static int64_t performance_counter(void) {
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return counter.QuadPart;
}

static int64_t performance_frequency(void) {
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    return frequency.QuadPart;
}

static int64_t ticks_to_ms(int64_t ticks, int64_t frequency) {
    return (ticks / frequency) * 1000 + (ticks % frequency) * 1000 / frequency;
}

int64_t monotonic_ms(void) {
    return ticks_to_ms(performance_counter(), performance_frequency());
}

struct deadline {
    int64_t start_ticks, frequency;
    int timeout_ms;
};

static DWORD remaining_ms(struct deadline deadline) {
    /* Rounding elapsed time down rounds the remaining budget up. */
    int64_t elapsed = ticks_to_ms(performance_counter() - deadline.start_ticks, deadline.frequency);
    return elapsed < deadline.timeout_ms ? (DWORD)(deadline.timeout_ms - elapsed) : 0;
}

static DWORD wait_until(const HANDLE *handles, DWORD count, struct deadline deadline) {
    DWORD timeout = remaining_ms(deadline);
    for (;;) {
        DWORD ready = WaitForMultipleObjects(count, handles, FALSE, timeout);
        if (ready != WAIT_TIMEOUT) return ready;
        timeout = remaining_ms(deadline);
        if (!timeout) return WAIT_TIMEOUT;
    }
}

static wchar_t *executable_path(const char *text) {
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    if (!length) return NULL;
    wchar_t *path = malloc((size_t)length * sizeof *path);
    if (!path) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, path, length)) {
        free(path);
        return NULL;
    }
    return path;
}

static wchar_t *child_environment(const char *library_path) {
    wchar_t *prefix = executable_path(library_path);
    if (!prefix) return NULL;
    wchar_t *parent = GetEnvironmentStringsW();
    if (!parent) {
        DWORD error = GetLastError();
        free(prefix);
        SetLastError(error);
        return NULL;
    }

    const wchar_t key[] = L"PATH=";
    const size_t key_length = sizeof key / sizeof *key - 1;
    const wchar_t *before = NULL, *after = NULL, *value = L"";
    const wchar_t *end = parent;
    while (*end) {
        size_t length = wcslen(end);
        int order = _wcsnicmp(end, key, key_length);
        if (order == 0) {
            before = end;
            after = end + length + 1;
            value = end + key_length;
        } else if (order > 0 && !before) {
            before = end;
        }
        end += length + 1;
    }
    if (!before) before = end;
    if (!after) after = before;

    size_t leading = (size_t)(before - parent), trailing = (size_t)(end - after);
    size_t prefix_length = wcslen(prefix), value_length = wcslen(value);
    size_t length = leading + key_length + prefix_length + (value_length != 0) + value_length + 1 + trailing + 1;
    wchar_t *environment = malloc(length * sizeof *environment);
    if (environment) {
        wchar_t *out = environment;
        wmemcpy(out, parent, leading);
        out += leading;
        wmemcpy(out, key, key_length);
        out += key_length;
        wmemcpy(out, prefix, prefix_length);
        out += prefix_length;
        if (value_length) *out++ = L';';
        wmemcpy(out, value, value_length + 1);
        out += value_length + 1;
        wmemcpy(out, after, trailing);
        out[trailing] = L'\0';
    }
    FreeEnvironmentStringsW(parent);
    free(prefix);
    if (!environment) SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return environment;
}

static BOOL create_worker_process(struct worker *worker, const char *executable,
                                  const wchar_t *mapping_name, const char *library_path) {
    wchar_t *path = executable_path(executable);
    if (!path) return FALSE;
    wchar_t *environment = library_path ? child_environment(library_path) : NULL;
    if (library_path && !environment) {
        DWORD error = GetLastError();
        free(path);
        SetLastError(error);
        return FALSE;
    }
    wchar_t command_line[96];
    swprintf(command_line, sizeof command_line / sizeof *command_line, L"worker %ls", mapping_name);

    SIZE_T size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = malloc(size);
    if (!attributes) {
        free(environment);
        free(path);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    STARTUPINFOEXW startup = { .StartupInfo.cb = sizeof startup, .lpAttributeList = attributes };
    PROCESS_INFORMATION information;
    BOOL initialized = InitializeProcThreadAttributeList(attributes, 1, 0, &size);
    BOOL launched = initialized &&
        UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &worker->job, sizeof worker->job,
                                  NULL, NULL) &&
        CreateProcessW(path, command_line, NULL, NULL, FALSE,
                       EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
                       environment, NULL, &startup.StartupInfo, &information);
    DWORD error = launched ? ERROR_SUCCESS : GetLastError();
    if (launched) {
        HANDLE self = GetCurrentProcess(), request, result;
        BOOL shared = DuplicateHandle(self, worker->request_ready, information.hProcess,
                                      &request, SYNCHRONIZE, FALSE, 0) &&
                      DuplicateHandle(self, worker->result_ready, information.hProcess,
                                      &result, EVENT_MODIFY_STATE, FALSE, 0);
        if (shared) {
            worker->mapping->request_ready = (uintptr_t)request;
            worker->mapping->result_ready = (uintptr_t)result;
            MemoryBarrier();
            shared = ResumeThread(information.hThread) != (DWORD)-1;
        }
        if (shared) {
            worker->process = information.hProcess;
        } else {
            error = GetLastError();
            CloseHandle(information.hProcess);
        }
        CloseHandle(information.hThread);
    }
    if (initialized) DeleteProcThreadAttributeList(attributes);
    free(attributes);
    free(environment);
    free(path);
    SetLastError(error);
    return error == ERROR_SUCCESS;
}

static int start_worker_with_library_path(struct worker *worker, const char *executable, const char *bundle,
                                          const char *plugin_id, const char *library_path) {
    size_t bundle_bytes = strlen(bundle) + 1, id_bytes = strlen(plugin_id) + 1;
    if (bundle_bytes > INT_MAX || id_bytes > INT_MAX ||
        bundle_bytes + id_bytes > UINT32_MAX - sizeof(struct isolation_windows_mapping)) {
        SetLastError(ERROR_BUFFER_OVERFLOW);
        return -1;
    }
    DWORD bytes = (DWORD)(sizeof(struct isolation_windows_mapping) + bundle_bytes + id_bytes);
    *worker = (struct worker){0};
    GUID launch_id;
    wchar_t guid_text[40], mapping_name[64];
    if (FAILED(CoCreateGuid(&launch_id)) || !StringFromGUID2(&launch_id, guid_text, 40)) {
        SetLastError(ERROR_GEN_FAILURE);
        return -1;
    }
    swprintf(mapping_name, sizeof mapping_name / sizeof *mapping_name, L"Local\\AudioPlugins-%ls", guid_text);
    SetLastError(ERROR_SUCCESS);
    worker->bootstrap_mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, bytes, mapping_name);
    if (!worker->bootstrap_mapping) return -1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(worker->bootstrap_mapping);
        SetLastError(ERROR_ALREADY_EXISTS);
        return -1;
    }
    DWORD error = ERROR_SUCCESS;

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    worker->mapping = MapViewOfFile(worker->bootstrap_mapping, FILE_MAP_WRITE, 0, 0, bytes);
    if (!worker->mapping) { error = GetLastError(); goto done; }
    worker->request_ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!worker->request_ready) { error = GetLastError(); goto done; }
    worker->result_ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!worker->result_ready) { error = GetLastError(); goto done; }
    worker->job = CreateJobObjectW(NULL, NULL);
    if (!worker->job || !SetInformationJobObject(worker->job, JobObjectExtendedLimitInformation,
                                                &limits, sizeof limits)) {
        error = GetLastError();
        goto done;
    }

    worker->mapping->plugin_id_offset = bundle_bytes;
    memcpy(worker->mapping->arguments, bundle, bundle_bytes);
    memcpy(worker->mapping->arguments + bundle_bytes, plugin_id, id_bytes);
    worker->audio = &worker->mapping->audio;
    if (!create_worker_process(worker, executable, mapping_name, library_path)) error = GetLastError();

done:
    if (!error) return 0;
    CloseHandle(worker->bootstrap_mapping);
    if (worker->job) CloseHandle(worker->job);
    if (worker->request_ready) CloseHandle(worker->request_ready);
    if (worker->result_ready) CloseHandle(worker->result_ready);
    if (worker->mapping) UnmapViewOfFile(worker->mapping);
    *worker = (struct worker){0};
    SetLastError(error);
    return -1;
}

int start_worker(struct worker *worker, const char *executable, const char *bundle, const char *plugin_id) {
    return start_worker_with_library_path(worker, executable, bundle, plugin_id, NULL);
}

static int retire_worker(struct worker *worker, int terminate, int64_t *exit_code) {
    DWORD error = ERROR_SUCCESS, code = 0;
    *exit_code = -1;
    if (terminate && !TerminateJobObject(worker->job, ERROR_PROCESS_ABORTED)) error = GetLastError();
    CloseHandle(worker->job);
    DWORD ready = WaitForSingleObject(worker->process, 0);
    if (ready == WAIT_OBJECT_0 && GetExitCodeProcess(worker->process, &code)) {
        *exit_code = code;
    } else if (!error && ready != WAIT_TIMEOUT) {
        error = GetLastError();
    }
    CloseHandle(worker->process);
    CloseHandle(worker->request_ready);
    CloseHandle(worker->result_ready);
    if (worker->bootstrap_mapping) CloseHandle(worker->bootstrap_mapping);
    UnmapViewOfFile(worker->mapping);
    *worker = (struct worker){0};
    return (int)error;
}

static void save_transport_error(struct result *result, const char *operation) {
    result->transport_error = (int)GetLastError();
    result->transport_operation = operation;
}

struct result exchange(struct worker *worker, struct request request, int timeout_ms) {
    struct result result = { .outcome = IPC_ERROR, .exit_code = -1 };
    if (!worker->process) return result;
    struct deadline deadline = { performance_counter(), performance_frequency(), timeout_ms };
    worker->mapping->request = request;
    if (SetEvent(worker->request_ready)) {
        HANDLE events[] = { worker->result_ready, worker->process };
        DWORD ready = wait_until(events, 2, deadline);
        if (ready == WAIT_OBJECT_0) {
            if (worker->bootstrap_mapping) {
                CloseHandle(worker->bootstrap_mapping);
                worker->bootstrap_mapping = NULL;
            }
            result.value = worker->mapping->result;
            result.outcome = REPLY;
        } else if (ready == WAIT_OBJECT_0 + 1) {
            result.outcome = WORKER_EXIT;
        } else if (ready == WAIT_TIMEOUT) {
            result.outcome = DEADLINE;
        } else {
            save_transport_error(&result, "wait for worker response");
        }
    } else {
        save_transport_error(&result, "signal worker request");
    }
    if (result.outcome == REPLY && request.operation != CLOSE) return result;
    if (result.outcome == REPLY) {
        DWORD ready = wait_until(&worker->process, 1, deadline);
        if (ready != WAIT_OBJECT_0) result.outcome = ready == WAIT_TIMEOUT ? DEADLINE : IPC_ERROR;
        if (result.outcome == IPC_ERROR) save_transport_error(&result, "wait for worker shutdown");
    }
    result.cleanup_error = retire_worker(worker, result.outcome == DEADLINE || result.outcome == IPC_ERROR,
                                         &result.exit_code);
    if (result.cleanup_error) result.outcome = IPC_ERROR;
    if (result.outcome == REPLY && result.exit_code != 0) result.outcome = WORKER_EXIT;
    return result;
}

#endif
