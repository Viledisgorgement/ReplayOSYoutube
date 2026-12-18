#include <string.h>
#include "../src/ytdlp.h"
#include "check.h"

static char *sep(char *s) { for (char *p = s; *p; p++) if (*p == '|') *p = 0x1f; return s; }

int main(void)
{
  yt_item it;
  char l1[] = "dQw4w9WgXcQ|Never Gonna|Rick|UCuAXFkgsw1L7xaCfnd5JJOw|212.0|1500000000|not_live|Youtube|https://www.youtube.com/watch?v=dQw4w9WgXcQ";
  CHECK(yt_parse_item(sep(l1), &it) == 0);
  CHECK(!strcmp(it.id, "dQw4w9WgXcQ") && !strcmp(it.channel, "Rick") && it.duration == 212);
  CHECK(it.views == 1500000000LL && !it.live && !it.is_list && !it.is_short);
  char ls[] = "shrt1234567|A Short|Rick|UC1|30|9000|not_live|Youtube|https://www.youtube.com/shorts/shrt1234567";
  CHECK(yt_parse_item(sep(ls), &it) == 0 && it.is_short && !it.is_list);
  char l2[] = "PLabc|My list|Me|||||YoutubeTab|https://www.youtube.com/playlist?list=PLabc";
  CHECK(yt_parse_item(sep(l2), &it) == 0 && it.is_list && it.views == -1 && it.duration == 0);
  char l3[] = "abc|Live|C|UC1|NA|10|is_live|Youtube|";
  CHECK(yt_parse_item(sep(l3), &it) == 0 && it.live == 1 && !strcmp(it.url, "https://www.youtube.com/watch?v=abc"));
  char bad[] = "only|two";
  CHECK(yt_parse_item(sep(bad), &it) < 0);

  yt_stream s;
  char s1[] = "T|C|UC1|125.0|not_live|http://v|http://a|{\"User-Agent\": \"Mozilla/5.0 X\", \"Accept\": \"*/*\"}|480";
  CHECK(yt_parse_stream(sep(s1), &s) == 0);
  CHECK(!strcmp(s.video_url, "http://v") && !strcmp(s.audio_url, "http://a"));
  CHECK(s.user_agent && !strcmp(s.user_agent, "Mozilla/5.0 X") && s.height == 480 && s.duration == 125);
  yt_stream_free(&s);
  char s2[] = "T|" "C|||is_live|http://hls.m3u8||{}|360";
  CHECK(yt_parse_stream(sep(s2), &s) == 0 && !s.audio_url && s.live == 1 && !s.user_agent);
  yt_stream_free(&s);

  char e[200];
  yt_friendly_error("WARNING: x\nERROR: [youtube] abc: Sign in to confirm you're not a bot.\n", e, sizeof(e));
  CHECK(strstr(e, "signed in") != NULL);
  yt_friendly_error("ERROR: [youtube] abc: Something new happened\n", e, sizeof(e));
  CHECK(!strcmp(e, "Something new happened"));
  yt_friendly_error("ERROR: [youtube:tab] :ytsubs: This tab requires authentication\n", e, sizeof(e));
  CHECK(strstr(e, "Sign in") != NULL);

  char f[400];
  yt_format_for(480, f, sizeof(f));
  CHECK(strstr(f, "height<=480") && strstr(f, "avc1"));
  DONE();
}
