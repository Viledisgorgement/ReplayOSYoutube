#include "aspect.h"

#include <stdlib.h>

#define BLACK_MAX 40     /* brightest sample allowed in a bar (limited range black is 16) */
#define BLACK_MEAN 26
#define AGREE 6          /* px: measurements this close agree */

const char *aspect_name(aspect_mode m)
{
  switch (m) {
  case ASPECT_AUTO: return "Auto";
  case ASPECT_FIT: return "Fit";
  case ASPECT_ZOOM: return "Zoom";
  case ASPECT_STRETCH: return "Stretch";
  default: return "?";
  }
}

static int row_black(const uint8_t *row, int w)
{
  int sum = 0, n = 0;
  for (int x = 0; x < w; x += 4, n++) {
    if (row[x] > BLACK_MAX) return 0;
    sum += row[x];
  }
  return n && sum <= BLACK_MEAN * n;
}

static int col_black(const uint8_t *luma, int stride, int x, int y0, int y1)
{
  int sum = 0, n = 0;
  for (int y = y0; y < y1; y += 4, n++) {
    uint8_t v = luma[(size_t)y * stride + x];
    if (v > BLACK_MAX) return 0;
    sum += v;
  }
  return n && sum <= BLACK_MEAN * n;
}

int aspect_bars(const uint8_t *luma, int stride, int w, int h, int *top, int *left)
{
  *top = *left = 0;
  if (!luma || w < 32 || h < 32) return 0;
  int t = 0, b = 0, l = 0, r = 0;
  while (t < h / 2 && row_black(luma + (size_t)t * stride, w)) t++;
  if (t >= h / 2) return 0;                         /* all black: can't tell */
  while (b < h / 2 && row_black(luma + (size_t)(h - 1 - b) * stride, w)) b++;
  int y0 = t, y1 = h - b;
  while (l < w / 2 && col_black(luma, stride, l, y0, y1)) l++;
  while (r < w / 2 && col_black(luma, stride, w - 1 - r, y0, y1)) r++;
  if (l >= w / 2) return 0;
  /* the picture inside must have some detail, or it's a dark scene that
   * happens to end in a bright spot */
  int tb = t < b ? t : b, lr = l < r ? l : r;
  if (tb > h / 4) tb = h / 4;
  if (lr > w / 4) lr = w / 4;
  *top = tb & ~1;
  *left = lr & ~1;
  return 1;
}

void aspect_track_reset(aspect_tracker *t)
{
  t->top = t->left = 0;
  t->committed = 0;
  t->cand_top = t->cand_left = -1;
  t->count = 0;
}

int aspect_track(aspect_tracker *t, int top, int left)
{
  if (abs(top - t->top) <= 2 && abs(left - t->left) <= 2 && t->committed) {
    t->count = 0;
    return 0;
  }
  if (t->count && abs(top - t->cand_top) <= AGREE && abs(left - t->cand_left) <= AGREE) {
    t->count++;
    if (top < t->cand_top) t->cand_top = top;     /* keep the smaller bar: never crop picture */
    if (left < t->cand_left) t->cand_left = left;
  } else {
    t->cand_top = top;
    t->cand_left = left;
    t->count = 1;
  }
  /* the first answer needs two looks; a change needs three (fewer when the
   * bars shrink: picture showing up where we crop is worse than a bar) */
  int need = !t->committed ? 2 : (t->cand_top < t->top || t->cand_left < t->left) ? 2 : 3;
  if (t->count >= need) {
    int changed = !t->committed || t->top != t->cand_top || t->left != t->cand_left;
    t->top = t->cand_top;
    t->left = t->cand_left;
    t->committed = 1;
    t->count = 0;
    return changed;
  }
  return 0;
}

static int even(int v) { return v & ~1; }

void aspect_layout(aspect_mode m, int w, int h, double sar, int top, int left,
                   int sw, int sh, int margin, rect *crop, rect *dst)
{
  if (sar <= 0.01 || sar > 100) sar = 1.0;
  if (m == ASPECT_FIT) top = left = 0;
  if (top * 2 >= h - 16) top = 0;
  if (left * 2 >= w - 16) left = 0;
  crop->x = even(left);
  crop->y = even(top);
  crop->w = even(w - 2 * crop->x);
  crop->h = even(h - 2 * crop->y);

  int mx = sw * margin / 100, my = sh * margin / 100;
  int aw = sw - 2 * mx, ah = sh - 2 * my;          /* area the picture may use */
  double area = (double)aw / ah;
  double dar = (double)crop->w * sar / crop->h;

  if (m == ASPECT_ZOOM) {
    if (dar > area) {                               /* too wide: crop the sides */
      int cw = even((int)(crop->h * area / sar + 0.5));
      if (cw < crop->w) { crop->x += even((crop->w - cw) / 2); crop->w = cw; }
    } else {
      int ch = even((int)(crop->w * sar / area + 0.5));
      if (ch < crop->h) { crop->y += even((crop->h - ch) / 2); crop->h = ch; }
    }
    dar = area;
  }
  if (m == ASPECT_STRETCH) dar = area;
  /* close enough to the screen's shape: fill it rather than draw thin bars */
  if (dar / area > 0.97 && dar / area < 1.03) dar = area;

  int dw, dh;
  if (dar >= area) { dw = aw; dh = (int)(aw / dar + 0.5); }
  else { dh = ah; dw = (int)(ah * dar + 0.5); }
  dw = even(dw < 2 ? 2 : dw);
  dh = even(dh < 2 ? 2 : dh);
  dst->w = dw;
  dst->h = dh;
  dst->x = even((sw - dw) / 2);
  dst->y = even((sh - dh) / 2);
}
