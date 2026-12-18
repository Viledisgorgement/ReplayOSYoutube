#define _GNU_SOURCE
#include "ytapi.h"

#include <ctype.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <strings.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "vendor/cJSON.h"

#define API "https://www.googleapis.com/youtube/v3/"
#define MAX_SUBS 400          /* channels read for the feed */
#define PER_CHANNEL 6         /* newest uploads looked at per channel */
#define FEED_MAX 200
#define LIST_MAX 400
#define CACHE_SECONDS 600
#define NCACHE 8

typedef struct {
  char source[200];
  time_t at;
  yt_list list;
} cached;

struct ytapi {
  pthread_mutex_t mu;
  gclient client;
  int has_client;
  char token_file[512];
  char refresh[512];
  char access[2048];
  time_t access_until;
  cached cache[NCACHE];
};

int ytapi_iso_duration(const char *s)
{
  if (!s || *s != 'P') return 0;
  int total = 0, num = 0, in_time = 0;
  for (const char *p = s + 1; *p; p++) {
    if (*p == 'T') { in_time = 1; continue; }
    if (isdigit((unsigned char)*p)) { num = num * 10 + (*p - '0'); continue; }
    switch (*p) {
    case 'D': total += num * 86400; break;
    case 'H': total += num * 3600; break;
    case 'M': total += in_time ? num * 60 : 0; break;
    case 'S': total += num; break;
    case 'W': total += num * 7 * 86400; break;
    default: break;
    }
    num = 0;
  }
  return total;
}

ytapi *ytapi_create(const gclient *client, const char *token_file)
{
  ytapi *a = calloc(1, sizeof(*a));
  if (!a) return NULL;
  pthread_mutex_init(&a->mu, NULL);
  if (client) { a->client = *client; a->has_client = client->id[0] && client->secret[0]; }
  snprintf(a->token_file, sizeof(a->token_file), "%s", token_file ? token_file : "");
  if (a->token_file[0]) gauth_load_token(a->token_file, a->refresh, sizeof(a->refresh));
  return a;
}

void ytapi_destroy(ytapi *a)
{
  if (!a) return;
  for (int i = 0; i < NCACHE; i++) yt_list_free(&a->cache[i].list);
  pthread_mutex_destroy(&a->mu);
  free(a);
}

int ytapi_has_client(ytapi *a) { return a && a->has_client; }
const gclient *ytapi_client(ytapi *a) { return &a->client; }

int ytapi_signed_in(ytapi *a)
{
  if (!a) return 0;
  pthread_mutex_lock(&a->mu);
  int s = a->has_client && a->refresh[0];
  pthread_mutex_unlock(&a->mu);
  return s;
}

int ytapi_set_refresh(ytapi *a, const char *refresh, const char *access, int expires_in)
{
  pthread_mutex_lock(&a->mu);
  snprintf(a->refresh, sizeof(a->refresh), "%s", refresh);
  snprintf(a->access, sizeof(a->access), "%s", access ? access : "");
  a->access_until = access && *access ? time(NULL) + expires_in - 60 : 0;
  for (int i = 0; i < NCACHE; i++) { yt_list_free(&a->cache[i].list); a->cache[i].source[0] = 0; }
  int rc = a->token_file[0] ? gauth_save_token(a->token_file, refresh) : 0;
  pthread_mutex_unlock(&a->mu);
  return rc;
}

void ytapi_sign_out(ytapi *a)
{
  pthread_mutex_lock(&a->mu);
  a->refresh[0] = a->access[0] = 0;
  a->access_until = 0;
  if (a->token_file[0]) unlink(a->token_file);
  for (int i = 0; i < NCACHE; i++) { yt_list_free(&a->cache[i].list); a->cache[i].source[0] = 0; }
  pthread_mutex_unlock(&a->mu);
}

/* A usable access token (refreshing it when needed). */
static int access_token(ytapi *a, char *out, size_t n, int force, char *err, size_t errlen, volatile int *cancel)
{
  pthread_mutex_lock(&a->mu);
  if (!a->refresh[0]) { pthread_mutex_unlock(&a->mu); snprintf(err, errlen, "Not signed in to Google"); return -1; }
  if (!force && a->access[0] && time(NULL) < a->access_until) {
    snprintf(out, n, "%s", a->access);
    pthread_mutex_unlock(&a->mu);
    return 0;
  }
  char refresh[512];
  snprintf(refresh, sizeof(refresh), "%s", a->refresh);
  gclient c = a->client;
  pthread_mutex_unlock(&a->mu);
  char at[2048];
  int exp = 3600;
  int r = gauth_refresh(&c, refresh, at, sizeof(at), &exp, err, errlen, cancel);
  if (r == -2) { ytapi_sign_out(a); return -1; }
  if (r != 0) return -1;
  pthread_mutex_lock(&a->mu);
  snprintf(a->access, sizeof(a->access), "%s", at);
  a->access_until = time(NULL) + exp - 60;
  pthread_mutex_unlock(&a->mu);
  snprintf(out, n, "%s", at);
  return 0;
}

/* ---------- HTTP: one curl run fetches many URLs in parallel ---------- */

typedef struct {
  char *url;
  cJSON *json;            /* the reply, or NULL */
} req;

static void cfg_quote(FILE *f, const char *key, const char *val)
{
  fprintf(f, "%s = \"", key);
  for (const char *p = val; *p; p++) {
    if (*p == '"' || *p == '\\') fputc('\\', f);
    fputc(*p, f);
  }
  fputs("\"\n", f);
}

static int fetch_all_once(const char *token, req *r, int n, volatile int *cancel)
{
  char dir[] = "/tmp/yt-api-XXXXXX";
  if (!mkdtemp(dir)) return -1;
  char cfg[64];
  snprintf(cfg, sizeof(cfg), "%s/curl.cfg", dir);
  int fd = open(cfg, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
  if (!f) { if (fd >= 0) close(fd); rmdir(dir); return -1; }
  char hdr[2100];
  snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s", token);
  cfg_quote(f, "header", hdr);                     /* the token stays in a private file */
  for (int i = 0; i < n; i++) {
    char out[96];
    snprintf(out, sizeof(out), "%s/%d.json", dir, i);
    cfg_quote(f, "url", r[i].url);
    cfg_quote(f, "output", out);
  }
  fclose(f);
  const char *argv[] = { yt_curl(), "-sS", "--parallel", "--parallel-max", "12", "--max-time", "30",
                         "--compressed", "--config", cfg, NULL };
  char *o = NULL;
  int rc = yt_exec_full(argv, 120, cancel, &o);
  free(o);
  for (int i = 0; i < n; i++) {
    char out[96];
    snprintf(out, sizeof(out), "%s/%d.json", dir, i);
    FILE *jf = fopen(out, "r");
    if (jf) {
      fseek(jf, 0, SEEK_END);
      long len = ftell(jf);
      fseek(jf, 0, SEEK_SET);
      char *buf = len > 0 && len < (32 << 20) ? malloc((size_t)len + 1) : NULL;
      if (buf && fread(buf, 1, (size_t)len, jf) == (size_t)len) { buf[len] = 0; r[i].json = cJSON_Parse(buf); }
      free(buf);
      fclose(jf);
      unlink(out);
    }
  }
  unlink(cfg);
  rmdir(dir);
  return rc < 0 ? -1 : 0;
}

static int http_code(const cJSON *j)
{
  const cJSON *e = cJSON_GetObjectItemCaseSensitive(j, "error");
  if (!cJSON_IsObject(e)) return 0;
  const cJSON *c = cJSON_GetObjectItemCaseSensitive(e, "code");
  return cJSON_IsNumber(c) ? c->valueint : 500;
}

static void api_error(const cJSON *j, char *err, size_t errlen)
{
  const cJSON *e = cJSON_GetObjectItemCaseSensitive(j, "error");
  const cJSON *m = cJSON_GetObjectItemCaseSensitive(e, "message");
  const char *msg = cJSON_IsString(m) ? m->valuestring : "error";
  char *txt = cJSON_PrintUnformatted(e);
  if (txt && strstr(txt, "quotaExceeded")) snprintf(err, errlen, "Today's YouTube API allowance is used up. It resets at midnight Pacific time.");
  else if (txt && (strstr(txt, "accessNotConfigured") || strstr(txt, "SERVICE_DISABLED")))
    snprintf(err, errlen, "Turn on the YouTube Data API v3 in your Google Cloud project");
  else snprintf(err, errlen, "YouTube API: %s", msg);
  free(txt);
}

/* Fetch every URL; refresh the token and retry once on 401. 0 if all came back. */
static int fetch_all(ytapi *a, req *r, int n, char *err, size_t errlen, volatile int *cancel)
{
  for (int attempt = 0; attempt < 2; attempt++) {
    char token[2048];
    if (access_token(a, token, sizeof(token), attempt > 0, err, errlen, cancel) != 0) return -1;
    for (int i = 0; i < n; i++) if (r[i].json) { cJSON_Delete(r[i].json); r[i].json = NULL; }
    if (fetch_all_once(token, r, n, cancel) != 0) { snprintf(err, errlen, "Can't reach YouTube. Is the Pi online?"); return -1; }
    if (cancel && *cancel) { snprintf(err, errlen, "cancelled"); return -1; }
    int unauthorized = 0, missing = 0;
    for (int i = 0; i < n; i++) {
      if (!r[i].json) missing++;
      else if (http_code(r[i].json) == 401) unauthorized++;
    }
    if (unauthorized && attempt == 0) continue;
    if (missing == n) { snprintf(err, errlen, "Can't reach YouTube. Is the Pi online?"); return -1; }
    for (int i = 0; i < n; i++)
      if (r[i].json && http_code(r[i].json)) { api_error(r[i].json, err, errlen); if (n == 1) return -1; }
    return 0;
  }
  return -1;
}

static cJSON *get_one(ytapi *a, const char *url, char *err, size_t errlen, volatile int *cancel)
{
  req r = { (char *)url, NULL };
  if (fetch_all(a, &r, 1, err, errlen, cancel) != 0) { cJSON_Delete(r.json); return NULL; }
  return r.json;
}

/* ---------- JSON helpers ---------- */

static const cJSON *path(const cJSON *o, const char *p)
{
  char key[64];
  while (o && *p) {
    size_t l = strcspn(p, ".");
    if (l >= sizeof(key)) return NULL;
    memcpy(key, p, l);
    key[l] = 0;
    o = cJSON_GetObjectItemCaseSensitive(o, key);
    p += l;
    if (*p == '.') p++;
  }
  return o;
}

static const char *pstr(const cJSON *o, const char *p)
{
  const cJSON *v = path(o, p);
  return cJSON_IsString(v) ? v->valuestring : "";
}

static int add_item(yt_list *l, const yt_item *it)
{
  if (l->n == l->cap) {
    int cap = l->cap ? l->cap * 2 : 64;
    yt_item *ni = realloc(l->items, sizeof(yt_item) * (size_t)cap);
    if (!ni) return -1;
    l->items = ni;
    l->cap = cap;
  }
  l->items[l->n++] = *it;
  return 0;
}

static void item_from_video(yt_item *it, const cJSON *v)
{
  const char *id = pstr(v, "id");
  snprintf(it->id, sizeof(it->id), "%s", id);
  snprintf(it->title, sizeof(it->title), "%s", pstr(v, "snippet.title"));
  snprintf(it->channel, sizeof(it->channel), "%s", pstr(v, "snippet.channelTitle"));
  snprintf(it->channel_id, sizeof(it->channel_id), "%s", pstr(v, "snippet.channelId"));
  snprintf(it->url, sizeof(it->url), "https://www.youtube.com/watch?v=%s", id);
  it->duration = ytapi_iso_duration(pstr(v, "contentDetails.duration"));
  const char *vc = pstr(v, "statistics.viewCount");
  it->views = *vc ? atoll(vc) : -1;
  const char *lb = pstr(v, "snippet.liveBroadcastContent");
  it->live = !strcmp(lb, "live") ? 1 : !strcmp(lb, "upcoming") ? 2 : 0;
}

/* Fill in durations, views and live state for a list of video ids (50 per call). */
static int details(ytapi *a, yt_list *l, char *err, size_t errlen, volatile int *cancel)
{
  int nreq = (l->n + 49) / 50;
  if (!nreq) return 0;
  req *r = calloc((size_t)nreq, sizeof(req));
  if (!r) return -1;
  for (int q = 0; q < nreq; q++) {
    size_t cap = 200 + 50 * 16;
    r[q].url = malloc(cap);
    int k = snprintf(r[q].url, cap, API "videos?part=snippet,contentDetails,statistics&maxResults=50&id=");
    for (int i = q * 50; i < l->n && i < q * 50 + 50; i++)
      k += snprintf(r[q].url + k, cap - (size_t)k, "%s%s", i > q * 50 ? "," : "", l->items[i].id);
  }
  int rc = fetch_all(a, r, nreq, err, errlen, cancel);
  if (rc == 0) {
    for (int q = 0; q < nreq; q++) {
      const cJSON *items = path(r[q].json, "items"), *v;
      cJSON_ArrayForEach(v, items) {
        const char *id = pstr(v, "id");
        for (int i = q * 50; i < l->n && i < q * 50 + 50; i++)
          if (!strcmp(l->items[i].id, id)) { item_from_video(&l->items[i], v); break; }
      }
    }
  }
  for (int q = 0; q < nreq; q++) { free(r[q].url); cJSON_Delete(r[q].json); }
  free(r);
  return rc;
}

/* Page through an API list (maxResults=50) until max items; calls cb per item. */
typedef void (*item_cb)(const cJSON *item, void *ctx);
static int paged(ytapi *a, const char *base, int max, item_cb cb, void *ctx, char *err, size_t errlen, volatile int *cancel)
{
  char token[256] = "", url[1200];
  int got = 0;
  do {
    snprintf(url, sizeof(url), "%s%s%s", base, token[0] ? "&pageToken=" : "", token);
    cJSON *j = get_one(a, url, err, errlen, cancel);
    if (!j) return got ? 0 : -1;
    const cJSON *items = path(j, "items"), *it;
    cJSON_ArrayForEach(it, items) { if (got < max) cb(it, ctx); got++; }
    snprintf(token, sizeof(token), "%s", pstr(j, "nextPageToken"));
    cJSON_Delete(j);
  } while (token[0] && got < max);
  return 0;
}

/* ---------- YouTube's TV API (after signing in as "YouTube on TV") ----------
 *
 * The same InnerTube API YouTube's TV app talks to, with the sign-in token. It
 * has what the Data API doesn't: home, watch history, watch later. Replies are
 * walked generically (lockupViewModel, tileRenderer, videoRenderer...), so a
 * layout change on YouTube's side moves things around without breaking us. */

#define TV_API "https://youtubei.googleapis.com/youtubei/v1/"
#define TV_CLIENT_VERSION "7.20260707.07.00"
#define TV_UA "Mozilla/5.0 (ChromiumStylePlatform) Cobalt/25.lts.30.1034943-gold (unlike Gecko), Unknown_TV_Unknown_0/Unknown (Unknown, Unknown)"
#define TV_PAGES 8              /* continuation pages followed per list */

static int tv_post_once(const char *token, const char *endpoint, const char *body, cJSON **out, volatile int *cancel)
{
  *out = NULL;
  char dir[] = "/tmp/yt-tv-XXXXXX";
  if (!mkdtemp(dir)) return -1;
  char cfg[64], data[64], res[64];
  snprintf(cfg, sizeof(cfg), "%s/curl.cfg", dir);
  snprintf(data, sizeof(data), "%s/body.json", dir);
  snprintf(res, sizeof(res), "%s/out.json", dir);
  int ok = 0;
  int fd = open(data, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd >= 0) { size_t l = strlen(body); ok = write(fd, body, l) == (ssize_t)l; close(fd); }
  fd = ok ? open(cfg, O_WRONLY | O_CREAT | O_TRUNC, 0600) : -1;
  FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
  if (!f) { if (fd >= 0) close(fd); unlink(data); rmdir(dir); return -1; }
  char hdr[2100], url[300], at[80];
  if (token) { snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s", token); cfg_quote(f, "header", hdr); }
  cfg_quote(f, "header", "Content-Type: application/json");
  cfg_quote(f, "header", "X-YouTube-Client-Name: 7");
  cfg_quote(f, "header", "X-YouTube-Client-Version: " TV_CLIENT_VERSION);
  cfg_quote(f, "user-agent", TV_UA);
  snprintf(at, sizeof(at), "@%s", data);
  cfg_quote(f, "data-binary", at);
  snprintf(url, sizeof(url), TV_API "%s?prettyPrint=false", endpoint);
  cfg_quote(f, "url", url);
  cfg_quote(f, "output", res);
  fclose(f);
  const char *argv[] = { yt_curl(), "-sS", "--max-time", "30", "--compressed", "--config", cfg, NULL };
  char *o = NULL;
  int rc = yt_exec_full(argv, 45, cancel, &o);
  free(o);
  FILE *jf = fopen(res, "r");
  if (jf) {
    fseek(jf, 0, SEEK_END);
    long len = ftell(jf);
    fseek(jf, 0, SEEK_SET);
    char *buf = len > 0 && len < (32 << 20) ? malloc((size_t)len + 1) : NULL;
    if (buf && fread(buf, 1, (size_t)len, jf) == (size_t)len) { buf[len] = 0; *out = cJSON_Parse(buf); }
    free(buf);
    fclose(jf);
  }
  unlink(res);
  unlink(data);
  unlink(cfg);
  rmdir(dir);
  return rc < 0 || !*out ? -1 : 0;
}

/* POST {context, ...fields} to a TV API endpoint; refresh the token and retry once on 401. */
static cJSON *tv_post(ytapi *a, const char *endpoint, cJSON *fields, char *err, size_t errlen, volatile int *cancel)
{
  cJSON *body = fields ? fields : cJSON_CreateObject();
  cJSON *ctx = cJSON_AddObjectToObject(body, "context");
  cJSON *cl = cJSON_AddObjectToObject(ctx, "client");
  cJSON_AddStringToObject(cl, "clientName", "TVHTML5");
  cJSON_AddStringToObject(cl, "clientVersion", TV_CLIENT_VERSION);
  cJSON_AddStringToObject(cl, "userAgent", TV_UA);
  cJSON_AddStringToObject(cl, "hl", "en");
  char *txt = cJSON_PrintUnformatted(body);
  cJSON_Delete(body);
  if (!txt) { snprintf(err, errlen, "out of memory"); return NULL; }
  cJSON *j = NULL;
  for (int attempt = 0; attempt < 2; attempt++) {
    char token[2048];
    if (access_token(a, token, sizeof(token), attempt > 0, err, errlen, cancel) != 0) break;
    cJSON_Delete(j);
    j = NULL;
    if (tv_post_once(token, endpoint, txt, &j, cancel) != 0) { snprintf(err, errlen, "Can't reach YouTube. Is the Pi online?"); break; }
    if (cancel && *cancel) { snprintf(err, errlen, "cancelled"); break; }
    int code = http_code(j);
    if (code == 401 && attempt == 0) continue;
    if (code) {
      const char *m = pstr(j, "error.message");
      if (code == 401 || code == 403) snprintf(err, errlen, "YouTube refused your sign-in (%d). Sign out and sign in again.", code);
      else snprintf(err, errlen, "YouTube: %s", *m ? m : "error");
      break;
    }
    free(txt);
    return j;
  }
  free(txt);
  cJSON_Delete(j);
  return NULL;
}

/* simpleText / runs[] / content: the text of a YouTube text object */
static void tv_text(const cJSON *t, char *out, size_t n)
{
  out[0] = 0;
  if (!t) return;
  if (cJSON_IsString(t)) { snprintf(out, n, "%s", t->valuestring); return; }
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(t, "simpleText");
  if (!cJSON_IsString(v)) v = cJSON_GetObjectItemCaseSensitive(t, "content");
  if (cJSON_IsString(v)) { snprintf(out, n, "%s", v->valuestring); return; }
  const cJSON *runs = cJSON_GetObjectItemCaseSensitive(t, "runs"), *r;
  size_t k = 0;
  cJSON_ArrayForEach(r, runs) {
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(r, "text");
    if (cJSON_IsString(x) && k < n) k += (size_t)snprintf(out + k, n - k, "%s", x->valuestring);
  }
}

/* "1:02:03" -> 3723; 0 if it isn't a duration */
static int tv_clock(const char *s)
{
  int total = 0, num = 0, colons = 0, digits = 0;
  for (const char *p = s; *p; p++) {
    if (isdigit((unsigned char)*p)) { num = num * 10 + (*p - '0'); digits++; }
    else if (*p == ':') { total = total * 60 + num; num = 0; colons++; }
    else return 0;
  }
  return colons && digits ? total * 60 + num : 0;
}

/* "539K views", "1.2M", "12,345 views" -> a number; -1 if none */
static long long tv_count(const char *s)
{
  while (*s && !isdigit((unsigned char)*s)) s++;
  if (!*s) return -1;
  double v = 0, frac = 0, scale = 1;
  int dot = 0;
  for (; *s; s++) {
    if (isdigit((unsigned char)*s)) { if (dot) { scale /= 10; frac += (*s - '0') * scale; } else v = v * 10 + (*s - '0'); }
    else if (*s == ',') continue;
    else if (*s == '.' && !dot) dot = 1;
    else break;
  }
  v += frac;
  while (*s == ' ') s++;
  if (*s == 'K' || *s == 'k' || !strncasecmp(s, "thousand", 8)) v *= 1e3;
  else if (*s == 'M' || !strncasecmp(s, "million", 7)) v *= 1e6;
  else if (*s == 'B' || !strncasecmp(s, "billion", 7)) v *= 1e9;
  return (long long)v;
}

/* the first string value named key anywhere under o (depth-first) */
static const char *tv_find(const cJSON *o, const char *key, const char *prefix)
{
  if (!o) return NULL;
  const cJSON *c;
  if (cJSON_IsObject(o)) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsString(v) && (!prefix || !strncmp(v->valuestring, prefix, strlen(prefix)))) return v->valuestring;
  }
  cJSON_ArrayForEach(c, o) {
    if (!cJSON_IsObject(c) && !cJSON_IsArray(c)) continue;
    const char *r = tv_find(c, key, prefix);
    if (r) return r;
  }
  return NULL;
}

static int tv_has_id(const yt_list *l, const char *id)
{
  for (int i = 0; i < l->n; i++) if (!strcmp(l->items[i].id, id)) return 1;
  return 0;
}

static void tv_finish(yt_list *l, yt_item *x, const char *type)
{
  if (!x->id[0] || !x->title[0]) return;
  x->views = x->views ? x->views : -1;
  if (strstr(type, "PLAYLIST") || strstr(type, "MIX")) {
    x->is_list = 1;
    snprintf(x->url, sizeof(x->url), "api:playlist:%s", x->id);
  } else if (strstr(type, "CHANNEL")) {
    x->is_list = 1;
    snprintf(x->channel_id, sizeof(x->channel_id), "%s", x->id);
    snprintf(x->url, sizeof(x->url), "https://www.youtube.com/channel/%s/videos", x->id);
  } else {
    if (strlen(x->id) != 11) return;            /* not a video id */
    snprintf(x->url, sizeof(x->url), "https://www.youtube.com/watch?v=%s", x->id);
  }
  if (!tv_has_id(l, x->id)) add_item(l, x);
}

/* the newer TV layout */
static void tv_lockup(const cJSON *v, yt_list *l)
{
  yt_item x;
  memset(&x, 0, sizeof(x));
  snprintf(x.id, sizeof(x.id), "%s", pstr(v, "contentId"));
  const char *type = pstr(v, "contentType");
  const cJSON *md = path(v, "metadata.lockupMetadataViewModel");
  tv_text(path(md, "title"), x.title, sizeof(x.title));
  const cJSON *rows = path(md, "metadata.contentMetadataViewModel.metadataRows"), *row;
  int part_no = 0;
  cJSON_ArrayForEach(row, rows) {
    const cJSON *parts = cJSON_GetObjectItemCaseSensitive(row, "metadataParts"), *p;
    cJSON_ArrayForEach(p, parts) {
      char t[128];
      tv_text(cJSON_GetObjectItemCaseSensitive(p, "text"), t, sizeof(t));
      const char *acc = pstr(p, "accessibilityLabel");
      if (part_no == 0 && t[0]) snprintf(x.channel, sizeof(x.channel), "%s", t);
      else if (strstr(acc, "view") || strstr(t, "view")) x.views = tv_count(*acc ? acc : t);
      part_no++;
    }
  }
  const char *cid = tv_find(v, "browseId", "UC");
  if (cid) snprintf(x.channel_id, sizeof(x.channel_id), "%s", cid);
  const char *badge = tv_find(path(v, "contentImage"), "text", NULL);
  if (badge) {
    x.duration = tv_clock(badge);
    if (!strcasecmp(badge, "LIVE")) x.live = 1;
  }
  const char *style = tv_find(path(v, "contentImage"), "badgeStyle", NULL);
  if (style && strstr(style, "LIVE")) x.live = 1;
  if (!*type) type = "VIDEO";
  if (strstr(type, "SHORT") || tv_find(v, "reelWatchEndpoint", NULL)) x.is_short = 1;
  tv_finish(l, &x, type);
}

/* the older TV layout */
static void tv_tile(const cJSON *v, yt_list *l)
{
  yt_item x;
  memset(&x, 0, sizeof(x));
  snprintf(x.id, sizeof(x.id), "%s", pstr(v, "contentId"));
  const char *type = pstr(v, "contentType");
  tv_text(path(v, "metadata.tileMetadataRenderer.title"), x.title, sizeof(x.title));
  const cJSON *lines = path(v, "metadata.tileMetadataRenderer.lines"), *ln;
  int part_no = 0;
  cJSON_ArrayForEach(ln, lines) {
    const cJSON *items = path(ln, "lineRenderer.items"), *li;
    cJSON_ArrayForEach(li, items) {
      char t[128];
      tv_text(path(li, "lineItemRenderer.text"), t, sizeof(t));
      if (!t[0] || !strcmp(t, " • ") || !strcmp(t, "•")) continue;
      if (part_no == 0) snprintf(x.channel, sizeof(x.channel), "%s", t);
      else if (strstr(t, "view")) x.views = tv_count(t);
      part_no++;
    }
  }
  const cJSON *o;
  cJSON_ArrayForEach(o, path(v, "header.tileHeaderRenderer.thumbnailOverlays")) {
    const cJSON *ts = cJSON_GetObjectItemCaseSensitive(o, "thumbnailOverlayTimeStatusRenderer");
    if (!ts) continue;
    char t[32];
    tv_text(cJSON_GetObjectItemCaseSensitive(ts, "text"), t, sizeof(t));
    x.duration = tv_clock(t);
    if (strstr(pstr(ts, "style"), "LIVE")) x.live = 1;
  }
  const char *cid = tv_find(v, "browseId", "UC");
  if (cid) snprintf(x.channel_id, sizeof(x.channel_id), "%s", cid);
  if (!x.id[0]) {
    const char *vid = tv_find(path(v, "onSelectCommand"), "videoId", NULL);
    if (vid) snprintf(x.id, sizeof(x.id), "%s", vid);
  }
  if (!*type) type = "VIDEO";
  if (strstr(type, "SHORT") || tv_find(v, "reelWatchEndpoint", NULL)) x.is_short = 1;
  tv_finish(l, &x, type);
}

/* web-style renderers, in case YouTube sends those */
static void tv_video(const cJSON *v, yt_list *l)
{
  yt_item x;
  memset(&x, 0, sizeof(x));
  snprintf(x.id, sizeof(x.id), "%s", pstr(v, "videoId"));
  tv_text(cJSON_GetObjectItemCaseSensitive(v, "title"), x.title, sizeof(x.title));
  tv_text(cJSON_GetObjectItemCaseSensitive(v, "shortBylineText"), x.channel, sizeof(x.channel));
  if (!x.channel[0]) tv_text(cJSON_GetObjectItemCaseSensitive(v, "longBylineText"), x.channel, sizeof(x.channel));
  char t[64];
  tv_text(cJSON_GetObjectItemCaseSensitive(v, "lengthText"), t, sizeof(t));
  x.duration = tv_clock(t);
  tv_text(cJSON_GetObjectItemCaseSensitive(v, "viewCountText"), t, sizeof(t));
  if (t[0]) x.views = tv_count(t);
  const char *cid = tv_find(v, "browseId", "UC");
  if (cid) snprintf(x.channel_id, sizeof(x.channel_id), "%s", cid);
  if (tv_find(v, "reelWatchEndpoint", NULL)) x.is_short = 1;
  tv_finish(l, &x, "VIDEO");
}

/* Collect items, and the continuation token nearest the top (the list's own,
 * not a shelf's) */
static void tv_walk(const cJSON *o, int depth, yt_list *l, char *cont, size_t cn, int *cont_depth)
{
  if (!o || depth > 120) return;
  if (cJSON_IsObject(o)) {
    const cJSON *v;
    if ((v = cJSON_GetObjectItemCaseSensitive(o, "lockupViewModel"))) { tv_lockup(v, l); return; }
    if ((v = cJSON_GetObjectItemCaseSensitive(o, "tileRenderer"))) { tv_tile(v, l); return; }
    static const char *const vr[] = { "videoRenderer", "gridVideoRenderer", "compactVideoRenderer",
                                      "playlistVideoRenderer", "playlistPanelVideoRenderer", NULL };
    for (int i = 0; vr[i]; i++)
      if ((v = cJSON_GetObjectItemCaseSensitive(o, vr[i]))) { tv_video(v, l); return; }
    const char *tok = NULL;
    if ((v = cJSON_GetObjectItemCaseSensitive(o, "nextContinuationData"))) tok = pstr(v, "continuation");
    else if ((v = cJSON_GetObjectItemCaseSensitive(o, "continuationCommand"))) tok = pstr(v, "token");
    if (tok && *tok && depth < *cont_depth) { snprintf(cont, cn, "%s", tok); *cont_depth = depth; }
  }
  const cJSON *c;
  cJSON_ArrayForEach(c, o) {
    if (cJSON_IsObject(c) || cJSON_IsArray(c)) {
      const char *k = c->string;
      if (k && (!strcmp(k, "menu") || !strcmp(k, "onLongPress") || !strcmp(k, "showMenuCommand") ||
                !strcmp(k, "frameworkUpdates"))) continue;
      tv_walk(c, depth + 1, l, cont, cn, cont_depth);
    }
  }
}

int ytapi_tv_parse(const char *json, yt_list *out, char *cont, size_t cn)
{
  if (cont && cn) cont[0] = 0;
  cJSON *j = cJSON_Parse(json);
  if (!j) return -1;
  char tok[2048] = "";
  int depth = 1 << 30;
  tv_walk(j, 0, out, tok, sizeof(tok), &depth);
  if (cont && cn) snprintf(cont, cn, "%s", tok);
  cJSON_Delete(j);
  return 0;
}

/* A browse id's items, following continuations up to max items. */
static int tv_browse(ytapi *a, const char *browse_id, int max, yt_list *out, char *err, size_t errlen, volatile int *cancel)
{
  char cont[2048] = "";
  for (int page = 0; page < TV_PAGES && out->n < max; page++) {
    cJSON *f = cJSON_CreateObject();
    if (page == 0) cJSON_AddStringToObject(f, "browseId", browse_id);
    else cJSON_AddStringToObject(f, "continuation", cont);
    cJSON *j = tv_post(a, "browse", f, err, errlen, cancel);
    if (!j) return page ? 0 : -1;
    int before = out->n, depth = 1 << 30;
    cont[0] = 0;
    tv_walk(j, 0, out, cont, sizeof(cont), &depth);
    cJSON_Delete(j);
    if (!cont[0] || out->n == before) break;
  }
  return 0;
}

static int tv_build(ytapi *a, const char *src, yt_list *out, char *err, size_t errlen, volatile int *cancel)
{
  static const struct { const char *src, *browse; int lists_only; } map[] = {
    { "api:home", "FEwhat_to_watch", 0 },
    { "api:subs", "FEsubscriptions", 0 },
    { "api:history", "FEhistory", 0 },
    { "api:wl", "VLWL", 0 },
    { "api:liked", "VLLL", 0 },
    { "api:playlists", "FEplaylist_aggregation", 1 },
    { "api:channels", "FEchannels", 1 },
  };
  for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
    if (strcmp(src, map[i].src)) continue;
    int rc = tv_browse(a, map[i].browse, LIST_MAX, out, err, errlen, cancel);
    if (map[i].lists_only) {                      /* keep the playlists / channels */
      int k = 0;
      for (int n = 0; n < out->n; n++) if (out->items[n].is_list) out->items[k++] = out->items[n];
      out->n = k;
      if (rc == 0 && !out->n && !strcmp(src, "api:playlists")) {     /* older layout: the library page */
        rc = tv_browse(a, "FEmy_youtube", LIST_MAX, out, err, errlen, cancel);
        k = 0;
        for (int n = 0; n < out->n; n++) if (out->items[n].is_list && out->items[n].url[0] == 'a') out->items[k++] = out->items[n];
        out->n = k;
      }
    }
    if (rc == 0 && !out->n) snprintf(err, errlen, "Nothing here yet.");
    return rc == 0 && out->n ? 0 : -1;
  }
  if (!strncmp(src, "api:playlist:", 13)) {
    char id[140];
    snprintf(id, sizeof(id), "VL%s", src + 13);
    for (char *p = id; *p; p++) if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-') { *p = 0; break; }
    int rc = tv_browse(a, id, LIST_MAX, out, err, errlen, cancel);
    if (rc == 0 && !out->n) { snprintf(err, errlen, "This playlist is empty."); return -1; }
    return rc;
  }
  snprintf(err, errlen, "unknown list %s", src);
  return -1;
}

static int tv_account(ytapi *a, char *name, size_t n, char *err, size_t errlen, volatile int *cancel)
{
  cJSON *j = tv_post(a, "account/accounts_list", NULL, err, errlen, cancel);
  if (!j) return -1;
  /* the selected account's name */
  const cJSON *stack[64];
  int sp = 0;
  stack[sp++] = j;
  name[0] = 0;
  while (sp && !name[0]) {
    const cJSON *o = stack[--sp], *c;
    const cJSON *an = cJSON_IsObject(o) ? cJSON_GetObjectItemCaseSensitive(o, "accountName") : NULL;
    if (an) tv_text(an, name, n);
    cJSON_ArrayForEach(c, o) if ((cJSON_IsObject(c) || cJSON_IsArray(c)) && sp < 64) stack[sp++] = c;
  }
  if (!name[0]) snprintf(name, n, "your YouTube account");
  cJSON_Delete(j);
  return 0;
}

/* ---------- sources ---------- */

typedef struct { yt_list *l; } lctx;

static void sub_cb(const cJSON *it, void *ctx)
{
  yt_item x;
  memset(&x, 0, sizeof(x));
  const char *cid = pstr(it, "snippet.resourceId.channelId");
  if (!*cid) return;
  snprintf(x.id, sizeof(x.id), "%s", cid);
  snprintf(x.title, sizeof(x.title), "%s", pstr(it, "snippet.title"));
  snprintf(x.channel, sizeof(x.channel), "%s", pstr(it, "snippet.title"));
  snprintf(x.channel_id, sizeof(x.channel_id), "%s", cid);
  snprintf(x.url, sizeof(x.url), "https://www.youtube.com/channel/%s/videos", cid);
  x.views = -1;
  x.is_list = 1;
  add_item(((lctx *)ctx)->l, &x);
}

static void video_cb(const cJSON *it, void *ctx)
{
  yt_item x;
  memset(&x, 0, sizeof(x));
  item_from_video(&x, it);
  if (x.id[0]) add_item(((lctx *)ctx)->l, &x);
}

static void playlist_cb(const cJSON *it, void *ctx)
{
  yt_item x;
  memset(&x, 0, sizeof(x));
  const char *id = pstr(it, "id");
  snprintf(x.id, sizeof(x.id), "%s", id);
  snprintf(x.title, sizeof(x.title), "%s", pstr(it, "snippet.title"));
  snprintf(x.channel, sizeof(x.channel), "%s", pstr(it, "snippet.channelTitle"));
  snprintf(x.url, sizeof(x.url), "api:playlist:%s", id);
  const cJSON *c = path(it, "contentDetails.itemCount");
  x.views = -1;
  x.duration = 0;
  if (cJSON_IsNumber(c)) snprintf(x.channel, sizeof(x.channel), "%d videos", c->valueint);
  x.is_list = 1;
  add_item(((lctx *)ctx)->l, &x);
}

static void plitem_cb(const cJSON *it, void *ctx)
{
  const char *vid = pstr(it, "contentDetails.videoId");
  const char *title = pstr(it, "snippet.title");
  if (!*vid || !strcmp(title, "Private video") || !strcmp(title, "Deleted video")) return;
  yt_item x;
  memset(&x, 0, sizeof(x));
  snprintf(x.id, sizeof(x.id), "%s", vid);
  snprintf(x.title, sizeof(x.title), "%s", title);
  snprintf(x.channel, sizeof(x.channel), "%s", pstr(it, "snippet.videoOwnerChannelTitle"));
  snprintf(x.channel_id, sizeof(x.channel_id), "%s", pstr(it, "snippet.videoOwnerChannelId"));
  snprintf(x.url, sizeof(x.url), "https://www.youtube.com/watch?v=%s", vid);
  x.views = -1;
  add_item(((lctx *)ctx)->l, &x);
}

typedef struct { yt_item it; char published[32]; } feed_entry;

static int by_date_desc(const void *a, const void *b)
{
  return strcmp(((const feed_entry *)b)->published, ((const feed_entry *)a)->published);
}

/* Newest uploads of every subscribed channel, newest first. */
static int build_feed(ytapi *a, yt_list *out, char *err, size_t errlen, volatile int *cancel)
{
  yt_list subs = { 0 };
  lctx c = { &subs };
  if (paged(a, API "subscriptions?part=snippet&mine=true&maxResults=50&order=relevance", MAX_SUBS, sub_cb, &c,
            err, errlen, cancel) != 0) return -1;
  if (!subs.n) { snprintf(err, errlen, "You don't subscribe to any channels yet."); yt_list_free(&subs); return -1; }
  req *r = calloc((size_t)subs.n, sizeof(req));
  if (!r) { yt_list_free(&subs); return -1; }
  for (int i = 0; i < subs.n; i++) {
    r[i].url = malloc(300);
    /* a channel's uploads playlist is its id with UC changed to UU */
    snprintf(r[i].url, 300, API "playlistItems?part=snippet,contentDetails&maxResults=%d&playlistId=UU%s",
             PER_CHANNEL, subs.items[i].channel_id + 2);
  }
  int rc = fetch_all(a, r, subs.n, err, errlen, cancel);
  feed_entry *all = NULL;
  int nall = 0, cap = 0;
  if (rc == 0) {
    for (int i = 0; i < subs.n; i++) {
      const cJSON *items = path(r[i].json, "items"), *it;
      cJSON_ArrayForEach(it, items) {
        const char *vid = pstr(it, "contentDetails.videoId");
        const char *title = pstr(it, "snippet.title");
        if (!*vid || !strcmp(title, "Private video") || !strcmp(title, "Deleted video")) continue;
        if (nall == cap) {
          cap = cap ? cap * 2 : 256;
          feed_entry *na = realloc(all, sizeof(feed_entry) * (size_t)cap);
          if (!na) break;
          all = na;
        }
        feed_entry *e = &all[nall++];
        memset(e, 0, sizeof(*e));
        snprintf(e->it.id, sizeof(e->it.id), "%s", vid);
        snprintf(e->it.title, sizeof(e->it.title), "%s", title);
        snprintf(e->it.channel, sizeof(e->it.channel), "%s", subs.items[i].title);
        snprintf(e->it.channel_id, sizeof(e->it.channel_id), "%s", subs.items[i].channel_id);
        snprintf(e->it.url, sizeof(e->it.url), "https://www.youtube.com/watch?v=%s", vid);
        e->it.views = -1;
        const char *pub = pstr(it, "contentDetails.videoPublishedAt");
        snprintf(e->published, sizeof(e->published), "%s", *pub ? pub : pstr(it, "snippet.publishedAt"));
      }
    }
  }
  for (int i = 0; i < subs.n; i++) { free(r[i].url); cJSON_Delete(r[i].json); }
  free(r);
  yt_list_free(&subs);
  if (rc != 0) { free(all); return -1; }
  if (nall > 1) qsort(all, (size_t)nall, sizeof(feed_entry), by_date_desc);
  for (int i = 0; i < nall && out->n < FEED_MAX; i++) add_item(out, &all[i].it);
  free(all);
  details(a, out, err, errlen, cancel);           /* durations: nice to have */
  return 0;
}

int ytapi_is_source(const char *s) { return s && !strncmp(s, "api:", 4); }

int ytapi_supports(ytapi *a, const char *s)
{
  if (!a || !ytapi_is_source(s)) return 0;
  if (a->client.tv) return 1;
  return strcmp(s, "api:home") && strcmp(s, "api:history") && strcmp(s, "api:wl");
}

int ytapi_is_tv(ytapi *a) { return a && a->client.tv; }

static int build(ytapi *a, const char *src, yt_list *out, char *err, size_t errlen, volatile int *cancel)
{
  lctx c = { out };
  if (a->client.tv) return tv_build(a, src, out, err, errlen, cancel);
  if (!strcmp(src, "api:subs")) return build_feed(a, out, err, errlen, cancel);
  if (!strcmp(src, "api:channels"))
    return paged(a, API "subscriptions?part=snippet&mine=true&maxResults=50&order=alphabetical", MAX_SUBS, sub_cb, &c,
                 err, errlen, cancel);
  if (!strcmp(src, "api:liked"))
    return paged(a, API "videos?part=snippet,contentDetails,statistics&myRating=like&maxResults=50", LIST_MAX,
                 video_cb, &c, err, errlen, cancel);
  if (!strcmp(src, "api:playlists"))
    return paged(a, API "playlists?part=snippet,contentDetails&mine=true&maxResults=50", LIST_MAX, playlist_cb, &c,
                 err, errlen, cancel);
  if (!strncmp(src, "api:playlist:", 13)) {
    char base[400], id[128];
    snprintf(id, sizeof(id), "%s", src + 13);
    for (char *p = id; *p; p++) if (!isalnum((unsigned char)*p) && *p != '_' && *p != '-') { *p = 0; break; }
    snprintf(base, sizeof(base), API "playlistItems?part=snippet,contentDetails&maxResults=50&playlistId=%s", id);
    if (paged(a, base, LIST_MAX, plitem_cb, &c, err, errlen, cancel) != 0) return -1;
    details(a, out, err, errlen, cancel);
    return 0;
  }
  snprintf(err, errlen, "unknown list %s", src);
  return -1;
}

int ytapi_list(ytapi *a, const char *source, int first, int last, yt_list *out, char *err, size_t errlen,
               volatile int *cancel)
{
  memset(out, 0, sizeof(*out));
  if (!ytapi_signed_in(a)) { snprintf(err, errlen, "Sign in with Google first (Sign-in and help)"); return -1; }
  if (first < 1) first = 1;
  /* a cached whole list? */
  yt_list full = { 0 };
  int have = 0;
  pthread_mutex_lock(&a->mu);
  for (int i = 0; i < NCACHE; i++)
    if (!strcmp(a->cache[i].source, source) && time(NULL) - a->cache[i].at < CACHE_SECONDS) {
      for (int k = first - 1; k < a->cache[i].list.n && k < last; k++) add_item(out, &a->cache[i].list.items[k]);
      have = 1;
      break;
    }
  pthread_mutex_unlock(&a->mu);
  if (have) return 0;
  if (first > 1) return 0;                          /* asked for more of a list that's gone: nothing */
  if (build(a, source, &full, err, errlen, cancel) != 0) { yt_list_free(&full); return -1; }
  for (int k = 0; k < full.n && k < last; k++) add_item(out, &full.items[k]);
  pthread_mutex_lock(&a->mu);
  int slot = 0;
  for (int i = 0; i < NCACHE; i++) {
    if (!strcmp(a->cache[i].source, source)) { slot = i; break; }
    if (a->cache[i].at < a->cache[slot].at) slot = i;
  }
  yt_list_free(&a->cache[slot].list);
  snprintf(a->cache[slot].source, sizeof(a->cache[slot].source), "%s", source);
  a->cache[slot].at = time(NULL);
  a->cache[slot].list = full;
  pthread_mutex_unlock(&a->mu);
  return 0;
}

void ytapi_flush(ytapi *a, const char *source)
{
  if (!a) return;
  pthread_mutex_lock(&a->mu);
  for (int i = 0; i < NCACHE; i++)
    if (!source || !strcmp(a->cache[i].source, source)) { yt_list_free(&a->cache[i].list); a->cache[i].source[0] = 0; a->cache[i].at = 0; }
  pthread_mutex_unlock(&a->mu);
}

int ytapi_account(ytapi *a, char *name, size_t n, char *err, size_t errlen, volatile int *cancel)
{
  name[0] = 0;
  if (a->client.tv) return tv_account(a, name, n, err, errlen, cancel);
  cJSON *j = get_one(a, API "channels?part=snippet&mine=true", err, errlen, cancel);
  if (!j) return -1;
  const cJSON *items = path(j, "items");
  const cJSON *first = cJSON_GetArrayItem(items, 0);
  snprintf(name, n, "%s", first ? pstr(first, "snippet.title") : "your Google account");
  cJSON_Delete(j);
  return 0;
}
