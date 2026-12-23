#include "fbink.h"
#include "touch.h"
#include <stdio.h>
#include <stdlib.h>
#include <poll.h>

int fbink_open(void) { return 100; }
int fbink_close(int fb) { (void)fb; return 0; }
int fbink_init(int fb, const FBInkConfig *config) { (void)fb; (void)config; return 0; }
void fbink_get_state(const FBInkConfig *config, FBInkState *state)
{
    (void)config;
    *state = (FBInkState){ .view_width = 1072, .view_height = 1448, .font_w = 24, .font_h = 32 };
}
int fbink_cls(int fb, const FBInkConfig *config, const FBInkRect *rect, bool no_rota)
{
    (void)fb; (void)config; (void)rect; (void)no_rota;
    puts("CLEAR");
    return 0;
}
int fbink_print(int fb, const char *text, const FBInkConfig *config)
{
    (void)fb;
    printf("%d,%d %s\n", config->hoffset, config->voffset, text);
    return 0;
}
int fbink_print_raw_data(int fb, unsigned char *data, int w, int h, size_t len,
                         short x, short y, const FBInkConfig *config)
{
    (void)fb; (void)config; (void)w; (void)x; (void)y;
    if (h > 1) {
        unsigned long sum = 0;
        for (size_t i = 0; i < len; i++) sum += data[i];
        printf("PDF %lu\n", sum);
    }
    return 0;
}
int fbink_refresh(int fb, uint32_t top, uint32_t left, uint32_t w, uint32_t h,
                  const FBInkConfig *config)
{
    (void)fb;
    printf("REFRESH %u %u %u %u %d\n", top, left, w, h, config->is_flashing);
    fflush(stdout);
    return 0;
}
int touch_open(Touch *touch) { (void)touch; return 0; }
bool touch_read(Touch *touch, Gesture *gesture, int width, int height,
                const volatile sig_atomic_t *running)
{
    (void)touch; (void)width; (void)height;
    char line[128];
    int held = 0;
    *gesture = (Gesture){0};
    if (!*running || !fgets(line, sizeof(line), stdin) ||
        sscanf(line, "%d %d %d %d %d", &gesture->x, &gesture->y,
               &gesture->dx, &gesture->dy, &held) < 4)
        return false;
    gesture->held = held != 0;
    return true;
}
TouchResult touch_read_timeout(Touch *touch, Gesture *gesture, int width, int height,
                               const volatile sig_atomic_t *running, int timeout_ms)
{
    if (getenv("KINDLE_STUB_REAL_TIMEOUT")) {
        struct pollfd fd = { .fd = 0, .events = POLLIN };
        if (poll(&fd, 1, timeout_ms) == 0) return TOUCH_TIMEOUT;
    }
    if (!touch_read(touch, gesture, width, height, running)) return TOUCH_STOP;
    if (gesture->x == -2) return TOUCH_POWER;
    return gesture->x < 0 ? TOUCH_TIMEOUT : TOUCH_GESTURE;
}
