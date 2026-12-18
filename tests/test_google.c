#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "../src/gauth.h"
#include "../src/ytapi.h"
#include "check.h"

int main(void)
{
  CHECK(ytapi_iso_duration("PT1H2M3S") == 3723);
  CHECK(ytapi_iso_duration("PT4M") == 240);
  CHECK(ytapi_iso_duration("P1DT1S") == 86401);
  CHECK(ytapi_iso_duration("P0D") == 0);
  CHECK(ytapi_iso_duration("") == 0);
  char e[64];
  gauth_urlencode("a b&c=d/é", e, sizeof(e));
  CHECK(!strcmp(e, "a%20b%26c%3Dd%2F%C3%A9"));

  char f[] = "/tmp/yt-gc-XXXXXX";
  int fd = mkstemp(f);
  const char *txt = "# my client\nclient_id = \"123-abc.apps.googleusercontent.com\"\nclient_secret=GOCSPX-xyz\n";
  CHECK(write(fd, txt, strlen(txt)) == (ssize_t)strlen(txt));
  close(fd);
  gclient c;
  /* without use_own_client: YouTube's TV client */
  CHECK(gauth_client_load(&c, f) == 0);
  CHECK(c.tv && strstr(c.id, ".apps.googleusercontent.com") && strstr(c.scope, "gdata.youtube.com"));
  CHECK(gauth_client_load(&c, NULL) == 0 && c.tv);
  fd = open(f, O_WRONLY | O_APPEND);
  CHECK(write(fd, "use_own_client = yes\n", 21) == 21);
  close(fd);
  CHECK(gauth_client_load(&c, f) == 0);
  CHECK(!c.tv && !strcmp(c.id, "123-abc.apps.googleusercontent.com") && !strcmp(c.secret, "GOCSPX-xyz"));
  CHECK(!strcmp(c.scope, GAUTH_SCOPE));
  unlink(f);

  char tf[] = "/tmp/yt-tok-XXXXXX";
  fd = mkstemp(tf);
  close(fd);
  CHECK(gauth_save_token(tf, "1//refresh") == 0);
  char rt[64];
  CHECK(gauth_load_token(tf, rt, sizeof(rt)) == 0 && !strcmp(rt, "1//refresh"));
  ytapi *a = ytapi_create(&c, tf);
  CHECK(ytapi_has_client(a) && ytapi_signed_in(a));
  ytapi_sign_out(a);
  CHECK(!ytapi_signed_in(a) && access(tf, F_OK) != 0);
  CHECK(ytapi_is_source("api:subs") && !ytapi_is_source(":ytsubs"));
  CHECK(ytapi_supports(a, "api:liked") && !ytapi_supports(a, "api:history") && !ytapi_is_tv(a));
  ytapi_destroy(a);

  /* TV API replies */
  gclient tvc;
  gauth_client_load(&tvc, NULL);
  a = ytapi_create(&tvc, NULL);
  CHECK(ytapi_is_tv(a) && ytapi_supports(a, "api:history") && ytapi_supports(a, "api:wl"));
  ytapi_destroy(a);
  const char *reply =
    "{\"contents\":{\"tvBrowseRenderer\":{\"content\":{\"sectionListRenderer\":{\"contents\":["
    "{\"shelfRenderer\":{\"content\":{\"horizontalListRenderer\":{\"items\":["
    "{\"lockupViewModel\":{\"contentId\":\"P9JXMVbPhfI\",\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\","
    "\"contentImage\":{\"thumbnailViewModel\":{\"overlays\":[{\"thumbnailBottomOverlayViewModel\":{\"badges\":["
    "{\"thumbnailBadgeViewModel\":{\"text\":\"1:37:14\"}}]}}]}},"
    "\"metadata\":{\"lockupMetadataViewModel\":{\"title\":{\"content\":\"Fixing a CRT\"},"
    "\"metadata\":{\"contentMetadataViewModel\":{\"metadataRows\":[{\"metadataParts\":["
    "{\"text\":{\"content\":\"Some Channel\"}},"
    "{\"text\":{\"content\":\"539K\"},\"accessibilityLabel\":\"539 thousand views\"}]}]}}}},"
    "\"rendererContext\":{\"commandContext\":{\"onLongPress\":{\"innertubeCommand\":{\"showMenuCommand\":{"
    "\"menu\":{\"menuRenderer\":{\"items\":[{\"menuNavigationItemRenderer\":{\"navigationEndpoint\":"
    "{\"browseEndpoint\":{\"browseId\":\"UCE5dIscvDxrb7CD5uiJJOiw\"}}}}]}}}}}}}}},"
    "{\"lockupViewModel\":{\"contentId\":\"PLabc123\",\"contentType\":\"LOCKUP_CONTENT_TYPE_PLAYLIST\","
    "\"metadata\":{\"lockupMetadataViewModel\":{\"title\":{\"content\":\"My list\"}}}}},"
    "{\"tileRenderer\":{\"contentId\":\"dQw4w9WgXcQ\",\"contentType\":\"TILE_CONTENT_TYPE_VIDEO\","
    "\"header\":{\"tileHeaderRenderer\":{\"thumbnailOverlays\":[{\"thumbnailOverlayTimeStatusRenderer\":"
    "{\"text\":{\"simpleText\":\"3:33\"},\"style\":\"DEFAULT\"}}]}},"
    "\"metadata\":{\"tileMetadataRenderer\":{\"title\":{\"simpleText\":\"Old tile\"},\"lines\":["
    "{\"lineRenderer\":{\"items\":[{\"lineItemRenderer\":{\"text\":{\"runs\":[{\"text\":\"Tile Channel\"}]}}},"
    "{\"lineItemRenderer\":{\"text\":{\"simpleText\":\"1.2M views\"}}}]}}]}}}},"
    "{\"lockupViewModel\":{\"contentId\":\"SHRT1234567\",\"contentType\":\"LOCKUP_CONTENT_TYPE_SHORTS\","
    "\"metadata\":{\"lockupMetadataViewModel\":{\"title\":{\"content\":\"A Short Clip\"}}}}}],"
    "\"continuations\":[{\"nextContinuationData\":{\"continuation\":\"SHELF\"}}]}}}}],"
    "\"continuations\":[{\"nextContinuationData\":{\"continuation\":\"LIST\"}}]}}}}}";
  yt_list l = { 0 };
  char cont[64];
  CHECK(ytapi_tv_parse(reply, &l, cont, sizeof(cont)) == 0);
  CHECK(l.n == 4);
  CHECK(!strcmp(cont, "LIST"));
  if (l.n == 4) {
    CHECK(!strcmp(l.items[0].id, "P9JXMVbPhfI") && !strcmp(l.items[0].title, "Fixing a CRT"));
    CHECK(!strcmp(l.items[0].channel, "Some Channel") && l.items[0].views == 539000);
    CHECK(l.items[0].duration == 5834 && !l.items[0].is_list && !l.items[0].is_short);
    CHECK(!strcmp(l.items[0].url, "https://www.youtube.com/watch?v=P9JXMVbPhfI"));
    CHECK(!strcmp(l.items[0].channel_id, "UCE5dIscvDxrb7CD5uiJJOiw"));
    CHECK(l.items[1].is_list && !strcmp(l.items[1].url, "api:playlist:PLabc123"));
    CHECK(!strcmp(l.items[2].title, "Old tile") && !strcmp(l.items[2].channel, "Tile Channel"));
    CHECK(l.items[2].duration == 213 && l.items[2].views == 1200000);
    CHECK(!strcmp(l.items[3].title, "A Short Clip") && l.items[3].is_short);
  }
  yt_list_free(&l);
  DONE();
}
