#define _GNU_SOURCE
#include "reading-state.h"
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

bool reading_position_file(char *out, size_t size, const char *state, const char *book)
{
    // Keep the existing on-disk filenames and format.
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const unsigned char *p = (const unsigned char *)book; *p; p++)
        hash = (hash ^ *p) * UINT64_C(1099511628211);
    int length = snprintf(out, size, "%s/%016llx.pos", state, (unsigned long long)hash);
    return length > 0 && (size_t)length < size;
}

bool reading_position_load(const char *file, ReadingPosition *position)
{
    FILE *input = fopen(file, "rb");
    if (!input)
        return false;
    ReadingPosition record = {0};
    char line[80];
    bool ok = false;
    if (!fgets(line, sizeof(line), input) || !strchr(line, '\n'))
        goto done;
    char *start = line;
    int *fields[] = { &record.page, &record.offset, &record.fit };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        char *end;
        errno = 0;
        long value = strtol(start, &end, 10);
        if (errno || end == start || value < 0 || value > INT_MAX ||
            *end != (i < 2 ? ' ' : '\n'))
            goto done;
        *fields[i] = (int)value;
        start = end + 1;
    }
    size_t size = fread(record.path, 1, sizeof(record.path), input);
    if (size < 2 || record.path[0] != '/' || record.path[size - 1] != '\0' ||
        memchr(record.path, '\0', size - 1) || fgetc(input) != EOF || ferror(input))
        goto done;
    *position = record;
    ok = true;
done:
    fclose(input);
    return ok;
}

bool reading_position_save(const char *file, const ReadingPosition *position)
{
    char temporary[PATH_MAX];
    int length = snprintf(temporary, sizeof(temporary), "%s.tmp.XXXXXX", file);
    if (length < 0 || (size_t)length >= sizeof(temporary))
        return false;
    int fd = mkstemp(temporary);
    if (fd < 0)
        return false;

    FILE *output = fdopen(fd, "wb");
    bool ok = false;
    if (output) {
        size_t bytes = strlen(position->path) + 1;
        ok = fprintf(output, "%d %d %d\n", position->page, position->offset, position->fit) > 0 &&
             fwrite(position->path, 1, bytes, output) == bytes &&
             fflush(output) == 0 && fsync(fd) == 0;
        if (fclose(output) != 0)
            ok = false;
    } else close(fd);
    if (ok && rename(temporary, file) == 0)
        return true;
    unlink(temporary);
    return false;
}

static bool available(const ReadingPosition *position, const char *root)
{
    char resolved[PATH_MAX];
    struct stat info;
    size_t prefix = strlen(root);
    const char *suffix = strrchr(position->path, '.');
    return suffix && strcasecmp(suffix, ".pdf") == 0 &&
           realpath(position->path, resolved) && strcmp(resolved, position->path) == 0 &&
           strncmp(resolved, root, prefix) == 0 &&
           (strcmp(root, "/") == 0 || resolved[prefix] == '/') &&
           stat(resolved, &info) == 0 && S_ISREG(info.st_mode);
}

bool reading_position_recent(const char *state, const char *root, ReadingPosition *position)
{
    char last[PATH_MAX];
    int length = snprintf(last, sizeof(last), "%s/last-read", state);
    if (length <= 0 || (size_t)length >= sizeof(last))
        return false;
    if (reading_position_load(last, position) && available(position, root))
        return true;

    // On first use, recover a legacy position, or find a remaining PDF
    // if the most recent download has since been moved or deleted.
    DIR *directory = opendir(state);
    if (!directory)
        return false;
    struct timespec newest = {0};
    bool found = false;
    for (struct dirent *entry; (entry = readdir(directory));) {
        if (strlen(entry->d_name) != 20 || strcmp(entry->d_name + 16, ".pos") != 0)
            continue;
        char file[PATH_MAX], expected[PATH_MAX];
        struct stat info;
        ReadingPosition candidate;
        length = snprintf(file, sizeof(file), "%s/%s", state, entry->d_name);
        if (length <= 0 || (size_t)length >= sizeof(file) ||
            lstat(file, &info) != 0 || !S_ISREG(info.st_mode))
            continue;
        if (found && (info.st_mtim.tv_sec < newest.tv_sec ||
            (info.st_mtim.tv_sec == newest.tv_sec && info.st_mtim.tv_nsec <= newest.tv_nsec)))
            continue;
        if (!reading_position_load(file, &candidate) || !available(&candidate, root) ||
            !reading_position_file(expected, sizeof(expected), state, candidate.path) ||
            strcmp(expected, file) != 0)
            continue;
        *position = candidate;
        newest = info.st_mtim;
        found = true;
    }
    return found;
}

static bool mode_file(char *file, const char *state, const char *key)
{
    if (!state || !*state || !key || *key != '/' || strlen(key) >= PATH_MAX ||
        !reading_position_file(file, PATH_MAX - 5, state, key))
        return false;
    strcat(file, ".mode");
    return true;
}

int reading_mode_load(const char *state, const char *key, int fallback)
{
    char file[PATH_MAX];
    ReadingPosition record;
    if (!mode_file(file, state, key) || !reading_position_load(file, &record) ||
        strcmp(key, record.path) || record.fit > 2)
        return fallback;
    return record.fit;
}

bool reading_mode_save(const char *state, const char *key, int mode)
{
    char file[PATH_MAX];
    if (mode < 0 || mode > 2 || !mode_file(file, state, key))
        return false;
    ReadingPosition record = { .fit = mode };
    strcpy(record.path, key);
    return reading_position_save(file, &record);
}
