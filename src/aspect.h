/* aspect.h - black bar detection and the picture rectangle on a 4:3 screen.
 * Pure C with no FFmpeg dependency, so it is unit tested on the host.
 *
 * YouTube shows a lot of 4:3 material inside a 16:9 frame with black bars on
 * the sides. AUTO mode finds those bars and crops them, so a 4:3 video fills
 * the CRT and a real 16:9 video is letterboxed. */
#ifndef YT_ASPECT_H
#define YT_ASPECT_H

#include <stdint.h>

typedef enum {
  ASPECT_AUTO = 0,   /* crop black bars, then fit (4:3 fills, 16:9 letterboxed) */
  ASPECT_FIT,        /* the whole frame, letterboxed or pillarboxed */
  ASPECT_ZOOM,       /* crop bars, then crop to fill 4:3 */
  ASPECT_STRETCH,    /* crop bars, then fill 4:3 (fixes 4:3 uploaded stretched to 16:9) */
  ASPECT_COUNT
} aspect_mode;

const char *aspect_name(aspect_mode m);

/* Measure black bars on an 8-bit luma plane. *top is the smaller of the
 * top/bottom bars and *left the smaller of the left/right bars, in pixels,
 * each at most a quarter of the frame. Returns 0 when the frame is too dark
 * (or too flat) to tell. */
int aspect_bars(const uint8_t *luma, int stride, int w, int h, int *top, int *left);

/* Bars only change after agreeing measurements, so a dark scene or a caption
 * in the bar doesn't make the picture jump. */
typedef struct {
  int top, left;            /* committed bars */
  int committed;            /* at least one measurement was accepted */
  int cand_top, cand_left;
  int count;
} aspect_tracker;

void aspect_track_reset(aspect_tracker *t);
/* Feed one valid measurement; returns 1 when the committed bars changed. */
int aspect_track(aspect_tracker *t, int top, int left);

typedef struct { int x, y, w, h; } rect;

/* Where the picture goes and which part of the source it shows.
 *   w, h, sar     decoded frame size and sample aspect ratio (1.0 = square)
 *   top, left     committed bars (ignored in FIT)
 *   sw, sh        screen size in pixels (square pixels, 4:3)
 *   margin        percent shrunk on every side (overscan)
 * crop comes out with even x/y/w/h, inside the frame. */
void aspect_layout(aspect_mode m, int w, int h, double sar, int top, int left,
                   int sw, int sh, int margin, rect *crop, rect *dst);

#endif
