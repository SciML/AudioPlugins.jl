#ifndef AUDIOPLUGINS_CLAP_TEST_RESOURCES_H
#define AUDIOPLUGINS_CLAP_TEST_RESOURCES_H

#include <dirent.h>
#include <stdio.h>
#include <string.h>

static int descriptor_count(void) {
    DIR *directory = opendir("/proc/self/fd");
    if (!directory) return -1;
    int count = 0;
    while (readdir(directory)) count++;
    closedir(directory);
    return count;
}

static int mapping_count(void) {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps) return -1;
    char line[512];
    int count = 0;
    while (fgets(line, sizeof line, maps)) {
        if (strstr(line, "/memfd:clap-isolation")) count++;
    }
    int error = ferror(maps);
    fclose(maps);
    return error ? -1 : count;
}

#endif
