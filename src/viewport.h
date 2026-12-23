#ifndef MANGA_VIEWPORT_H
#define MANGA_VIEWPORT_H
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include "touch.h"

typedef enum { ZOOM_OFF, ZOOM_PICK, ZOOM_ACTIVE } ZoomMode;
typedef struct { ZoomMode mode; double x, y; } Zoom;
typedef struct { double x, y, scale, width, height; } PageFrame;

static inline bool reader_tap_only(Gesture g, int width)
{
    int tolerance = width / 40;
    return abs(g.dx) < tolerance && abs(g.dy) < tolerance && g.travel < tolerance;
}

static inline double zoom_clamp(double value, double lower, double upper)
{
    return fmin(upper, fmax(lower, value));
}

static inline void zoom_select(Zoom *zoom, PageFrame frame, Gesture g, int top)
{
    zoom->mode = ZOOM_ACTIVE;
    zoom->x = zoom_clamp((g.x - frame.x) / frame.scale, 0, frame.width);
    zoom->y = zoom_clamp((g.y - top - frame.y) / frame.scale, 0, frame.height);
}

static inline double zoom_center(double value, double extent, double viewport, double scale)
{
    double half = viewport / (2 * scale);
    return extent <= 2 * half ? extent / 2 : zoom_clamp(value, half, extent - half);
}

static inline PageFrame zoom_frame(Zoom *zoom, PageFrame base, int width, int height)
{
    base.scale *= 2;
    zoom->x = zoom_center(zoom->x, base.width, width, base.scale);
    zoom->y = zoom_center(zoom->y, base.height, height, base.scale);
    base.x = width / 2.0 - zoom->x * base.scale;
    base.y = height / 2.0 - zoom->y * base.scale;
    return base;
}

// Touch events arrive after release. Clamp here so dragging against an
// edge doesn't repaint an identical view; the tapped point is centered
// whenever there is enough image around it to fill the viewport.
static inline bool zoom_pan(Zoom *zoom, PageFrame base, Gesture g, int width, int height)
{
    if (base.scale <= 0) return false;
    double scale = 2 * base.scale;
    double x = zoom_center(zoom->x - g.dx / scale, base.width, width, scale);
    double y = zoom_center(zoom->y - g.dy / scale, base.height, height, scale);
    if (fabs(x - zoom->x) * scale < 1 && fabs(y - zoom->y) * scale < 1) return false;
    zoom->x = x;
    zoom->y = y;
    return true;
}

/* A final partial step uses the last visible area. The reverse sequence
 * visits the same offsets as forward instead of constructing a new grid. */
static inline int viewport_step(int offset, int last, int visible, bool forward)
{
    int step = visible * 9 / 10;
    if (step < 1) step = 1;
    if (forward) return offset + step < last ? offset + step : last;
    return offset > 0 ? (offset - 1) / step * step : 0;
}
#endif
