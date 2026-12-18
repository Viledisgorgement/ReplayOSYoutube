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
  CHECK(gauth_client_load(&c, f) == 0);
  CHECK(!strcmp(c.id, "123-abc.apps.googleusercontent.com") && !strcmp(c.secret, "GOCSPX-xyz"));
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
  ytapi_destroy(a);
  DONE();
}
