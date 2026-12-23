#define _GNU_SOURCE
#include "touch.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

static bool axes(Touch *touch, int fd, int x, int y)
{
    if (ioctl(fd, EVIOCGABS(x), &touch->x_range) < 0 ||
        ioctl(fd, EVIOCGABS(y), &touch->y_range) < 0 ||
        touch->x_range.maximum <= touch->x_range.minimum ||
        touch->y_range.maximum <= touch->y_range.minimum)
        return false;
    touch->x_code = x;
    touch->y_code = y;
    return true;
}

int touch_open(Touch *touch)
{
    for (int i = 0; i < 32; i++) {
        char path[40];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            continue;
        unsigned char keys[(KEY_MAX + 8) / 8] = {0};
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys);
        bool has_button = keys[BTN_TOUCH / 8] & (1u << (BTN_TOUCH % 8));
        bool has_power = keys[KEY_POWER / 8] & (1u << (KEY_POWER % 8));
        if (touch->fd < 0 &&
            (axes(touch, fd, ABS_MT_POSITION_X, ABS_MT_POSITION_Y) ||
             (has_button && axes(touch, fd, ABS_X, ABS_Y))) &&
            ioctl(fd, EVIOCGRAB, 1) == 0) {
            touch->fd = fd;
        } else if (touch->power_fd < 0 && has_power) {
            touch->power_fd = fd;
        } else {
            close(fd);
        }
    }
    return touch->fd >= 0 ? 0 : -1;
}

static int scale_axis(int value, struct input_absinfo range, int size)
{
    if (value <= range.minimum) return 0;
    if (value >= range.maximum) return size - 1;
    return (int)(((long long)value - range.minimum) * (size - 1) /
                 ((long long)range.maximum - range.minimum));
}

static int64_t monotonic_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

TouchResult touch_read_timeout(Touch *touch, Gesture *gesture, int width, int height,
                               const volatile sig_atomic_t *running, int timeout_ms)
{
    struct pollfd devices[] = {
        { .fd = touch->fd, .events = POLLIN },
        { .fd = touch->power_fd, .events = POLLIN },
    };
    struct input_event event;
    int64_t deadline = timeout_ms < 0 ? 0 : monotonic_ms() + timeout_ms;
    while (*running) {
        int64_t remaining = timeout_ms < 0 ? -1 : deadline - monotonic_ms();
        if (timeout_ms >= 0 && remaining < 0)
            return TOUCH_TIMEOUT;
        int ready = poll(devices, 2, (int)remaining);
        if (ready == 0)
            return TOUCH_TIMEOUT;
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready < 0 || !*running)
            break;

        int index = devices[1].revents & POLLIN ? 1 : 0;
        if (index == 0 && (devices[1].revents & (POLLERR | POLLHUP | POLLNVAL)))
            devices[1].fd = -1;
        if (!(devices[index].revents & POLLIN)) {
            if (devices[0].revents & (POLLERR | POLLHUP | POLLNVAL))
                break;
            continue;
        }
        ssize_t bytes = read(devices[index].fd, &event, sizeof(event));
        if (bytes < 0 && errno == EINTR)
            continue;
        if (bytes != sizeof(event)) {
            if (index == 0)
                break;
            devices[1].fd = -1;
            continue;
        }
        if (event.type == EV_KEY && event.code == KEY_POWER && event.value == 0) {
            fprintf(stderr, "Beenden ueber die Einschalttaste.\n");
            return TOUCH_POWER;
        }
        if (index == 1)
            continue;

        if (event.type == EV_ABS && event.code == touch->x_code) {
            touch->x = event.value;
            touch->has_x = true;
        } else if (event.type == EV_ABS && event.code == touch->y_code) {
            touch->y = event.value;
            touch->has_y = true;
        } else if ((event.type == EV_ABS && event.code == ABS_MT_TRACKING_ID) ||
                   (event.type == EV_KEY && event.code == BTN_TOUCH)) {
            bool pressed = event.type == EV_ABS ? event.value >= 0 : event.value != 0;
            if (!pressed && touch->down)
                touch->releasing = true;
            touch->down = pressed;
        } else if (event.type == EV_SYN && event.code == SYN_DROPPED) {
            touch->down = touch->captured = touch->has_x = touch->has_y = touch->releasing = false;
        } else if (event.type == EV_SYN && event.code == SYN_REPORT) {
            int x = scale_axis(touch->x, touch->x_range, width);
            int y = scale_axis(touch->y, touch->y_range, height);
            if (touch->down && !touch->captured && touch->has_x && touch->has_y) {
                touch->start_x = x;
                touch->start_y = y;
                touch->captured = true;
                touch->pressed_at = monotonic_ms();
                touch->travel = 0;
            }
            if (touch->captured) {
                int dx = abs(x - touch->start_x), dy = abs(y - touch->start_y);
                if (dx > touch->travel) touch->travel = dx;
                if (dy > touch->travel) touch->travel = dy;
            }
            if (touch->releasing) {
                bool was_captured = touch->captured;
                touch->releasing = touch->captured = false;
                if (was_captured) {
                    *gesture = (Gesture){ x, y, x - touch->start_x, y - touch->start_y,
                                          touch->travel, monotonic_ms() - touch->pressed_at >= 550 };
                    return TOUCH_GESTURE;
                }
            }
        }
    }
    return TOUCH_STOP;
}


bool touch_read(Touch *touch, Gesture *gesture, int width, int height,
                const volatile sig_atomic_t *running)
{
    return touch_read_timeout(touch, gesture, width, height, running, -1) == TOUCH_GESTURE;
}
