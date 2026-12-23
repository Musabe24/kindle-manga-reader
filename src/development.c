#define _GNU_SOURCE
#include "fbink.h"
#include "touch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t running = 1;
static void stop(int signum) { (void)signum; running = 0; }

typedef struct {
    int fb, width, height, font_width, font_height;
    FBInkConfig drawing;
    char usb[128], wifi[128], notice[256];
} Panel;

static int invoke(const char *script, const char *action, char *out, size_t max)
{
    int fds[2];
    if (pipe(fds) != 0) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        close(fds[0]);
        if (dup2(fds[1], STDOUT_FILENO) == -1) _exit(126);
        close(fds[1]);
        execl("/bin/sh", "sh", script, action, (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    if (pid < 0) { close(fds[0]); return -1; }

    char buffer[256];
    size_t size = 0;
    bool new_line = true;
    ssize_t n;
    while ((n = read(fds[0], buffer, sizeof(buffer))) > 0) {
        fwrite(buffer, 1, (size_t)n, stderr);
        for (ssize_t i = 0; i < n; i++) {
            if (buffer[i] == '\n') { new_line = true; continue; }
            if (new_line) { size = 0; new_line = false; }
            if (size + 1 < max) {
                out[size++] = buffer[i];
                out[size] = '\0';
            }
        }
    }
    close(fds[0]);
    int status;
    return waitpid(pid, &status, 0) == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static void label(Panel *p, const char *text, int x, int center, int width)
{
    FBInkConfig config = p->drawing;
    config.hoffset = (short)x;
    config.voffset = (short)(center - p->font_height / 2);
    int chars = width / p->font_width;
    if (chars > 0) {
        char line[256];
        snprintf(line, sizeof(line), "%.*s", chars, text);
        fbink_print(p->fb, line, &config);
    }
}
static void rule(Panel *p, int y)
{
    uint8_t line[2048];
    memset(line, 144, (size_t)p->width);
    fbink_print_raw_data(p->fb, line, p->width, 1, (size_t)p->width,
                         0, (short)y, &p->drawing);
}
static void show(Panel *p)
{
    int w = p->width, h = p->height / 10;
    fbink_cls(p->fb, &p->drawing, NULL, false);
    label(p, "Kindle Development", 24, h / 2, 3 * w / 4 - 28);
    label(p, "Schliessen", 3 * w / 4 + 8, h / 2, w / 4 - 16);
    rule(p, h);
    label(p, p->usb, 24, 2 * h, w - 48);
    label(p, "USB einschalten", 24, 7 * h / 2, w / 2 - 36);
    label(p, "USB ausschalten", w / 2 + 24, 7 * h / 2, w / 2 - 36);
    rule(p, 4 * h);
    label(p, p->wifi, 24, 5 * h, w - 48);
    label(p, "WLAN einschalten", 24, 13 * h / 2, w / 2 - 36);
    label(p, "WLAN ausschalten", w / 2 + 24, 13 * h / 2, w / 2 - 36);
    rule(p, 7 * h);
    if (*p->notice) {
        int chars = (w - 48) / p->font_width;
        const char *text = p->notice;
        for (int row = 0; row < 2 && *text && chars > 0; row++) {
            int length = (int)strlen(text);
            if (length > chars) {
                length = chars;
                while (length > 0 && text[length] != ' ') length--;
                if (!length) length = chars;
            }
            char line[256];
            snprintf(line, sizeof(line), "%.*s", length, text);
            label(p, line, 24, (15 + row) * h / 2, w - 48);
            text += length;
            while (*text == ' ') text++;
        }
    }
    label(p, "Status aktualisieren", 24, 19 * h / 2, w - 48);
    fbink_refresh(p->fb, 0, 0, 0, 0, &(FBInkConfig){0});
}
static void status(Panel *p, const char *usb, const char *wifi)
{
    if (invoke(usb, "status", p->usb, sizeof(p->usb))) strcpy(p->usb, "USB: Status nicht ermittelbar");
    if (invoke(wifi, "status", p->wifi, sizeof(p->wifi))) strcpy(p->wifi, "WLAN: Status nicht ermittelbar");
}
int main(int argc, char **argv)
{
    if (argc != 2) return EXIT_FAILURE;
    char usb[512], wifi[512];
    int a = snprintf(usb, sizeof(usb), "%s/enable.sh", argv[1]);
    int b = snprintf(wifi, sizeof(wifi), "%s/wifi.sh", argv[1]);
    if (a < 0 || b < 0 || a >= (int)sizeof(usb) || b >= (int)sizeof(wifi)) return EXIT_FAILURE;
    Panel p = { .drawing = { .is_quiet = true, .no_refresh = true,
                            .no_viewport = true } };
    p.fb = fbink_open();
    if (p.fb < 0) return EXIT_FAILURE;
    int result = EXIT_FAILURE;
    Touch touch = { .fd = -1, .power_fd = -1 };
    if (fbink_init(p.fb, &p.drawing) < 0) goto done;
    FBInkState state;
    fbink_get_state(&p.drawing, &state);
    p.width = state.view_width;
    p.height = state.view_height;
    p.font_width = state.font_w;
    p.font_height = state.font_h;
    if (p.width < 400 || p.width > 2048 || p.height < 500 || p.height > 3000 ||
        p.font_width <= 0 || touch_open(&touch) < 0) goto done;
    struct sigaction action = { .sa_handler = stop };
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
    status(&p, usb, wifi);
    show(&p);
    Gesture tap;
    while (running && touch_read(&touch, &tap, p.width, p.height, &running)) {
        const int row = tap.y / (p.height / 10);
        if (abs(tap.dx) > p.width / 10 || abs(tap.dy) > p.height / 12) continue;
        if (row == 0 && tap.x >= 3 * p.width / 4) break;
        if (row == 3 || row == 6) {
            const char *script = row == 3 ? usb : wifi;
            const char *direction = tap.x < p.width / 2 ? "on" : "off";
            strcpy(p.notice, "Bitte warten...");
            show(&p);
            p.notice[0] = '\0';
            int code = invoke(script, direction, p.notice, sizeof(p.notice));
            if (code != 0 && (!*p.notice || p.notice[0] == '['))
                strcpy(p.notice, "Aktion fehlgeschlagen.");
        } else if (row >= 9) p.notice[0] = '\0';
        else continue;
        status(&p, usb, wifi);
        show(&p);
    }
    result = EXIT_SUCCESS;
done:
    if (touch.fd >= 0) close(touch.fd);
    if (touch.power_fd >= 0) close(touch.power_fd);
    fbink_close(p.fb);
    return result;
}
