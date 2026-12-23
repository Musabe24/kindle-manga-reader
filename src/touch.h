#ifndef MANGA_TOUCH_H
#define MANGA_TOUCH_H
#include <linux/input.h>
#include <signal.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    int fd, power_fd, x_code, y_code;
    struct input_absinfo x_range, y_range;
    int x, y, start_x, start_y, travel;
    int64_t pressed_at;
    bool down, captured, has_x, has_y, releasing;
} Touch;

typedef struct { int x, y, dx, dy, travel; bool held; } Gesture;

typedef enum { TOUCH_STOP, TOUCH_GESTURE, TOUCH_TIMEOUT, TOUCH_POWER } TouchResult;

int touch_open(Touch *touch);
TouchResult touch_read_timeout(Touch *touch, Gesture *gesture, int width, int height,
                               const volatile sig_atomic_t *running, int timeout_ms);
bool touch_read(Touch *touch, Gesture *gesture, int width, int height,
                const volatile sig_atomic_t *running);

#endif
