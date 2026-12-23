#ifndef READING_STATE_H
#define READING_STATE_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    int page, offset, fit;
    char path[PATH_MAX];
} ReadingPosition;

bool reading_position_file(char *out, size_t size, const char *state, const char *book);
bool reading_position_load(const char *file, ReadingPosition *position);
bool reading_position_save(const char *file, const ReadingPosition *position);
bool reading_position_recent(const char *state, const char *root, ReadingPosition *position);

/* Mode records are separate from progress; the stored identity verifies the key. */
int reading_mode_load(const char *state, const char *key, int fallback);
bool reading_mode_save(const char *state, const char *key, int mode);

#endif
