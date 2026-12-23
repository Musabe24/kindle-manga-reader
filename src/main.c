#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "pdf.h"
#include "navigation.h"
#include "reading-state.h"
#include "touch.h"
#include "fbink.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

typedef struct {
    char *name, *detail;
    bool directory, selected;
    unsigned chapters;
    uint64_t bytes;
    struct stat identity;
    const char *reading_status;
} Entry;
typedef enum { HOME, SERIES, CHAPTERS, FILES, DOWNLOADS, DOWNLOAD_CHAPTERS } View;

typedef struct {
    int fb, width, height, first, count, rows, page, pages, offset, max_offset;
    int next, series_first;
    bool zoom_region, refresh_ink;
    View view;
    bool rtl, controls, can_resume, position_saved, finished;
    bool confirm_delete, sort_by_name;
    size_t delete_preview_page, delete_preview_pages;
    uint64_t download_bytes, free_bytes;
    bool free_known;
    char download_source[NAME_MAX + 1], download_notice[96];
    Fit fit, default_fit;
    PageFrame frame;
    Zoom zoom;
    char mode_key[PATH_MAX];
    char root[PATH_MAX], base[PATH_MAX], folder[PATH_MAX], book[PATH_MAX];
    char downloads[PATH_MAX], next_book[PATH_MAX], series_title[256];
    ReadingPosition recent;
    const char *status;
    const char *state;
    FBInkConfig drawing;
    FBInkState display;
    Entry *entries;
    FPDF_DOCUMENT document;
    uint8_t *pixels;
} App;

static volatile sig_atomic_t running = 1;
static const char *const fit_names[] = { "Ganze Seite", "Randbeschnitt", "Auf Breite" };

static void stop(int signal_number)
{
    (void)signal_number;
    running = 0;
}

static bool join(char *out, size_t size, const char *folder, const char *name)
{
    int length = snprintf(out, size, "%s/%s", folder, name);
    return length > 0 && (size_t)length < size;
}

static bool pdf_name(const char *name)
{
    const char *suffix = strrchr(name, '.');
    return suffix && suffix != name && strcasecmp(suffix, ".pdf") == 0;
}

static void chapter_title(char *title, size_t size, const char *name)
{
    snprintf(title, size, "%.*s", (int)(strrchr(name, '.') - name), name);
}

static int entry_compare(const void *left, const void *right)
{
    const Entry *a = left, *b = right;
    if (a->directory != b->directory) return a->directory ? -1 : 1;
    int by_name = strverscmp(a->name, b->name);
    return by_name ? by_name : strverscmp(a->detail ? a->detail : "", b->detail ? b->detail : "");
}

static int chapter_compare(const char *a, const char *b)
{
    char aa[NAME_MAX + 1], bb[NAME_MAX + 1];
    chapter_title(aa, sizeof(aa), a);
    chapter_title(bb, sizeof(bb), b);
    int order = strverscmp(aa, bb);
    return order ? order : strcmp(a, b);
}

static int chapter_entry_compare(const void *left, const void *right)
{
    const Entry *a = left, *b = right;
    return chapter_compare(a->name, b->name);
}

static void clear_entries(App *app)
{
    for (int i = 0; i < app->count; i++) {
        free(app->entries[i].name);
        free(app->entries[i].detail);
    }
    free(app->entries);
    app->entries = NULL;
    app->count = app->first = 0;
}

static bool append_entry(App *app, int *capacity, const char *name, bool directory, const char *detail)
{
    if (app->count == *capacity) {
        if (*capacity > INT_MAX / 2) return false;
        int next = *capacity ? *capacity * 2 : 32;
        Entry *entries = realloc(app->entries, (size_t)next * sizeof(*entries));
        if (!entries) return false;
        app->entries = entries;
        *capacity = next;
    }
    char *copy = strdup(name), *other = detail ? strdup(detail) : NULL;
    if (!copy || (detail && !other)) {
        free(copy);
        free(other);
        return false;
    }
    app->entries[app->count++] = (Entry){ .name = copy, .detail = other, .directory = directory };
    return true;
}

static bool is_entry(int fd, const char *name, bool directory)
{
    struct stat info;
    return name[0] != '.' && fstatat(fd, name, &info, AT_SYMLINK_NOFOLLOW) == 0 &&
           (directory ? S_ISDIR(info.st_mode) : (S_ISREG(info.st_mode) && pdf_name(name)));
}

static bool canonical(const char *path)
{
    char resolved[PATH_MAX];
    return realpath(path, resolved) && strcmp(resolved, path) == 0;
}

static DIR *child_directory(int parent, const char *name)
{
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return NULL;
    DIR *dir = fdopendir(fd);
    if (!dir) close(fd);
    return dir;
}

static DIR *downloads_root(const App *app)
{
    if (!*app->downloads || !canonical(app->downloads)) return NULL;
    return child_directory(AT_FDCWD, app->downloads);
}

static DIR *download_folder(const App *app)
{
    DIR *root = downloads_root(app);
    if (!root) return NULL;
    DIR *source = child_directory(dirfd(root), app->download_source);
    closedir(root);
    if (!source) return NULL;
    DIR *series = child_directory(dirfd(source), app->series_title);
    closedir(source);
    return series;
}

static int size_compare(const void *left, const void *right)
{
    const Entry *a = left, *b = right;
    return a->bytes == b->bytes ? entry_compare(left, right) : a->bytes > b->bytes ? -1 : 1;
}

static void format_bytes(char *out, size_t size, uint64_t bytes)
{
    const char *const units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double value = bytes;
    unsigned unit = 0;
    while (value >= 1024 && unit < sizeof(units) / sizeof(*units) - 1) {
        value /= 1024;
        unit++;
    }
    snprintf(out, size, "%.*f %s", unit ? 1 : 0, value, units[unit]);
    char *point = strchr(out, '.');
    if (point) *point = ',';
}

static bool download_stat(int fd, const char *name, struct stat *info)
{
    return name[0] != '.' && pdf_name(name) &&
           fstatat(fd, name, info, AT_SYMLINK_NOFOLLOW) == 0 &&
           S_ISREG(info->st_mode) && info->st_size >= 0;
}

// POSIX st_blocks uses 512-byte units. Sparse files and allocation rounding
// make logical PDF length a poor measure of the local space actually used.
static uint64_t allocated_bytes(const struct stat *info)
{
    return info->st_blocks > 0 ? (uint64_t)info->st_blocks * 512 : 0;
}

static void scan_downloads(App *app)
{
    clear_entries(app);
    app->download_bytes = 0;
    struct statvfs space;
    app->free_known = statvfs(app->root, &space) == 0;
    if (app->free_known) app->free_bytes = (uint64_t)space.f_bavail * space.f_frsize;
    DIR *root = downloads_root(app);
    if (!root) return;
    if (fstatvfs(dirfd(root), &space) == 0) {
        app->free_known = true;
        app->free_bytes = (uint64_t)space.f_bavail * space.f_frsize;
    }
    int capacity = 0;
    bool complete = true;
    for (struct dirent *src; complete && (src = readdir(root));) {
        if (src->d_name[0] == '.') continue;
        DIR *source = child_directory(dirfd(root), src->d_name);
        if (!source) continue;
        for (struct dirent *title; (title = readdir(source));) {
            if (title->d_name[0] == '.') continue;
            DIR *series = child_directory(dirfd(source), title->d_name);
            if (!series) continue;
            uint64_t bytes = 0;
            unsigned chapters = 0;
            for (struct dirent *chapter; (chapter = readdir(series));) {
                struct stat info;
                if (!download_stat(dirfd(series), chapter->d_name, &info)) continue;
                bytes += allocated_bytes(&info);
                chapters++;
            }
            closedir(series);
            if (!chapters) continue;
            if (!(complete = append_entry(app, &capacity, title->d_name, true, src->d_name))) break;
            app->entries[app->count - 1].bytes = bytes;
            app->entries[app->count - 1].chapters = chapters;
            app->download_bytes += bytes;
        }
        closedir(source);
    }
    closedir(root);
    if (!complete) app->status = "Download-Liste unvollstaendig.";
    if (app->count > 1)
        qsort(app->entries, app->count, sizeof(*app->entries),
              app->sort_by_name ? entry_compare : size_compare);
}

static bool has_pdf(const char *folder)
{
    DIR *dir = opendir(folder);
    if (!dir) return false;
    bool found = false;
    for (struct dirent *entry; (entry = readdir(dir));)
        if ((found = is_entry(dirfd(dir), entry->d_name, false))) break;
    closedir(dir);
    return found;
}

static void scan_series(App *app)
{
    clear_entries(app);
    int capacity = 0;
    DIR *sources = canonical(app->downloads) ? opendir(app->downloads) : NULL;
    if (!sources) {
        app->status = "Noch keine Downloads vorhanden.";
        return;
    }
    for (struct dirent *source; (source = readdir(sources));) {
        char path[PATH_MAX];
        if (!is_entry(dirfd(sources), source->d_name, true) ||
            !join(path, sizeof(path), app->downloads, source->d_name)) continue;
        DIR *series = opendir(path);
        if (!series) continue;
        for (struct dirent *entry; (entry = readdir(series));) {
            char folder[PATH_MAX];
            if (!is_entry(dirfd(series), entry->d_name, true) ||
                !join(folder, sizeof(folder), path, entry->d_name) || !has_pdf(folder)) continue;
            if (!append_entry(app, &capacity, entry->d_name, true, source->d_name)) {
                app->status = "Zu wenig Speicher fuer die Serienliste.";
                break;
            }
        }
        closedir(series);
        if (app->status) break;
    }
    closedir(sources);
    if (app->count > 1)
        qsort(app->entries, app->count, sizeof(*app->entries), entry_compare);
}

static void scan(App *app)
{
    clear_entries(app);
    DIR *directory = canonical(app->folder) ? opendir(app->folder) : NULL;
    if (!directory) {
        app->status = "Ordner kann nicht gelesen werden.";
        return;
    }
    int capacity = 0;
    for (struct dirent *entry; (entry = readdir(directory));) {
        bool folder = app->view == FILES && is_entry(dirfd(directory), entry->d_name, true);
        if (!folder && !is_entry(dirfd(directory), entry->d_name, false)) continue;
        if (!append_entry(app, &capacity, entry->d_name, folder, NULL)) {
            app->status = "Zu wenig Speicher fuer die Dateiliste.";
            break;
        }
    }
    closedir(directory);
    if (app->count > 1)
        qsort(app->entries, app->count, sizeof(*app->entries),
              app->view == CHAPTERS ? chapter_entry_compare : entry_compare);
}

// The downloader appends language in square brackets, e.g. " [de].pdf".
static size_t language_suffix(const char *name, const char **tag)
{
    const char *suffix = strrchr(name, '.');
    const char *bracket = strrchr(name, '[');
    if (!suffix || !bracket || bracket == name || bracket[-1] != ' ' ||
        suffix - bracket < 4 || suffix[-1] != ']') return 0;
    const char *p = bracket + 1;
    while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) p++;
    if (p - bracket < 3 || p - bracket > 4) return 0;
    if (p != suffix - 1 && *p++ != '-') return 0;
    for (; p < suffix - 1; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '-')) return 0;
    *tag = bracket + 1;
    return (size_t)(suffix - bracket - 2);
}

static bool same_language(const char *a, const char *b)
{
    const char *tag_a = "", *tag_b = "";
    size_t size_a = language_suffix(a, &tag_a), size_b = language_suffix(b, &tag_b);
    return size_a == size_b && strncasecmp(tag_a, tag_b, size_a) == 0;
}

// Only HakuNeko's exact source/series/chapter hierarchy gets auto-next.
static void find_next(const App *app, const char *path, char *next)
{
    next[0] = '\0';
    size_t length = strlen(app->downloads);
    if (!length || strncmp(path, app->downloads, length) || path[length] != '/') return;
    const char *series = strchr(path + length + 1, '/');
    if (!series || series == path + length + 1) return;
    const char *chapter = strchr(series + 1, '/');
    if (!chapter || chapter == series + 1 || strchr(chapter + 1, '/')) return;
    char folder[PATH_MAX], best[NAME_MAX + 1] = "";
    snprintf(folder, sizeof(folder), "%.*s", (int)(chapter - path), path);
    DIR *dir = opendir(folder);
    if (!dir) return;
    for (struct dirent *entry; (entry = readdir(dir));)
        if (is_entry(dirfd(dir), entry->d_name, false) &&
            same_language(entry->d_name, chapter + 1) &&
            chapter_compare(entry->d_name, chapter + 1) > 0 &&
            (!*best || chapter_compare(entry->d_name, best) < 0))
            snprintf(best, sizeof(best), "%s", entry->d_name);
    closedir(dir);
    if (*best && !join(next, PATH_MAX, folder, best)) next[0] = '\0';
}

static bool chapter_state_file(const App *app, const char *book, bool done, char file[PATH_MAX])
{
    if (!reading_position_file(file, PATH_MAX, app->state, book)) return false;
    if (done) {
        size_t length = strlen(file);
        if (length + 1 >= PATH_MAX) return false;
        memcpy(file + length - 4, ".done", sizeof(".done"));
    }
    return true;
}

static bool load_chapter_state(const App *app, const char *book, bool done, ReadingPosition *position)
{
    char file[PATH_MAX];
    return chapter_state_file(app, book, done, file) &&
           reading_position_load(file, position) && !strcmp(book, position->path);
}

static const char *chapter_status(const App *app, const char *book)
{
    ReadingPosition saved;
    if (load_chapter_state(app, book, true, &saved)) return "Gelesen";
    if (!load_chapter_state(app, book, false, &saved)) return "Ungelesen";
    // Existing .pos files can prove completion in whole-page modes.
    if (saved.page > 0 && saved.fit != FIT_WIDTH) {
        FPDF_DOCUMENT doc = FPDF_LoadDocument(book, NULL);
        if (doc) {
            int pages = FPDF_GetPageCount(doc);
            FPDF_CloseDocument(doc);
            if (saved.page == pages - 1) return "Gelesen";
        }
    }
    return "Angefangen";
}

static void scan_download_chapters(App *app)
{
    clear_entries(app);
    DIR *folder = download_folder(app);
    if (!folder) {
        app->status = "Download-Ordner nicht erreichbar.";
        return;
    }
    int capacity = 0;
    for (struct dirent *file; (file = readdir(folder));) {
        struct stat info;
        if (!download_stat(dirfd(folder), file->d_name, &info)) continue;
        if (!append_entry(app, &capacity, file->d_name, false, NULL)) {
            app->status = "Kapitelliste unvollstaendig.";
            break;
        }
        Entry *entry = &app->entries[app->count - 1];
        entry->bytes = allocated_bytes(&info);
        entry->identity = info;
    }
    closedir(folder);
    if (app->count > 1)
        qsort(app->entries, app->count, sizeof(*app->entries), chapter_entry_compare);
}

static const char *download_reading_status(App *app, Entry *entry)
{
    char path[PATH_MAX];
    if (!entry->reading_status)
        entry->reading_status = join(path, sizeof(path), app->folder, entry->name) ?
            chapter_status(app, path) : "Unbekannt";
    return entry->reading_status;
}

static int selection(const App *app, uint64_t *bytes)
{
    int count = 0;
    *bytes = 0;
    for (int i = 0; i < app->count; i++) {
        if (!app->entries[i].selected) continue;
        count++;
        // Removing one of several hard links is not guaranteed to reclaim blocks.
        if (app->entries[i].identity.st_nlink == 1) *bytes += app->entries[i].bytes;
    }
    return count;
}

static bool same_file(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
           a->st_blocks == b->st_blocks && a->st_nlink == b->st_nlink &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

static void delete_downloads(App *app)
{
    DIR *folder = download_folder(app);
    int deleted = 0, failed = 0;
    for (int i = 0; i < app->count; i++) {
        Entry *entry = &app->entries[i];
        if (!entry->selected) continue;
        struct stat now;
        if (folder && download_stat(dirfd(folder), entry->name, &now) &&
            same_file(&entry->identity, &now) && unlinkat(dirfd(folder), entry->name, 0) == 0) deleted++;
        else failed++;
    }
    if (folder) closedir(folder);
    // Keep progress and favorites, but never offer an already removed PDF on Home.
    app->can_resume = reading_position_recent(app->state, app->root, &app->recent);
    app->confirm_delete = false;
    int page = app->first;
    scan_download_chapters(app);
    if (app->count > 0) {
        int last = ((app->count - 1) / app->rows) * app->rows;
        app->first = page < last ? page : last;
    }
    if (failed)
        snprintf(app->download_notice, sizeof(app->download_notice),
                 "%d geloescht, %d nicht entfernt.", deleted, failed);
    else
        snprintf(app->download_notice, sizeof(app->download_notice), "%d Kapitel geloescht.", deleted);
    app->status = app->download_notice;
}

static void load_position(App *app)
{
    char file[PATH_MAX];
    ReadingPosition saved;
    if (reading_position_file(file, sizeof(file), app->state, app->book) &&
        reading_position_load(file, &saved) && strcmp(saved.path, app->book) == 0 &&
        saved.page < app->pages) {
        app->page = saved.page;
        app->offset = saved.fit == (int)app->fit ? saved.offset : 0;
    }
}

static void save_position(App *app)
{
    if (app->position_saved && app->recent.page == app->page &&
        app->recent.offset == app->offset && app->recent.fit == (int)app->fit)
        return;

    ReadingPosition position = { .page = app->page, .offset = app->offset, .fit = app->fit };
    strcpy(position.path, app->book);
    char file[PATH_MAX];
    if (!reading_position_file(file, sizeof(file), app->state, app->book) ||
        !reading_position_save(file, &position)) {
        fprintf(stderr, "Leseposition konnte nicht gespeichert werden.\n");
        return;
    }
    if (!join(file, sizeof(file), app->state, "last-read") ||
        !reading_position_save(file, &position)) {
        fprintf(stderr, "Weiterlesen konnte nicht gespeichert werden.\n");
        return;
    }
    app->recent = position;
    app->can_resume = app->position_saved = true;
}

static void preferences(App *app, bool save)
{
    char path[PATH_MAX], temporary[PATH_MAX];
    if (!join(path, sizeof(path), app->state, "preferences"))
        return;
    if (!save) {
        FILE *file = fopen(path, "r");
        if (file) {
            int fit, rtl;
            if (fscanf(file, "%d %d", &fit, &rtl) == 2 && fit >= 0 && fit < FIT_COUNT) {
                app->fit = fit;
                app->rtl = rtl != 0;
            }
            fclose(file);
        }
        return;
    }
    if (!join(temporary, sizeof(temporary), app->state, "preferences.tmp"))
        return;
    FILE *file = fopen(temporary, "w");
    if (!file)
        return;
    bool written = fprintf(file, "%d %d\n", app->default_fit, app->rtl) > 0;
    if (fclose(file) != 0 || !written || rename(temporary, path) != 0)
        unlink(temporary);
}

static void close_book(App *app)
{
    if (!app->document)
        return;
    FPDF_CloseDocument(app->document);
    app->document = NULL;
    app->controls = false;
    app->zoom = (Zoom){0};
    app->frame = (PageFrame){0};
    app->fit = app->default_fit;
}

static void open_book(App *app, const char *path)
{
    if (!canonical(path)) {
        app->status = "PDF nicht mehr vorhanden.";
        return;
    }
    FPDF_DOCUMENT document = FPDF_LoadDocument(path, NULL);
    if (!document) {
        app->status = FPDF_GetLastError() == FPDF_ERR_PASSWORD ?
                      "Diese PDF ist passwortgeschuetzt." : "PDF kann nicht geoeffnet werden.";
        return;
    }
    int pages = FPDF_GetPageCount(document);
    if (pages <= 0) {
        FPDF_CloseDocument(document);
        app->status = "Die PDF enthaelt keine Seiten.";
        return;
    }
    if (app->document) close_book(app);
    app->status = NULL;
    app->document = document;
    app->position_saved = false;
    strcpy(app->book, path);
    strcpy(app->mode_key, app->book);
    char *slash = strrchr(app->mode_key, '/');
    if (slash && slash != app->mode_key) *slash = '\0';
    app->fit = (Fit)reading_mode_load(app->state, app->mode_key,
                                      app->default_fit);
    find_next(app, app->book, app->next_book);
    ReadingPosition finished;
    app->finished = load_chapter_state(app, app->book, true, &finished);
    app->page = app->offset = 0;
    app->pages = pages;
    load_position(app);
}

static bool at_end(const App *app)
{
    return app->page == app->pages - 1 && app->max_offset >= 0 && app->offset >= app->max_offset;
}

static void mark_finished(App *app)
{
    if (app->finished || !at_end(app)) return;
    ReadingPosition position = { .page = app->page, .offset = app->offset, .fit = app->fit };
    strcpy(position.path, app->book);
    char file[PATH_MAX];
    if (chapter_state_file(app, app->book, true, file) && reading_position_save(file, &position))
        app->finished = true;
}

static void label(App *app, const char *text, int x, int center_y, int max_width)
{
    FBInkConfig config = app->drawing;
    config.hoffset = (short)x;
    config.voffset = (short)(center_y - app->display.font_h / 2);
    int columns = max_width / app->display.font_w;
    char line[256];
    size_t i = 0, out = 0;
    while (text[i] && columns > 0 && out < sizeof(line) - 5) {
        unsigned char c = (unsigned char)text[i];
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        line[out++] = (char)c;
        i++;
        while (((unsigned char)text[i] & 0xC0) == 0x80 && out < sizeof(line) - 4)
            line[out++] = text[i++];
        columns--;
    }
    if (text[i] && out > 3 && max_width / app->display.font_w > 3) {
        do { out--; } while (out && ((unsigned char)line[out] & 0xC0) == 0x80);
        line[out++] = '~';
    }
    line[out] = '\0';
    fbink_print(app->fb, line, &config);
}

static int band(const App *app) { return app->height / 10; }

static void rule(App *app, int y)
{
    uint8_t line[2048];
    memset(line, 190, (size_t)app->width);
    fbink_print_raw_data(app->fb, line, app->width, 1, (size_t)app->width, 0,
                        (short)y, &app->drawing);
}

static void draw_home(App *app)
{
    int h = band(app), w = app->width;
    label(app, "Manga Reader", 32, h / 2, 3 * w / 4 - 48);
    label(app, "Beenden", 3 * w / 4 + 16, h / 2, w / 4 - 20);
    rule(app, h);
    label(app, "WEITERLESEN", 32, h + h / 2, w - 64);
    if (app->can_resume) {
        char title[PATH_MAX];
        strcpy(title, app->recent.path);
        char *chapter = strrchr(title, '/') + 1;
        *strrchr(chapter, '.') = '\0';
        if (chapter > title + 1) {
            chapter[-1] = '\0';
            const char *series = strrchr(title, '/') + 1;
            label(app, series, 32, 2 * h + h / 2, w - 64);
        }
        label(app, chapter, 32, 3 * h + h / 3, w - 64);
        char page[64];
        snprintf(page, sizeof(page), "Seite %d", app->recent.page < INT_MAX ? app->recent.page + 1 : INT_MAX);
        label(app, page, 32, 4 * h, w - 64);
    } else {
        label(app, "Noch keine Leseposition gespeichert.", 32, 3 * h, w - 64);
    }
    rule(app, 5 * h);
    static const char *const names[] = { "Bibliothek", "Quellen-Suche", "Dateien", "Downloads", "Manga suchen" };
    for (int i = 0; i < 5; i++) {
        label(app, names[i], 32, (5 + i) * h + h / 2, w - 104);
        label(app, ">", w - 60, (5 + i) * h + h / 2, 35);
        rule(app, (6 + i) * h);
    }
    if (app->status)
        label(app, app->status, 32, 9 * h / 2, w - 64);
}

static bool exit_button(const App *app, Gesture gesture)
{
    return !gesture.held && !app->confirm_delete && (!app->document || app->controls) && gesture.y < band(app) &&
           gesture.x >= 3 * app->width / 4 && abs(gesture.dx) < app->width / 8 &&
           abs(gesture.dy) < band(app) / 2;
}

static void toolbar(App *app)
{
    int unit = band(app);
    int w = app->width;
    const char *back = "< Start";
    if (app->document && app->view == CHAPTERS) back = "< Kapitel";
    else if (app->document && app->view == FILES) back = "< Dateien";
    else if (!app->document && app->view == CHAPTERS) back = "< Serien";
    else if (!app->document && app->view == FILES && strcmp(app->folder, app->base)) back = "< Ordner";
    label(app, back, 16, unit / 2, w / 4 - 18);
    label(app, app->rtl ? "RTL" : "LTR", w / 4 + 16, unit / 2, w / 4 - 18);
    label(app, fit_names[app->fit], w / 2 + 16, unit / 2, w / 4 - 18);
    label(app, "Beenden", 3 * w / 4 + 16, unit / 2, w / 4 - 20);
    rule(app, unit - 1);
}

static void draw_library(App *app)
{
    int unit = band(app);
    char title[128];
    const char *relative = app->folder + strlen(app->base);
    snprintf(title, sizeof(title), "%s", app->view == SERIES ? "Bibliothek" :
             app->view == CHAPTERS ? app->series_title : *relative ? relative + 1 : "Dateien");
    toolbar(app);
    if (!app->status)
        label(app, title, 32, unit + unit / 2, app->width - 64);
    rule(app, 2 * unit);
    for (int row = 0; row < app->rows && app->first + row < app->count; row++) {
        Entry entry = app->entries[app->first + row];
        int y = (row + 2) * unit;
        if (app->view == SERIES) {
            label(app, entry.name, 32, y + unit / 3, app->width - 64);
            label(app, entry.detail, 48, y + 2 * unit / 3, app->width - 80);
        } else if (app->view == CHAPTERS) {
            char name[NAME_MAX + 1], path[PATH_MAX];
            chapter_title(name, sizeof(name), entry.name);
            int status_width = 11 * app->display.font_w;
            label(app, name, 32, y + unit / 2, app->width - status_width - 64);
            if (join(path, sizeof(path), app->folder, entry.name))
                label(app, chapter_status(app, path), app->width - status_width - 16,
                      y + unit / 2, status_width);
        } else {
            label(app, entry.name, 32, y + unit / 2, app->width - 192);
            label(app, entry.directory ? "Ordner" : "PDF", app->width - 145, y + unit / 2, 145);
        }
        rule(app, y + unit);
    }
    int footer = app->height - unit / 2;
    if (app->status) {
        label(app, app->status, 32, unit + unit / 2, app->width - 64);
    } else if (!app->count) {
        label(app, app->view == SERIES ? "Noch keine Downloads vorhanden." :
                   app->view == CHAPTERS ? "Keine lokalen Kapitel vorhanden." :
                   "Keine Ordner oder PDFs in diesem Verzeichnis.",
              32, 2 * unit + unit / 2, app->width - 64);
    }
    label(app, "Zurueck", 32, footer, app->width / 3);
    label(app, "Weiter", 2 * app->width / 3, footer, app->width / 3);
    char count[64];
    snprintf(count, sizeof(count), "%d / %d", app->first / app->rows + 1,
             app->count ? 1 + (app->count - 1) / app->rows : 1);
    label(app, count, app->width / 2 - 60, footer, app->width / 3);
}

// Wrap selected filenames on UTF-8 boundaries. Pagination is over lines
// rather than chapters, so even a long name stays inspectable.
static const char *preview_line(const char *text, char *line, size_t capacity, int columns)
{
    size_t n = 0;
    while (*text && columns-- > 0) {
        size_t length = 1;
        while (((unsigned char)text[length] & 0xC0) == 0x80) length++;
        if (length >= capacity - n) break;
        memcpy(line + n, text, length);
        n += length;
        text += length;
    }
    line[n] = '\0';
    return text;
}

static void draw_delete_preview(App *app)
{
    int h = band(app), w = app->width;
    uint64_t bytes;
    int count = selection(app, &bytes);
    int line_height = app->display.font_h + 8;
    size_t lines_per_page = 4 * h / line_height;
    if (!lines_per_page) lines_per_page = 1;
    char line[128], size[32];
    format_bytes(size, sizeof(size), bytes);
    snprintf(line, sizeof(line), "%d Kapitel loeschen?", count);
    label(app, line, 24, h / 2, w - 48);
    label(app, app->series_title, 24, h + h / 2, w - 48);
    snprintf(line, sizeof(line), "Ca. %s werden frei", size);
    label(app, line, 24, 2 * h + h / 3, w - 48);
    label(app, "Nur lokale PDFs werden entfernt.", 24, 2 * h + 2 * h / 3, w - 48);
    rule(app, 3 * h);
    size_t total = 0, first = app->delete_preview_page * lines_per_page;
    int columns = (w - 64) / app->display.font_w;
    if (columns < 1) columns = 1;
    for (int i = 0; i < app->count; i++) {
        const Entry *entry = &app->entries[i];
        if (!entry->selected) continue;
        const char *text = entry->name;
        bool start = true;
        while (*text) {
            char name[NAME_MAX + 1];
            text = preview_line(text, name, sizeof(name), columns);
            if (total >= first && total - first < lines_per_page)
                label(app, name, start ? 24 : 36,
                      3 * h + line_height / 2 + (int)(total - first) * line_height, w - 64);
            start = false;
            total++;
        }
    }
    app->delete_preview_pages = total ? (total - 1) / lines_per_page + 1 : 1;
    rule(app, 7 * h);
    label(app, "Abbrechen", 24, 7 * h + h / 2, w / 2 - 48);
    label(app, "Loeschen", w / 2 + 24, 7 * h + h / 2, w / 2 - 48);
    rule(app, 8 * h);
    if (app->delete_preview_pages > 1) {
        int footer = app->height - h / 2;
        if (app->delete_preview_page) label(app, "Zurueck", 24, footer, w / 3 - 24);
        if (app->delete_preview_page + 1 < app->delete_preview_pages)
            label(app, "Weiter", 2 * w / 3, footer, w / 3 - 16);
        snprintf(line, sizeof(line), "%zu / %zu", app->delete_preview_page + 1, app->delete_preview_pages);
        label(app, line, w / 3 + 20, footer, w / 3 - 36);
    }
}

static void draw_downloads(App *app)
{
    int h = band(app), w = app->width;
    bool chapters = app->view == DOWNLOAD_CHAPTERS;
    char line[128], size[32];
    if (app->confirm_delete) {
        draw_delete_preview(app);
        return;
    }
    label(app, chapters ? "< Serien" : "< Start", 16, h / 2, w / 4 - 20);
    if (chapters) {
        label(app, "Gelesene", w / 4 + 8, h / 2, w / 4 - 12);
        label(app, "Alle", w / 2 + 8, h / 2, w / 4 - 16);
    } else {
        label(app, app->sort_by_name ? "Sortierung: Name" : "Sortierung: Speicher",
              w / 4 + 8, h / 2, w / 2 - 16);
    }
    label(app, "Beenden", 3 * w / 4 + 8, h / 2, w / 4 - 12);
    rule(app, h);
    if (chapters) {
        uint64_t bytes;
        const int marked = selection(app, &bytes);
        if (marked) {
            format_bytes(size, sizeof(size), bytes);
            label(app, "Loeschen >", w / 2 + 20, h + h / 2, w / 2 - 32);
            snprintf(line, sizeof(line), "%d x | %s", marked, size);
            label(app, line, 24, h + 2 * h / 3, w / 2 - 36);
            label(app, app->series_title, 24, h + h / 3, w / 2 - 36);
        } else if (!app->status) label(app, app->series_title, 24, h + h / 2, w - 48);
    } else {
        if (app->free_known) {
            format_bytes(size, sizeof(size), app->free_bytes);
            snprintf(line, sizeof(line), "%s frei", size);
        } else snprintf(line, sizeof(line), "Freier Platz unbekannt");
        label(app, line, 24, h + h / 3, w - 48);
        format_bytes(size, sizeof(size), app->download_bytes);
        snprintf(line, sizeof(line), "Downloads: %s", size);
        label(app, line, 24, h + 2 * h / 3, w - 48);
    }
    rule(app, 2 * h);
    for (int row = 0; row < app->rows && app->first + row < app->count; row++) {
        Entry *entry = &app->entries[app->first + row];
        int y = (row + 2) * h;
        format_bytes(size, sizeof(size), entry->bytes);
        if (chapters) {
            char title[NAME_MAX + 1];
            chapter_title(title, sizeof(title), entry->name);
            snprintf(line, sizeof(line), "%s | %s", download_reading_status(app, entry), size);
            label(app, title, 24, y + h / 3, w - 160);
            label(app, line, 24, y + 2 * h / 3, w - 160);
            label(app, entry->selected ? "[x]" : "[ ]", w - 110, y + h / 2, 100);
        } else {
            label(app, entry->name, 24, y + h / 3, w * 2 / 3 - 32);
            label(app, entry->detail, 24, y + 2 * h / 3, w * 2 / 3 - 32);
            snprintf(line, sizeof(line), "%u Kap.", entry->chapters);
            label(app, line, w * 2 / 3, y + h / 3, w / 3 - 12);
            label(app, size, w * 2 / 3, y + 2 * h / 3, w / 3 - 12);
        }
        rule(app, y + h);
    }
    if (app->status || !app->count)
        label(app, app->status ? app->status : "Keine Downloads vorhanden.",
              24, app->count ? h + h / 2 : 2 * h + h / 2, w - 48);
    int footer = app->height - h / 2;
    if (app->first) label(app, "Zurueck", 24, footer, w / 3 - 24);
    if (app->first + app->rows < app->count) label(app, "Weiter", 2 * w / 3, footer, w / 3 - 16);
    snprintf(line, sizeof(line), "%d / %d", app->first / app->rows + 1,
             app->count ? 1 + (app->count - 1) / app->rows : 1);
    label(app, line, w / 3 + 20, footer, w / 3 - 36);
}

static bool reader_footer(const App *app)
{
    return *app->next_book && app->page == app->pages - 1;
}

static void draw_reader(App *app)
{
    int unit = band(app), w = app->width;
    if (app->controls) {
        toolbar(app);
        char page[64];
        snprintf(page, sizeof(page), "Seite %d von %d", app->page + 1, app->pages);
        label(app, page, 32, 3 * unit / 2, w - 64);
        rule(app, 2 * unit);
        label(app, "Zurueck zur Seite", 32, 5 * unit / 2, w - 64);
        rule(app, 3 * unit);
        label(app, "Lupe (2x)", 32, 7 * unit / 2, w - 64);
        rule(app, 4 * unit);
        for (int i = 0; i < FIT_COUNT; i++) {
            char mode[64];
            snprintf(mode, sizeof(mode), "%s%s", (int)app->fit == i ? "* " : "", fit_names[i]);
            label(app, mode, 32, (9 + 2 * i) * unit / 2, w - 64);
            rule(app, (5 + i) * unit);
        }
        label(app, "Bildschirm auffrischen", 32, (9 + 2 * FIT_COUNT) * unit / 2, w - 64);
        rule(app, (5 + FIT_COUNT) * unit);
        if (app->status) label(app, app->status, 32, (10 + 2 * FIT_COUNT) * unit / 2 + unit / 2, w - 64);
        return;
    }
    bool footer = reader_footer(app);
    int visible = app->height - (footer ? unit : 0);
    int top = app->zoom.mode == ZOOM_ACTIVE ? unit : 0;
    int height = top ? app->height - top : visible;
    app->max_offset = render_pdf(app->document, app->page, app->fit, app->pixels,
                                w, height, &app->offset, &app->frame, &app->zoom, visible);
    if (app->max_offset < 0) {
        app->frame = (PageFrame){0};
        fbink_cls(app->fb, &app->drawing, NULL, false);
        label(app, "Seite kann nicht gerendert werden.", 32, 2 * unit, w - 64);
        label(app, top ? "Lupe schliessen." : "Mitte antippen fuer das Menue.", 32, 3 * unit, w - 64);
    } else {
        if (!app->zoom_region && (footer || app->zoom.mode != ZOOM_OFF))
            fbink_cls(app->fb, &app->drawing, NULL, false);
        if (fbink_print_raw_data(app->fb, app->pixels, w, height, (size_t)w * height,
                                0, (short)top, &app->drawing) >= 0 && app->zoom.mode == ZOOM_OFF) {
            save_position(app);
            mark_finished(app);
            if (footer && at_end(app)) {
                rule(app, height);
                label(app, "Naechstes Kapitel >", 32, height + unit / 2, w - 64);
            }
        }
    }
    if (!app->zoom_region && app->zoom.mode != ZOOM_OFF) {
        int bar = top ? 0 : app->height - unit;
        FBInkRect rect = { .top = bar, .left = 0, .width = w, .height = unit };
        fbink_cls(app->fb, &app->drawing, &rect, false);
        if (top) rule(app, unit - 1);
        else rule(app, bar);
        label(app, top ? "Lupe 2x | Ziehen" : "Stelle antippen", 20,
              bar + unit / 2, 2 * w / 3 - 25);
        label(app, top ? "Fertig" : "Abbruch", 2 * w / 3 + 12,
              bar + unit / 2, w / 3 - 20);
    }
}

static void draw(App *app)
{
    if (!app->document || app->controls)
        fbink_cls(app->fb, &app->drawing, NULL, false);
    if (app->document) draw_reader(app);
    else if (app->view == HOME) draw_home(app);
    else if (app->view == DOWNLOADS || app->view == DOWNLOAD_CHAPTERS) draw_downloads(app);
    else draw_library(app);
    FBInkConfig refresh = {0};
    refresh.is_flashing = app->refresh_ink;
    int top = app->zoom_region && app->max_offset >= 0 ? band(app) : 0;
    app->refresh_ink = app->zoom_region = false;
    if (fbink_refresh(app->fb, top, 0, top ? app->width : 0, top ? app->height - top : 0, &refresh) < 0)
        fprintf(stderr, "E-Ink-Aktualisierung fehlgeschlagen\n");
}

static void home_tap(App *app, Gesture gesture)
{
    int row = gesture.y / band(app);
    app->status = NULL;
    if (row >= 1 && row < 5 && app->can_resume) {
        open_book(app, app->recent.path);
    } else if (row == 9) {
        app->next = OPEN_GLOBAL;
    } else if (row == 6) {
        app->next = OPEN_SEARCH;
    } else if (row == 5) {
        app->view = SERIES;
        scan_series(app);
    } else if (row == 7) {
        strcpy(app->base, app->root);
        strcpy(app->folder, app->base);
        app->view = FILES;
        scan(app);
    } else if (row == 8) {
        app->view = DOWNLOADS;
        scan_downloads(app);
    }
}

static void downloads_tap(App *app, Gesture gesture)
{
    int h = band(app), row = gesture.y / h, x = gesture.x, w = app->width;
    bool chapters = app->view == DOWNLOAD_CHAPTERS;
    app->status = NULL;
    if (app->confirm_delete) {
        if (row == 7) {
            if (x >= w / 2) delete_downloads(app);
            else app->confirm_delete = false;
        } else if (row >= 9) {
            if (x < w / 3 && app->delete_preview_page) app->delete_preview_page--;
            if (x >= 2 * w / 3 && app->delete_preview_page + 1 < app->delete_preview_pages)
                app->delete_preview_page++;
        }
        return;
    }
    if (row == 0) {
        if (x < w / 4) {
            if (chapters) {
                app->view = DOWNLOADS;
                scan_downloads(app);
                if (app->series_first < app->count) app->first = app->series_first;
            } else {
                clear_entries(app);
                app->view = HOME;
            }
        } else if (x < 3 * w / 4) {
            if (!chapters) {
                app->sort_by_name = !app->sort_by_name;
                app->first = 0;
                if (app->count > 1)
                    qsort(app->entries, app->count, sizeof(*app->entries),
                          app->sort_by_name ? entry_compare : size_compare);
            } else {
                bool read_only = x < w / 2;
                bool pending = false;
                for (int i = 0; i < app->count; i++) {
                    Entry *entry = &app->entries[i];
                    if ((!read_only || !strcmp(download_reading_status(app, entry), "Gelesen")) &&
                        !entry->selected) pending = true;
                }
                for (int i = 0; i < app->count; i++) {
                    Entry *entry = &app->entries[i];
                    if (!read_only || !strcmp(download_reading_status(app, entry), "Gelesen"))
                        entry->selected = pending;
                }
            }
        }
        return;
    }
    if (row == 1) {
        uint64_t bytes;
        if (chapters && x >= w / 2 && selection(app, &bytes)) {
            app->delete_preview_page = 0;
            app->confirm_delete = true;
        }
        return;
    }
    if (row >= 9) {
        if (x < w / 3 && app->first >= app->rows) app->first -= app->rows;
        if (x >= 2 * w / 3 && app->first + app->rows < app->count) app->first += app->rows;
        return;
    }
    int index = app->first + row - 2;
    if (index >= app->count) return;
    Entry *entry = &app->entries[index];
    if (chapters) {
        entry->selected = !entry->selected;
        return;
    }
    char source[PATH_MAX];
    if (!join(source, sizeof(source), app->downloads, entry->detail) ||
        !join(app->folder, sizeof(app->folder), source, entry->name)) return;
    strcpy(app->download_source, entry->detail);
    snprintf(app->series_title, sizeof(app->series_title), "%s", entry->name);
    app->series_first = app->first;
    app->view = DOWNLOAD_CHAPTERS;
    scan_download_chapters(app);
}

static void library_tap(App *app, Gesture gesture)
{
    int unit = band(app);
    int column = 3 * gesture.x / app->width;
    app->status = NULL;
    if (gesture.y < unit) {
        int button = 4 * gesture.x / app->width;
        if (button == 1) app->rtl = !app->rtl;
        else if (button == 2) app->fit = (app->fit + 1) % FIT_COUNT;
        else if (button == 0) {
            if (app->view == CHAPTERS) {
                app->view = SERIES;
                scan_series(app);
                if (app->series_first < app->count) app->first = app->series_first;
            } else if (app->view == FILES && strcmp(app->folder, app->base)) {
                *strrchr(app->folder, '/') = '\0';
                scan(app);
            } else {
                clear_entries(app);
                app->view = HOME;
            }
        }
    } else if (gesture.y >= 9 * unit) {
        if (column == 0 && app->first >= app->rows) app->first -= app->rows;
        if (column == 2 && app->first + app->rows < app->count) app->first += app->rows;
    } else if (gesture.y >= 2 * unit) {
        int entry = app->first + gesture.y / unit - 2;
        if (entry >= app->count)
            return;
        char path[PATH_MAX];
        if (app->view == SERIES) {
            Entry selected = app->entries[entry];
            char source[PATH_MAX];
            if (!join(source, sizeof(source), app->downloads, selected.detail) ||
                !join(app->folder, sizeof(app->folder), source, selected.name)) return;
            app->series_first = app->first;
            snprintf(app->series_title, sizeof(app->series_title), "%s", selected.name);
            app->view = CHAPTERS;
            scan(app);
            return;
        }
        if (!join(path, sizeof(path), app->folder, app->entries[entry].name))
            return;
        if (app->entries[entry].directory) {
            strcpy(app->folder, path);
            scan(app);
        } else open_book(app, path);
    }
}

static void turn(App *app, bool forward)
{
    int visible = app->height - (reader_footer(app) ? band(app) : 0);
    if (forward && app->offset < app->max_offset) {
        app->offset = viewport_step(app->offset, app->max_offset, visible, true);
    } else if (!forward && app->offset > 0) {
        app->offset = viewport_step(app->offset, app->max_offset, visible, false);
    } else if (forward && app->page + 1 < app->pages) {
        app->page++;
        app->offset = 0;
    } else if (!forward && app->page > 0) {
        app->page--;
        app->offset = app->fit == FIT_WIDTH ? INT_MAX : 0;
    }
}

static void set_reader_mode(App *app, Fit mode)
{
    if (mode == app->fit) return;
    app->fit = mode;
    app->offset = 0;
    if (!reading_mode_save(app->state, app->mode_key, mode))
        app->status = "Lesemodus nicht gespeichert.";
}

static void reader_tap(App *app, Gesture gesture)
{
    int column = 3 * gesture.x / app->width, unit = band(app);
    bool tap = reader_tap_only(gesture, app->width);
    if (app->zoom.mode == ZOOM_ACTIVE) {
        if (tap && gesture.y < unit && column == 2) app->zoom.mode = ZOOM_OFF;
        else if (!tap && gesture.y - gesture.dy >= unit && app->frame.scale > 0)
            app->zoom_region = zoom_pan(&app->zoom, app->frame, gesture,
                                        app->width, app->height - unit);
        return;
    }
    if (app->zoom.mode == ZOOM_PICK) {
        if (tap && gesture.y >= app->height - unit && column == 2) app->zoom.mode = ZOOM_OFF;
        else if (tap && gesture.y < app->height - unit && app->frame.scale > 0)
            zoom_select(&app->zoom, app->frame, gesture, 0);
        return;
    }
    if (app->controls) {
        if (!tap || gesture.held) return;
        int button = 4 * gesture.x / app->width;
        int row = gesture.y / unit;
        if (row == 0) {
            if (button == 0) close_book(app);
            else if (button == 1) app->rtl = !app->rtl;
            else if (button == 2) set_reader_mode(app, (app->fit + 1) % FIT_COUNT);
        } else if (row == 3 && app->frame.scale > 0) {
            app->controls = false;
            app->zoom.mode = ZOOM_PICK;
        } else if (row >= 4 && row < 4 + FIT_COUNT) {
            set_reader_mode(app, (Fit)(row - 4));
            app->controls = false;
        } else if (row == 4 + FIT_COUNT) {
            app->refresh_ink = true;
            app->controls = false;
        } else app->controls = false;
        return;
    }
    if (gesture.held && tap) {
        if (app->frame.scale > 0 && (!reader_footer(app) || gesture.y < app->height - unit))
            zoom_select(&app->zoom, app->frame, gesture, 0);
        return;
    }
    if (*app->next_book && at_end(app) && gesture.y >= app->height - band(app) &&
        abs(gesture.dx) < app->width / 8 && abs(gesture.dy) < band(app) / 2) {
        open_book(app, app->next_book);
        if (app->status) app->controls = true;
        return;
    }
    if (abs(gesture.dx) > app->width / 8 && abs(gesture.dx) > abs(gesture.dy))
        turn(app, (gesture.dx > 0) == app->rtl);
    else if (app->fit == FIT_WIDTH && abs(gesture.dy) > app->height / 10)
        turn(app, gesture.dy < 0);
    else if (column == 1 || gesture.y < band(app))
        app->controls = true;
    else
        turn(app, (column == 0) == app->rtl);
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--check") == 0) {
        fprintf(stderr, "PDFium initialisieren ...\n");
        FPDF_InitLibrary();
        FPDF_DestroyLibrary();
        fprintf(stderr, "PDFium bereit.\n");
        return EXIT_SUCCESS;
    }
    App app = { .fb = -1, .rtl = true, .rows = 7 };
    Touch touch = { .fd = -1, .power_fd = -1 };
    int result = EXIT_FAILURE;
    if ((argc != 3 && (argc != 4 || strcmp(argv[3], "--search-failed"))) ||
        !realpath(argv[1], app.root)) {
        fprintf(stderr, "Aufruf: %s MANGA-ORDNER STATUS-ORDNER\n", argv[0]);
        return result;
    }
    if (!join(app.downloads, sizeof(app.downloads), app.root, "documents/Manga/HakuNeko"))
        app.downloads[0] = '\0';
    app.state = argv[2];
    app.can_resume = reading_position_recent(app.state, app.root, &app.recent);
    if (argc == 4)
        app.status = "Suche konnte nicht gestartet werden.";
    preferences(&app, false);
    app.default_fit = (Fit)reading_mode_load(app.state, "/default-mode", app.fit);
    app.fit = app.default_fit;
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGHUP, &action, NULL);

    app.drawing = (FBInkConfig){ .is_quiet = true, .no_refresh = true,
                                .ignore_alpha = true, .no_viewport = true };
    app.fb = fbink_open();
    if (app.fb < 0 || fbink_init(app.fb, &app.drawing) < 0) {
        fprintf(stderr, "Framebuffer nicht verfuegbar.\n");
        goto cleanup;
    }
    fbink_get_state(&app.drawing, &app.display);
    app.width = (int)app.display.view_width;
    app.height = (int)app.display.view_height;
    if (app.width < 400 || app.width > 2048 || app.height <= app.width ||
        app.height > 3000 || !app.display.font_w) {
        fprintf(stderr, "Hochformat-Display nicht erkannt.\n");
        goto cleanup;
    }
    if (touch_open(&touch) < 0) {
        fprintf(stderr, "Touchscreen konnte nicht geoeffnet werden.\n");
        goto cleanup;
    }
    app.pixels = malloc((size_t)((app.width + 3) & ~3) * app.height);
    if (!app.pixels)
        goto cleanup;

    FPDF_InitLibrary();
    draw(&app);
    Gesture gesture;
    while (running && touch_read(&touch, &gesture, app.width, app.height, &running)) {
        if (exit_button(&app, gesture)) {
            fprintf(stderr, "Beenden ueber die Bildschirmtaste.\n");
            break;
        }
        Fit old_fit = app.fit;
        bool was_zoom = app.document && app.zoom.mode == ZOOM_ACTIVE;
        bool old_rtl = app.rtl;
        if (app.document) reader_tap(&app, gesture);
        else if (abs(gesture.dx) < app.width / 8 && abs(gesture.dy) < band(&app) / 2) {
            if (app.view == HOME) home_tap(&app, gesture);
            else if (app.view == DOWNLOADS || app.view == DOWNLOAD_CHAPTERS)
                downloads_tap(&app, gesture);
            else library_tap(&app, gesture);
        }
        if (app.next) break;
        if (app.fit != old_fit && !app.document && app.fit != app.default_fit) {
            app.default_fit = app.fit;
            reading_mode_save(app.state, "/default-mode", app.fit);
        }
        if (app.rtl != old_rtl)
            preferences(&app, true);
        if (running && (!was_zoom || app.zoom.mode != ZOOM_ACTIVE || app.zoom_region)) draw(&app);
    }
    fprintf(stderr, "Reader gibt Touchscreen und Display frei.\n");
    close(touch.fd);
    touch.fd = -1;
    close_book(&app);
    FPDF_DestroyLibrary();
    result = app.next ? app.next : EXIT_SUCCESS;
cleanup:
    clear_entries(&app);
    free(app.pixels);
    if (touch.fd >= 0) close(touch.fd);
    if (touch.power_fd >= 0) close(touch.power_fd);
    if (app.fb >= 0) fbink_close(app.fb);
    return result;
}
