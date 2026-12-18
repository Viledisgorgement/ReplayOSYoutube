#include "osd.h"

#include <string.h>

#include "font8x8_basic.h"
#include "font8x8_ext_latin.h"

static void clip(canvas *c, int *x, int *y, int *w, int *h)
{
  if (*x < 0) { *w += *x; *x = 0; }
  if (*y < 0) { *h += *y; *y = 0; }
  if (*x + *w > c->w) *w = c->w - *x;
  if (*y + *h > c->h) *h = c->h - *y;
}

void osd_fill(canvas *c, int x, int y, int w, int h, uint32_t color)
{
  clip(c, &x, &y, &w, &h);
  if (w <= 0 || h <= 0) return;
  for (int j = 0; j < h; j++) {
    uint32_t *row = c->px + (size_t)(y + j) * c->w + x;
    for (int i = 0; i < w; i++) row[i] = color;
  }
}

void osd_blend(canvas *c, int x, int y, int w, int h, uint32_t color, int a)
{
  clip(c, &x, &y, &w, &h);
  if (w <= 0 || h <= 0) return;
  uint32_t cr = (color >> 16) & 255, cg = (color >> 8) & 255, cb = color & 255;
  for (int j = 0; j < h; j++) {
    uint32_t *row = c->px + (size_t)(y + j) * c->w + x;
    for (int i = 0; i < w; i++) {
      uint32_t p = row[i];
      uint32_t r = (((p >> 16) & 255) * (255 - a) + cr * a) / 255;
      uint32_t g = (((p >> 8) & 255) * (255 - a) + cg * a) / 255;
      uint32_t b = ((p & 255) * (255 - a) + cb * a) / 255;
      row[i] = (r << 16) | (g << 8) | b;
    }
  }
}

void osd_frame(canvas *c, int x, int y, int w, int h, int t, uint32_t color)
{
  osd_fill(c, x, y, w, t, color);
  osd_fill(c, x, y + h - t, w, t, color);
  osd_fill(c, x, y, t, h, color);
  osd_fill(c, x + w - t, y, t, h, color);
}

/* the 8-bit code for one code point, 0 = skip */
static int map_cp(unsigned cp)
{
  if (cp == '\t' || cp == '\n' || cp == '\r') return ' ';
  if (cp >= 32 && cp < 127) return (int)cp;
  if (cp >= 0xA0 && cp <= 0xFF) return (int)cp;
  switch (cp) {
  case 0x2018: case 0x2019: case 0x201A: case 0x2032: case 0x02BC: return '\'';
  case 0x201C: case 0x201D: case 0x201E: case 0x2033: return '"';
  case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: case 0x2212: return '-';
  case 0x2022: case 0x2027: case 0x30FB: return 0xB7;
  case 0x2026: return 0x85;                         /* expanded to "..." below */
  case 0x2122: return 0x99;                         /* "TM" */
  case 0x00: return 0;
  case 0xFF5C: case 0x2502: case 0x23D0: return '|';
  case 0x3000: case 0x2002: case 0x2003: case 0x2009: case 0x200A: case 0x202F: return ' ';
  /* Latin Extended-A letters people use in names: their base letter */
  case 0x0141: return 'L';
  case 0x0142: return 'l';
  case 0x0152: return 'O';
  case 0x0153: return 'o';
  default: break;
  }
  if (cp >= 0x0100 && cp <= 0x017F) {               /* Āā Ăă ... : roughly the base letter */
    static const char base[] =
      "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiJjJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
    unsigned i = cp - 0x0100;
    if (i < sizeof(base) - 1) return base[i];
  }
  return 0;
}

int osd_to_font(const char *s, unsigned char *out, int outlen)
{
  int n = 0, last_space = 1;
  const unsigned char *p = (const unsigned char *)(s ? s : "");
  while (*p && n < outlen - 4) {
    unsigned cp;
    int len;
    if (*p < 0x80) { cp = *p; len = 1; }
    else if ((*p & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) { cp = ((p[0] & 0x1Fu) << 6) | (p[1] & 0x3F); len = 2; }
    else if ((*p & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
      cp = ((p[0] & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3F); len = 3;
    } else if ((*p & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
      cp = ((p[0] & 0x07u) << 18) | ((p[1] & 0x3Fu) << 12) | ((p[2] & 0x3Fu) << 6) | (p[3] & 0x3F); len = 4;
    } else { cp = 0; len = 1; }
    p += len;
    int ch = map_cp(cp);
    if (!ch) continue;
    if (ch == 0x85) { out[n++] = '.'; out[n++] = '.'; out[n++] = '.'; last_space = 0; continue; }
    if (ch == 0x99) { out[n++] = 'T'; out[n++] = 'M'; last_space = 0; continue; }
    if (ch == ' ' || ch == 0xA0) { if (n == 0 || (last_space && cp != ' ')) continue; ch = ' '; last_space = 1; }
    else last_space = 0;
    out[n++] = (unsigned char)ch;
  }
  while (n > 0 && out[n - 1] == ' ') n--;
  out[n] = 0;
  return n;
}

static const char *glyph(unsigned char ch)
{
  if (ch < 128) return font8x8_basic[ch];
  if (ch >= 0xA0) return font8x8_ext_latin[ch - 0xA0];
  return font8x8_basic['?'];
}

static void draw_char(canvas *c, int x, int y, unsigned char ch, uint32_t color, int sx)
{
  const char *g = glyph(ch);
  for (int row = 0; row < 8; row++) {
    unsigned bits = (unsigned char)g[row];
    if (!bits) continue;
    for (int col = 0; col < 8; col++) {
      if (!(bits & (1u << col))) continue;
      for (int dy = 0; dy < 2; dy++) {
        int py = y + row * 2 + dy;
        if (py < 0 || py >= c->h) continue;
        for (int dx = 0; dx < sx; dx++) {
          int px = x + col * sx + dx;
          if (px >= 0 && px < c->w) c->px[(size_t)py * c->w + px] = color;
        }
      }
    }
  }
}

static int draw_font(canvas *c, int x, int y, const unsigned char *t, int n, uint32_t color, int big, int maxw)
{
  int cw = big ? 16 : 8;
  if (maxw > 0 && n * cw > maxw) {
    int fit = maxw / cw - 3;
    if (fit < 0) fit = 0;
    while (fit > 0 && t[fit - 1] == ' ') fit--;
    for (int i = 0; i < fit; i++) draw_char(c, x + i * cw, y, t[i], color, big ? 2 : 1);
    for (int i = 0; i < 3; i++) draw_char(c, x + (fit + i) * cw, y, '.', color, big ? 2 : 1);
    return (fit + 3) * cw;
  }
  for (int i = 0; i < n; i++) draw_char(c, x + i * cw, y, t[i], color, big ? 2 : 1);
  return n * cw;
}

int osd_text(canvas *c, int x, int y, const char *s, uint32_t color, int big, int maxw)
{
  unsigned char t[1024];
  int n = osd_to_font(s, t, sizeof(t));
  return draw_font(c, x, y & ~1, t, n, color, big, maxw);
}

int osd_text_shadow(canvas *c, int x, int y, const char *s, uint32_t color, int big, int maxw)
{
  osd_text(c, x + (big ? 2 : 1), y + 2, s, 0, big, maxw);
  return osd_text(c, x, y, s, color, big, maxw);
}

int osd_text_width(const char *s, int big)
{
  unsigned char t[1024];
  return osd_to_font(s, t, sizeof(t)) * (big ? 16 : 8);
}

int osd_text_wrap(canvas *c, int x, int y, const char *s, uint32_t color, int big, int maxw,
                  int max_lines, int line_h)
{
  unsigned char t[1024];
  int n = osd_to_font(s, t, sizeof(t));
  int cw = big ? 16 : 8, per = maxw / cw;
  if (per < 4) return 0;
  int pos = 0, lines = 0;
  while (pos < n && lines < max_lines) {
    while (pos < n && t[pos] == ' ') pos++;
    int left = n - pos;
    int take = left;
    if (left > per) {
      take = per;
      int k = per;
      while (k > per / 2 && t[pos + k] != ' ') k--;
      if (t[pos + k] == ' ') take = k;
    }
    if (lines == max_lines - 1 && left > take) {
      draw_font(c, x, (y + lines * line_h) & ~1, t + pos, left, color, big, maxw);
      return lines + 1;
    }
    draw_font(c, x, (y + lines * line_h) & ~1, t + pos, take, color, big, 0);
    pos += take;
    lines++;
  }
  return lines;
}

void osd_image(canvas *c, int x, int y, const uint32_t *img, int w, int h)
{
  for (int j = 0; j < h; j++) {
    int py = y + j;
    if (py < 0 || py >= c->h) continue;
    int x0 = x < 0 ? -x : 0, x1 = x + w > c->w ? c->w - x : w;
    if (x1 > x0) memcpy(c->px + (size_t)py * c->w + x + x0, img + (size_t)j * w + x0, (size_t)(x1 - x0) * 4);
  }
}
