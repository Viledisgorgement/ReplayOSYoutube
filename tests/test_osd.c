#include <string.h>
#include "../src/osd.h"
#include "check.h"

int main(void)
{
  unsigned char b[256];
  CHECK(osd_to_font("Caf\xc3\xa9", b, sizeof(b)) == 4 && b[3] == 0xE9);
  CHECK(osd_to_font("\xe2\x80\x98hi\xe2\x80\x99 \xe2\x80\x94 x", b, sizeof(b)) && !strcmp((char *)b, "'hi' - x"));
  CHECK(osd_to_font("\xe6\x97\xa5\xe6\x9c\xac abc", b, sizeof(b)) && !strcmp((char *)b, "abc"));
  CHECK(osd_to_font("a\xe2\x80\xa6", b, sizeof(b)) && !strcmp((char *)b, "a..."));
  CHECK(osd_to_font("A  B", b, sizeof(b)) && !strcmp((char *)b, "A  B"));
  CHECK(osd_to_font("\xf0\x9f\x94\xa5 Fire", b, sizeof(b)) && !strcmp((char *)b, "Fire"));
  static uint32_t px[64 * 32];
  canvas c = { px, 64, 32 };
  CHECK(osd_text(&c, 0, 0, "abcdefghij", 0xffffff, 0, 40) == 40);  /* cut with ... */
  CHECK(osd_text_width("abc", 1) == 48);
  DONE();
}
