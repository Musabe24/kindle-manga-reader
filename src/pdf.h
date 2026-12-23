#ifndef MANGA_PDF_H
#define MANGA_PDF_H
#include <stdint.h>
#include "fpdfview.h"
#include "viewport.h"

typedef enum { FIT_PAGE, FIT_CROP, FIT_WIDTH, FIT_COUNT } Fit;
int render_pdf(FPDF_DOCUMENT document, int page_number, Fit fit,
               uint8_t *pixels, int width, int height, int *offset,
               PageFrame *frame, Zoom *zoom, int visible);

#endif
