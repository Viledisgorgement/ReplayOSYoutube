#define _GNU_SOURCE
#include "gauth.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "vendor/cJSON.h"
#include "ytdlp.h"

#ifndef GOOGLE_CLIENT_ID
#define GOOGLE_CLIENT_ID ""
#endif
#ifndef GOOGLE_CLIENT_SECRET
#define GOOGLE_CLIENT_SECRET ""
#endif

/* "YouTube on TV": the OAuth client of YouTube's TV app (youtube.com/tv). */
#define TV_CLIENT_ID "861556708454-d6dlm3lh05idd8npek18k6be8ba3oc68.apps.googleusercontent.com"
#define TV_CLIENT_SECRET "SboVhoG9s0rNafixCSGGKXAT"

#define DEVICE_URL "https://oauth2.googleapis.com/device/code"
#define TOKEN_URL "https://oauth2.googleapis.com/token"

static void trim(char *s)
{
  size_t l = strlen(s);
  while (l && (s[l - 1] == '\n' || s[l - 1] == '\r' || s[l - 1] == ' ' || s[l - 1] == '\t' || s[l - 1] == '"')) s[--l] = 0;
  char *p = s;
  while (*p == ' ' || *p == '\t' || *p == '"') p++;
  if (p != s) memmove(s, p, strlen(p) + 1);
}

static int yes(const char *v)
{
  return !strcasecmp(v, "yes") || !strcasecmp(v, "true") || !strcmp(v, "1") || !strcasecmp(v, "on");
}

int gauth_client_load(gclient *c, const char *file)
{
  memset(c, 0, sizeof(*c));
  gclient own;
  memset(&own, 0, sizeof(own));
  snprintf(own.id, sizeof(own.id), "%s", GOOGLE_CLIENT_ID);
  snprintf(own.secret, sizeof(own.secret), "%s", GOOGLE_CLIENT_SECRET);
  int use_own = 0;
  FILE *f = file ? fopen(file, "r") : NULL;
  if (f) {
    char line[512];
    while (fgets(line, sizeof(line), f)) {
      char *eq = strchr(line, '=');
      if (!eq || line[0] == '#') continue;
      *eq = 0;
      char key[64], val[400];
      snprintf(key, sizeof(key), "%s", line);
      snprintf(val, sizeof(val), "%s", eq + 1);
      trim(key);
      trim(val);
      if (!strcmp(key, "client_id") && val[0]) snprintf(own.id, sizeof(own.id), "%s", val);
      if (!strcmp(key, "client_secret") && val[0]) snprintf(own.secret, sizeof(own.secret), "%s", val);
      if (!strcmp(key, "use_own_client")) use_own = yes(val);
    }
    fclose(f);
  }
  if (use_own) {
    *c = own;
    snprintf(c->scope, sizeof(c->scope), "%s", GAUTH_SCOPE);
    return c->id[0] && c->secret[0] ? 0 : -1;
  }
  snprintf(c->id, sizeof(c->id), "%s", TV_CLIENT_ID);
  snprintf(c->secret, sizeof(c->secret), "%s", TV_CLIENT_SECRET);
  snprintf(c->scope, sizeof(c->scope), "%s", GAUTH_TV_SCOPE);
  c->tv = 1;
  return 0;
}

void gauth_urlencode(const char *in, char *out, size_t n)
{
  static const char hex[] = "0123456789ABCDEF";
  size_t k = 0;
  for (const unsigned char *p = (const unsigned char *)in; *p && k + 4 < n; p++) {
    if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
        *p == '-' || *p == '_' || *p == '.' || *p == '~') out[k++] = (char)*p;
    else { out[k++] = '%'; out[k++] = hex[*p >> 4]; out[k++] = hex[*p & 15]; }
  }
  out[k] = 0;
}

/* POST a form; the body goes through a private temporary file so the secrets
 * never show up in a process list. Returns the parsed JSON reply or NULL. */
static cJSON *post_form(const char *url, const char *body, char *err, size_t errlen, volatile int *cancel)
{
  char tmp[] = "/tmp/yt-form-XXXXXX";
  int fd = mkstemp(tmp);
  if (fd < 0) { snprintf(err, errlen, "can't write a temporary file"); return NULL; }
  size_t len = strlen(body);
  int ok = write(fd, body, len) == (ssize_t)len;
  close(fd);
  if (!ok) { unlink(tmp); snprintf(err, errlen, "can't write a temporary file"); return NULL; }
  char data[64];
  snprintf(data, sizeof(data), "@%s", tmp);
  const char *argv[] = { yt_curl(), "-sS", "--max-time", "20", "--data", data, url, NULL };
  char *out = NULL;
  int rc = yt_exec_full(argv, 30, cancel, &out);
  unlink(tmp);
  if (rc != 0 || !out) { free(out); snprintf(err, errlen, "Can't reach Google. Is the Pi online?"); return NULL; }
  cJSON *j = cJSON_Parse(out);
  free(out);
  if (!j) snprintf(err, errlen, "Google sent an answer we can't read");
  return j;
}

static const char *jstr(const cJSON *o, const char *k)
{
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
  return cJSON_IsString(v) ? v->valuestring : NULL;
}

static int jint(const cJSON *o, const char *k, int def)
{
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
  return cJSON_IsNumber(v) ? v->valueint : def;
}

static void google_error(const cJSON *j, char *err, size_t errlen)
{
  const char *e = jstr(j, "error"), *d = jstr(j, "error_description");
  if (!e) { snprintf(err, errlen, "Google said no"); return; }
  if (!strcmp(e, "invalid_client"))
    snprintf(err, errlen, "Google won't accept this sign-in. Check for a core update, or use cookies.txt for now (own client: check google-client.txt)");
  else if (!strcmp(e, "access_denied")) snprintf(err, errlen, "Sign-in was cancelled on the phone");
  else if (!strcmp(e, "expired_token")) snprintf(err, errlen, "The code expired. Try again.");
  else if (!strcmp(e, "invalid_grant")) snprintf(err, errlen, "Your Google sign-in expired or was removed. Sign in again.");
  else if (!strcmp(e, "invalid_scope")) snprintf(err, errlen, "Google refused the YouTube permission for this client");
  else if (!strcmp(e, "org_internal")) snprintf(err, errlen, "This Google app only allows accounts of its own organisation");
  else snprintf(err, errlen, "Google: %s%s%s", e, d ? " - " : "", d ? d : "");
}

int gauth_device_start(const gclient *c, gdevice *d, char *err, size_t errlen, volatile int *cancel)
{
  memset(d, 0, sizeof(*d));
  char id[600], scope[600], body[1400];
  gauth_urlencode(c->id, id, sizeof(id));
  gauth_urlencode(c->scope[0] ? c->scope : GAUTH_SCOPE, scope, sizeof(scope));
  int k = snprintf(body, sizeof(body), "client_id=%s&scope=%s", id, scope);
  if (c->tv) {                                   /* what YouTube's TV app sends */
    char dev[33];
    FILE *r = fopen("/dev/urandom", "rb");
    unsigned char b[16] = { 0 };
    if (r) { if (fread(b, 1, sizeof(b), r) != sizeof(b)) memset(b, 0, sizeof(b)); fclose(r); }
    for (int i = 0; i < 16; i++) snprintf(dev + 2 * i, 3, "%02x", b[i]);
    snprintf(body + k, sizeof(body) - (size_t)k, "&device_id=%s&device_model=ytlr%%3A%%3A", dev);
  }
  cJSON *j = post_form(DEVICE_URL, body, err, errlen, cancel);
  if (!j) return -1;
  const char *dc = jstr(j, "device_code"), *uc = jstr(j, "user_code"), *url = jstr(j, "verification_url");
  if (!url) url = jstr(j, "verification_uri");
  if (!dc || !uc || !url) { google_error(j, err, errlen); cJSON_Delete(j); return -1; }
  snprintf(d->device_code, sizeof(d->device_code), "%s", dc);
  snprintf(d->user_code, sizeof(d->user_code), "%s", uc);
  snprintf(d->url, sizeof(d->url), "%s", url);
  d->interval = jint(j, "interval", 5);
  if (d->interval < 1) d->interval = 5;
  d->expires_in = jint(j, "expires_in", 1800);
  cJSON_Delete(j);
  return 0;
}

static int token_request(const char *body, char *refresh, size_t rn, char *access, size_t an, int *expires_in,
                         char *err, size_t errlen, volatile int *cancel, const char **error_code_out, cJSON **keep)
{
  cJSON *j = post_form(TOKEN_URL, body, err, errlen, cancel);
  if (!j) return -1;
  const char *at = jstr(j, "access_token");
  if (!at) { *keep = j; *error_code_out = jstr(j, "error"); return 1; }
  snprintf(access, an, "%s", at);
  const char *rt = jstr(j, "refresh_token");
  if (rt && refresh) snprintf(refresh, rn, "%s", rt);
  if (expires_in) *expires_in = jint(j, "expires_in", 3600);
  cJSON_Delete(j);
  return 0;
}

int gauth_device_poll(const gclient *c, const gdevice *d, char *refresh, size_t rn, char *access, size_t an,
                      int *expires_in, char *err, size_t errlen, volatile int *cancel)
{
  char id[600], sec[300], dc[1200], body[2400];
  gauth_urlencode(c->id, id, sizeof(id));
  gauth_urlencode(c->secret, sec, sizeof(sec));
  gauth_urlencode(d->device_code, dc, sizeof(dc));
  snprintf(body, sizeof(body), "client_id=%s&client_secret=%s&device_code=%s&grant_type=%s", id, sec, dc,
           "urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code");
  const char *code = NULL;
  cJSON *j = NULL;
  int r = token_request(body, refresh, rn, access, an, expires_in, err, errlen, cancel, &code, &j);
  if (r == 0) return 1;
  if (r < 0) return 0;                          /* a network hiccup: just try again */
  int out = -1;
  if (code && !strcmp(code, "authorization_pending")) out = 0;
  else if (code && !strcmp(code, "slow_down")) out = 2;
  else google_error(j, err, errlen);
  cJSON_Delete(j);
  return out;
}

int gauth_refresh(const gclient *c, const char *refresh, char *access, size_t an, int *expires_in,
                  char *err, size_t errlen, volatile int *cancel)
{
  char id[600], sec[300], rt[1200], body[2400];
  gauth_urlencode(c->id, id, sizeof(id));
  gauth_urlencode(c->secret, sec, sizeof(sec));
  gauth_urlencode(refresh, rt, sizeof(rt));
  snprintf(body, sizeof(body), "client_id=%s&client_secret=%s&refresh_token=%s&grant_type=refresh_token", id, sec, rt);
  const char *code = NULL;
  cJSON *j = NULL;
  int r = token_request(body, NULL, 0, access, an, expires_in, err, errlen, cancel, &code, &j);
  if (r <= 0) return r;
  int out = code && !strcmp(code, "invalid_grant") ? -2 : -1;
  google_error(j, err, errlen);
  cJSON_Delete(j);
  return out;
}

int gauth_save_token(const char *file, const char *refresh)
{
  char tmp[600];
  snprintf(tmp, sizeof(tmp), "%s.tmp", file);
  int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return -1;
  size_t len = strlen(refresh);
  int ok = write(fd, refresh, len) == (ssize_t)len && write(fd, "\n", 1) == 1;
  ok = close(fd) == 0 && ok;
  if (!ok || rename(tmp, file) != 0) { unlink(tmp); return -1; }
  return 0;
}

int gauth_load_token(const char *file, char *refresh, size_t n)
{
  refresh[0] = 0;
  FILE *f = fopen(file, "r");
  if (!f) return -1;
  if (!fgets(refresh, (int)n, f)) refresh[0] = 0;
  fclose(f);
  refresh[strcspn(refresh, "\r\n")] = 0;
  return refresh[0] ? 0 : -1;
}
