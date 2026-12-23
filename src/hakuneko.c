#define _GNU_SOURCE
#include "fbink.h"
#include "touch.h"
#include "navigation.h"
#include "viewport.h"
#include "reading-state.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

enum { PAGE_ROWS = 8, LABEL_LEN = 192, COVER_WIDTH = 480, COVER_HEIGHT = 720,
       ONLINE_WIDTH = 1600, ONLINE_HEIGHT = 4320, BATCH_LIMIT = 20, CHAPTER_TOKEN = 20, REQUEST_ID = 399 };
typedef enum { SOURCES, TITLES, CHAPTERS, FAVORITE_MANGA, GLOBAL_MANGA } View;
typedef enum { FILTER_CLOSED, FILTER_MENU, FILTER_LANGUAGE, FILTER_MEDIA } FilterView;
typedef struct { char language[32], media[32]; } SourceFilters;
typedef struct {
    unsigned char *pixels;
    int width, height, index, total;
} OnlinePage;
typedef enum { HEALTH_UNKNOWN, HEALTH_CATALOG, HEALTH_REACHABLE, HEALTH_TEMPORARY, HEALTH_UNAVAILABLE } SourceHealth;
typedef struct { char id[192], name[LABEL_LEN], source[LABEL_LEN]; bool starred; SourceHealth health; } Row;
typedef struct {
    View view;
    int offset, count, total;
    char source[192], source_label[LABEL_LEN], title_query[101], message[300];
    Row rows[PAGE_ROWS];
} TitleReturn;
typedef struct {
    int fb, width, height, count, total, offset;
    View view;
    FilterView filter_view;
    SourceFilters filters;
    char language_label[LABEL_LEN], media_label[LABEL_LEN];
    bool typing, checked_only, checking, favorite_sources, starring, jumping, jump_replace;
    bool title_wait, refresh_ink, zoom_region;
    TitleReturn title_return;
    char committed_title_query[101];
    int source_offset;
    char jump_input[12];
    View chapters_from;
    int previous_offset, star_row;
    char favorite_query[101], global_query[101], global_term[101];
    bool global_started, global_running, global_cancelled, global_truncated;
    int global_searched, global_failed, global_skipped, global_total;
    char global_error[192];
    char scan_summary[128];
    bool selecting, batch_running, batch_summary;
    struct { char state, title[121], reason[161]; } batch_rows[BATCH_LIMIT];
    int batch_count, batch_page;
    int marked;
    char marked_ids[BATCH_LIMIT][CHAPTER_TOKEN];
    char source[192], series[192], source_label[LABEL_LEN], series_label[LABEL_LEN];
    char source_query[101], title_query[101], job[64], message[300];
    const char *notice;
    bool chapter_menu, online, online_from_end, online_menu;
    int online_fit;
    Zoom online_zoom;
    PageFrame online_frame;
    char online_mode_key[450], chapter_reading_key[65];
    const char *reader_state;
    unsigned char *view_pixels;
    int online_width, online_height, online_index, online_total, online_slice, online_target;
    char online_token[64];
    Row chapter;
    unsigned char *online_pixels;
    OnlinePage adjacent[2];
    int ahead_index, ahead_attempt;
    char ahead_job[64];
    unsigned forward_hits, forward_turns, backward_hits, backward_turns;
    long long wait_started_ms, total_wait_ms;
    int progress_done, progress_total;
    bool first_poll, preview;
    int selected, cover_width, cover_height;
    unsigned char *cover_pixels;
    time_t started;
    int elapsed;
    Row rows[PAGE_ROWS];
    FBInkConfig drawing;
    FBInkState state;
} App;

static volatile sig_atomic_t running = 1;
static int next_screen;
static const char *const keys[] = { "1234567890", "QWERTZUIOP", "ASDFGHJKL", "YXCVBNM" };

static void stop(int signum)
{
    (void)signum;
    running = 0;
}

static void escape(char *out, const char *input)
{
    const char hex[] = "0123456789ABCDEF";
    while (*input) {
        unsigned char c = (unsigned char)*input++;
        if (isalnum(c) || c == '-' || c == '.' || c == '_') {
            *out++ = (char)c;
        } else {
            *out++ = '%';
            *out++ = hex[c >> 4];
            *out++ = hex[c & 15];
        }
    }
    *out = '\0';
}

static bool request_with_timeout(const char *action, const char *id, const char *query, int offset,
                                 char *response, size_t capacity, size_t *received,
                                 const SourceFilters *filters, int wait_ms)
{
    char quoted_id[REQUEST_ID * 3 + 1], quoted_query[303], request_text[1800];
    if (strlen(id) > REQUEST_ID || strlen(query) > 100) {
        errno = EINVAL;
        return false;
    }
    escape(quoted_id, id);
    escape(quoted_query, query);
    char language[96], media[96];
    escape(language, filters ? filters->language : "");
    escape(media, filters ? filters->media : "");
    int length = snprintf(request_text, sizeof(request_text),
                          "%s /%s?id=%s&q=%s&offset=%d&language=%s&media=%s HTTP/1.0\r\n"
                          "Host: 127.0.0.1:8765\r\nX-Kindle-Client: hakuneko\r\n"
                          "Content-Length: 0\r\nConnection: close\r\n\r\n",
                          (strcmp(action, "download") == 0 || strcmp(action, "batch-download") == 0 ||
                           (strcmp(action, "global-start") == 0 || strcmp(action, "global-stop") == 0 ||
                            strncmp(action, "scan-", 5) == 0 || strncmp(action, "star-", 5) == 0 ||
                            (strcmp(action, "cancel-titles") == 0 ||
                             (strncmp(action, "read-", 5) == 0 && strcmp(action, "read-image") != 0)))) ? "POST" : "GET",
                          action, quoted_id, quoted_query, offset, language, media);
    if (length < 0 || (size_t)length >= sizeof(request_text))
        return false;
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return false;
    struct timeval limit = { .tv_sec = wait_ms / 1000, .tv_usec = (wait_ms % 1000) * 1000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
    struct sockaddr_in host = { .sin_family = AF_INET, .sin_port = htons(8765) };
    inet_pton(AF_INET, "127.0.0.1", &host.sin_addr);
    bool ok = false;
    const char *phase = "connect";
    if (connect(fd, (struct sockaddr *)&host, sizeof(host)) != 0)
        goto done;
    phase = "send";
    for (size_t sent = 0; sent < (size_t)length;) {
        ssize_t bytes = send(fd, request_text + sent, (size_t)length - sent, MSG_NOSIGNAL);
        if (bytes <= 0)
            goto done;
        sent += (size_t)bytes;
    }

    size_t read = 0, body_start = 0, body_length = 0;
    phase = "receive";
    while (read + 1 < capacity) {
        ssize_t bytes = recv(fd, response + read, capacity - read - 1, 0);
        if (bytes <= 0) {
            if (!bytes) errno = EPROTO;
            goto done;
        }
        read += (size_t)bytes;
        response[read] = '\0';
        if (!body_start) {
            char *end = strstr(response, "\r\n\r\n");
            if (!end)
                continue;
            *end = '\0';
            char *header = strcasestr(response, "\r\nContent-Length:");
            if (!header) {
                errno = EPROTO;
                goto done;
            }
            size_t size = strtoul(header + strlen("\r\nContent-Length:"), NULL, 10);
            body_start = (size_t)(end + 4 - response);
            if (size >= capacity - body_start) {
                errno = EMSGSIZE;
                goto done;
            }
            body_length = size;
        }
        if (read - body_start >= body_length) {
            memmove(response, response + body_start, body_length);
            response[body_length] = '\0';
            if (received) *received = body_length;
            ok = true;
            break;
        }
    }
done:
    if (!ok) {
        int failure = errno;
        fprintf(stderr, "HakuNeko lokal /%s %s: %s (%d)\n",
                action, phase, strerror(failure), failure);
        close(fd);
        errno = failure;
    } else {
        close(fd);
    }
    return ok;
}

static time_t clock_seconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

static bool request(const char *action, const char *id, const char *query, int offset,
                    char *response, size_t capacity, size_t *received, const SourceFilters *filters)
{
    return request_with_timeout(action, id, query, offset, response, capacity, received, filters, 4000);
}

static long long clock_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void load(App *app);
static void clear_preview(App *app);

static void clear_online_pages(App *app)
{
    free(app->online_pixels);
    app->online_pixels = NULL;
    for (size_t i = 0; i < 2; i++) {
        free(app->adjacent[i].pixels);
        app->adjacent[i] = (OnlinePage){0};
    }
    app->ahead_job[0] = '\0';
    app->ahead_attempt = -1;
    if (app->forward_turns || app->backward_turns)
        fprintf(stderr, "Online-Puffer: vor %u/%u aus RAM, zurueck %u/%u aus RAM, Wartezeit %lld ms\n",
                app->forward_hits, app->forward_turns, app->backward_hits, app->backward_turns, app->total_wait_ms);
    app->forward_hits = app->forward_turns = app->backward_hits = app->backward_turns = 0;
    app->wait_started_ms = app->total_wait_ms = 0;
}

static OnlinePage *cached_page(App *app, int index)
{
    for (size_t i = 0; i < 2; i++)
        if (app->adjacent[i].pixels && app->adjacent[i].index == index) return &app->adjacent[i];
    return NULL;
}

static void prune_adjacent(App *app, int index)
{
    for (size_t i = 0; i < 2; i++) {
        OnlinePage *slot = &app->adjacent[i];
        if (slot->pixels && abs(slot->index - index) != 1) {
            free(slot->pixels);
            *slot = (OnlinePage){0};
        }
    }
}

static void store_adjacent(App *app, OnlinePage page)
{
    for (size_t i = 0; i < 2; i++) {
        if (!app->adjacent[i].pixels) {
            app->adjacent[i] = page;
            return;
        }
    }
    free(page.pixels);
}

static void show_page(App *app, OnlinePage page)
{
    prune_adjacent(app, page.index);
    if (app->online_pixels && abs(app->online_index - page.index) == 1) {
        store_adjacent(app, (OnlinePage){ app->online_pixels, app->online_width,
                        app->online_height, app->online_index, app->online_total });
    } else free(app->online_pixels);
    app->ahead_attempt = -1;
    if (app->wait_started_ms) {
        app->total_wait_ms += clock_ms() - app->wait_started_ms;
        app->wait_started_ms = 0;
    }
    app->online_pixels = page.pixels;
    app->online_width = page.width;
    app->online_height = page.height;
    app->online_index = page.index;
    app->online_total = page.total;
    app->online_slice = app->online_from_end ? -1 : 0;
}

// A frame is accepted only for the expected page and chapter. At most three
// pixel buffers (current and its two neighbors) belong to the native reader.
static OnlinePage fetch_frame(App *app, char *value, int expected, bool background)
{
    char *fields;
    char *job = strtok_r(value, "\t", &fields);
    char *token = strtok_r(NULL, "\t", &fields);
    char *width = strtok_r(NULL, "\t", &fields);
    char *height = strtok_r(NULL, "\t", &fields);
    char *index = strtok_r(NULL, "\t", &fields);
    char *total = strtok_r(NULL, "\t", &fields);
    int w = width ? atoi(width) : 0, h = height ? atoi(height) : 0;
    int n = total ? atoi(total) : 0, page = index ? atoi(index) : -1;
    if (!app->online || !job || !token || strlen(token) >= sizeof(app->online_token) ||
        w < 1 || w > ONLINE_WIDTH || h < 1 || h > ONLINE_HEIGHT ||
        n < 1 || n > 300 || page != expected || page < 0 || page >= n ||
        (app->online_token[0] && (strcmp(token, app->online_token) || n != app->online_total)))
        return (OnlinePage){0};
    if (!background) prune_adjacent(app, page);
    size_t wanted = (size_t)w * h;
    size_t received = 0;
    unsigned char *pixels = malloc(wanted + 512);
    if (!pixels) return (OnlinePage){0};
    if (!request_with_timeout("read-image", job, "", 0, (char *)pixels, wanted + 512,
                              &received, NULL, background ? 500 : 4000) ||
        received != wanted) {
        free(pixels);
        return (OnlinePage){0};
    }
    snprintf(app->online_token, sizeof(app->online_token), "%s", token);
    return (OnlinePage){ pixels, w, h, page, n };
}

static void query(App *app, const char *action, const char *id, const char *search)
{
    char buffer[8192];
    app->message[0] = '\0';
    app->notice = NULL;
    const bool starting_scan = strcmp(action, "scan-start") == 0;
    const SourceFilters *filters = strcmp(action, "sources") == 0 || starting_scan ? &app->filters : NULL;
    if (!request(action, id, search, app->offset, buffer, sizeof(buffer), NULL, filters)) {
        snprintf(app->message, sizeof(app->message), "%s",
                 errno == EAGAIN || errno == ETIMEDOUT ?
                 (app->job[0] ? "Warte auf den Dienst. Erneuter Versuch laeuft." :
                  "HakuNeko antwortet zu langsam.") :
                 (app->job[0] ? "Dienst kurz unterbrochen. Erneuter Versuch laeuft." :
                  "Lokaler HakuNeko-Dienst unterbrochen. App neu starten."));
        return;
    }
    char *next;
    char *line = strtok_r(buffer, "\n", &next);
    char *value = line ? strchr(line, '\t') : NULL;
    if (!value) {
        snprintf(app->message, sizeof(app->message), "Ungueltige Antwort vom HakuNeko-Dienst.");
        return;
    }
    *value++ = '\0';
    if (strcmp(line, "WAIT") == 0) {
        if (starting_scan) app->checking = true;
        if (!strcmp(action, "titles")) app->title_wait = true;
        if (strcmp(action, "batch-download") == 0) {
            app->selecting = false;
            app->marked = 0;
            app->batch_running = true;
        }
        char *fields;
        char *job = strtok_r(value, "\t", &fields);
        char *completed = strtok_r(NULL, "\t", &fields);
        char *total = strtok_r(NULL, "\t", &fields);
        char *label = strtok_r(NULL, "\t", &fields);
        if (!job) return;
        if (strcmp(app->job, job) != 0) {
            app->started = clock_seconds();
            app->elapsed = 0;
            app->first_poll = true;
        }
        snprintf(app->job, sizeof(app->job), "%s", job);
        app->progress_done = completed ? atoi(completed) : 0;
        app->progress_total = total ? atoi(total) : 0;
        snprintf(app->message, sizeof(app->message), "%s", label ? label : "Vorgang laeuft");
        return;
    }
    app->job[0] = '\0';
    app->title_wait = false;
    app->progress_done = app->progress_total = 0;
    if (app->checking) {
        app->checking = false;
        if (strcmp(line, "CHECKED") == 0 || strcmp(line, "CANCELLED") == 0) {
            if (strcmp(line, "CHECKED") == 0) app->checked_only = true;
            app->offset = 0;
            load(app);
            snprintf(app->scan_summary, sizeof(app->scan_summary), "%s", value);
            app->notice = app->scan_summary;
            return;
        }
    }
    bool was_batch = app->batch_running;
    app->batch_running = false;
    if (strcmp(line, "BATCH") == 0 || (was_batch && strcmp(line, "ERR") == 0)) {
        app->selecting = false;
        app->marked = 0;
        app->batch_summary = true;
        snprintf(app->message, sizeof(app->message), "%s", value);
        app->batch_count = app->batch_page = 0;
        while (app->batch_count < BATCH_LIMIT && (line = strtok_r(NULL, "\n", &next))) {
            char *fields;
            char *state = strtok_r(line, "\t", &fields);
            char *title = strtok_r(NULL, "\t", &fields);
            char *reason = strtok_r(NULL, "\t", &fields);
            if (!state || !title) continue;
            char code = !strcmp(state, "SAVED") ? '1' : !strcmp(state, "EXISTING") ? '2' :
                        !strcmp(state, "FAILED") ? '3' : 0;
            if (!code) continue;
            int slot = app->batch_count++;
            app->batch_rows[slot].state = code;
            snprintf(app->batch_rows[slot].title, sizeof(app->batch_rows[slot].title), "%s", title);
            snprintf(app->batch_rows[slot].reason, sizeof(app->batch_rows[slot].reason), "%s", reason ? reason : "");
        }
        // Group by outcome; retain chapter order within each group.
        for (int i = 1; i < app->batch_count; i++)
            for (int j = i; j > 0 && app->batch_rows[j-1].state > app->batch_rows[j].state; j--) {
                __typeof__(*app->batch_rows) hold = app->batch_rows[j];
                app->batch_rows[j] = app->batch_rows[j-1];
                app->batch_rows[j-1] = hold;
            }
        return;
    }
    if (app->starring) {
        app->starring = false;
        if (strcmp(line, "STAR") != 0) {
            app->notice = "Nicht gespeichert";
            return;
        }
        bool saved = strcmp(value, "1") == 0;
        app->rows[app->star_row].starred = saved;
        if (!saved && (app->view == FAVORITE_MANGA || (app->view == SOURCES && app->favorite_sources))) {
            if (app->preview) clear_preview(app);
            app->preview = false;
            if (app->count == 1 && app->offset >= PAGE_ROWS) app->offset -= PAGE_ROWS;
            app->count = app->total = 0;
            load(app);
        }
        app->notice = saved ? "Gemerkt" : "Entfernt";
        return;
    }
    if (strcmp(line, "FRAME") == 0) {
        OnlinePage page = fetch_frame(app, value, app->online_target, false);
        if (page.pixels) {
            show_page(app, page);
            return;
        }
        snprintf(app->message, sizeof(app->message), "Seite konnte nicht angezeigt werden.");
        return;
    }
    if (strcmp(line, "COVER") == 0) {
        char *fields;
        char *job = strtok_r(value, "\t", &fields);
        char *width = strtok_r(NULL, "\t", &fields);
        char *height = strtok_r(NULL, "\t", &fields);
        int w = width ? atoi(width) : 0;
        int h = height ? atoi(height) : 0;
        if (app->preview && job && w > 0 && w <= COVER_WIDTH && h > 0 && h <= COVER_HEIGHT) {
            size_t wanted = (size_t)w * h;
            size_t received = 0;
            unsigned char *pixels = malloc(wanted + 512);
            if (pixels && request("cover-image", job, "", 0, (char *)pixels, wanted + 512, &received, NULL)
                && received == wanted) {
                app->cover_pixels = pixels;
                app->cover_width = w;
                app->cover_height = h;
                return;
            }
            free(pixels);
        }
        snprintf(app->message, sizeof(app->message), "Titelbild konnte nicht angezeigt werden.");
        return;
    }
    if (strcmp(line, "EMPTY") == 0) {
        snprintf(app->message, sizeof(app->message), "%s", value);
        return;
    }
    if (strcmp(line, "ERR") == 0) {
        if (strcmp(action, "batch-download") == 0) {
            app->selecting = false;
            app->marked = 0;
            app->batch_summary = true;
        }
        snprintf(app->message, sizeof(app->message), "%s", value);
        return;
    }
    if (strcmp(line, "DONE") == 0) {
        app->notice = strncmp(value, "PDF bereits gespeichert:", strlen("PDF bereits gespeichert:")) == 0 ?
                      "PDF da" : "PDF fertig";
        return;
    }
    if (strcmp(line, "OK") != 0)
        return;
    app->total = atoi(value);
    if (app->view == CHAPTERS) {
        const char *key = strchr(value, '\t');
        app->chapter_reading_key[0] = '\0';
        if (key && strlen(++key) == 64 && strspn(key, "0123456789abcdef") == 64)
            snprintf(app->chapter_reading_key, sizeof(app->chapter_reading_key), "%s", key);
    }
    if (app->view == TITLES)
        snprintf(app->committed_title_query, sizeof(app->committed_title_query), "%s", app->title_query);
    app->count = 0;
    while (app->count < PAGE_ROWS && (line = strtok_r(NULL, "\n", &next)) != NULL) {
        value = strchr(line, '\t');
        if (!value) continue;
        *value++ = '\0';
        Row *row = &app->rows[app->count++];
        char *star = strchr(value, '\t');
        row->health = HEALTH_UNKNOWN;
        if (star) {
            *star++ = '\0';
            char *health = strchr(star, '\t');
            if (health) {
                *health++ = '\0';
                row->health = !strcmp(health, "catalog") ? HEALTH_CATALOG :
                              !strcmp(health, "reachable") ? HEALTH_REACHABLE :
                              !strcmp(health, "temporary") ? HEALTH_TEMPORARY :
                              !strcmp(health, "unavailable") ? HEALTH_UNAVAILABLE : HEALTH_UNKNOWN;
            }
        }
        row->starred = star && !strcmp(star, "1");
        snprintf(row->id, sizeof(row->id), "%s", line);
        snprintf(row->name, sizeof(row->name), "%s", value);
    }
    if (!app->count) snprintf(app->message, sizeof(app->message), "%s",
        app->view == FAVORITE_MANGA || (app->view == SOURCES && app->favorite_sources) ?
            "Keine Favoriten gefunden." :
        app->view == SOURCES && app->checked_only ? "Keine bestaetigten Titellisten. Pruefen oder Alle zeigen." :
        app->view == SOURCES && (app->filters.language[0] || app->filters.media[0]) ?
            "Keine Quellen mit diesen Filtern. Oben links Filter aendern." : "Keine Treffer.");
}

static bool global_reply(App *app, const char *action, const char *input)
{
    char buffer[8192];
    bool was_running = app->global_running;
    char previous[sizeof(app->global_error)];
    snprintf(previous, sizeof(previous), "%s", app->global_error);
    if (!request(action, "", input, app->offset, buffer, sizeof(buffer), NULL, NULL)) {
        snprintf(app->global_error, sizeof(app->global_error), "Suchdienst nicht erreichbar.");
        app->global_running = false;
        return was_running || strcmp(previous, app->global_error);
    }
    char *next;
    char *line = strtok_r(buffer, "\n", &next);
    int total, done, checked, failed, skipped, sources, capped, interrupted;
    if (!line || sscanf(line, "GLOBAL\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d",
                        &total, &done, &checked, &failed, &skipped, &sources, &capped,
                        &interrupted) != 8 || total < 0 || total > 384 || checked < 0 ||
        failed < 0 || skipped < 0 || sources < 0 || sources > 10000 ||
        checked > sources || failed > sources || skipped > sources || checked + failed + skipped > sources) {
        snprintf(app->global_error, sizeof(app->global_error), "%s",
                 line && !strncmp(line, "ERR\t", 4) ? line + 4 : "Ungueltige Suchantwort.");
        app->global_running = false;
        return was_running || strcmp(previous, app->global_error);
    }
    app->global_error[0] = '\0';
    if (!strcmp(action, "global-start")) {
        app->global_started = true;
        snprintf(app->global_term, sizeof(app->global_term), "%s", input);
    }
    bool changed = previous[0] || was_running != !done || app->total != total ||
        app->global_searched != checked || app->global_failed != failed || app->global_skipped != skipped ||
        app->global_total != sources || app->global_truncated != !!capped || app->global_cancelled != !!interrupted;
    app->global_running = !done;
    app->global_cancelled = interrupted != 0;
    app->global_truncated = capped != 0;
    app->global_searched = checked;
    app->global_failed = failed;
    app->global_skipped = skipped;
    app->global_total = sources;
    app->total = total;
    // Search results are append-only for the duration of a query.
    app->count = 0;
    while (app->count < PAGE_ROWS && (line = strtok_r(NULL, "\n", &next)) != NULL) {
        char *fields;
        char *id = strtok_r(line, "\t", &fields);
        char *title = strtok_r(NULL, "\t", &fields);
        char *source = strtok_r(NULL, "\t", &fields);
        if (!id || !title || !source) continue;
        Row *row = &app->rows[app->count++];
        snprintf(row->id, sizeof(row->id), "%s", id);
        snprintf(row->name, sizeof(row->name), "%s", title);
        snprintf(row->source, sizeof(row->source), "%s", source);
        row->starred = false;
    }
    return changed;
}

static void load(App *app)
{
    switch (app->view) {
    case SOURCES: query(app, "sources", app->favorite_sources ? "favorites" : app->checked_only ? "checked" : "",
                        app->source_query); break;
    case GLOBAL_MANGA: if (app->global_started) global_reply(app, "global-page", ""); break;
    case FAVORITE_MANGA: query(app, "favorite-manga", "", app->favorite_query); break;
    case TITLES: query(app, "titles", app->source, app->title_query); break;
    case CHAPTERS: query(app, "chapters", app->series, ""); break;
    }
}

static void label(App *app, const char *text, int x, int center, int width)
{
    if (!text[0])
        return;
    FBInkConfig cfg = app->drawing;
    char line[256];
    int chars = width / app->state.font_w;
    size_t out = 0;
    for (size_t index = 0; text[index] && chars > 0 && out < sizeof(line) - 5; chars--) {
        line[out++] = text[index++];
        while (((unsigned char)text[index] & 0xC0) == 0x80 && out < sizeof(line) - 4)
            line[out++] = text[index++];
    }
    line[out] = '\0';
    cfg.hoffset = (short)x;
    cfg.voffset = (short)(center - app->state.font_h / 2);
    fbink_print(app->fb, line, &cfg);
}

static void message_lines(App *app, int unit_height)
{
    const char *cursor = app->message;
    int columns = (app->width - 48) / app->state.font_w;
    if (columns > 250) columns = 250;
    if (columns < 1) return;
    for (int row = 0; row < 5 && *cursor; row++) {
        char line[256];
        size_t length = strlen(cursor);
        if (length > (size_t)columns) {
            length = (size_t)columns;
            size_t split = length;
            while (split > 0 && cursor[split] != ' ') split--;
            if (split) length = split;
        }
        memcpy(line, cursor, length);
        line[length] = '\0';
        label(app, line, 24, (5 + 2 * row) * unit_height / 2, app->width - 48);
        cursor += length;
        while (*cursor == ' ') cursor++;
    }
}

static void separator(App *app, int y)
{
    uint8_t line[2048];
    memset(line, 170, (size_t)app->width);
    fbink_print_raw_data(app->fb, line, app->width, 1, (size_t)app->width, 0,
                        (short)y, &app->drawing);
}

static int marked_index(const App *app, const char *id)
{
    for (int i = 0; i < app->marked; i++)
        if (strcmp(app->marked_ids[i], id) == 0) return i;
    return -1;
}

static void mark_chapter(App *app, const char *id)
{
    app->notice = NULL;
    int index = marked_index(app, id);
    if (index >= 0) {
        for (int i = index; i + 1 < app->marked; i++)
            memcpy(app->marked_ids[i], app->marked_ids[i + 1], CHAPTER_TOKEN);
        app->marked--;
    } else if (app->marked >= BATCH_LIMIT) {
        app->notice = "Max. 20";
    } else if (strlen(id) < CHAPTER_TOKEN) {
        memcpy(app->marked_ids[app->marked++], id, strlen(id) + 1);
    }
}

static void start_batch(App *app)
{
    if (!app->marked) return;
    app->batch_count = app->batch_page = 0;
    char ids[REQUEST_ID + 1];
    size_t written = 0;
    for (int i = 0; i < app->marked; i++) {
        const char *id = app->marked_ids[i];
        if (i) ids[written++] = ',';
        memcpy(ids + written, id, strlen(id) + 1);
        written += strlen(id);
    }
    query(app, "batch-download", ids, "");
}

static int unit(const App *app) { return app->height / 12; }
static char *search(App *app)
{
    return app->view == GLOBAL_MANGA ? app->global_query :
           app->view == SOURCES ? app->source_query :
           app->view == FAVORITE_MANGA ? app->favorite_query : app->title_query;
}

static void star_row(App *app, int index)
{
    app->star_row = index;
    app->starring = true;
    query(app, app->view == SOURCES ? "star-source" : "star-manga", app->rows[index].id, "");
    if (app->starring && !app->job[0]) {
        app->starring = false;
        app->notice = "Nicht gespeichert";
    }
    if (app->notice) app->message[0] = '\0';
}

static void draw_progress(App *app)
{
    int h = unit(app);
    int w = app->width - 48;
    message_lines(app, h);

    char status[96];
    if (app->progress_total > 0) {
        snprintf(status, sizeof(status), "%s %d von %d", app->checking ? "Geprueft:" : app->batch_running ? "Kapitel:" : "Seite", app->progress_done, app->progress_total);
        int done = app->progress_done;
        if (done < 0) done = 0;
        if (done > app->progress_total) done = app->progress_total;
        int filled = (int)((long long)w * done / app->progress_total);
        uint8_t bar[2048 * 12];
        for (int row = 0; row < 12; row++) {
            memset(bar + row * w, 24, (size_t)filled);
            memset(bar + row * w + filled, 216, (size_t)(w - filled));
        }
        fbink_print_raw_data(app->fb, bar, w, 12, (size_t)w * 12, 24, (short)(5 * h), &app->drawing);
    } else {
        snprintf(status, sizeof(status), "Seit %d Sek.", app->elapsed);
    }
    label(app, status, 24, 11 * h / 2 + 16, w);
}

static void loading_actions(App *app)
{
    int h = unit(app), w = app->width;
    // Leave the bottom controls outside the area repainted by progress polling.
    separator(app, app->height - h);
    label(app, "Abbrechen", 24, app->height - h / 2, w / 2 - 48);
    label(app, "Beenden", w / 2 + 24, app->height - h / 2, w / 2 - 48);
}

static void refresh_region(App *app, int top, int height)
{
    FBInkConfig refresh = {0};
    fbink_refresh(app->fb, top, 0, app->width, height, &refresh);
}

static void clear_region(App *app, int top, int height)
{
    FBInkRect region = { .top = top, .left = 0, .width = app->width, .height = height };
    fbink_cls(app->fb, &app->drawing, &region, false);
}

static void refresh_online_wait(App *app, bool controls)
{
    int h = unit(app);
    clear_region(app, 0, h);
    char status[96];
    snprintf(status, sizeof(status), "Seite %d wird geladen ...", app->online_target + 1);
    label(app, status, 24, h / 2, app->width - 48);
    refresh_region(app, 0, h);
    if (controls) {
        clear_region(app, app->height - h, h);
        loading_actions(app);
        refresh_region(app, app->height - h, h);
    }
}

static void refresh_progress(App *app)
{
    int h = unit(app);
    if (app->online && app->online_pixels) return; // Static header; no repeating panel refresh over the page.
    clear_region(app, 2 * h + 1, 5 * h);
    draw_progress(app);
    refresh_region(app, 2 * h + 1, 5 * h);
}

static void show_preview(App *app, int h, int w)
{
    label(app, app->rows[app->selected].name, 24, 3 * h / 2, w - 48);
    separator(app, 2 * h);
    if (app->job[0]) {
        draw_progress(app);
        return;
    }

    if (app->notice) label(app, app->notice, 24, 5 * h / 2, w - 48);
    if (app->cover_pixels) {
        int scaled_w = app->cover_width;
        int scaled_h = app->cover_height;
        if (scaled_w > w - 48) {
            scaled_h = scaled_h * (w - 48) / scaled_w;
            scaled_w = w - 48;
        }
        if (scaled_h > 9 * h - 24) {
            scaled_w = scaled_w * (9 * h - 24) / scaled_h;
            scaled_h = 9 * h - 24;
        }
        if (scaled_w > 0 && scaled_h > 0) {
            FBInkConfig drawing = app->drawing;
            drawing.scaled_width = scaled_w;
            drawing.scaled_height = scaled_h;
            fbink_print_raw_data(app->fb, app->cover_pixels, app->cover_width, app->cover_height,
                                (size_t)app->cover_width * app->cover_height, (short)((w - scaled_w) / 2),
                                (short)(2 * h + (9 * h - scaled_h) / 2), &drawing);
        }
    } else {
        message_lines(app, h);
    }
    separator(app, app->height - h);
    if (app->selected > 0)
        label(app, "< Titel", 24, app->height - h / 2, w / 3 - 25);
    label(app, "Kapitel", w / 3 + 24, app->height - h / 2, w / 3 - 25);
    if (app->selected + 1 < app->count)
        label(app, "Titel >", 2 * w / 3 + 24, app->height - h / 2, w / 3 - 25);
}

enum { ONLINE_PAGE = 0, ONLINE_AUTO = 1, ONLINE_WIDE = 2 };

static int online_visible(const App *app)
{
    return app->height - 2 * unit(app) - 8;
}

static double online_scale(const App *app)
{
    double scale = (double)(app->width - 16) / app->online_width;
    bool wide = app->online_fit == ONLINE_WIDE ||
                (app->online_fit == ONLINE_AUTO && app->online_height > 2 * app->online_width);
    return wide ? scale : fmin(scale, (double)online_visible(app) / app->online_height);
}

static int online_step(const App *app) { return online_visible(app) * 9 / 10; }

static int online_max_offset(const App *app)
{
    return (int)fmax(0, round(app->online_height * online_scale(app)) - online_visible(app));
}

static int slice_count(const App *app)
{
    return app->online_pixels ? 1 + (online_max_offset(app) + online_step(app) - 1) / online_step(app) : 1;
}

static void online_set_fit(App *app, int fit)
{
    if (app->online_fit == fit) return;
    app->online_fit = fit;
    app->online_slice = 0;
    if (app->reader_state && !reading_mode_save(app->reader_state, app->online_mode_key, fit))
        fprintf(stderr, "Online-Lesemodus konnte nicht gespeichert werden.\n");
}

static void online_draw_bitmap(App *app, int h, int w)
{
    int height = online_visible(app), top = h + 4;
    int offset = (int)fmin(app->online_slice * online_step(app), online_max_offset(app));
    double scale = online_scale(app);
    app->online_frame = (PageFrame){
        (w - app->online_width * scale) / 2,
        fmax(0, (height - app->online_height * scale) / 2) - offset,
        scale, app->online_width, app->online_height
    };
    PageFrame frame = app->online_frame;
    if (app->online_zoom.mode == ZOOM_ACTIVE) frame = zoom_frame(&app->online_zoom, frame, w, height);
    memset(app->view_pixels, 255, (size_t)w * height);
    // Sampling is from the received page bitmap, never from a screenshot.
    // Precalculate columns once; off-page areas remain white.
    int columns[2048];
    for (int x = 0; x < w; x++) columns[x] = (int)floor((x + 0.5 - frame.x) / frame.scale);
    for (int y = 0; y < height; y++) {
        int input_y = (int)floor((y + 0.5 - frame.y) / frame.scale);
        if (input_y < 0 || input_y >= app->online_height) continue;
        const unsigned char *src = app->online_pixels + (size_t)input_y * app->online_width;
        unsigned char *out = app->view_pixels + (size_t)y * w;
        for (int x = 0; x < w; x++)
            if (columns[x] >= 0 && columns[x] < app->online_width) out[x] = src[columns[x]];
    }
    fbink_print_raw_data(app->fb, app->view_pixels, w, height, (size_t)w * height, 0,
                        (short)top, &app->drawing);
}

static void draw_online(App *app, int h, int w)
{
    int slices = slice_count(app);
    if (app->online_slice < 0) app->online_slice = slices - 1;
    if (app->online_slice >= slices) app->online_slice = slices - 1;
    char status[48];
    if (app->online_total && slices > 1)
        snprintf(status, sizeof(status), "%d/%d (%d/%d)", app->online_index + 1, app->online_total,
                 app->online_slice + 1, slices);
    else if (app->online_total)
        snprintf(status, sizeof(status), "Seite %d/%d", app->online_index + 1, app->online_total);
    else snprintf(status, sizeof(status), "Online lesen");
    if (app->online_zoom.mode != ZOOM_OFF) {
        bool active = app->online_zoom.mode == ZOOM_ACTIVE;
        label(app, active ? "Lupe 2x | Ziehen" : "Stelle antippen", 20, h / 2, 2 * w / 3 - 25);
        label(app, active ? "Fertig" : "Abbruch", 2 * w / 3 + 12, h / 2, w / 3 - 20);
        separator(app, h);
        online_draw_bitmap(app, h, w);
        return;
    }
    label(app, app->job[0] ? "Bitte warten" : "< Kapitel", 24, h / 2, w / 3 - 25);
    label(app, status, w / 3 + 12, h / 2, w / 3 - 16);
    if (!app->job[0]) {
        if (app->message[0]) label(app, "Erneut", 2 * w / 3 + 12, h / 2, w / 3 - 20);
        else if (app->online_pixels) label(app, "Menue", 2 * w / 3 + 12, h / 2, w / 3 - 20);
    }
    separator(app, h);
    if (app->job[0]) {
        draw_progress(app);
    } else if (app->message[0]) {
        if (app->online_pixels) {
            online_draw_bitmap(app, h, w);
            separator(app, app->height - h);
            label(app, app->message, 24, app->height - h / 2, w - 48);
        } else message_lines(app, h);
    } else if (app->online_menu) {
        label(app, "Zurueck zur Seite", 24, 5 * h / 2, w - 48);
        separator(app, 3 * h);
        label(app, "Lupe (2x)", 24, 7 * h / 2, w - 48);
        separator(app, 4 * h);
        label(app, app->online_fit == ONLINE_PAGE ? "* Ganze Seite" : "Ganze Seite",
              24, 9 * h / 2, w - 48);
        separator(app, 5 * h);
        label(app, app->online_fit == ONLINE_WIDE ? "* Auf Breite" : "Auf Breite",
              24, 11 * h / 2, w - 48);
        separator(app, 6 * h);
        label(app, app->online_fit == ONLINE_AUTO ? "* Automatisch" : "Automatisch",
              24, 13 * h / 2, w - 48);
        separator(app, 7 * h);
        label(app, "Bildschirm auffrischen", 24, 15 * h / 2, w - 48);
        separator(app, 8 * h);
    } else if (app->online_pixels) {
        online_draw_bitmap(app, h, w);
        separator(app, app->height - h);
        if (app->online_slice + 1 < slices || app->online_index + 1 < app->online_total)
            label(app, "< Weiter", 24, app->height - h / 2, w / 3 - 25);
        else label(app, "Kapitelende", w / 3 + 24, app->height - h / 2, w / 3 - 25);
        if (app->online_slice > 0 || app->online_index > 0)
            label(app, "Zurueck >", 2 * w / 3 + 24, app->height - h / 2, w / 3 - 25);
    }
}

static void ahead_reply(App *app, char *reply, int target)
{
    reply[strcspn(reply, "\r\n")] = '\0';
    if (!strncmp(reply, "WAIT\t", 5)) {
        const size_t len = strcspn(reply + 5, "\t");
        if (len && len < sizeof(app->ahead_job)) {
            memcpy(app->ahead_job, reply + 5, len);
            app->ahead_job[len] = '\0';
            app->ahead_index = target;
            return;
        }
    }
    app->ahead_job[0] = '\0';
    if (!strncmp(reply, "FRAME\t", 6) && !cached_page(app, target)) {
        OnlinePage page = fetch_frame(app, reply + 6, target, true);
        if (page.pixels) store_adjacent(app, page);
    }
}

static void online_read_ahead(App *app)
{
    if (!app->online || !app->online_pixels || app->job[0] || app->message[0] ||
        app->ahead_attempt == app->online_index) return;
    app->ahead_attempt = app->online_index;
    int target = app->online_index + 1;
    char reply[1024];
    if (app->ahead_job[0] && app->ahead_index == target) return;
    if (target >= app->online_total || cached_page(app, target)) {
        if (app->ahead_job[0]) request_with_timeout("read-ahead-cancel", app->online_token, "", 0,
                                                  reply, sizeof(reply), NULL, NULL, 300);
        app->ahead_job[0] = '\0';
        return;
    }
    app->ahead_job[0] = '\0';
    if (request_with_timeout("read-ahead", app->online_token, "", target,
                             reply, sizeof(reply), NULL, NULL, 300))
        ahead_reply(app, reply, target);
}

static void poll_read_ahead(App *app)
{
    char reply[1024];
    if (request_with_timeout("status", app->ahead_job, "", 0, reply,
                             sizeof(reply), NULL, NULL, 300))
        ahead_reply(app, reply, app->ahead_index);
    else app->ahead_job[0] = '\0';
}

static void online_request(App *app)
{
    OnlinePage *slot = cached_page(app, app->online_target);
    if (slot) {
        OnlinePage page = *slot;
        *slot = (OnlinePage){0};
        show_page(app, page);
        return;
    }
    // The service can promote an in-flight prefetch rather than fetching it twice.
    app->ahead_job[0] = '\0';
    if (app->online_pixels) app->wait_started_ms = clock_ms();
    int list_offset = app->offset;
    app->offset = app->online_target;
    query(app, app->online_token[0] ? "read-page" : "read-open",
          app->online_token[0] ? app->online_token : app->chapter.id, "");
    app->offset = list_offset;
}

static void online_turn(App *app, bool forward)
{
    int direction = forward ? 1 : -1;
    int slice = app->online_slice + direction;
    if (slice >= 0 && slice < slice_count(app)) {
        app->online_slice = slice;
        return;
    }
    int target = app->online_index + direction;
    if (target < 0 || target >= app->online_total) return;
    if (forward) {
        app->forward_turns++;
        app->forward_hits += cached_page(app, target) != NULL;
    } else {
        app->backward_turns++;
        app->backward_hits += cached_page(app, target) != NULL;
    }
    app->online_target = target;
    app->online_from_end = !forward;
    online_request(app);
}

static void tap_online(App *app, Gesture gesture, int row, int col)
{
    if (app->job[0]) return;
    int top = unit(app) + 4;
    bool press = reader_tap_only(gesture, app->width);
    if (app->online_zoom.mode == ZOOM_ACTIVE) {
        if (press && row == 0 && col == 2) app->online_zoom.mode = ZOOM_OFF;
        else if (!press && gesture.y - gesture.dy >= top)
            app->zoom_region = zoom_pan(&app->online_zoom, app->online_frame, gesture,
                                        app->width, online_visible(app));
        return;
    }
    if (app->online_zoom.mode == ZOOM_PICK) {
        if (press && row == 0 && col == 2) app->online_zoom.mode = ZOOM_OFF;
        else if (press && gesture.y >= top && gesture.y < top + online_visible(app))
            zoom_select(&app->online_zoom, app->online_frame, gesture, top);
        return;
    }
    if (app->online_menu && !(row == 0 && col == 0)) {
        if (!press || gesture.held) return;
        app->online_menu = false;
        if (row == 3 && app->online_frame.scale > 0) app->online_zoom.mode = ZOOM_PICK;
        else if (row == 4) online_set_fit(app, ONLINE_PAGE);
        else if (row == 5) online_set_fit(app, ONLINE_WIDE);
        else if (row == 6) online_set_fit(app, ONLINE_AUTO);
        else if (row == 7) app->refresh_ink = true;
        return;
    }
    if (gesture.held && press) {
        if (app->online_pixels && !app->message[0] &&
            gesture.y >= top && gesture.y < top + online_visible(app))
            zoom_select(&app->online_zoom, app->online_frame, gesture, top);
        return;
    }
    if (row == 0 && col == 0 && press) {
        char reply[1024];
        if (app->online_token[0])
            request("read-close", app->online_token, "", 0, reply, sizeof(reply), NULL, NULL);
        app->online = false;
        app->online_token[0] = app->message[0] = '\0';
        clear_online_pages(app);
    } else if (app->message[0]) {
        if (row == 0 && col == 2) online_request(app);
    } else if (app->online_pixels && row == 0 && col == 2 && press) {
        app->online_menu = true;
    } else if (row > 0 && app->online_pixels) {
        if (abs(gesture.dy) > app->height / 10 && abs(gesture.dy) > abs(gesture.dx))
            online_turn(app, gesture.dy < 0);
        else if (abs(gesture.dx) > app->width / 8)
            online_turn(app, gesture.dx > 0);
        else if (col != 1)
            online_turn(app, col == 0);
        else if (press) app->online_menu = true;
    }
}

static bool filters_active(const App *app)
{
    return app->filters.language[0] || app->filters.media[0];
}

static int page_count(const App *app)
{
    return app->total > 0 ? (app->total - 1) / PAGE_ROWS + 1 : 1;
}

static void draw_page_number(App *app, int h, int w)
{
    char status[48];
    snprintf(status, sizeof(status), "[%d/%d]", app->offset / PAGE_ROWS + 1, page_count(app));
    label(app, status, w / 3 + 24, app->height - h / 2, w / 3 - 25);
}

static const char jump_keys[4][3] = { { '1', '2', '3' }, { '4', '5', '6' },
                                     { '7', '8', '9' }, { 0, '0', 0 } };

static int jump_target(const App *app)
{
    if (!app->jump_input[0]) return 0;
    long long value = strtoll(app->jump_input, NULL, 10);
    return value >= 1 && value <= page_count(app) ? (int)value : 0;
}

static void draw_jump(App *app, int h, int w)
{
    char text[64];
    label(app, "Abbrechen", 24, h / 2, w / 3 - 25);
    label(app, "Seitenwahl", w / 3 + 24, h / 2, w / 3 - 25);
    if (jump_target(app)) label(app, "Springen", 2 * w / 3 + 24, h / 2, w / 3 - 25);
    separator(app, h);
    snprintf(text, sizeof(text), "Aktuell: Seite %d von %d", app->offset / PAGE_ROWS + 1, page_count(app));
    label(app, text, 24, 3 * h / 2, w - 48);
    snprintf(text, sizeof(text), "Gehe zu Seite: %s", app->jump_input[0] ? app->jump_input : "_");
    label(app, text, 24, 5 * h / 2, w - 48);
    snprintf(text, sizeof(text), "%s 1 bis %d", jump_target(app) ? "Seiten" : "Nur Seiten", page_count(app));
    label(app, text, 24, 7 * h / 2, w - 48);
    for (int row = 0; row < 4; row++) {
        separator(app, (4 + row) * h);
        for (int col = 0; col < 3; col++) {
            const char key[] = { jump_keys[row][col], '\0' };
            const char *caption = row == 3 && col == 2 ? "Loeschen" : key;
            label(app, caption, col * w / 3 + w / 12, (9 + 2 * row) * h / 2, w / 4);
        }
    }
    separator(app, 8 * h);
}

static void draw_filters(App *app, int h, int w)
{
    const bool overview = app->filter_view == FILTER_MENU;
    label(app, overview ? "Quellenfilter" : "< Filter", 24, h / 2, w / 3 - 25);
    label(app, "Fertig", 2 * w / 3 + 24, h / 2, w / 3 - 25);
    separator(app, h);
    int line_width = w - 48;
    if (overview) {
        char row[LABEL_LEN + 24];
        label(app, "Quellensprache, nicht Kapitelsprache", 24, 3 * h / 2, line_width);
        snprintf(row, sizeof(row), "Quellensprache: %s", app->filters.language[0] ? app->language_label : "Alle");
        label(app, row, 24, 5 * h / 2, line_width);
        snprintf(row, sizeof(row), "Medientyp: %s", app->filters.media[0] ? app->media_label : "Alle");
        label(app, row, 24, 7 * h / 2, line_width);
        label(app, "Filter zuruecksetzen", 24, 9 * h / 2, line_width);
        separator(app, 2 * h);
        separator(app, 3 * h);
        separator(app, 4 * h);
        separator(app, 5 * h);
        return;
    }
    const bool language = app->filter_view == FILTER_LANGUAGE;
    const char *selected = language ? app->filters.language : app->filters.media;
    label(app, language ? "Quellensprache waehlen" : "Medientyp waehlen", 24, 3 * h / 2, line_width);
    separator(app, 2 * h);
    if (app->message[0]) {
        message_lines(app, h);
        label(app, "Erneut laden", 24, app->height - h / 2, w / 2 - 25);
    } else {
        for (int row = 0; row < app->count; row++) {
            const char *id = app->rows[row].id;
            char text[LABEL_LEN + 4];
            snprintf(text, sizeof(text), "%s%s",
                     strcmp(id, selected[0] ? selected : "all") == 0 ? "* " : "  ",
                     app->rows[row].name);
            label(app, text, 24, (2 * row + 5) * h / 2, line_width);
            separator(app, (row + 3) * h);
        }
        if (app->offset > 0) label(app, "< Seite", 24, app->height - h / 2, w / 3 - 25);
        draw_page_number(app, h, w);
        if (app->offset + PAGE_ROWS < app->total)
            label(app, "Seite >", 2 * w / 3 + 24, app->height - h / 2, w / 3 - 25);
    }
}

static void global_header(App *app, int h, int w)
{
    label(app, "< Start", 24, h / 2, w / 3 - 25);
    label(app, "Neuer Titel", w / 3 + 24, h / 2, w / 3 - 25);
    if (app->global_running)
        label(app, "Stopp", 2 * w / 3 + 24, h / 2, w / 3 - 25);
    separator(app, h);
    label(app, *app->global_term ? app->global_term : "Manga suchen", 24, 3 * h / 2, w - 48);
    separator(app, 2 * h);
    char info[112];
    if (app->global_error[0]) {
        label(app, app->global_error, 24, 9 * h / 4, w - 48);
    } else if (app->global_started) {
        const char *status = app->global_running ? "Suche laeuft" : app->global_cancelled ? "Gestoppt" : "Fertig";
        snprintf(info, sizeof(info), "%s | %d Treffer%s", status, app->total, app->global_truncated ? "+" : "");
        label(app, info, 24, 13 * h / 6, w - 48);
        snprintf(info, sizeof(info), "Geprueft: %d/%d (%d Fehler)",
                 app->global_searched + app->global_failed, app->global_total, app->global_failed);
        label(app, info, 24, 5 * h / 2, w - 48);
        snprintf(info, sizeof(info), "%d uebersprungen", app->global_skipped);
        label(app, info, 24, 17 * h / 6, w - 48);
    }
    separator(app, 3 * h);
}

static void global_rows(App *app, int h, int w, int first)
{
    for (int i = first; i < app->count; i++) {
        label(app, app->rows[i].name, 24, (i + 3) * h + h / 3, w - 48);
        label(app, app->rows[i].source, 48, (i + 3) * h + 2 * h / 3, w - 72);
        separator(app, (i + 4) * h);
    }
    if (!app->count && app->global_started && !app->global_running && !app->global_error[0])
        label(app, app->global_searched ? "Keine Treffer in geprueften Quellen." :
              "Keine Quelle beantwortete die Suche.", 24, 7 * h / 2, w - 48);
}

static void global_footer(App *app, int h, int w)
{
    if (app->offset >= PAGE_ROWS) label(app, "< Seite", 24, app->height - h / 2, w / 3 - 25);
    if (app->total) draw_page_number(app, h, w);
    if (app->offset + PAGE_ROWS < app->total)
        label(app, "Seite >", 2 * w / 3 + 24, app->height - h / 2, w / 3 - 25);
}

static void refresh_global_poll(App *app)
{
    int h = unit(app), w = app->width;
    int count = app->count, old_total = app->total;
    Row old[PAGE_ROWS];
    memcpy(old, app->rows, sizeof(old));
    bool changed = global_reply(app, "global-page", "");
    int first = 0;
    while (first < count && first < app->count &&
           !strcmp(old[first].id, app->rows[first].id) &&
           !strcmp(old[first].name, app->rows[first].name) &&
           !strcmp(old[first].source, app->rows[first].source)) first++;
    if (changed) {
        clear_region(app, 0, 3 * h + 1);
        global_header(app, h, w);
        refresh_region(app, 0, 3 * h + 1);
    }
    if (first < count || first < app->count || (changed && !app->count)) {
        int begin = (3 + first) * h + 1, height = (8 - first) * h;
        clear_region(app, begin, height);
        global_rows(app, h, w, first);
        refresh_region(app, begin, height);
    }
    if (old_total != app->total) {
        clear_region(app, app->height - h, h);
        global_footer(app, h, w);
        refresh_region(app, app->height - h, h);
    }
}

static void batch_title(App *app, const char *text, int y, int spacing)
{
    size_t columns = (app->width - 48) / app->state.font_w;
    if (columns > 120) columns = 120;
    for (int i = 0; i < 3 && *text && columns; i++) {
        char line[124];
        size_t n = strlen(text);
        if (n > columns) {
            n = columns;
            // Keep individual words together where there is room.
            if (i < 2) {
                size_t split = n;
                while (split > n / 2 && text[split] != ' ') split--;
                if (split > n / 2) n = split;
            }
        }
        bool more = i == 2 && text[n] && n > 3;
        if (more) n -= 3;
        memcpy(line, text, n);
        if (more) memcpy(line + n, "...", 4);
        else line[n] = '\0';
        label(app, line, 24, y + i * spacing, app->width - 48);
        text += n;
        while (*text == ' ') text++;
    }
}

static void draw_batch_report(App *app, int h, int w)
{
    label(app, "Kapitel-Downloads", 24, h / 2, 2 * w / 3 - 25);
    label(app, "Schliessen", 2 * w / 3 + 24, h / 2, w / 3 - 25);
    separator(app, h);
    if (!app->batch_count) { message_lines(app, h); return; }
    label(app, app->message, 24, 3 * h / 2, w - 48);
    separator(app, 2 * h);
    for (int i = 0; i < 4 && 4 * app->batch_page + i < app->batch_count; i++) {
        int row = 4 * app->batch_page + i;
        const char *state = app->batch_rows[row].state == '1' ? "Neu gespeichert" :
                            app->batch_rows[row].state == '2' ? "Schon vorhanden" : "Fehlgeschlagen";
        int y = (2 + 2 * i) * h;
        // Keep the chapter name on its own full-width line.
        label(app, state, 24, y + h / 5, w - 48);
        batch_title(app, app->batch_rows[row].title, y + 3 * h / 5, h / 3);
        label(app, app->batch_rows[row].reason, 24, y + 5 * h / 3, w - 48);
        separator(app, y + 2 * h);
    }
    char page[40];
    snprintf(page, sizeof(page), "%d/%d", app->batch_page + 1, (app->batch_count + 3) / 4);
    if (app->batch_page) label(app, "< Seite", 24, app->height - h / 2, w / 3 - 25);
    label(app, page, w / 3 + 24, app->height - h / 2, w / 3 - 25);
    if ((app->batch_page + 1) * 4 < app->batch_count)
        label(app, "Seite >", 2 * w / 3 + 24, app->height - h / 2, w / 3 - 25);
}

static void draw(App *app)
{
    int w = app->width, h = unit(app);
    if (app->online && app->job[0] && app->online_pixels) {
        refresh_online_wait(app, true);
        return;
    }
    if (app->online && app->zoom_region) {
        app->zoom_region = false;
        online_draw_bitmap(app, h, w);
        refresh_region(app, h + 4, online_visible(app));
        return;
    }
    fbink_cls(app->fb, &app->drawing, NULL, false);
    if (app->online) {
        draw_online(app, h, w);
        if (app->job[0]) loading_actions(app);
        FBInkConfig refresh = { .is_flashing = app->refresh_ink };
        app->refresh_ink = false;
        fbink_refresh(app->fb, 0, 0, 0, 0, &refresh);
        return;
    }
    if (app->chapter_menu) {
        label(app, "< Kapitel", 24, h / 2, w / 3 - 25);
        label(app, app->chapter.name, 24, 3 * h / 2, w - 48);
        separator(app, h);
        separator(app, 2 * h);
        label(app, "Online lesen", 24, 5 * h / 2, w - 48);
        label(app, "Seiten einzeln laden, kein PDF", 24, 7 * h / 2, w - 48);
        separator(app, 4 * h);
        label(app, "Herunterladen", 24, 9 * h / 2, w - 48);
        label(app, "PDF fuer offline speichern", 24, 11 * h / 2, w - 48);
        separator(app, 6 * h);
        fbink_refresh(app->fb, 0, 0, 0, 0, &(FBInkConfig){0});
        return;
    }
    if (app->jumping) {
        draw_jump(app, h, w);
        fbink_refresh(app->fb, 0, 0, 0, 0, &(FBInkConfig){0});
        return;
    }
    if (app->filter_view != FILTER_CLOSED) {
        draw_filters(app, h, w);
        FBInkConfig refresh = {0};
        fbink_refresh(app->fb, 0, 0, 0, 0, &refresh);
        return;
    }
    if (app->batch_summary) {
        draw_batch_report(app, h, w);
        fbink_refresh(app->fb, 0, 0, 0, 0, &(FBInkConfig){0});
        return;
    }
    if (app->view == GLOBAL_MANGA && !app->typing) {
        global_header(app, h, w);
        global_rows(app, h, w, 0);
        global_footer(app, h, w);
        fbink_refresh(app->fb, 0, 0, 0, 0, &(FBInkConfig){0});
        return;
    }
    label(app, app->batch_running ? "Bitte warten" : app->selecting ? "Abbrechen" :
          app->typing ? "Abbrechen" : app->preview ? "< Liste" :
          app->view == SOURCES && !app->favorite_sources ? (filters_active(app) ? "Filter *" : "Filter") : "< Zurueck",
          24, h / 2, w / 3 - 25);
    if (!app->checking && !app->typing && !app->preview && app->view != CHAPTERS &&
        !(app->view == SOURCES && app->favorite_sources))
        label(app, "Suchen", w / 3 + 24, h / 2, w / 3 - 25);
    if (app->preview && !app->job[0])
        label(app, app->rows[app->selected].starred ? "Entmerken" : "Merken",
              w / 3 + 24, h / 2, w / 3 - 25);
    if (app->view == CHAPTERS && !app->typing && !app->job[0] && !app->selecting && !app->message[0])
        label(app, "Auswahl", w / 3 + 24, h / 2, w / 3 - 25);
    if (app->selecting) {
        char selection[32];
        snprintf(selection, sizeof(selection), "%d gewaehlt", app->marked);
        label(app, selection, w / 3 + 24, h / 2, w / 3 - 25);
    }
    label(app, app->selecting ? (app->marked ? "Laden" : "") : app->typing ? "Suchen" :
          app->checking ? "Abbrechen" : app->job[0] ? "" : "Startseite", 2 * w / 3 + 24, h / 2, w / 3 - 25);
    separator(app, h);
    if (app->typing) {
        label(app, app->view == GLOBAL_MANGA && !*search(app) ? "Titel eingeben" : search(app),
              24, h * 3 / 2, w - 48);
        for (int row = 0; row < 4; row++) {
            int length = (int)strlen(keys[row]);
            for (int col = 0; col < length; col++) {
                char key[] = { keys[row][col], '\0' };
                label(app, key, w * col / length + w / length / 3,
                      (2 * row + 5) * h / 2, w / length);
            }
            separator(app, (row + 3) * h);
        }
        label(app, "Leerzeichen", 24, 13 * h / 2, w / 2 - 25);
        label(app, "Loeschen", w / 2 + 24, 13 * h / 2, w / 2 - 25);
    } else if (app->preview) {
        show_preview(app, h, w);
    } else {
        const char *title = app->view == SOURCES ? "Quellen" :
                            app->view == TITLES ? app->source_label :
                            app->view == FAVORITE_MANGA ? "Manga-Favoriten" : app->series_label;
        if (app->view == SOURCES && !app->job[0]) {
            if (app->favorite_sources) {
                label(app, "Gemerkte Quellen", 24, 3 * h / 2, 2 * w / 3 - 48);
                label(app, "Manga >", 2 * w / 3 + 24, 3 * h / 2, w / 3 - 25);
            } else {
                int y = filters_active(app) ? 5 * h / 4 : 3 * h / 2;
                label(app, "Favoriten", 24, y, w / 3 - 25);
                label(app, "Pruefen", w / 3 + 24, y, w / 3 - 25);
                label(app, app->checked_only ? "Alle zeigen" : "Nur OK", 2 * w / 3 + 24, y, w / 3 - 25);
                if (filters_active(app)) {
                    char description[2 * LABEL_LEN + 40];
                    snprintf(description, sizeof(description), "Quelle: %s | Typ: %s",
                             app->filters.language[0] ? app->language_label : "Alle Sprachen",
                             app->filters.media[0] ? app->media_label : "Alle");
                    label(app, description, 24, 7 * h / 4, w - 48);
                }
            }
        } else {
            label(app, app->checking ? "Quellencheck" : title, 24, 3 * h / 2, w - 48);
        }
        separator(app, 2 * h);
        if (app->job[0]) {
            draw_progress(app);
        } else if (app->message[0]) {
            message_lines(app, h);
        } else {
            for (int row = 0; row < app->count; row++) {
                char display[LABEL_LEN + 5];
                if (app->selecting)
                    snprintf(display, sizeof(display), "%s %s",
                             marked_index(app, app->rows[row].id) >= 0 ? "[x]" : "[ ]",
                             app->rows[row].name);
                const char *health = (app->view == SOURCES && app->filter_view == FILTER_CLOSED) ?
                    (const char *[]) { "", "Titelliste OK", "Erreichbar, Titelliste unklar", "Voruebergehender Fehler", "Nicht erreichbar" }
                    [app->rows[row].health] : "";
                int center = (2 * row + 5) * h / 2;
                label(app, app->selecting ? display : app->rows[row].name,
                      24, *health ? center - h / 5 : center, app->view == CHAPTERS ? w - 48 : 5 * w / 6 - 48);
                if (*health) label(app, health, 48, center + h / 5, 5 * w / 6 - 72);
                if (app->view != CHAPTERS)
                    label(app, app->rows[row].starred ? "[*]" : "[+]",
                          5 * w / 6, (2 * row + 5) * h / 2, w / 6);
                separator(app, (row + 3) * h);
            }
        }
        if (!app->job[0]) {
            label(app, app->message[0] ? "Erneut laden" : "< Seite",
                  24, app->height - h / 2, w / 3 - 25);
            if (app->notice) label(app, app->notice, 24, 21 * h / 2, w - 48);
            if (!app->message[0]) draw_page_number(app, h, w);
            if (!app->message[0])
                label(app, "Seite >", 2 * w / 3 + 24, app->height - h / 2, w / 3 - 25);
        }
    }
    if (app->job[0]) loading_actions(app);
    FBInkConfig refresh = {0};
    fbink_refresh(app->fb, 0, 0, 0, 0, &refresh);
}

static void keyboard(App *app, Gesture gesture, int row, int col)
{
    char *input = search(app);
    size_t length = strlen(input);
    if (row == 0 && col == 0) {
        app->typing = false;
    } else if (row == 0 && col == 2) {
        if (app->view == GLOBAL_MANGA && strspn(input, " ") == length) return;
        app->typing = false;
        app->offset = 0;
        if (app->view == GLOBAL_MANGA) {
            app->count = app->total = 0;
            global_reply(app, "global-start", input);
        } else load(app);
    } else if (row >= 2 && row < 6 && length < 100) {
        const char *keyrow = keys[row - 2];
        input[length] = keyrow[gesture.x * (int)strlen(keyrow) / app->width];
        input[length + 1] = '\0';
    } else if (row == 6) {
        if (gesture.x < app->width / 2 && length < 100) {
            input[length] = ' ';
            input[length + 1] = '\0';
        } else if (gesture.x >= app->width / 2 && length) {
            input[length - 1] = '\0';
        }
    }
}

static void clear_preview(App *app)
{
    free(app->cover_pixels);
    app->cover_pixels = NULL;
    app->cover_width = app->cover_height = 0;
    app->message[0] = '\0';
}

static void preview_title(App *app, int selected)
{
    clear_preview(app);
    app->preview = true;
    app->selected = selected;
    query(app, "cover", app->rows[selected].id, "");
}

static void start_jump(App *app)
{
    if (page_count(app) < 2) return;
    app->jumping = true;
    snprintf(app->jump_input, sizeof(app->jump_input), "%d", app->offset / PAGE_ROWS + 1);
    app->jump_replace = true;
}

static void tap_jump(App *app, int row, int col)
{
    if (row == 0 && col == 0) {
        app->jumping = false;
    } else if (row == 0 && col == 2) {
        int page = jump_target(app);
        if (!page) return;
        app->jumping = false;
        int offset = (page - 1) * PAGE_ROWS;
        if (offset == app->offset) return;
        app->offset = offset;
        if (app->filter_view != FILTER_CLOSED)
            query(app, "source-filters", app->filter_view == FILTER_LANGUAGE ? "language" : "media", "");
        else load(app);
    } else if (row >= 4 && row < 8) {
        char key = jump_keys[row - 4][col];
        if (app->jump_replace && (key || (row == 7 && col == 2))) {
            app->jump_replace = false;
            app->jump_input[0] = '\0';
        }
        size_t length = strlen(app->jump_input);
        if (row == 7 && col == 2 && length)
            app->jump_input[length - 1] = '\0';
        else if (key && length + 1 < sizeof(app->jump_input)) {
            app->jump_input[length] = key;
            app->jump_input[length + 1] = '\0';
        }
    }
}

static void tap_filter(App *app, int row, int col)
{
    if (row == 0 && col == 2) {
        app->filter_view = FILTER_CLOSED;
        app->count = app->total = app->offset = 0;
        load(app);
        return;
    }
    if (app->filter_view == FILTER_MENU) {
        if (row == 4) {
            app->filters = (SourceFilters){0};
        } else if (row == 2 || row == 3) {
            app->filter_view = row == 2 ? FILTER_LANGUAGE : FILTER_MEDIA;
            app->count = app->total = app->offset = 0;
            query(app, "source-filters", row == 2 ? "language" : "media", "");
        }
        return;
    }
    const bool language = app->filter_view == FILTER_LANGUAGE;
    if (row == 0 && col == 0) {
        app->filter_view = FILTER_MENU;
    } else if (row >= 11) {
        if (app->message[0] && col == 0) {
            query(app, "source-filters", language ? "language" : "media", "");
        } else if (!app->message[0] && col == 1) start_jump(app);
        else if (col == 0 && app->offset >= PAGE_ROWS) {
            app->offset -= PAGE_ROWS;
            query(app, "source-filters", language ? "language" : "media", "");
        } else if (col == 2 && app->offset + PAGE_ROWS < app->total) {
            app->offset += PAGE_ROWS;
            query(app, "source-filters", language ? "language" : "media", "");
        }
    } else if (!app->message[0] && row >= 2 && row - 2 < app->count) {
        const Row *choice = &app->rows[row - 2];
        const char *id = strcmp(choice->id, "all") == 0 ? "" : choice->id;
        char *tag = language ? app->filters.language : app->filters.media;
        char *name = language ? app->language_label : app->media_label;
        if (strlen(id) < sizeof(app->filters.language)) {
            strcpy(tag, id);
            snprintf(name, LABEL_LEN, "%s", choice->name);
            app->filter_view = FILTER_MENU;
        }
    }
}

static void tap_global(App *app, int row, int col)
{
    if (row == 0) {
        if (col == 0) { next_screen = OPEN_HOME; running = 0; }
        else if (col == 1) app->typing = true;
        else if (app->global_running) global_reply(app, "global-stop", "");
        return;
    }
    if (row >= 11) {
        if (col == 1) start_jump(app);
        else if (col == 0 && app->offset >= PAGE_ROWS) { app->offset -= PAGE_ROWS; load(app); }
        else if (col == 2 && app->offset + PAGE_ROWS < app->total) { app->offset += PAGE_ROWS; load(app); }
        return;
    }
    if (row < 3 || row - 3 >= app->count) return;
    Row *hit = &app->rows[row - 3];
    snprintf(app->series, sizeof(app->series), "%s", hit->id);
    snprintf(app->series_label, sizeof(app->series_label), "%s", hit->name);
    snprintf(app->source, sizeof(app->source), "%s", hit->source);
    app->chapters_from = GLOBAL_MANGA;
    app->previous_offset = app->offset;
    app->view = CHAPTERS;
    app->count = app->total = app->offset = 0;
    load(app);
}

static void tap(App *app, Gesture gesture)
{
    if (gesture.x < 0 || gesture.x >= app->width || gesture.y < 0 || gesture.y >= app->height)
        return;
    int row = gesture.y / unit(app);
    int col = 3 * gesture.x / app->width;
    if (!app->job[0] && (app->view == SOURCES || app->view == TITLES || app->view == CHAPTERS)) {
        TitleReturn *back = &app->title_return;
        back->view = app->view;
        back->offset = app->offset;
        back->count = app->count;
        back->total = app->total;
        memcpy(back->rows, app->rows, sizeof(back->rows));
        memcpy(back->source, app->source, sizeof(back->source));
        memcpy(back->source_label, app->source_label, sizeof(back->source_label));
        memcpy(back->title_query, app->committed_title_query, sizeof(back->title_query));
        memcpy(back->message, app->message, sizeof(back->message));
    }
    if (app->job[0] && gesture.y >= app->height - unit(app) &&
        reader_tap_only(gesture, app->width) && !gesture.held) {
        if (gesture.x >= app->width / 2) {
            next_screen = EXIT_READER;
            running = 0;
        } else if (app->checking) {
            char id[sizeof(app->job)];
            snprintf(id, sizeof(id), "%s", app->job);
            query(app, "scan-cancel", id, "");
        } else if (app->title_wait) {
            char response[256];
            if (request_with_timeout("cancel-titles", app->job, "", 0, response, sizeof(response), NULL, NULL, 400) &&
                !strncmp(response, "OK\t", 3)) {
                const TitleReturn *back = &app->title_return;
                app->view = back->view;
                app->offset = back->offset;
                app->count = back->count;
                app->total = back->total;
                memcpy(app->rows, back->rows, sizeof(app->rows));
                memcpy(app->source, back->source, sizeof(app->source));
                memcpy(app->source_label, back->source_label, sizeof(app->source_label));
                memcpy(app->title_query, back->title_query, sizeof(app->title_query));
                memcpy(app->message, back->message, sizeof(app->message));
                app->job[0] = '\0';
                app->title_wait = app->typing = app->jumping = false;
                app->notice = "Laden abgebrochen";
                return;
            }
            next_screen = OPEN_SEARCH;
            running = 0;
        } else {
            // Do not wait on a stuck connector. The launcher stops the
            // worker and starts a fresh search screen after releasing input.
            next_screen = app->chapters_from == GLOBAL_MANGA && app->view == CHAPTERS ?
                          OPEN_GLOBAL : OPEN_SEARCH;
            running = 0;
        }
        return;
    }
    if (app->online) {
        tap_online(app, gesture, row, col);
        return;
    }
    if (app->chapter_menu) {
        if (row == 0 && col == 0) app->chapter_menu = false;
        else if (row == 2 || row == 3) {
            app->chapter_menu = false;
            app->online = true;
            clear_online_pages(app);
            app->online_token[0] = '\0';
            app->online_index = app->online_total = app->online_target = app->online_slice = 0;
            app->online_from_end = app->online_menu = false;
            app->online_zoom = (Zoom){0};
            app->online_frame = (PageFrame){0};
            snprintf(app->online_mode_key, sizeof(app->online_mode_key), "/online/%zu:%s/%s",
                     strlen(app->source), app->source, app->series);
            app->online_fit = reading_mode_load(app->reader_state, app->online_mode_key, ONLINE_AUTO);
            if (app->chapter_reading_key[0]) {
                snprintf(app->online_mode_key, sizeof(app->online_mode_key), "/online-v2/%s",
                         app->chapter_reading_key);
                app->online_fit = reading_mode_load(app->reader_state, app->online_mode_key, app->online_fit);
            }
            online_request(app);
        } else if (row == 4 || row == 5) {
            app->chapter_menu = false;
            query(app, "download", app->chapter.id, "");
        }
        return;
    }
    if (app->jumping) {
        tap_jump(app, row, col);
        return;
    }
    if (app->batch_summary) {
        if (row == 0 && col == 2) {
            app->batch_summary = false;
            app->message[0] = '\0';
        } else if (row >= 11 && col == 0 && app->batch_page > 0) app->batch_page--;
        else if (row >= 11 && col == 2 && (app->batch_page + 1) * 4 < app->batch_count)
            app->batch_page++;
        return;
    }
    if (app->filter_view != FILTER_CLOSED) {
        tap_filter(app, row, col);
        return;
    }
    if (app->typing) {
        keyboard(app, gesture, row, col);
        return;
    }
    if (app->view == GLOBAL_MANGA) {
        if (reader_tap_only(gesture, app->width) && !gesture.held) tap_global(app, row, col);
        return;
    }
    if (app->preview) {
        if (app->job[0]) return;
        if (row == 0 && col == 2) { next_screen = OPEN_HOME; running = 0; }
        if (row == 0 && col == 0) {
            clear_preview(app);
            app->preview = false;
        } else if (row == 0 && col == 1) {
            star_row(app, app->selected);
        } else if (gesture.y >= app->height - unit(app)) {
            if (col == 0 && app->selected > 0) preview_title(app, app->selected - 1);
            else if (col == 2 && app->selected + 1 < app->count) preview_title(app, app->selected + 1);
            else if (col == 1) {
                Row selected = app->rows[app->selected];
                clear_preview(app);
                app->preview = false;
                snprintf(app->series, sizeof(app->series), "%s", selected.id);
                snprintf(app->series_label, sizeof(app->series_label), "%s", selected.name);
                app->chapters_from = app->view;
                app->previous_offset = app->offset;
                app->view = CHAPTERS;
                app->count = app->total = app->offset = 0;
                load(app);
            }
        }
        return;
    }
    if (app->checking) {
        if (row == 0 && col == 2) {
            char id[sizeof(app->job)];
            snprintf(id, sizeof(id), "%s", app->job);
            query(app, "scan-cancel", id, "");
        }
        return;
    }
    if (row == 0) {
        if (app->selecting) {
            if (app->job[0]) return;
            if (col == 0) {
                app->selecting = false;
                app->marked = 0;
                app->notice = NULL;
            } else if (col == 2) start_batch(app);
            return;
        }
        if (app->view == CHAPTERS && col == 1 && !app->job[0] && !app->message[0]) {
            app->selecting = true;
            app->marked = 0;
            app->notice = NULL;
            return;
        }
        if (col == 2 && !app->job[0]) { next_screen = OPEN_HOME; running = 0; }
        else if (col == 1 && app->view != CHAPTERS && !app->job[0] &&
                 !(app->view == SOURCES && app->favorite_sources)) app->typing = true;
        else if (col == 0 && app->view == SOURCES && !app->job[0]) {
            if (app->favorite_sources) {
                app->favorite_sources = false;
                app->count = app->total = app->offset = 0;
                load(app);
            } else app->filter_view = FILTER_MENU;
        } else if (col == 0 && app->view != SOURCES && !app->job[0]) {
            app->offset = app->view == CHAPTERS ? app->previous_offset : app->view == TITLES ? app->source_offset : 0;
            app->view = app->view == CHAPTERS ? app->chapters_from : SOURCES;
            app->count = app->total = 0;
            load(app);
        }
        return;
    }
    if (app->job[0])
        return;
    if (app->view == SOURCES && row == 1) {
        if (app->favorite_sources) {
            if (col == 2) {
                app->view = FAVORITE_MANGA;
                app->favorite_query[0] = '\0';
                app->count = app->total = app->offset = 0;
                load(app);
            }
        } else if (col == 0) {
            app->favorite_sources = true;
            app->count = app->total = app->offset = 0;
            load(app);
        } else if (col == 1) query(app, "scan-start", "", app->source_query);
        else if (col == 2) {
            app->checked_only = !app->checked_only;
            app->offset = 0;
            load(app);
        }
        return;
    }
    if (row >= 11) {
        if (app->message[0]) {
            if (col == 0) load(app);
        } else if (col == 1) start_jump(app);
        else if (col == 0 && app->offset >= PAGE_ROWS) {
            app->offset -= PAGE_ROWS;
            load(app);
        } else if (col == 2 && app->offset + PAGE_ROWS < app->total) {
            app->offset += PAGE_ROWS;
            load(app);
        }
        return;
    }
    if (row < 2 || row - 2 >= app->count || app->message[0])
        return;
    Row row_data = app->rows[row - 2];
    if (app->view == CHAPTERS) {
        if (app->selecting) mark_chapter(app, row_data.id);
        else {
            app->chapter = row_data;
            app->chapter_menu = true;
        }
        return;
    }
    if (gesture.x >= 5 * app->width / 6) {
        star_row(app, row - 2);
        return;
    }
    if (app->view == SOURCES) {
        app->source_offset = app->offset;
        app->committed_title_query[0] = '\0';
        snprintf(app->source, sizeof(app->source), "%s", row_data.id);
        snprintf(app->source_label, sizeof(app->source_label), "%s", row_data.name);
        app->title_query[0] = '\0';
    } else {
        preview_title(app, row - 2);
        return;
    }
    app->view++;
    app->count = app->total = app->offset = 0;
    load(app);
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--check") == 0) {
        char response[8192];
        if (!request("sources", "", "MangaDex", 0, response, sizeof(response), NULL, NULL) ||
            strncmp(response, "OK\t", 3) != 0 || !strstr(response, "mangadex\t"))
            return EXIT_FAILURE;
        printf("HakuNeko lokal: %s", response);
        return EXIT_SUCCESS;
    }
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGHUP, &action, NULL);
    App app = { .fb = -1, .reader_state = getenv("KINDLE_READER_STATE") };
    Touch touch = { .fd = -1, .power_fd = -1 };
    int result = EXIT_FAILURE;
    app.drawing = (FBInkConfig){ .is_quiet = true, .no_refresh = true,
                                .ignore_alpha = true, .no_viewport = true, .fontmult = 4 };
    app.fb = fbink_open();
    if (app.fb < 0 || fbink_init(app.fb, &app.drawing) < 0)
        goto done;
    fbink_get_state(&app.drawing, &app.state);
    app.width = (int)app.state.view_width;
    app.height = (int)app.state.view_height;
    if (app.width < 400 || app.width > 2048 || app.height <= app.width || app.height > 4096 || !app.state.font_w)
        goto done;
    app.view_pixels = malloc((size_t)app.width * app.height);
    if (!app.view_pixels || touch_open(&touch) < 0)
        goto done;
    if (argc == 2 && !strcmp(argv[1], "--global")) {
        app.view = GLOBAL_MANGA;
        app.typing = true;
    } else load(&app);
    draw(&app);
    Gesture gesture;
    while (running) {
        online_read_ahead(&app);
        bool poll_global = app.view == GLOBAL_MANGA && !app.typing && !app.jumping && app.global_running;
        int timeout = app.job[0] ? (app.first_poll ? 200 : 1000) : app.ahead_job[0] ? 500 : poll_global ? 1100 : -1;
        TouchResult event = touch_read_timeout(&touch, &gesture, app.width, app.height,
                                               &running, timeout);
        if (event == TOUCH_STOP || event == TOUCH_POWER) {
            if (event == TOUCH_POWER) next_screen = EXIT_READER;
            break;
        }
        if (event == TOUCH_GESTURE) {
            bool pending = app.job[0] != '\0';
            bool was_zoom = app.online && app.online_zoom.mode == ZOOM_ACTIVE;
            tap(&app, gesture);
            if (running && (!pending || !app.job[0]) &&
                (!was_zoom || app.online_zoom.mode != ZOOM_ACTIVE || app.zoom_region)) draw(&app);
            continue;
        }

        if (app.ahead_job[0] && !app.job[0]) {
            poll_read_ahead(&app);
            continue;
        }
        if (poll_global && !app.job[0]) {
            refresh_global_poll(&app);
            continue;
        }
        app.first_poll = false;
        char previous[sizeof(app.message)];
        snprintf(previous, sizeof(previous), "%s", app.message);
        int complete = app.progress_done;
        int total = app.progress_total;
        int elapsed = app.elapsed;
        query(&app, "status", app.job, "");
        if (!app.job[0]) {
            draw(&app);
        } else {
            app.elapsed = (int)((clock_seconds() - app.started) / 5 * 5);
            if (strcmp(previous, app.message) || complete != app.progress_done ||
                total != app.progress_total || (!app.progress_total && elapsed != app.elapsed))
                refresh_progress(&app);
        }
    }
    result = next_screen ? next_screen : EXIT_SUCCESS;
done:
    free(app.cover_pixels);
    clear_online_pages(&app);
    free(app.view_pixels);
    if (touch.fd >= 0) close(touch.fd);
    if (touch.power_fd >= 0) close(touch.power_fd);
    if (app.fb >= 0) fbink_close(app.fb);
    return result;
}
