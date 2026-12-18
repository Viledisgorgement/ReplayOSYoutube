#include <string.h>
#include "../src/aspect.h"
#include "check.h"

static uint8_t img[720][1280];

/* a frame w x h with a bright picture inside bars of bt (top/bottom) and bl (left/right) */
static void frame(int w, int h, int bt, int bl)
{
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      img[y][x] = (y < bt || y >= h - bt || x < bl || x >= w - bl) ? 16 : (uint8_t)(60 + (x * 7 + y * 3) % 180);
}

int main(void)
{
  int t, l;
  /* 4:3 inside 16:9 (1280x720): 160 px bars left and right */
  frame(1280, 720, 0, 160);
  CHECK(aspect_bars(&img[0][0], 1280, 1280, 720, &t, &l) == 1);
  CHECK(t == 0 && l == 160);
  /* plain picture: no bars */
  frame(1280, 720, 0, 0);
  CHECK(aspect_bars(&img[0][0], 1280, 1280, 720, &t, &l) == 1 && t == 0 && l == 0);
  /* all black: can't tell */
  memset(img, 16, sizeof(img));
  CHECK(aspect_bars(&img[0][0], 1280, 1280, 720, &t, &l) == 0);
  /* huge "bars" (a title card) are capped at a quarter */
  frame(1280, 720, 300, 500);
  CHECK(aspect_bars(&img[0][0], 1280, 1280, 720, &t, &l) == 1 && t <= 180 && l <= 320);

  /* tracker: two agreeing looks commit, a change needs three, a shrink two */
  aspect_tracker tr;
  aspect_track_reset(&tr);
  CHECK(aspect_track(&tr, 0, 160) == 0 && !tr.committed);
  CHECK(aspect_track(&tr, 0, 160) == 1 && tr.left == 160);
  CHECK(aspect_track(&tr, 0, 200) == 0);
  CHECK(aspect_track(&tr, 0, 200) == 0);
  CHECK(aspect_track(&tr, 0, 200) == 1 && tr.left == 200);
  CHECK(aspect_track(&tr, 0, 0) == 0);
  CHECK(aspect_track(&tr, 0, 0) == 1 && tr.left == 0);

  rect c, d;
  /* AUTO: pillarboxed 4:3 fills the 4:3 screen */
  aspect_layout(ASPECT_AUTO, 1280, 720, 1.0, 0, 160, 640, 480, 0, &c, &d);
  CHECK(c.x == 160 && c.w == 960 && c.h == 720);
  CHECK(d.x == 0 && d.y == 0 && d.w == 640 && d.h == 480);
  /* AUTO: real 16:9 is letterboxed */
  aspect_layout(ASPECT_AUTO, 854, 480, 1.0, 0, 0, 640, 480, 0, &c, &d);
  CHECK(d.w == 640 && d.h == 360 && d.y == 60);
  /* FIT ignores the bars */
  aspect_layout(ASPECT_FIT, 1280, 720, 1.0, 0, 160, 640, 480, 0, &c, &d);
  CHECK(c.x == 0 && c.w == 1280 && d.h == 360);
  /* ZOOM: 16:9 cropped to fill */
  aspect_layout(ASPECT_ZOOM, 1280, 720, 1.0, 0, 0, 640, 480, 0, &c, &d);
  CHECK(c.w == 960 && c.x == 160 && d.w == 640 && d.h == 480);
  /* STRETCH: fills whatever the shape */
  aspect_layout(ASPECT_STRETCH, 1280, 720, 1.0, 0, 0, 640, 480, 0, &c, &d);
  CHECK(c.w == 1280 && d.w == 640 && d.h == 480);
  /* 4:3 with a 5% margin */
  aspect_layout(ASPECT_AUTO, 640, 480, 1.0, 0, 0, 640, 480, 5, &c, &d);
  CHECK(d.w == 576 && d.h == 432 && d.x == 32 && d.y == 24);
  /* vertical video (a Short): pillarboxed on the screen */
  aspect_layout(ASPECT_AUTO, 720, 1280, 1.0, 0, 0, 640, 480, 0, &c, &d);
  CHECK(d.h == 480 && d.w == 270);
  /* anamorphic: 720x480 with SAR 32:27 is 16:9 */
  aspect_layout(ASPECT_AUTO, 720, 480, 32.0 / 27, 0, 0, 640, 480, 0, &c, &d);
  CHECK(d.w == 640 && d.h == 360);
  DONE();
}
