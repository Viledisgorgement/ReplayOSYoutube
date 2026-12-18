/* osd.h - drawing on the 640x480 XRGB8888 canvas: boxes and 8x8 bitmap text.
 *
 * Text is always drawn two pixels tall per font row and at even y, so a 240p
 * output (two lines averaged into one) keeps it sharp. */
#ifndef YT_OSD_H
#define YT_OSD_H

#include <stdint.h>

typedef struct { uint32_t *px; int w, h; } canvas;

#define RGB(r, g, b) ((uint32_t)(((r) << 16) | ((g) << 8) | (b)))

void osd_fill(canvas *c, int x, int y, int w, int h, uint32_t color);
/* alpha 0..255 */
void osd_blend(canvas *c, int x, int y, int w, int h, uint32_t color, int alpha);
void osd_frame(canvas *c, int x, int y, int w, int h, int t, uint32_t color);

/* Text: UTF-8 in, Latin-1 drawn, common punctuation mapped, the rest skipped.
 * big = 16x16 cells, else 8x16. Returns the width drawn. maxw > 0 cuts the
 * text with "..." to fit. */
int osd_text(canvas *c, int x, int y, const char *utf8, uint32_t color, int big, int maxw);
int osd_text_shadow(canvas *c, int x, int y, const char *utf8, uint32_t color, int big, int maxw);
int osd_text_width(const char *utf8, int big);
/* Word-wrap into at most max_lines lines of maxw; returns lines used. */
int osd_text_wrap(canvas *c, int x, int y, const char *utf8, uint32_t color, int big, int maxw,
                  int max_lines, int line_h);

/* Decode UTF-8 into the font's 8-bit set (ASCII + Latin-1). Returns length. */
int osd_to_font(const char *utf8, unsigned char *out, int outlen);

/* Copy an XRGB image (w x h) at x, y. */
void osd_image(canvas *c, int x, int y, const uint32_t *img, int w, int h);

#endif
