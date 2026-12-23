#include "pdf.h"
#include <math.h>
#include <string.h>

typedef struct { double left, top, right, bottom; } Bounds;

static Bounds content_bounds(FPDF_PAGE page, double width, double height)
{
    enum { SIDE = 144 };
    uint8_t pixels[SIDE * SIDE];
    Bounds bounds = { 0, 0, width, height };
    FPDF_BITMAP bitmap = FPDFBitmap_CreateEx(SIDE, SIDE, FPDFBitmap_Gray, pixels, SIDE);
    if (!bitmap)
        return bounds;
    memset(pixels, 255, sizeof(pixels));
    FPDF_RenderPageBitmap(bitmap, page, 0, 0, SIDE, SIDE, 0, FPDF_GRAYSCALE);
    FPDFBitmap_Destroy(bitmap);

    int min_x = SIDE, min_y = SIDE, max_x = 0, max_y = 0;
    for (int y = 0; y < SIDE; y++) {
        for (int x = 0; x < SIDE; x++) {
            if (pixels[y * SIDE + x] >= 225)
                continue;
            if (x < min_x) min_x = x;
            if (y < min_y) min_y = y;
            if (x > max_x) max_x = x;
            if (y > max_y) max_y = y;
        }
    }
    if (max_x > min_x && max_y > min_y) {
        bounds.left = fmax(0, min_x - 2) * width / SIDE;
        bounds.top = fmax(0, min_y - 2) * height / SIDE;
        bounds.right = fmin(SIDE, max_x + 3) * width / SIDE;
        bounds.bottom = fmin(SIDE, max_y + 3) * height / SIDE;
    }
    return bounds;
}

int render_pdf(FPDF_DOCUMENT document, int page_number, Fit fit,
               uint8_t *pixels, int width, int height, int *offset,
               PageFrame *frame, Zoom *zoom, int visible)
{
    double page_width, page_height;
    int max_offset = -1;
    FPDF_PAGE page = FPDF_LoadPage(document, page_number);
    if (!page)
        return -1;

    page_width = FPDF_GetPageWidth(page);
    page_height = FPDF_GetPageHeight(page);
    if (!isfinite(page_width) || !isfinite(page_height) || page_width <= 0 || page_height <= 0)
        goto done;

    Bounds box = { 0, 0, page_width, page_height };
    if (fit == FIT_CROP)
        box = content_bounds(page, page_width, page_height);
    double scale = width / (box.right - box.left);
    if (fit != FIT_WIDTH)
        scale = fmin(scale, visible / (box.bottom - box.top));
    double fitted_width = (box.right - box.left) * scale;
    double fitted_height = (box.bottom - box.top) * scale;
    // Only the width mode scrolls. A rounded-up subpixel in full-page
    // mode must not consume a page-turn gesture.
    max_offset = fit == FIT_WIDTH ? (int)fmax(0, round(fitted_height) - visible) : 0;
    if (*offset < 0) *offset = 0;
    if (*offset > max_offset) *offset = max_offset;

    double x = (width - fitted_width) / 2 - box.left * scale;
    double y = fmax(0, (visible - fitted_height) / 2) - box.top * scale - *offset;
    *frame = (PageFrame){ x, y, scale, page_width, page_height };
    PageFrame draw = zoom->mode == ZOOM_ACTIVE ? zoom_frame(zoom, *frame, width, height) : *frame;
    if (page_width * draw.scale > 100000 || page_height * draw.scale > 100000) {
        max_offset = -1;
        goto done;
    }
    int stride = (width + 3) & ~3;
    FPDF_BITMAP bitmap = FPDFBitmap_CreateEx(width, height, FPDFBitmap_Gray, pixels, stride);
    if (!bitmap) {
        max_offset = -1;
        goto done;
    }
    memset(pixels, 255, (size_t)stride * height);
    FPDF_RenderPageBitmap(bitmap, page, (int)round(draw.x), (int)round(draw.y),
                          (int)fmax(1, round(page_width * draw.scale)),
                          (int)fmax(1, round(page_height * draw.scale)), 0,
                          FPDF_ANNOT | FPDF_GRAYSCALE);
    FPDFBitmap_Destroy(bitmap);

    /* FBInk expects tightly packed scanlines. */
    if (stride != width) {
        for (int row = 1; row < height; row++)
            memmove(pixels + row * width, pixels + row * stride, width);
    }
done:
    FPDF_ClosePage(page);
    return max_offset;
}
