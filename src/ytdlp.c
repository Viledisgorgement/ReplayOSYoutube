#define _GNU_SOURCE
#include "ytdlp.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#define SEP "\x1f"
#define MAX_OUT (16 << 20)

const char *const YT_ITEM_TEMPLATE =
  "%(id|)s" SEP "%(title|)s" SEP "%(channel,uploader|)s" SEP "%(channel_id|)s" SEP
  "%(duration|)s" SEP "%(view_count|)s" SEP "%(live_status|)s" SEP "%(ie_key|)s" SEP "%(url|)s";

const char *const YT_STREAM_TEMPLATE =
  "%(title|)s" SEP "%(channel,uploader|)s" SEP "%(channel_id|)s" SEP "%(duration|)s" SEP
  "%(live_status|)s" SEP "%(requested_formats.0.url,url|)s" SEP "%(requested_formats.1.url|)s" SEP
  "%(requested_formats.0.http_headers,http_headers|)j" SEP
  "%(requested_formats.0.height,height|)s";

void yt_format_for(int h, char *out, size_t n)
{
  if (h <= 0) h = 480;
  /* H.264 + AAC first: cheapest to decode in software on the Pi; then anything
   * but AV1 with separate sound; then a single stream (live streams are those) */
  snprintf(out, n,
           "bv*[height<=%d][vcodec^=avc1]+ba[acodec^=mp4a]/"
           "bv*[height<=%d][vcodec!^=av01]+ba/"
           "b[height<=%d]/bv*[height<=%d]+ba/"
           "wv*+ba/w",
           h, h, h, h);
}

/* ---------- running yt-dlp ---------- */

typedef struct { char *buf; size_t len, cap; } sbuf;

static int sbuf_add(sbuf *b, const char *d, size_t n)
{
  if (b->len + n + 1 > b->cap) {
    size_t cap = b->cap ? b->cap * 2 : 16384;
    while (cap < b->len + n + 1) cap *= 2;
    if (cap > MAX_OUT) return -1;
    char *nb = realloc(b->buf, cap);
    if (!nb) return -1;
    b->buf = nb;
    b->cap = cap;
  }
  memcpy(b->buf + b->len, d, n);
  b->len += n;
  b->buf[b->len] = 0;
  return 0;
}

static double now_s(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int file_exists(const char *p) { struct stat st; return p && *p && stat(p, &st) == 0; }

/* The child's environment: ours, with yt-dlp's cache and Deno's folder on PATH. */
static char **child_env(const yt_env *env)
{
  int n = 0;
  while (environ && environ[n]) n++;
  char **e = calloc((size_t)n + 5, sizeof(char *));
  if (!e) return NULL;
  int k = 0;
  char *path = NULL;
  for (int i = 0; i < n; i++) {
    if (!strncmp(environ[i], "PATH=", 5)) { path = environ[i] + 5; continue; }
    if (!strncmp(environ[i], "XDG_CACHE_HOME=", 15) && env->cache[0]) continue;
    if (!strncmp(environ[i], "TMPDIR=", 7) && env->tmpdir[0]) continue;
    e[k++] = strdup(environ[i]);
  }
  char dir[512] = "";
  if (env->deno[0]) {
    snprintf(dir, sizeof(dir), "%s", env->deno);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0; else dir[0] = 0;
  }
  size_t pl = strlen(dir) + strlen(path ? path : "/usr/local/bin:/usr/bin:/bin") + 16;
  e[k] = malloc(pl);
  if (e[k]) snprintf(e[k++], pl, "PATH=%s%s%s", dir, dir[0] ? ":" : "", path ? path : "/usr/local/bin:/usr/bin:/bin");
  if (env->cache[0]) {
    size_t cl = strlen(env->cache) + 32;
    e[k] = malloc(cl);
    if (e[k]) snprintf(e[k++], cl, "XDG_CACHE_HOME=%s", env->cache);
  }
  if (env->tmpdir[0]) {
    size_t tl = strlen(env->tmpdir) + 16;
    e[k] = malloc(tl);
    if (e[k]) snprintf(e[k++], tl, "TMPDIR=%s", env->tmpdir);
  }
  e[k] = NULL;
  return e;
}

static void free_env(char **e)
{
  for (int i = 0; e && e[i]; i++) free(e[i]);
  free(e);
}

/* Run argv; collect stdout and stderr. Returns the exit status, or -1 when it
 * couldn't start, was cancelled or timed out (err says which). */
static int run(const yt_env *env, const yt_ctl *ctl, char *const argv[], sbuf *out, sbuf *errb,
               char *err, size_t errlen)
{
  int po[2], pe[2];
  if (pipe2(po, O_CLOEXEC) < 0) { snprintf(err, errlen, "pipe: %s", strerror(errno)); return -1; }
  if (pipe2(pe, O_CLOEXEC) < 0) { close(po[0]); close(po[1]); snprintf(err, errlen, "pipe: %s", strerror(errno)); return -1; }
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_adddup2(&fa, po[1], 1);
  posix_spawn_file_actions_adddup2(&fa, pe[1], 2);
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
  posix_spawn_file_actions_addclosefrom_np(&fa, 3);  /* none of the frontend's files */
#endif
  posix_spawnattr_t at;
  posix_spawnattr_init(&at);
  /* its own process group, so a cancel also stops what yt-dlp started */
  posix_spawnattr_setpgroup(&at, 0);
  sigset_t def;
  sigemptyset(&def);
  sigaddset(&def, SIGPIPE);
  sigaddset(&def, SIGCHLD);
  sigaddset(&def, SIGTERM);
  sigaddset(&def, SIGINT);
  posix_spawnattr_setsigdefault(&at, &def);
  sigset_t none;
  sigemptyset(&none);
  posix_spawnattr_setsigmask(&at, &none);
  posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);
  char **e = child_env(env);
  pid_t pid;
  int r = posix_spawn(&pid, argv[0], &fa, &at, argv, e ? e : environ);
  free_env(e);
  posix_spawn_file_actions_destroy(&fa);
  posix_spawnattr_destroy(&at);
  close(po[1]);
  close(pe[1]);
  if (r != 0) {
    close(po[0]);
    close(pe[0]);
    snprintf(err, errlen, "can't run %s: %s", argv[0], strerror(r));
    return -1;
  }

  double deadline = now_s() + (ctl && ctl->timeout_s > 0 ? ctl->timeout_s : 90);
  struct pollfd fds[2] = { { po[0], POLLIN, 0 }, { pe[0], POLLIN, 0 } };
  int open_fds = 2, killed = 0;
  char buf[16384];
  while (open_fds > 0) {
    if (!killed && ((ctl && ctl->cancel && *ctl->cancel) || now_s() > deadline)) {
      killed = (ctl && ctl->cancel && *ctl->cancel) ? 1 : 2;
      kill(-pid, SIGKILL);
      kill(pid, SIGKILL);
    }
    int pr = poll(fds, 2, 100);
    if (pr < 0 && errno != EINTR) break;
    for (int i = 0; i < 2; i++) {
      if (fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
      ssize_t n = read(fds[i].fd, buf, sizeof(buf));
      if (n > 0) {
        if (sbuf_add(i == 0 ? out : errb, buf, (size_t)n) < 0 && !killed) {
          killed = 3;
          kill(-pid, SIGKILL);
        }
      } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
        close(fds[i].fd);
        fds[i].fd = -1;
        open_fds--;
      }
    }
  }
  if (fds[0].fd >= 0) close(fds[0].fd);
  if (fds[1].fd >= 0) close(fds[1].fd);
  int status = 0;
  pid_t w;
  do { w = waitpid(pid, &status, 0); } while (w < 0 && errno == EINTR);
  if (killed == 1) { snprintf(err, errlen, "cancelled"); return -1; }
  if (killed == 2) { snprintf(err, errlen, "YouTube took too long to answer"); return -1; }
  if (killed == 3) { snprintf(err, errlen, "too much output from yt-dlp"); return -1; }
  if (w < 0) return 0;                       /* SIGCHLD ignored by the frontend: no status */
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return 128;
}

/* Common leading arguments. Returns the count; strings live in env/static. */
static int base_args(const yt_env *env, const char **a, char *jsr, size_t jsrn)
{
  int n = 0;
  a[n++] = env->ytdlp;
  a[n++] = "--ignore-config";
  a[n++] = "--no-warnings";
  a[n++] = "--no-progress";
  a[n++] = "--encoding";
  a[n++] = "utf-8";
  if (env->cookies[0] && file_exists(env->cookies)) {
    a[n++] = "--cookies";
    a[n++] = env->cookies;
  }
  if (env->deno[0] && file_exists(env->deno)) {
    snprintf(jsr, jsrn, "deno:%s", env->deno);
    a[n++] = "--js-runtimes";
    a[n++] = jsr;
  }
  if (!env->cache[0]) a[n++] = "--no-cache-dir";
  return n;
}

/* ---------- parsing ---------- */

/* Split on 0x1f; returns the number of fields. */
static int split(char *line, char **f, int max)
{
  int n = 0;
  char *s = line;
  while (n < max) {
    f[n++] = s;
    char *e = strchr(s, 0x1f);
    if (!e) break;
    *e = 0;
    s = e + 1;
  }
  return n;
}

static void copy(char *dst, size_t n, const char *src)
{
  if (!src || !strcmp(src, "NA")) src = "";
  snprintf(dst, n, "%s", src);
}

static long long num(const char *s)
{
  if (!s || !*s || !strcmp(s, "NA")) return -1;
  char *e;
  double v = strtod(s, &e);
  return e == s ? -1 : (long long)(v + 0.5);
}

static int live_code(const char *s)
{
  if (!s) return 0;
  if (!strcmp(s, "is_live")) return 1;
  if (!strcmp(s, "is_upcoming")) return 2;
  return 0;
}

int yt_parse_item(char *line, yt_item *it)
{
  char *f[9] = { 0 };
  memset(it, 0, sizeof(*it));
  int n = split(line, f, 9);
  if (n < 9) return -1;
  copy(it->id, sizeof(it->id), f[0]);
  copy(it->title, sizeof(it->title), f[1]);
  copy(it->channel, sizeof(it->channel), f[2]);
  copy(it->channel_id, sizeof(it->channel_id), f[3]);
  long long d = num(f[4]);
  it->duration = d > 0 ? (int)d : 0;
  it->views = num(f[5]);
  it->live = live_code(f[6]);
  copy(it->url, sizeof(it->url), f[8]);
  /* a playlist or channel (YoutubeTab) rather than a single video */
  it->is_list = !strcmp(f[7], "YoutubeTab") ||
                (strstr(it->url, "list=") && !strstr(it->url, "watch?")) ||
                strstr(it->url, "/channel/") || strstr(it->url, "/@");
  it->is_short = !it->is_list && strstr(it->url, "/shorts/") != NULL;
  if (!it->id[0]) return -1;
  if (!it->url[0] && !it->is_list)
    snprintf(it->url, sizeof(it->url), "https://www.youtube.com/watch?v=%s", it->id);
  return 0;
}

static char *dup_or_null(const char *s)
{
  if (!s || !*s || !strcmp(s, "NA")) return NULL;
  return strdup(s);
}

/* "User-Agent": "..." out of yt-dlp's JSON header dict (no escapes in practice;
 * a \" ends the value early, which only shortens the agent string). */
static char *header_value(const char *json, const char *key)
{
  if (!json) return NULL;
  char pat[64];
  snprintf(pat, sizeof(pat), "\"%s\": \"", key);
  const char *p = strstr(json, pat);
  if (!p) return NULL;
  p += strlen(pat);
  const char *e = strchr(p, '"');
  if (!e || e == p) return NULL;
  return strndup(p, (size_t)(e - p));
}

int yt_parse_stream(char *line, yt_stream *s)
{
  char *f[9] = { 0 };
  memset(s, 0, sizeof(*s));
  int n = split(line, f, 9);
  if (n < 9) return -1;
  copy(s->title, sizeof(s->title), f[0]);
  copy(s->channel, sizeof(s->channel), f[1]);
  copy(s->channel_id, sizeof(s->channel_id), f[2]);
  long long d = num(f[3]);
  s->duration = d > 0 ? (double)d : 0;
  s->live = live_code(f[4]);
  s->video_url = dup_or_null(f[5]);
  s->audio_url = dup_or_null(f[6]);
  s->user_agent = header_value(f[7], "User-Agent");
  long long h = num(f[8]);
  s->height = h > 0 ? (int)h : 0;
  return s->video_url ? 0 : -1;
}

void yt_friendly_error(const char *text, char *err, size_t errlen)
{
  const char *e = NULL;
  /* the last "ERROR:" line is the one that matters */
  for (const char *p = text; p && (p = strstr(p, "ERROR:")); p++) e = p;
  if (!text || !*text) { snprintf(err, errlen, "yt-dlp stopped without saying why"); return; }
  struct { const char *needle, *msg; } map[] = {
    { "cookies are no longer valid", "Your YouTube sign-in expired. Run \"Get YouTube Cookies\" on your PC again." },
    { "Sign in to confirm you", "YouTube wants you signed in. Run \"Get YouTube Cookies\" on your PC (Sign in and help)." },
    { "Sign in to confirm your age", "Age-restricted: sign in first (run the PC helper)." },
    { "age-restricted", "Age-restricted: sign in first (run the PC helper)." },
    { "Private video", "This video is private." },
    { "members-only", "This video is for channel members only." },
    { "Join this channel", "This video is for channel members only." },
    { "Video unavailable", "This video isn't available." },
    { "not available in your country", "This video isn't available in your country." },
    { "This live event will begin", "This live stream hasn't started yet." },
    { "Premieres in", "This premiere hasn't started yet." },
    { "HTTP Error 429", "YouTube says: too many requests. Wait a while and try again." },
    { "Unable to download API page", "Can't reach YouTube. Is the Pi online?" },
    { "Failed to resolve", "Can't reach YouTube. Is the Pi online?" },
    { "Temporary failure in name resolution", "Can't reach YouTube. Is the Pi online?" },
    { "Network is unreachable", "Can't reach YouTube. Is the Pi online?" },
    { "Requested format is not available", "No playable format for this video." },
    { "n challenge", "YouTube changed something. Update yt-dlp (Extra menu)." },
    { "JavaScript runtime", "Deno is missing. Run the installer again." },
    { "The playlist does not exist", "That list is empty or needs you signed in." },
    { "Got error: ", NULL },
  };
  for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
    if (map[i].msg && strstr(text, map[i].needle)) { snprintf(err, errlen, "%s", map[i].msg); return; }
  if (strstr(text, ":ytsubs") || strstr(text, ":ythistory") || strstr(text, "login required") ||
      strstr(text, "needs to be logged in") || strstr(text, "requires authentication")) {
    snprintf(err, errlen, "Sign in first: run \"Get YouTube Cookies\" on your PC (Sign in and help).");
    return;
  }
  const char *s = e ? e + 6 : text;
  while (*s == ' ') s++;
  /* drop yt-dlp's "[youtube] id: " prefix */
  if (*s == '[') { const char *c = strstr(s, ": "); if (c && c - s < 40) s = c + 2; }
  size_t len = strcspn(s, "\r\n");
  if (len >= errlen) len = errlen - 1;
  memcpy(err, s, len);
  err[len] = 0;
}

/* ---------- calls ---------- */

int yt_list_fetch(const yt_env *env, const yt_ctl *ctl, const char *source, int first, int last,
                  yt_list *out, char *err, size_t errlen)
{
  memset(out, 0, sizeof(*out));
  const char *a[40];
  char jsr[600], items[48];
  int n = base_args(env, a, jsr, sizeof(jsr));
  snprintf(items, sizeof(items), "%d:%d", first < 1 ? 1 : first, last);
  a[n++] = "--flat-playlist";
  a[n++] = "--playlist-items";
  a[n++] = items;
  a[n++] = "--print";
  a[n++] = YT_ITEM_TEMPLATE;
  a[n++] = "--";
  a[n++] = source;
  a[n] = NULL;
  sbuf o = { 0 }, e = { 0 };
  int rc = run(env, ctl, (char *const *)a, &o, &e, err, errlen);
  if (rc < 0) { free(o.buf); free(e.buf); return -1; }
  char *save = NULL;
  for (char *line = o.buf ? strtok_r(o.buf, "\n", &save) : NULL; line; line = strtok_r(NULL, "\n", &save)) {
    size_t l = strlen(line);
    if (l && line[l - 1] == '\r') line[l - 1] = 0;
    yt_item it;
    if (yt_parse_item(line, &it) < 0) continue;
    if (out->n == out->cap) {
      int cap = out->cap ? out->cap * 2 : 64;
      yt_item *ni = realloc(out->items, sizeof(yt_item) * (size_t)cap);
      if (!ni) break;
      out->items = ni;
      out->cap = cap;
    }
    out->items[out->n++] = it;
  }
  if (out->n == 0 && rc != 0) {
    yt_friendly_error(e.buf, err, errlen);
    free(o.buf);
    free(e.buf);
    return -1;
  }
  free(o.buf);
  free(e.buf);
  return 0;
}

void yt_list_free(yt_list *l)
{
  free(l->items);
  memset(l, 0, sizeof(*l));
}

int yt_stream_resolve(const yt_env *env, const yt_ctl *ctl, const char *video, int max_height,
                      yt_stream *out, char *err, size_t errlen)
{
  memset(out, 0, sizeof(*out));
  const char *a[40];
  char jsr[600], fmt[400], url[400];
  int n = base_args(env, a, jsr, sizeof(jsr));
  yt_format_for(max_height, fmt, sizeof(fmt));
  if (strstr(video, "://")) snprintf(url, sizeof(url), "%s", video);
  else snprintf(url, sizeof(url), "https://www.youtube.com/watch?v=%s", video);
  a[n++] = "--no-playlist";
  if (env->mark_watched && env->cookies[0] && file_exists(env->cookies)) a[n++] = "--mark-watched";
  a[n++] = "-f";
  a[n++] = fmt;
  a[n++] = "--print";
  a[n++] = YT_STREAM_TEMPLATE;
  a[n++] = "--";
  a[n++] = url;
  a[n] = NULL;
  sbuf o = { 0 }, e = { 0 };
  int rc = run(env, ctl, (char *const *)a, &o, &e, err, errlen);
  if (rc < 0) { free(o.buf); free(e.buf); return -1; }
  int ok = -1;
  if (o.buf) {
    char *line = strtok(o.buf, "\n");
    if (line) {
      size_t l = strlen(line);
      if (l && line[l - 1] == '\r') line[l - 1] = 0;
      ok = yt_parse_stream(line, out);
    }
  }
  if (ok < 0) {
    yt_stream_free(out);
    yt_friendly_error(e.buf, err, errlen);
  }
  free(o.buf);
  free(e.buf);
  return ok;
}

void yt_stream_free(yt_stream *s)
{
  free(s->video_url);
  free(s->audio_url);
  free(s->user_agent);
  s->video_url = s->audio_url = s->user_agent = NULL;
}

int yt_version(const yt_env *env, char *out, size_t n)
{
  out[0] = 0;
  const char *a[] = { env->ytdlp, "--version", NULL };
  sbuf o = { 0 }, e = { 0 };
  char err[128];
  yt_ctl ctl = { NULL, 30 };
  int rc = run(env, &ctl, (char *const *)a, &o, &e, err, sizeof(err));
  if (rc == 0 && o.buf) {
    size_t l = strcspn(o.buf, "\r\n");
    if (l >= n) l = n - 1;
    memcpy(out, o.buf, l);
    out[l] = 0;
  }
  free(o.buf);
  free(e.buf);
  return out[0] ? 0 : -1;
}

int yt_self_update(const yt_env *env, const yt_ctl *ctl, char *out, size_t n)
{
  const char *a[] = { env->ytdlp, "--ignore-config", "--update", NULL };
  sbuf o = { 0 }, e = { 0 };
  int rc = run(env, ctl, (char *const *)a, &o, &e, out, n);
  if (rc >= 0) {
    const char *txt = o.buf ? o.buf : "";
    if (strstr(txt, "Updated yt-dlp to")) snprintf(out, n, "yt-dlp updated");
    else if (strstr(txt, "is up to date")) snprintf(out, n, "yt-dlp is up to date");
    else yt_friendly_error(e.buf && *e.buf ? e.buf : txt, out, n);
  }
  free(o.buf);
  free(e.buf);
  return rc < 0 ? -1 : 0;
}

int yt_exec(const char *const argv[], int timeout_s, volatile int *cancel, char *out, size_t n)
{
  yt_env e;
  memset(&e, 0, sizeof(e));
  yt_ctl ctl = { cancel, timeout_s };
  sbuf o = { 0 }, eb = { 0 };
  char err[256] = "";
  int rc = run(&e, &ctl, (char *const *)argv, &o, &eb, err, sizeof(err));
  if (out && n) {
    if (rc < 0) snprintf(out, n, "%s", err);
    else {
      /* stdout, or the last lines of stderr when stdout is empty */
      const char *s = o.buf && *o.buf ? o.buf : eb.buf ? eb.buf : "";
      size_t l = strlen(s);
      if (l >= n) s += l - (n - 1);
      snprintf(out, n, "%s", s);
    }
  }
  free(o.buf);
  free(eb.buf);
  return rc;
}

int yt_exec_full(const char *const argv[], int timeout_s, volatile int *cancel, char **out)
{
  yt_env e;
  memset(&e, 0, sizeof(e));
  yt_ctl ctl = { cancel, timeout_s };
  sbuf o = { 0 }, eb = { 0 };
  char err[256] = "";
  int rc = run(&e, &ctl, (char *const *)argv, &o, &eb, err, sizeof(err));
  free(eb.buf);
  if (rc < 0) { free(o.buf); *out = NULL; return -1; }
  *out = o.buf ? o.buf : strdup("");
  return rc;
}

const char *yt_curl(void)
{
  const char *c = getenv("YOUTUBE_CURL");
  return c && *c ? c : "/usr/bin/curl";
}
