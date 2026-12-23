#define _GNU_SOURCE
#include "fbink.h"
#include "touch.h"
#include "viewport.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t running = 1;
static void stop(int unused) { (void)unused; running = 0; }

typedef struct {
    int fb, w, h, font_w, font_h;
    FBInkConfig drawing;
    char current[48], previous[48], target[48], digest[65], detail[192];
    int mib;
    bool working, rollback, beta;
} Panel;

static void label(Panel *p, const char *text, int x, int center, int width)
{
    FBInkConfig c = p->drawing;
    c.hoffset = (short)x;
    c.voffset = (short)(center - p->font_h / 2);
    char line[256];
    snprintf(line, sizeof(line), "%.*s", width / p->font_w, text);
    if (*line) fbink_print(p->fb, line, &c);
}

static void show(Panel *p)
{
    int w = p->w, b = p->h / 10;
    fbink_cls(p->fb, &p->drawing, NULL, false);
    label(p, "Manga Reader Pakete", 24, b / 2, w - 260);
    if (!p->working) label(p, "Schliessen", w - 252, b / 2, 240);
    char text[112];
    snprintf(text, sizeof(text), "Installiert: %s", *p->current ? p->current : "keine Version");
    label(p, text, 24, 3 * b / 2, w - 48);
    if (p->working) {
        label(p, "Bitte warten, Kindle wach lassen", 24, 7 * b / 2, w - 48);
        if (!p->rollback) label(p, "Abbrechen", 24, 19 * b / 2, w - 48);
    } else if (*p->digest || p->rollback) {
        snprintf(text, sizeof(text), "%s: %s", p->rollback ? "Wiederherstellen" : "Gefunden", p->target);
        label(p, text, 24, 7 * b / 2, w - 48);
        if (!p->rollback) {
            snprintf(text, sizeof(text), "%s | Download: ca. %d MiB", p->beta ? "Beta" : "Stabil", p->mib);
            label(p, text, 24, 9 * b / 2, w - 48);
        }
        label(p, "Abbrechen", 24, 19 * b / 2, w / 2 - 48);
        label(p, "Bestaetigen", w / 2 + 24, 19 * b / 2, w / 2 - 48);
    } else {
        label(p, "Nach stabiler Version suchen", 24, 7 * b / 2, w - 48);
        label(p, "Nach Beta-Version suchen", 24, 9 * b / 2, w - 48);
        if (*p->previous) {
            snprintf(text, sizeof(text), "Vorherige Version: %s", p->previous);
            label(p, text, 24, 11 * b / 2, w - 48);
        }
        const char *rest = p->detail;
        int columns = (w - 48) / p->font_w;
        for (int i = 0; i < 3 && *rest && columns > 0; i++) {
            size_t n = strnlen(rest, (size_t)columns + 1);
            if (n > (size_t)columns) {
                n = (size_t)columns;
                size_t cut = n;
                while (cut > n / 2 && rest[cut] != ' ') cut--;
                if (cut > n / 2) n = cut;
            }
            char line[192];
            snprintf(line, sizeof(line), "%.*s", (int)n, rest);
            label(p, line, 24, (13 + 2 * i) * b / 2, w - 48);
            rest += n;
            while (*rest == ' ') rest++;
        }
    }
    fbink_refresh(p->fb, 0, 0, 0, 0, &(FBInkConfig){0});
}

static int exec_tool(Panel *p, Touch *touch, const char *bin, const char *action,
                     const char *arg1, const char *arg2, char *out, size_t max, bool cancellable)
{
    int fds[2];
    if (pipe(fds) != 0) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        close(fds[0]);
        if (dup2(fds[1], STDOUT_FILENO) < 0) _exit(126);
        close(fds[1]);
        execl(bin, bin, action, arg1, arg2, (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    if (pid < 0) { close(fds[0]); return -1; }
    bool cancelled = false;
    int status;
    for (;;) {
        pid_t waited = waitpid(pid, &status, WNOHANG);
        if (waited == pid) break;
        if (waited < 0 && errno != EINTR) { close(fds[0]); return -1; }
        Gesture g;
        TouchResult event = touch_read_timeout(touch, &g, p->w, p->h, &running, 200);
        if (!cancelled && (!running || (cancellable && (event == TOUCH_POWER ||
            (event == TOUCH_GESTURE && g.y >= 9 * (p->h / 10) && reader_tap_only(g, p->w)))))) {
            kill(pid, SIGTERM);
            cancelled = true;
        }
        if (event == TOUCH_STOP) { struct timespec delay = { .tv_nsec = 50000000 }; nanosleep(&delay, NULL); }
    }
    ssize_t n;
    do { n = read(fds[0], out, max - 1); } while (n < 0 && errno == EINTR);
    close(fds[0]);
    out[n < 0 ? 0 : (size_t)n] = '\0';
    out[strcspn(out, "\r\n")] = '\0';
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static void device_status(Panel *p, const char *bin)
{
    // Status is a local read (with crash recovery). Do not consume any taps.
    char out[256] = "";
    int fds[2];
    if (pipe(fds) != 0) return;
    pid_t pid = fork();
    if (pid == 0) {
        close(fds[0]); if (dup2(fds[1], STDOUT_FILENO) < 0) _exit(126);
        close(fds[1]); execl(bin, bin, "status", (char *)NULL); _exit(127);
    }
    close(fds[1]);
    if (pid < 0) { close(fds[0]); return; }
    ssize_t n = read(fds[0], out, sizeof(out) - 1);
    close(fds[0]);
    int status;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (n <= 0) return;
    out[strcspn(out, "\r\n")] = '\0';
    char *ptr = out;
    char *kind = strsep(&ptr, "\t"), *current = strsep(&ptr, "\t"), *prev = strsep(&ptr, "\t");
    if (current && !strcmp(kind, "ERROR")) snprintf(p->detail, sizeof(p->detail), "%s", current);
    if (current && prev && !strcmp(kind, "VERSION")) {
        snprintf(p->current, sizeof(p->current), "%s", current);
        snprintf(p->previous, sizeof(p->previous), "%s", prev);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) return EXIT_FAILURE;
    Panel p = { .drawing = { .is_quiet = true, .no_refresh = true, .no_viewport = true, .fontmult = 3 } };
    p.fb = fbink_open();
    if (p.fb < 0) return EXIT_FAILURE;
    Touch touch = { .fd = -1, .power_fd = -1 };
    int result = EXIT_FAILURE;
    if (fbink_init(p.fb, &p.drawing) < 0) goto done;
    FBInkState state;
    fbink_get_state(&p.drawing, &state);
    p.w = state.view_width; p.h = state.view_height; p.font_w = state.font_w; p.font_h = state.font_h;
    if (p.w < 400 || p.w > 2048 || p.h < 500 || p.h > 4096 || p.font_w < 1 ||
        touch_open(&touch) < 0) goto done;
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
    const char *bin = argv[1];
    device_status(&p, bin);
    show(&p);
    Gesture g;
    while (running && touch_read(&touch, &g, p.w, p.h, &running)) {
        if (!reader_tap_only(g, p.w) || g.held) continue;
        int row = g.y / (p.h / 10);
        if (row == 0 && g.x >= 3 * p.w / 4) break;
        char out[256] = "", saved[65], *ptr;
        if (*p.digest || p.rollback) {
            if (row < 9) continue;
            if (g.x >= p.w / 2) {
                p.working = true; show(&p);
                snprintf(saved, sizeof(saved), "%s", p.digest);
                if (p.rollback) exec_tool(&p, &touch, bin, "rollback", p.current, p.previous, out, sizeof(out), false);
                else exec_tool(&p, &touch, bin, "apply", saved, NULL, out, sizeof(out), true);
                ptr = strchr(out, '\t');
                snprintf(p.detail, sizeof(p.detail), "%s", ptr ? ptr + 1 : "Vorgang fehlgeschlagen.");
                device_status(&p, bin);
            }
            p.digest[0] = '\0'; p.rollback = p.working = false;
        } else if (row == 3 || row == 4) {
            p.beta = row == 4; p.working = true; show(&p);
            exec_tool(&p, &touch, bin, "prepare", p.beta ? "beta" : "stable", NULL, out, sizeof(out), true);
            p.working = false;
            ptr = out;
            char *kind = strsep(&ptr, "\t"), *value = strsep(&ptr, "\t");
            if (value && !strcmp(kind, "READY") && strlen(value) == 64) {
                char *before = strsep(&ptr, "\t"), *target = strsep(&ptr, "\t"), *bytes = strsep(&ptr, "\t");
                if (before && target && bytes && strlen(target) < sizeof(p.target)) {
                    strcpy(p.digest, value);
                    strcpy(p.target, target);
                    snprintf(p.current, sizeof(p.current), "%s", before);
                    p.mib = (int)((strtol(bytes, NULL, 10) + 1048575) / 1048576);
                }
            } else snprintf(p.detail, sizeof(p.detail), "%s", value ? value : "Suche fehlgeschlagen.");
        } else if (row == 5 && *p.previous) {
            p.rollback = true;
            strcpy(p.target, p.previous);
        } else continue;
        if (running) show(&p);
    }
    result = EXIT_SUCCESS;
done:
    if (touch.fd >= 0) close(touch.fd);
    if (touch.power_fd >= 0) close(touch.power_fd);
    fbink_close(p.fb);
    return result;
}
