#include <string.h>
#include <unistd.h>
#include "../src/store.h"
#include "check.h"

int main(void)
{
  char dir[] = "/tmp/yt-store-test-XXXXXX";
  CHECK(mkdtemp(dir) != NULL);
  store s;
  store_init(&s, dir);
  yt_item a = { 0 }, b = { 0 };
  strcpy(a.id, "aaa"); strcpy(a.title, "Title\x1fwith sep\nand newline"); strcpy(a.channel, "C"); a.duration = 600;
  strcpy(b.id, "bbb"); strcpy(b.title, "B");
  store_touch(&s, &a, 100, 1);
  store_touch(&s, &b, 0, 2);
  store_touch(&s, &a, 200, 3);
  CHECK(s.nhist == 2 && !strcmp(s.hist[0].item.id, "aaa"));
  CHECK(store_resume_at(&s, "aaa") == 200 && store_resume_at(&s, "zzz") == 0);
  store_add_search(&s, "cats");
  store_add_search(&s, "dogs");
  store_add_search(&s, "CATS");
  CHECK(s.nsearch == 2 && !strcmp(s.searches[0], "CATS"));
  CHECK(store_save(&s) == 0);
  store t;
  store_init(&t, dir);
  store_load(&t);
  CHECK(t.nhist == 2 && t.hist[0].position == 200 && t.hist[0].item.duration == 600);
  CHECK(strchr(t.hist[0].item.title, '\n') == NULL);
  CHECK(t.nsearch == 2);
  store_forget_search(&t, 0);
  CHECK(t.nsearch == 1 && !strcmp(t.searches[0], "dogs"));
  for (int i = 0; i < HISTORY_MAX + 20; i++) { yt_item x = { 0 }; snprintf(x.id, sizeof(x.id), "v%d", i); store_touch(&t, &x, 0, i); }
  CHECK(t.nhist == HISTORY_MAX);
  /* async save (used during playback) persists once the writer is flushed */
  yt_item c = { 0 };
  strcpy(c.id, "ccc"); strcpy(c.title, "Async");
  store_touch(&s, &c, 42, 9);
  store_save_async(&s);
  store_free(&s);                 /* flushes and stops the background writer */
  store u;
  store_init(&u, dir);
  store_load(&u);
  CHECK(store_resume_at(&u, "ccc") == 42);
  store_free(&t);
  store_free(&u);
  DONE();
}
