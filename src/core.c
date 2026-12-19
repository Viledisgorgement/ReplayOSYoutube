/* core.c - the libretro core: menus, search, lists and the player screen.
 *
 * Rules: retro_run never blocks. Everything slow (yt-dlp, thumbnails, the
 * stream itself) runs on threads; the UI polls their results once a frame. */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <libgen.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "libretro.h"

#include "aspect.h"
#include "ffapi.h"
#include "osd.h"
#include "player.h"
#include "store.h"
#include "thumb.h"
#include "update.h"
#include "gauth.h"
#include "ytapi.h"
#include "vendor/qrcodegen.h"
#include "ytdlp.h"

#ifndef CORE_VERSION
#define CORE_VERSION "dev"
#endif

#define W CANVAS_W
#define H CANVAS_H
#define PAGE_ITEMS 50
#define MAX_VIEWS 10

/* colours: a dark theme with a red accent, toned down a little for CRTs */
#define C_BG       RGB(18, 18, 18)
#define C_PANEL    RGB(34, 34, 34)
#define C_SEL      RGB(62, 62, 62)
#define C_ACCENT   RGB(214, 32, 32)
#define C_TEXT     RGB(240, 240, 240)
#define C_DIM      RGB(160, 160, 160)
#define C_FAINT    RGB(100, 100, 100)
#define C_YELLOW   RGB(250, 210, 80)
#define C_GREEN    RGB(120, 210, 120)

/* ---------- libretro plumbing ---------- */

static retro_environment_t env_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static retro_log_printf_t log_cb;

static void logf_(enum retro_log_level lvl, const char *fmt, ...)
{
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (log_cb) log_cb(lvl, "[youtube] %s\n", buf);
  FILE *f = fopen("/tmp/youtube-core.log", "a");
  if (f) {
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    fprintf(f, "%02d:%02d:%02d %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec, buf);
    fclose(f);
  }
}

/* ---------- settings ---------- */

typedef struct {
  int quality;          /* max height */
  int out240;
  aspect_mode aspect;
  int margin;
  int refresh;          /* 60 or 50 */
  int resume;
  int mark_watched;
  int autoupdate;
  int osd_seconds;
  int autoplay;
  int volume;           /* playback volume, percent (100 = as-is) */
  int hide_shorts;      /* leave Shorts out of feeds and lists */
  int screen_pct;       /* shrink the whole picture for CRT overscan (100 = full) */
} settings;

static settings cfg = { 360, 0, ASPECT_AUTO, 0, 60, 1, 1, 1, 4, 0, 100, 1, 100 };
static int cur_volume = 100;   /* the volume in use (the X menu changes it for the session) */

static const int volume_steps[] = { 50, 75, 100, 125, 150, 200, 300 };
#define NVOL ((int)(sizeof(volume_steps) / sizeof(volume_steps[0])))

static const struct retro_variable variables[] = {
  { "youtube_quality", "Video quality; 360p|480p|240p|720p" },
  { "youtube_aspect", "Picture; Auto (crop black bars)|Fit|Zoom|Stretch" },
  { "youtube_output", "Output; 480 lines|240p" },
  { "youtube_overscan", "Overscan margin; 0%|5%|10%" },
  { "youtube_screen_size", "Screen size (shrink to fit the CRT); Full|96%|92%|88%|84%|80%" },
  { "youtube_refresh", "Refresh rate; 60 Hz|50 Hz" },
  { "youtube_resume", "Resume where you left off; On|Off" },
  { "youtube_autoplay", "Play the next video in the list; Off|On" },
  { "youtube_mark_watched", "Add what you watch to YouTube history; On|Off" },
  { "youtube_autoupdate", "Update yt-dlp once a day; On|Off" },
  { "youtube_volume", "Volume; 100%|125%|150%|200%|300%|75%|50%" },
  { "youtube_hide_shorts", "Hide Shorts; On|Off" },
  { "youtube_osd", "Info bar timeout; 4 s|2 s|8 s" },
  { NULL, NULL },
};

static const char *getvar(const char *key)
{
  struct retro_variable v = { key, NULL };
  if (env_cb && env_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &v) && v.value) return v.value;
  return NULL;
}

static void read_settings(void)
{
  const char *v;
  if ((v = getvar("youtube_quality"))) cfg.quality = atoi(v) > 0 ? atoi(v) : 360;
  if ((v = getvar("youtube_aspect"))) {
    cfg.aspect = !strncmp(v, "Fit", 3) ? ASPECT_FIT : !strncmp(v, "Zoom", 4) ? ASPECT_ZOOM
               : !strncmp(v, "Stretch", 7) ? ASPECT_STRETCH : ASPECT_AUTO;
  }
  if ((v = getvar("youtube_output"))) cfg.out240 = !strcmp(v, "240p");
  if ((v = getvar("youtube_overscan"))) cfg.margin = atoi(v);
  if ((v = getvar("youtube_screen_size"))) cfg.screen_pct = !strcmp(v, "Full") ? 100 : atoi(v) > 0 ? atoi(v) : 100;
  if ((v = getvar("youtube_refresh"))) cfg.refresh = atoi(v) == 50 ? 50 : 60;
  if ((v = getvar("youtube_resume"))) cfg.resume = !strcmp(v, "On");
  if ((v = getvar("youtube_autoplay"))) cfg.autoplay = !strcmp(v, "On");
  if ((v = getvar("youtube_mark_watched"))) cfg.mark_watched = !strcmp(v, "On");
  if ((v = getvar("youtube_autoupdate"))) cfg.autoupdate = !strcmp(v, "On");
  if ((v = getvar("youtube_volume"))) cfg.volume = atoi(v) > 0 ? atoi(v) : 100;
  if ((v = getvar("youtube_hide_shorts"))) cfg.hide_shorts = !strcmp(v, "On");
  if ((v = getvar("youtube_osd"))) cfg.osd_seconds = atoi(v) > 0 ? atoi(v) : 4;
}

/* ---------- paths ---------- */

static char storage_dir[512];     /* <storage>: /media/nfs etc. */
static char data_dir[512];        /* <storage>/youtube: cookies.txt, README */
static char home_dir[512];        /* /media/sd/youtube: programs, cache, live cookies */
static char save_dir[512];
static yt_env yenv;
static char content_path[1024];

static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
static int is_exec(const char *p) { return access(p, X_OK) == 0; }
static long long mtime_of(const char *p) { struct stat st; return stat(p, &st) == 0 ? (long long)st.st_mtime : 0; }

static int copy_file(const char *from, const char *to)
{
  FILE *a = fopen(from, "rb");
  if (!a) return -1;
  char tmp[600];
  snprintf(tmp, sizeof(tmp), "%s.tmp", to);
  FILE *b = fopen(tmp, "wb");
  if (!b) { fclose(a); return -1; }
  char buf[8192];
  size_t n;
  int rc = 0;
  while ((n = fread(buf, 1, sizeof(buf), a)) > 0) if (fwrite(buf, 1, n, b) != n) { rc = -1; break; }
  fclose(a);
  if (fclose(b) != 0) rc = -1;
  if (rc == 0) { chmod(tmp, 0600); rc = rename(tmp, to); }
  if (rc != 0) unlink(tmp);
  return rc;
}

/* The storage root: three folders up from roms/youtube/<file>, else what
 * replay.cfg says, else the first ReplayOS storage that exists. */
static void find_storage(const char *game)
{
  storage_dir[0] = 0;
  const char *over = getenv("YOUTUBE_STORAGE");
  if (over && *over) { snprintf(storage_dir, sizeof(storage_dir), "%s", over); return; }
  if (game && *game) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", game);
    char *d = dirname(tmp);                         /* roms/youtube */
    char d2[1024];
    snprintf(d2, sizeof(d2), "%s", d);
    char *r = dirname(d2);                          /* roms */
    if (!strcmp(basename(r), "roms")) {
      char d3[1024];
      snprintf(d3, sizeof(d3), "%s", r);
      snprintf(storage_dir, sizeof(storage_dir), "%s", dirname(d3));
      return;
    }
  }
  FILE *f = fopen("/media/sd/config/replay.cfg", "r");
  if (f) {
    char line[256];
    while (fgets(line, sizeof(line), f)) {
      char kind[32];
      if (sscanf(line, " system_storage = \"%31[a-z]\"", kind) == 1 ||
          sscanf(line, " system_storage = %31[a-z]", kind) == 1) {
        snprintf(storage_dir, sizeof(storage_dir), "/media/%s", kind);
        break;
      }
    }
    fclose(f);
    if (storage_dir[0] && exists(storage_dir)) return;
  }
  const char *roots[] = { "/media/nfs", "/media/usb", "/media/nvme", "/media/sd" };
  for (size_t i = 0; i < 4; i++) {
    char p[64];
    snprintf(p, sizeof(p), "%s/roms", roots[i]);
    if (exists(p)) { snprintf(storage_dir, sizeof(storage_dir), "%s", roots[i]); return; }
  }
  snprintf(storage_dir, sizeof(storage_dir), "/media/sd");
}

static void setup_paths(const char *game)
{
  find_storage(game);
  snprintf(data_dir, sizeof(data_dir), "%s/youtube", storage_dir);
  const char *over = getenv("YOUTUBE_HOME");
  if (over && *over) snprintf(home_dir, sizeof(home_dir), "%s", over);
  else snprintf(home_dir, sizeof(home_dir), "/media/sd/youtube");

  memset(&yenv, 0, sizeof(yenv));
  /* the installer puts the programs on the SD card, or in /opt/replay/youtube
   * when the SD card won't run programs */
  char bindir[600] = "", p[700];
  const char *bins[] = { home_dir, "/opt/replay/youtube", data_dir };
  for (size_t i = 0; i < 3 && !bindir[0]; i++) {
    snprintf(p, sizeof(p), "%s/bin/yt-dlp", bins[i]);
    if (is_exec(p)) snprintf(bindir, sizeof(bindir), "%s", bins[i]);
  }
  if (bindir[0]) {
    snprintf(yenv.ytdlp, sizeof(yenv.ytdlp), "%s/bin/yt-dlp", bindir);
    snprintf(p, sizeof(p), "%s/bin/deno", bindir);
    if (is_exec(p)) snprintf(yenv.deno, sizeof(yenv.deno), "%s", p);
    snprintf(p, sizeof(p), "%s/tmpdir", bindir);
    FILE *tf = fopen(p, "r");
    if (tf) {
      if (fgets(yenv.tmpdir, sizeof(yenv.tmpdir), tf)) yenv.tmpdir[strcspn(yenv.tmpdir, "\r\n")] = 0;
      fclose(tf);
    }
  } else {
    snprintf(yenv.ytdlp, sizeof(yenv.ytdlp), "%s", is_exec("/usr/local/bin/yt-dlp") ? "/usr/local/bin/yt-dlp" : "/usr/bin/yt-dlp");
  }
  snprintf(yenv.cache, sizeof(yenv.cache), "%s/cache", home_dir);
  mkdir(home_dir, 0755);
  if (!exists(home_dir)) yenv.cache[0] = 0;
  else mkdir(yenv.cache, 0755);
}

/* cookies.txt lives on the storage, where it's easy to drop in from a PC. yt-dlp
 * keeps it fresh by writing it back, which an NFS share (root squashed) may
 * not allow, so it works on a copy on the SD card, refreshed whenever the one
 * on the storage changes. */
static int cookies_ok;
static long long cookies_time;

/* Sign in with Google */
static ytapi *api;
static char google_account[128];
static int google_ok(void) { return api && ytapi_signed_in(api); }
static void import_cookies(void)
{
  char src[600], dst[600], alt[600];
  snprintf(src, sizeof(src), "%s/cookies.txt", data_dir);
  /* the PC helper used to drop it in the pc-signin subfolder; take it from
   * there too, newest wins */
  snprintf(alt, sizeof(alt), "%s/pc-signin/cookies.txt", data_dir);
  if (mtime_of(alt) > mtime_of(src)) snprintf(src, sizeof(src), "%s", alt);
  snprintf(dst, sizeof(dst), "%s/cookies.txt", home_dir);
  long long ms = mtime_of(src), md = mtime_of(dst);
  char stamp[600];
  snprintf(stamp, sizeof(stamp), "%s/cookies.imported", home_dir);
  long long imported = 0;
  FILE *f = fopen(stamp, "r");
  if (f) { if (fscanf(f, "%lld", &imported) != 1) imported = 0; fclose(f); }
  if (ms && (ms != imported || !md)) {
    if (copy_file(src, dst) == 0) {
      f = fopen(stamp, "w");
      if (f) { fprintf(f, "%lld\n", ms); fclose(f); }
      logf_(RETRO_LOG_INFO, "cookies: imported %s", src);
      md = mtime_of(dst);
    }
  }
  if (md) snprintf(yenv.cookies, sizeof(yenv.cookies), "%s", dst);
  else if (ms) snprintf(yenv.cookies, sizeof(yenv.cookies), "%s", src);
  else yenv.cookies[0] = 0;
  cookies_ok = yenv.cookies[0] != 0;
  cookies_time = ms ? ms : md;
}

/* ---------- the worker: one yt-dlp job at a time ---------- */

enum { JOB_NONE, JOB_LIST, JOB_RESOLVE, JOB_UPDATE, JOB_CORE_UPDATE };

typedef struct {
  int kind, gen;
  char source[600];
  int first, last;
  int append;
  int view;
  yt_item item;
  double start;
} job;

typedef struct {
  int kind, gen, ok;
  int append, view;
  yt_list list;
  yt_stream stream;
  yt_item item;
  double start;
  char err[256];
} result;

static struct {
  pthread_t th;
  int live;
  pthread_mutex_t mu;
  pthread_cond_t cv;
  int stop;
  job pending;
  int has_pending;
  volatile int cancel;
  int busy;
  result ready;
  int has_ready;
  int gen;
} wk;

static void result_free(result *r)
{
  yt_list_free(&r->list);
  yt_stream_free(&r->stream);
}

/* A Short: flagged as one by the feed (contentType, reel endpoint, /shorts/ URL).
 * Duration alone isn't used -- plenty of normal videos are under a minute. */
static int item_is_short(const yt_item *it)
{
  return !it->is_list && it->is_short;
}

/* Drop Shorts from a fetched list in place. */
static void drop_shorts(yt_list *l)
{
  int w = 0;
  for (int i = 0; i < l->n; i++)
    if (!item_is_short(&l->items[i])) l->items[w++] = l->items[i];
  l->n = w;
}

static void *worker(void *arg)
{
  (void)arg;
  pthread_setname_np(pthread_self(), "yt-worker");
  pthread_mutex_lock(&wk.mu);
  while (!wk.stop) {
    if (!wk.has_pending) { pthread_cond_wait(&wk.cv, &wk.mu); continue; }
    job j = wk.pending;
    wk.has_pending = 0;
    wk.cancel = 0;
    wk.busy = 1;
    yt_env e = yenv;
    pthread_mutex_unlock(&wk.mu);

    result r;
    memset(&r, 0, sizeof(r));
    r.kind = j.kind;
    r.gen = j.gen;
    r.append = j.append;
    r.view = j.view;
    r.item = j.item;
    r.start = j.start;
    yt_ctl ctl = { &wk.cancel, j.kind == JOB_UPDATE ? 180 : 75 };
    double t0 = (double)clock();
    (void)t0;
    if (j.kind == JOB_LIST && ytapi_is_source(j.source)) {
      r.ok = ytapi_list(api, j.source, j.first, j.last, &r.list, r.err, sizeof(r.err), &wk.cancel) == 0;
      if (r.ok && cfg.hide_shorts) drop_shorts(&r.list);
      logf_(RETRO_LOG_INFO, "api %s [%d:%d]: %s (%d items)", j.source, j.first, j.last, r.ok ? "ok" : r.err, r.list.n);
    } else if (j.kind == JOB_LIST) {
      r.ok = yt_list_fetch(&e, &ctl, j.source, j.first, j.last, &r.list, r.err, sizeof(r.err)) == 0;
      if (r.ok && cfg.hide_shorts) drop_shorts(&r.list);
      logf_(RETRO_LOG_INFO, "list %s [%d:%d]: %s (%d items)", j.source, j.first, j.last, r.ok ? "ok" : r.err, r.list.n);
    } else if (j.kind == JOB_RESOLVE) {
      r.ok = yt_stream_resolve(&e, &ctl, j.item.id, cfg.quality, &r.stream, r.err, sizeof(r.err)) == 0;
      logf_(RETRO_LOG_INFO, "resolve %s: %s (%dp, %s)", j.item.id, r.ok ? "ok" : r.err, r.stream.height,
            r.stream.audio_url ? "separate audio" : "one stream");
    } else if (j.kind == JOB_UPDATE) {
      r.ok = yt_self_update(&e, &ctl, r.err, sizeof(r.err)) == 0;
      logf_(RETRO_LOG_INFO, "update: %s", r.err);
    } else if (j.kind == JOB_CORE_UPDATE) {
      r.ok = update_install(j.source, r.err, sizeof(r.err), &wk.cancel) == 0;
      logf_(RETRO_LOG_INFO, "core update to %s: %s (%s)", j.source, r.ok ? "ok" : "failed", r.err);
    }

    pthread_mutex_lock(&wk.mu);
    wk.busy = 0;
    if (wk.has_ready) result_free(&wk.ready);
    wk.ready = r;
    wk.has_ready = 1;
  }
  pthread_mutex_unlock(&wk.mu);
  return NULL;
}

static int submit(job *j)
{
  pthread_mutex_lock(&wk.mu);
  j->gen = ++wk.gen;
  wk.pending = *j;
  wk.has_pending = 1;
  if (wk.busy) wk.cancel = 1;
  pthread_cond_signal(&wk.cv);
  pthread_mutex_unlock(&wk.mu);
  return j->gen;
}

static void cancel_jobs(void)
{
  pthread_mutex_lock(&wk.mu);
  wk.gen++;
  wk.has_pending = 0;
  if (wk.busy) wk.cancel = 1;
  pthread_mutex_unlock(&wk.mu);
}

static int take_result(result *out)
{
  pthread_mutex_lock(&wk.mu);
  int have = wk.has_ready;
  if (have) {
    *out = wk.ready;
    wk.has_ready = 0;
    if (out->gen != wk.gen) { result_free(out); have = 0; }   /* stale */
  }
  pthread_mutex_unlock(&wk.mu);
  return have;
}

static int job_running(void)
{
  pthread_mutex_lock(&wk.mu);
  int b = wk.busy || wk.has_pending;
  pthread_mutex_unlock(&wk.mu);
  return b;
}

/* ---------- background: yt-dlp version and the daily update ---------- */

static char ytdlp_version[64];
static char update_note[128];
static char core_latest[32];        /* a newer release of this core, or "" */
static int core_updated;            /* installed: starts next time */
static pthread_t bg_th;
static int bg_live;
static volatile int bg_cancel;

static void *background(void *arg)
{
  (void)arg;
  pthread_setname_np(pthread_self(), "yt-bg");
  yt_env e = yenv;
  char v[64];
  if (yt_version(&e, v, sizeof(v)) == 0) snprintf(ytdlp_version, sizeof(ytdlp_version), "%s", v);
  else snprintf(ytdlp_version, sizeof(ytdlp_version), "not found");
  if (api && ytapi_signed_in(api)) {
    char name[128], err[256];
    if (ytapi_account(api, name, sizeof(name), err, sizeof(err), &bg_cancel) == 0)
      snprintf(google_account, sizeof(google_account), "%s", name);
    else logf_(RETRO_LOG_WARN, "google account: %s", err);
  }
  if (!cfg.autoupdate) return NULL;
  char latest[32];
  if (update_latest(latest, sizeof(latest), &bg_cancel) == 0) {
    if (update_is_newer(CORE_VERSION, latest)) snprintf(core_latest, sizeof(core_latest), "%s", latest);
    logf_(RETRO_LOG_INFO, "latest release %s (this is %s)", latest, CORE_VERSION);
  }
  if (!ytdlp_version[0] || !strcmp(ytdlp_version, "not found")) return NULL;
  char stamp[600];
  snprintf(stamp, sizeof(stamp), "%s/last-update", home_dir);
  long long last = mtime_of(stamp);
  if (last && time(NULL) - last < 20 * 3600) return NULL;
  yt_ctl ctl = { &bg_cancel, 180 };
  char msg[128];
  if (yt_self_update(&e, &ctl, msg, sizeof(msg)) == 0) {
    FILE *f = fopen(stamp, "w");
    if (f) { fprintf(f, "%s\n", msg); fclose(f); }
    snprintf(update_note, sizeof(update_note), "%s", msg);
    if (strstr(msg, "updated") && yt_version(&e, v, sizeof(v)) == 0)
      snprintf(ytdlp_version, sizeof(ytdlp_version), "%s", v);
    logf_(RETRO_LOG_INFO, "daily update: %s", msg);
  }
  return NULL;
}

/* ---------- input ---------- */

enum { B_UP, B_DOWN, B_LEFT, B_RIGHT, B_A, B_B, B_X, B_Y, B_START, B_SELECT, B_L, B_R, B_L2, B_R2, NB };
static const unsigned joy_ids[NB] = {
  RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN, RETRO_DEVICE_ID_JOYPAD_LEFT,
  RETRO_DEVICE_ID_JOYPAD_RIGHT, RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_B,
  RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_START,
  RETRO_DEVICE_ID_JOYPAD_SELECT, RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_R,
  RETRO_DEVICE_ID_JOYPAD_L2, RETRO_DEVICE_ID_JOYPAD_R2,
};
static int held[NB];          /* frames held */
static unsigned pressed;      /* this frame: newly pressed, or auto-repeat */
static unsigned released;
#define P(b) (pressed & (1u << (b)))

/* Xbox-style pads: ReplayOS maps the bottom button (A) to libretro B and the
 * right one (B) to libretro A. On screen we name the Xbox labels, so "A"
 * (confirm) reads libretro B and "B" (back) reads libretro A. */
static int confirm_is_retro_b = 1;
#define OK_BTN (confirm_is_retro_b ? B_B : B_A)
#define BACK_BTN (confirm_is_retro_b ? B_A : B_B)
#define ALT1_BTN (confirm_is_retro_b ? B_Y : B_X)   /* Xbox X (left) */
#define ALT2_BTN (confirm_is_retro_b ? B_X : B_Y)   /* Xbox Y (top) */

static void poll_input(void)
{
  input_poll_cb();
  unsigned now = 0;
  int16_t mask = 0;
  int have_mask = env_cb && env_cb(RETRO_ENVIRONMENT_GET_INPUT_BITMASKS, NULL);
  if (have_mask) mask = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_MASK);
  for (int b = 0; b < NB; b++) {
    int down = have_mask ? (mask >> joy_ids[b]) & 1 : input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, joy_ids[b]) != 0;
    if (down) now |= 1u << b;
  }
  pressed = released = 0;
  for (int b = 0; b < NB; b++) {
    int down = (now >> b) & 1;
    if (down) {
      held[b]++;
      int rep = b <= B_RIGHT || b == B_L || b == B_R;   /* directions and paging repeat */
      if (held[b] == 1 || (rep && held[b] > 18 && (held[b] - 18) % 4 == 0)) pressed |= 1u << b;
    } else {
      if (held[b]) released |= 1u << b;
      held[b] = 0;
    }
  }
}

/* keyboard (search): characters from the frontend's callback */
static _Atomic unsigned kq_w, kq_r;
static uint32_t kq[64];
static void RETRO_CALLCONV keyboard_cb(bool down, unsigned keycode, uint32_t character, uint16_t mods)
{
  (void)mods;
  if (!down) return;
  uint32_t v = character;
  if (keycode == RETROK_BACKSPACE) v = 8;
  else if (keycode == RETROK_RETURN || keycode == RETROK_KP_ENTER) v = 13;
  else if (keycode == RETROK_ESCAPE) v = 27;
  if (!v) return;
  unsigned w = atomic_load(&kq_w);
  if (w - atomic_load(&kq_r) >= 64) return;
  kq[w % 64] = v;
  atomic_store(&kq_w, w + 1);
}
static int key_next(uint32_t *c)
{
  unsigned r = atomic_load(&kq_r);
  if (r == atomic_load(&kq_w)) return 0;
  *c = kq[r % 64];
  atomic_store(&kq_r, r + 1);
  return 1;
}

/* ---------- views ---------- */

enum { V_HOME, V_SEARCH, V_LIST, V_HELP };

typedef struct {
  int type;
  char title[160];
  char source[600];
  int local;                 /* the list is this TV's history, not YouTube's */
  yt_list list;
  int more;                  /* more items may follow */
  int loading, job_gen;
  char err[256];
  int sel, top;
} view;

static view views[MAX_VIEWS];
static int nviews;

/* api: what it reads after signing in with a code (when that sign-in can give
 * it); cookie: through yt-dlp with cookies.txt (or anonymously). needs (for the
 * cookie path): 0 nothing, 1 a sign-in */
typedef struct { const char *label; const char *api; const char *cookie; int needs; int local; } home_item;
static const home_item home_items[] = {
  { "Search", NULL, NULL, 0, 0 },
  { "Subscriptions", "api:subs", ":ytsubs", 1, 0 },
  { "Recommended", "api:home", ":ytrec", 0, 0 },
  { "Continue watching", NULL, NULL, 0, 1 },
  { "Liked videos", "api:liked", ":ytfav", 1, 0 },
  { "Your playlists", "api:playlists", "https://www.youtube.com/feed/playlists", 1, 0 },
  { "Subscribed channels", "api:channels", "https://www.youtube.com/feed/channels", 1, 0 },
  { "Watch history", "api:history", ":ythistory", 1, 0 },
  { "Watch later", "api:wl", ":ytwatchlater", 1, 0 },
  { "Sign in and help", NULL, NULL, 0, 0 },
};
#define NHOME ((int)(sizeof(home_items) / sizeof(home_items[0])))

/* search keyboard */
static const char *kb_rows[4] = { "1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm-.&" };
#define KB_SPECIALS 4
static const char *kb_special[KB_SPECIALS] = { "SPACE", "DELETE", "CLEAR", "SEARCH" };
static char query[128];
static int kb_r, kb_c;               /* row 0..4 (4 = specials), or 5+ = recent list */
static int kb_recent;                /* selection in the recent list, when kb_r == 5 */

static store st;
static thumbs *th;
static player *pl;
static int frame_no;

/* messages */
static char toast[160];
static int toast_until;
static char modal[320];
static char modal_title[80];

static void show_toast(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(toast, sizeof(toast), fmt, ap);
  va_end(ap);
  toast_until = frame_no + cfg.refresh * 3;
}

static void show_modal(const char *title, const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(modal, sizeof(modal), fmt, ap);
  va_end(ap);
  snprintf(modal_title, sizeof(modal_title), "%s", title);
}

static view *top_view(void) { return nviews ? &views[nviews - 1] : NULL; }

static void view_free(view *v) { yt_list_free(&v->list); memset(v, 0, sizeof(*v)); }

static view *push_view(int type, const char *title)
{
  if (nviews == MAX_VIEWS) {                         /* drop the oldest above home */
    view_free(&views[1]);
    memmove(&views[1], &views[2], sizeof(view) * (MAX_VIEWS - 2));
    memset(&views[MAX_VIEWS - 1], 0, sizeof(view));
    nviews--;
  }
  view *v = &views[nviews++];
  memset(v, 0, sizeof(*v));
  v->type = type;
  snprintf(v->title, sizeof(v->title), "%s", title);
  thumbs_clear_queue(th);
  return v;
}

static void pop_view(void)
{
  if (nviews <= 1) return;
  view *v = top_view();
  if (v->loading) cancel_jobs();
  view_free(v);
  nviews--;
}

static void load_list(view *v, int append)
{
  job j;
  memset(&j, 0, sizeof(j));
  j.kind = JOB_LIST;
  snprintf(j.source, sizeof(j.source), "%s", v->source);
  j.first = append ? v->list.n + 1 : 1;
  j.last = j.first + PAGE_ITEMS - 1;
  j.append = append;
  j.view = (int)(v - views);
  v->loading = 1;
  v->err[0] = 0;
  v->job_gen = submit(&j);
}

static int home_api(const home_item *h);

static void open_list(const char *title, const char *source)
{
  for (int i = 0; i < NHOME; i++)                    /* :ythistory etc. from a shortcut: the signed-in list */
    if (home_items[i].cookie && !strcmp(source, home_items[i].cookie) && home_api(&home_items[i])) {
      source = home_items[i].api;
      break;
    }
  view *v = push_view(V_LIST, title);
  snprintf(v->source, sizeof(v->source), "%s", source);
  load_list(v, 0);
}

static void open_local_history(void)
{
  view *v = push_view(V_LIST, "Continue watching");
  v->local = 1;
  for (int i = 0; i < st.nhist; i++) {
    if (v->list.n == v->list.cap) {
      int cap = v->list.cap ? v->list.cap * 2 : 64;
      yt_item *ni = realloc(v->list.items, sizeof(yt_item) * (size_t)cap);
      if (!ni) break;
      v->list.items = ni;
      v->list.cap = cap;
    }
    v->list.items[v->list.n++] = st.hist[i].item;
  }
  if (!v->list.n) snprintf(v->err, sizeof(v->err), "Nothing watched on this TV yet.");
}

static void run_search(const char *q)
{
  if (!q || !*q) return;
  store_add_search(&st, q);
  store_save(&st);
  char src[300], title[200];
  snprintf(src, sizeof(src), "ytsearch%d:%s", 200, q);
  snprintf(title, sizeof(title), "Search: %s", q);
  open_list(title, src);
}

static void open_channel(const char *name, const char *channel_id)
{
  if (!channel_id || !*channel_id) { show_toast("No channel for this video"); return; }
  char src[200];
  snprintf(src, sizeof(src), "https://www.youtube.com/channel/%s/videos", channel_id);
  open_list(name && *name ? name : "Channel", src);
}

/* ---------- playing ---------- */

static struct {
  int active;                /* the player screen is up (resolving or playing) */
  int resolving, job_gen;
  yt_item item;
  double start;
  int live;
  int osd_until;
  double seek_target;        /* pending seek while the button is pressed (-1 = none) */
  int seek_at;               /* frame to apply it */
  int menu, menu_sel;
  aspect_mode aspect;
  int save_at;               /* next frame to save the position */
  int list_view, list_index; /* where it came from, for autoplay */
  int announced;             /* "resumed at" shown */
} pv;

static void stop_playback(int keep_position)
{
  if (!pv.active) return;
  if (pv.resolving) cancel_jobs();
  pstate s = player_state(pl);
  if (!pv.resolving && !pv.live && (s == PS_PLAYING || s == PS_BUFFERING || s == PS_ENDED)) {
    double pos = player_position(pl), dur = player_duration(pl);
    if (s == PS_ENDED || (dur > 0 && pos > dur - 30) || !keep_position) pos = 0;
    store_touch(&st, &pv.item, pos, (long long)time(NULL));
  }
  store_save(&st);
  player_close(pl);
  pv.active = 0;
  pv.resolving = 0;
  pv.menu = 0;
}

static void start_playback(const yt_item *it, int from_view, int index)
{
  if (pv.active) stop_playback(1);
  memset(&pv, 0, sizeof(pv));
  pv.active = 1;
  pv.resolving = 1;
  pv.item = *it;
  pv.aspect = cfg.aspect;
  pv.seek_target = -1;
  pv.list_view = from_view;
  pv.list_index = index;
  pv.start = cfg.resume && !it->live ? store_resume_at(&st, it->id) : 0;
  if (it->duration > 0 && pv.start > it->duration - 20) pv.start = 0;
  if (pv.start < 15) pv.start = 0;
  pv.osd_until = frame_no + cfg.refresh * cfg.osd_seconds;
  job j;
  memset(&j, 0, sizeof(j));
  j.kind = JOB_RESOLVE;
  j.item = *it;
  j.start = pv.start;
  pv.job_gen = submit(&j);
  thumbs_want(th, it->id);
}

static void got_stream(result *r)
{
  pv.resolving = 0;
  yt_stream *s = &r->stream;
  if (s->title[0]) snprintf(pv.item.title, sizeof(pv.item.title), "%s", s->title);
  if (s->channel[0]) snprintf(pv.item.channel, sizeof(pv.item.channel), "%s", s->channel);
  if (s->channel_id[0]) snprintf(pv.item.channel_id, sizeof(pv.item.channel_id), "%s", s->channel_id);
  if (s->duration > 0) pv.item.duration = (int)s->duration;
  pv.live = s->live == 1;
  pv.item.live = pv.live;
  player_source src = { s->video_url, s->audio_url, s->user_agent, pv.live ? 0 : pv.start, s->duration, pv.live };
  player_set_aspect(pl, pv.aspect);
  player_set_margin(pl, cfg.margin);
  if (player_open(pl, &src) != 0) {
    show_modal("Can't play", "The player couldn't start.");
    pv.active = 0;
    return;
  }
  store_touch(&st, &pv.item, pv.start, (long long)time(NULL));
  store_save(&st);
  pv.save_at = frame_no + cfg.refresh * 15;
}

static void play_next_in_list(void)
{
  if (pv.list_view < 0 || pv.list_view >= nviews) return;
  view *v = &views[pv.list_view];
  int i = pv.list_index + 1;
  while (i < v->list.n && v->list.items[i].is_list) i++;
  if (i >= v->list.n) return;
  v->sel = i;
  start_playback(&v->list.items[i], pv.list_view, i);
}

/* ---------- formatting ---------- */

static void fmt_time(char *out, size_t n, double s)
{
  if (s < 0) s = 0;
  long t = (long)s;
  if (t >= 3600) snprintf(out, n, "%ld:%02ld:%02ld", t / 3600, (t / 60) % 60, t % 60);
  else snprintf(out, n, "%ld:%02ld", t / 60, t % 60);
}

static void fmt_views(char *out, size_t n, long long v)
{
  if (v < 0) { out[0] = 0; return; }
  if (v >= 1000000000LL) snprintf(out, n, "%.1fB views", v / 1e9);
  else if (v >= 1000000) snprintf(out, n, "%.1fM views", v / 1e6);
  else if (v >= 1000) snprintf(out, n, "%.0fK views", v / 1e3);
  else snprintf(out, n, "%lld views", v);
}

/* ---------- drawing ---------- */

static uint32_t *fb;                 /* the canvas (W x H) */
static uint32_t *out240;             /* 240p output */
static uint32_t *fbshrink;           /* scratch for the "Screen size" shrink */

/* Shrink the whole composed frame into a centered safe area with a black
 * border, so a CRT's overscan doesn't cut off the title and the bottom bar.
 * pct is 100 for no change, down to ~80. Bilinear, which a CRT softens anyway. */
static void shrink_frame(uint32_t *buf, int pct)
{
  if (pct >= 100 || pct < 50) return;
  int iw = W * pct / 100, ih = H * pct / 100;
  int offx = (W - iw) / 2, offy = (H - ih) / 2;
  memset(fbshrink, 0, (size_t)W * H * 4);
  for (int dy = 0; dy < ih; dy++) {
    float sy = (dy + 0.5f) * H / ih - 0.5f;
    int y0 = (int)sy; if (y0 < 0) y0 = 0; if (y0 > H - 1) y0 = H - 1;
    int y1 = y0 + 1 < H ? y0 + 1 : y0;
    float fy = sy - (int)sy; if (fy < 0) fy = 0;
    uint32_t *drow = fbshrink + (size_t)(offy + dy) * W + offx;
    const uint32_t *r0 = buf + (size_t)y0 * W, *r1 = buf + (size_t)y1 * W;
    for (int dx = 0; dx < iw; dx++) {
      float sx = (dx + 0.5f) * W / iw - 0.5f;
      int x0 = (int)sx; if (x0 < 0) x0 = 0; if (x0 > W - 1) x0 = W - 1;
      int x1 = x0 + 1 < W ? x0 + 1 : x0;
      float fx = sx - (int)sx; if (fx < 0) fx = 0;
      uint32_t a = r0[x0], b = r0[x1], cc = r1[x0], d = r1[x1];
      uint32_t out = 0;
      for (int s = 0; s < 24; s += 8) {
        float top = ((a >> s) & 0xff) * (1 - fx) + ((b >> s) & 0xff) * fx;
        float bot = ((cc >> s) & 0xff) * (1 - fx) + ((d >> s) & 0xff) * fx;
        int v = (int)(top * (1 - fy) + bot * fy + 0.5f);
        out |= (uint32_t)(v & 0xff) << s;
      }
      drow[dx] = out;
    }
  }
  memcpy(buf, fbshrink, (size_t)W * H * 4);
}

static void draw_header(canvas *c, const char *title)
{
  osd_fill(c, 0, 0, W, 44, C_PANEL);
  osd_fill(c, 0, 44, W, 2, C_ACCENT);
  /* a small play-button mark */
  osd_fill(c, 24, 12, 28, 20, C_ACCENT);
  for (int i = 0; i < 6; i++) osd_fill(c, 35 + i, 16 + i, 1, 12 - 2 * i, C_TEXT);
  osd_text(c, 62, 14, title, C_TEXT, 1, W - 62 - 120);
  if (job_running() || (pv.active && pv.resolving)) {
    static const char *dots[] = { "   ", ".  ", ".. ", "..." };
    char b[16];
    snprintf(b, sizeof(b), "%s", dots[(frame_no / 15) % 4]);
    osd_text(c, W - 48, 14, b, C_DIM, 1, 0);
  }
}

static void draw_hints(canvas *c, const char *hints)
{
  osd_fill(c, 0, H - 30, W, 30, C_PANEL);
  osd_text(c, 24, H - 22, hints, C_DIM, 0, W - 48);
}

static void draw_bg(canvas *c) { osd_fill(c, 0, 0, W, H, C_BG); }

static int home_api(const home_item *h) { return h->api && google_ok() && ytapi_supports(api, h->api); }

static int home_available(const home_item *h)
{
  if (home_api(h) || h->needs == 0) return 1;
  return cookies_ok;
}

static void draw_home(canvas *c, view *v)
{
  draw_header(c, "YouTube");
  int y = 60;
  for (int i = 0; i < NHOME; i++) {
    int sel = i == v->sel;
    if (sel) {
      osd_fill(c, 40, y - 6, W - 80, 30, C_SEL);
      osd_fill(c, 40, y - 6, 6, 30, C_ACCENT);
    }
    int ok = home_available(&home_items[i]);
    osd_text(c, 64, y + 2, home_items[i].label, ok ? C_TEXT : C_DIM, 1, 0);
    if (!ok) {
      const char *why = google_ok() ? "needs cookies.txt" : "needs sign-in";
      osd_text(c, W - 64 - osd_text_width(why, 0), y + 2, why, C_FAINT, 0, 0);
    }
    y += 34;
  }
  char status[200];
  if (google_ok()) snprintf(status, sizeof(status), "Signed in as %s%s", google_account[0] ? google_account : "your Google account",
                            cookies_ok ? " (+ cookies.txt)" : "");
  else if (cookies_ok) snprintf(status, sizeof(status), "Signed in with cookies.txt");
  else snprintf(status, sizeof(status), "Not signed in - choose Sign in and help");
  osd_text(c, 64, y + 2, status, google_ok() || cookies_ok ? C_GREEN : C_YELLOW, 0, W - 128);
  if (core_updated) {
    osd_text(c, 64, y + 22, "Update installed: reopen YouTube to use it", C_GREEN, 0, 0);
  } else if (core_latest[0]) {
    char u[96];
    snprintf(u, sizeof(u), "Update %s available - press Select to install", core_latest);
    osd_text(c, 64, y + 22, u, C_YELLOW, 0, 0);
  }
  draw_hints(c, core_latest[0] && !core_updated ? "A Open    Start Search    Select Install update"
                                                : "A Open    Start Search");
}

static void draw_search(canvas *c, view *v)
{
  (void)v;
  draw_header(c, "Search");
  osd_fill(c, 40, 58, W - 80, 36, RGB(8, 8, 8));
  osd_frame(c, 40, 58, W - 80, 36, 2, kb_r < 5 ? C_ACCENT : C_FAINT);
  int qw = osd_text(c, 52, 68, query, C_TEXT, 1, 0);
  int maxq = W - 80 - 24;
  if (qw > maxq) {                                   /* long query: show its end */
    osd_fill(c, 42, 60, W - 84, 32, RGB(8, 8, 8));
    osd_text(c, 52, 68, query + (strlen(query) - (size_t)(maxq / 16) + 1), C_TEXT, 1, 0);
    qw = maxq - 16;
  }
  if ((frame_no / 20) % 2 == 0) osd_fill(c, 52 + qw + 2, 68, 12, 16, C_ACCENT);

  int kx = 60, ky = 108, kw = 52, kh = 38;
  for (int r = 0; r < 4; r++)
    for (int col = 0; col < 10; col++) {
      int x = kx + col * kw, y = ky + r * (kh + 4);
      int sel = kb_r == r && kb_c == col;
      osd_fill(c, x + 2, y, kw - 4, kh, sel ? C_ACCENT : C_PANEL);
      char s[2] = { kb_rows[r][col], 0 };
      if (s[0] >= 'a' && s[0] <= 'z') s[0] = (char)toupper(s[0]);
      osd_text(c, x + (kw - 16) / 2, y + 11, s, C_TEXT, 1, 0);
    }
  int sy = ky + 4 * (kh + 4), sw = 520 / KB_SPECIALS;
  for (int i = 0; i < KB_SPECIALS; i++) {
    int x = kx + i * sw, sel = kb_r == 4 && kb_c == i;
    osd_fill(c, x + 2, sy, sw - 4, kh, sel ? C_ACCENT : (i == 3 ? RGB(70, 30, 30) : C_PANEL));
    osd_text(c, x + (sw - osd_text_width(kb_special[i], 0)) / 2, sy + 11, kb_special[i], C_TEXT, 0, 0);
  }
  int ry = sy + kh + 14;
  osd_text(c, 60, ry, st.nsearch ? "Recent searches" : "No recent searches", C_DIM, 0, 0);
  ry += 20;
  int rows = 4;
  int first = kb_r == 5 && kb_recent >= rows ? kb_recent - rows + 1 : 0;
  for (int i = first; i < st.nsearch && i < first + rows; i++) {
    int sel = kb_r == 5 && kb_recent == i;
    if (sel) osd_fill(c, 56, ry - 2, W - 112, 20, C_SEL);
    osd_text(c, 64, ry, st.searches[i], sel ? C_TEXT : C_DIM, 0, W - 140);
    ry += 20;
  }
  draw_hints(c, kb_r == 5 ? "A Search this   Select Forget it   B Back"
                          : "A Type   X Delete   Y Space   Start Search   B Back");
}

static void draw_list(canvas *c, view *v)
{
  char right[48] = "";
  draw_header(c, v->title);
  if (v->list.n) {
    snprintf(right, sizeof(right), "%d/%d%s", v->sel + 1, v->list.n, v->more ? "+" : "");
    osd_text(c, W - 24 - osd_text_width(right, 0) - 40, 16, right, C_DIM, 0, 0);
  }
  if (!v->list.n) {
    if (v->loading) osd_text(c, 64, 200, "Loading...", C_DIM, 1, 0);
    else if (v->err[0]) {
      osd_text(c, 64, 180, "Nothing to show", C_TEXT, 1, 0);
      osd_text_wrap(c, 64, 216, v->err, C_YELLOW, 0, W - 128, 5, 20);
    }
    draw_hints(c, v->err[0] ? "B Back    Start Try again" : "B Back");
    return;
  }
  /* the selected item: thumbnail and details */
  yt_item *it = &v->list.items[v->sel];
  osd_fill(c, 32, 56, THUMB_W, THUMB_H, C_PANEL);
  if (!it->is_list && !thumbs_draw(th, it->id, c, 32, 56)) osd_text(c, 32 + 60, 56 + 46, "...", C_FAINT, 1, 0);
  if (it->is_list) {
    const char *k = strstr(it->url, "/channel/") || strstr(it->url, "/@") ? "CHANNEL" : "PLAYLIST";
    osd_text(c, 32 + (THUMB_W - osd_text_width(k, 1)) / 2, 56 + 46, k, C_DIM, 1, 0);
  }
  if (it->duration > 0 && !it->is_list) {
    char d[16];
    fmt_time(d, sizeof(d), it->duration);
    int dw = osd_text_width(d, 0) + 8;
    osd_fill(c, 32 + THUMB_W - dw - 4, 56 + THUMB_H - 22, dw, 18, RGB(0, 0, 0));
    osd_text(c, 32 + THUMB_W - dw, 56 + THUMB_H - 21, d, C_TEXT, 0, 0);
  }
  int tx = 240, tw = W - tx - 28;
  int lines = osd_text_wrap(c, tx, 58, it->title[0] ? it->title : "(no title)", C_TEXT, 1, tw, 3, 20);
  int y = 58 + lines * 20 + 6;
  if (it->channel[0]) { osd_text(c, tx, y, it->channel, C_DIM, 0, tw); y += 20; }
  char meta[128] = "", vbuf[32];
  fmt_views(vbuf, sizeof(vbuf), it->views);
  if (it->live == 1) snprintf(meta, sizeof(meta), "LIVE NOW%s%s", vbuf[0] ? "  " : "", vbuf);
  else if (it->live == 2) snprintf(meta, sizeof(meta), "Upcoming");
  else snprintf(meta, sizeof(meta), "%s", vbuf);
  if (meta[0]) { osd_text(c, tx, y, meta, it->live == 1 ? C_ACCENT : C_DIM, 0, tw); y += 20; }
  double at = store_resume_at(&st, it->id);
  if (at >= 15 && !it->is_list) {
    char t[16], line[64];
    fmt_time(t, sizeof(t), at);
    snprintf(line, sizeof(line), "Resumes at %s", t);
    if (y < 160) osd_text(c, tx, y, line, C_YELLOW, 0, tw);
  }

  /* the list */
  int ly = 178, rh = 24, rows = (H - 34 - ly) / rh;
  if (v->sel < v->top) v->top = v->sel;
  if (v->sel >= v->top + rows) v->top = v->sel - rows + 1;
  int shown = v->list.n + (v->more ? 1 : 0);
  for (int i = v->top; i < shown && i < v->top + rows; i++) {
    int yy = ly + (i - v->top) * rh;
    int sel = i == v->sel;
    if (sel) { osd_fill(c, 24, yy, W - 48, rh - 2, C_SEL); osd_fill(c, 24, yy, 4, rh - 2, C_ACCENT); }
    if (i == v->list.n) {
      osd_text(c, 40, yy + 4, v->loading ? "Loading more..." : "Load more", C_DIM, 0, 0);
      continue;
    }
    yt_item *e = &v->list.items[i];
    char d[16] = "";
    if (e->live == 1) snprintf(d, sizeof(d), "LIVE");
    else if (e->is_list) snprintf(d, sizeof(d), "LIST");
    else if (e->duration > 0) fmt_time(d, sizeof(d), e->duration);
    int dw = osd_text_width(d, 0);
    osd_text(c, 40, yy + 4, e->title, sel ? C_TEXT : RGB(205, 205, 205), 0, W - 96 - dw - 16);
    osd_text(c, W - 40 - dw, yy + 4, d, e->live == 1 ? C_ACCENT : C_DIM, 0, 0);
    if (store_resume_at(&st, e->id) >= 15 && !e->is_list) osd_fill(c, 30, yy + rh - 5, 6, 3, C_YELLOW);
  }
  draw_hints(c, it->is_list ? "A Open   B Back   L/R Page   Start Reload"
                            : "A Play   Y Channel   B Back   L/R Page   Start Reload");
}

/* ---------- Sign in with Google (device flow on its own thread) ---------- */

enum { AU_IDLE, AU_STARTING, AU_WAITING, AU_DONE, AU_FAILED };
static struct {
  pthread_t th;
  int live;
  volatile int cancel;
  pthread_mutex_t mu;
  int state;
  gdevice dev;
  time_t expires;
  char err[256];
} au;

static void au_set(int state, const char *err)
{
  pthread_mutex_lock(&au.mu);
  au.state = state;
  if (err) snprintf(au.err, sizeof(au.err), "%s", err);
  pthread_mutex_unlock(&au.mu);
}

static void *auth_thread(void *arg)
{
  (void)arg;
  pthread_setname_np(pthread_self(), "yt-signin");
  gclient c = *ytapi_client(api);
  gdevice d;
  char err[256] = "";
  if (gauth_device_start(&c, &d, err, sizeof(err), &au.cancel) != 0) {
    logf_(RETRO_LOG_WARN, "sign-in: %s", err);
    au_set(AU_FAILED, err);
    return NULL;
  }
  pthread_mutex_lock(&au.mu);
  au.dev = d;
  au.expires = time(NULL) + d.expires_in;
  au.state = AU_WAITING;
  pthread_mutex_unlock(&au.mu);
  logf_(RETRO_LOG_INFO, "sign-in: code %s at %s", d.user_code, d.url);
  int interval = d.interval;
  while (!au.cancel) {
    for (int i = 0; i < interval * 10 && !au.cancel; i++) usleep(100000);
    if (au.cancel) break;
    if (time(NULL) > au.expires) { au_set(AU_FAILED, "The code expired. Press A for a new one."); return NULL; }
    char refresh[512] = "", access[2048] = "";
    int exp = 3600;
    int r = gauth_device_poll(&c, &d, refresh, sizeof(refresh), access, sizeof(access), &exp, err, sizeof(err), &au.cancel);
    if (r == 1) {
      if (!refresh[0]) { au_set(AU_FAILED, "Google didn't send a lasting sign-in. Try again."); return NULL; }
      ytapi_set_refresh(api, refresh, access, exp);
      char name[128] = "", e2[256];
      if (ytapi_account(api, name, sizeof(name), e2, sizeof(e2), &au.cancel) == 0)
        snprintf(google_account, sizeof(google_account), "%s", name);
      logf_(RETRO_LOG_INFO, "sign-in: signed in as %s", google_account);
      au_set(AU_DONE, NULL);
      return NULL;
    }
    if (r == 2) interval += 5;
    if (r < 0) { logf_(RETRO_LOG_WARN, "sign-in: %s", err); au_set(AU_FAILED, err); return NULL; }
  }
  au_set(AU_IDLE, NULL);
  return NULL;
}

static void auth_stop(void)
{
  if (!au.live) return;
  au.cancel = 1;
  pthread_join(au.th, NULL);
  au.live = 0;
}

static void auth_start(void)
{
  auth_stop();
  au.cancel = 0;
  au.err[0] = 0;
  au.state = AU_STARTING;
  au.live = pthread_create(&au.th, NULL, auth_thread, NULL) == 0;
  if (!au.live) au.state = AU_FAILED;
}

/* a QR code of text, scale px per module, with a white quiet zone */
static int draw_qr(canvas *c, int x, int y, const char *text, int scale)
{
  uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(10)], tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
  if (!qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true)) return 0;
  int n = qrcodegen_getSize(qr), q = 2;
  int size = (n + 2 * q) * scale;
  osd_fill(c, x, y, size, size, RGB(255, 255, 255));
  for (int my = 0; my < n; my++)
    for (int mx = 0; mx < n; mx++)
      if (qrcodegen_getModule(qr, mx, my)) osd_fill(c, x + (mx + q) * scale, y + (my + q) * scale, scale, scale, 0);
  return size;
}

static void draw_help(canvas *c, view *v)
{
  (void)v;
  draw_header(c, "Sign in and help");
  char line[700], t[64];
  pthread_mutex_lock(&au.mu);
  int state = au.state;
  gdevice d = au.dev;
  time_t exp = au.expires;
  char aerr[256];
  snprintf(aerr, sizeof(aerr), "%s", au.err);
  pthread_mutex_unlock(&au.mu);

  int y = 58;
  if (state == AU_WAITING) {
    int qs = draw_qr(c, 40, y + 4, d.url, 5);
    int tx = 40 + qs + 28, tw = W - tx - 24;
    osd_text(c, tx, y + 6, "On your phone, scan the code", C_TEXT, 0, tw);
    osd_text(c, tx, y + 26, "or go to:", C_TEXT, 0, tw);
    const char *u = d.url;
    if (!strncmp(u, "https://", 8)) u += 8;
    if (!strncmp(u, "www.", 4)) u += 4;
    osd_text(c, tx, y + 52, u, C_YELLOW, 1, tw);
    osd_text(c, tx, y + 86, "and enter this code:", C_TEXT, 0, tw);
    osd_fill(c, tx - 8, y + 108, osd_text_width(d.user_code, 1) + 16, 34, RGB(8, 8, 8));
    osd_text(c, tx, y + 117, d.user_code, C_TEXT, 1, tw);
    long left = (long)(exp - time(NULL));
    if (left < 0) left = 0;
    snprintf(line, sizeof(line), "Waiting for you to say yes%s",
             (frame_no / 20) % 4 == 0 ? "" : (frame_no / 20) % 4 == 1 ? "." : (frame_no / 20) % 4 == 2 ? ".." : "...");
    osd_text(c, tx, y + 156, line, C_DIM, 0, tw);
    snprintf(line, sizeof(line), "The code works for %ld:%02ld", left / 60, left % 60);
    osd_text(c, tx, y + 176, line, C_FAINT, 0, tw);
    y += (qs > 196 ? qs : 196) + 18;
  } else if (state == AU_STARTING) {
    osd_text(c, 40, y, "Getting a code from Google...", C_TEXT, 1, 0);
    y += 40;
  } else {
    osd_text(c, 40, y, "SIGN IN", C_ACCENT, 1, 0); y += 26;
    if (google_ok()) {
      snprintf(line, sizeof(line), "Signed in as %s.", google_account[0] ? google_account : "your Google account");
      osd_text(c, 40, y, line, C_GREEN, 0, W - 80); y += 20;
      osd_text_wrap(c, 40, y, ytapi_is_tv(api) ? "Home, subscriptions, history, watch later, liked videos and playlists all work. Press Y to sign out."
                                               : "Subscriptions, liked videos and playlists work (history and watch later need cookies.txt). Press Y to sign out.",
                    C_DIM, 0, W - 80, 2, 18);
      y += 42;
    } else if (ytapi_has_client(api)) {
      osd_text_wrap(c, 40, y, "Press A. The TV shows a code: on your phone, go to the address shown (or scan the QR code), enter the code and allow access. That's it.",
                    C_TEXT, 0, W - 80, 3, 18);
      y += 58;
      if (state == AU_FAILED && aerr[0]) { osd_text_wrap(c, 40, y, aerr, C_YELLOW, 0, W - 80, 2, 18); y += 38; }
    }
    /* cookies.txt from a PC: the fallback */
    if (cookies_ok) {
      time_t ct = (time_t)cookies_time;
      struct tm tm;
      localtime_r(&ct, &tm);
      strftime(t, sizeof(t), "%Y-%m-%d", &tm);
      snprintf(line, sizeof(line), "Also using cookies.txt from %s (Start reloads it).", t);
      osd_text(c, 40, y, line, C_GREEN, 0, W - 80); y += 26;
    } else if (!google_ok()) {
      osd_text_wrap(c, 40, y, "Or, from a Windows PC: run \"Get YouTube Cookies\" (in the youtube folder on your storage), then press Start here.",
                    C_DIM, 0, W - 80, 2, 18);
      y += 42;
    }
    y += 4;
    osd_text(c, 40, y, "STATUS", C_ACCENT, 1, 0); y += 24;
    snprintf(line, sizeof(line), "yt-dlp: %s%s%s", ytdlp_version[0] ? ytdlp_version : "checking...",
             update_note[0] ? " - " : "", update_note);
    osd_text(c, 40, y, line, strcmp(ytdlp_version, "not found") ? C_TEXT : C_YELLOW, 0, W - 80); y += 20;
    snprintf(line, sizeof(line), "Deno: %s    Core: %s", yenv.deno[0] ? "installed" : "not found (run the installer again)", CORE_VERSION);
    osd_text(c, 40, y, line, yenv.deno[0] ? C_TEXT : C_YELLOW, 0, W - 80);
  }
  if (state == AU_WAITING) draw_hints(c, "B Cancel");
  else if (google_ok()) draw_hints(c, "Y Sign out   Start Reload cookies.txt   X Update yt-dlp   B Back");
  else if (ytapi_has_client(api)) draw_hints(c, "A Sign in   Start Reload cookies.txt   X Update yt-dlp   B Back");
  else draw_hints(c, "Start Reload cookies.txt   X Update yt-dlp   B Back");
}

static void draw_modal(canvas *c)
{
  int bw = 520, bh = 170, bx = (W - bw) / 2, by = (H - bh) / 2;
  osd_blend(c, 0, 0, W, H, 0, 120);
  osd_fill(c, bx, by, bw, bh, C_PANEL);
  osd_fill(c, bx, by, bw, 4, C_ACCENT);
  osd_text(c, bx + 20, by + 18, modal_title, C_TEXT, 1, bw - 40);
  osd_text_wrap(c, bx + 20, by + 50, modal, C_TEXT, 0, bw - 40, 5, 18);
  osd_text(c, bx + 20, by + bh - 26, "Press A", C_DIM, 0, 0);
}

static void draw_toast(canvas *c)
{
  if (!toast[0] || frame_no > toast_until) return;
  int w = osd_text_width(toast, 0) + 24;
  if (w > W - 40) w = W - 40;
  int x = W - w - 24, y = 54;
  osd_blend(c, x, y, w, 26, 0, 190);
  osd_text(c, x + 12, y + 5, toast, C_TEXT, 0, w - 24);
}

static void draw_player(canvas *c)
{
  pstate s = pv.resolving ? PS_OPENING : player_state(pl);
  int pic = !pv.resolving && player_video(pl, c->px);
  if (!pic) {
    osd_fill(c, 0, 0, W, H, RGB(0, 0, 0));
    /* while it loads: the thumbnail, big enough to recognise */
    if (thumbs_draw(th, pv.item.id, c, (W - THUMB_W) / 2, (H - THUMB_H) / 2 - 20)) {}
  }
  if (pv.resolving || s == PS_OPENING || s == PS_BUFFERING) {
    const char *msg = pv.resolving ? "Asking YouTube" : s == PS_OPENING ? "Connecting" : "Buffering";
    static const char *dots[] = { "", ".", "..", "..." };
    char b[64];
    snprintf(b, sizeof(b), "%s%s", msg, dots[(frame_no / 15) % 4]);
    int w = osd_text_width("Asking YouTube...", 1) + 32;
    osd_blend(c, (W - w) / 2, H / 2 + 50, w, 34, 0, 170);
    osd_text(c, (W - w) / 2 + 16, H / 2 + 59, b, C_TEXT, 1, 0);
  }
  double pos = player_position(pl), dur = player_duration(pl);
  if (pv.seek_target >= 0) pos = pv.seek_target;
  int show = frame_no < pv.osd_until || player_paused(pl) || pv.seek_target >= 0 || pv.menu || !pic;
  int m = cfg.margin * W / 100, mh = cfg.margin * H / 100;
  if (show) {
    osd_blend(c, 0, 0, W, 66 + mh, 0, 170);
    osd_text_shadow(c, 24 + m, 14 + mh, pv.item.title, C_TEXT, 1, W - 48 - 2 * m);
    osd_text_shadow(c, 24 + m, 40 + mh, pv.item.channel, C_DIM, 0, W - 48 - 2 * m);
    osd_blend(c, 0, H - 76 - mh, W, 76 + mh, 0, 170);
    int bx = 24 + m, bw = W - 48 - 2 * m, by = H - 64 - mh;
    char a[16], b[16], line[64];
    if (pv.live) {
      osd_fill(c, bx, by, 56, 18, C_ACCENT);
      osd_text(c, bx + 12, by + 1, "LIVE", C_TEXT, 0, 0);
    } else {
      osd_fill(c, bx, by + 6, bw, 6, RGB(90, 90, 90));
      double buf = pos + player_buffered(pl);
      if (dur > 0) {
        int bf = (int)(bw * (buf > dur ? 1.0 : buf / dur));
        osd_fill(c, bx, by + 6, bf, 6, RGB(150, 150, 150));
        int f = (int)(bw * (pos > dur ? 1.0 : pos / dur));
        osd_fill(c, bx, by + 6, f, 6, C_ACCENT);
        osd_fill(c, bx + f - 5, by + 2, 10, 14, C_TEXT);
      }
      fmt_time(a, sizeof(a), pos);
      fmt_time(b, sizeof(b), dur);
      snprintf(line, sizeof(line), dur > 0 ? "%s / %s" : "%s", a, b);
      osd_text_shadow(c, bx, by + 22, line, C_TEXT, 0, 0);
    }
    player_info info;
    player_get_info(pl, &info);
    char asp[64];
    if (pv.aspect == ASPECT_AUTO && info.width && (info.bars_left || info.bars_top))
      snprintf(asp, sizeof(asp), "Picture: Auto (bars cropped)");
    else snprintf(asp, sizeof(asp), "Picture: %s", aspect_name(pv.aspect));
    osd_text_shadow(c, bx + bw - osd_text_width(asp, 0), by + 22, asp, C_DIM, 0, 0);
    osd_text_shadow(c, bx, by + 44, "A Pause  Left/Right 10s  L/R 1min  Y Picture  X Menu  B Stop", C_DIM, 0, bw);
    if (player_paused(pl)) {
      int w = osd_text_width("PAUSED", 1) + 32;
      osd_blend(c, (W - w) / 2, H / 2 - 20, w, 36, 0, 170);
      osd_text(c, (W - w) / 2 + 16, H / 2 - 10, "PAUSED", C_TEXT, 1, 0);
    }
  }
  if (pv.menu) {
    const char *items[5];
    char vol[48], asp[48], chan[160];
    snprintf(vol, sizeof(vol), "Volume: %d%%", cur_volume);
    snprintf(asp, sizeof(asp), "Picture: %s", aspect_name(pv.aspect));
    snprintf(chan, sizeof(chan), "More from %s", pv.item.channel[0] ? pv.item.channel : "this channel");
    items[0] = vol;
    items[1] = asp;
    items[2] = "Start from the beginning";
    items[3] = chan;
    items[4] = "Stop watching";
    int n = 5;
    int bw = 400, bh = 34 + n * 30, bx = (W - bw) / 2, by = (H - bh) / 2;
    osd_fill(c, bx, by, bw, bh, C_PANEL);
    osd_fill(c, bx, by, bw, 3, C_ACCENT);
    for (int i = 0; i < n; i++) {
      int yy = by + 16 + i * 30;
      if (i == pv.menu_sel) osd_fill(c, bx + 8, yy - 4, bw - 16, 26, C_SEL);
      osd_text(c, bx + 20, yy, items[i], C_TEXT, 0, bw - 40);
      if (i <= 1) osd_text(c, bx + bw - 44, yy, "< >", C_FAINT, 0, 0);
    }
  }
}

/* ---------- per-screen input ---------- */

static void home_input(view *v)
{
  if (P(B_UP)) v->sel = (v->sel + NHOME - 1) % NHOME;
  if (P(B_DOWN)) v->sel = (v->sel + 1) % NHOME;
  if (P(B_START)) { push_view(V_SEARCH, "Search"); kb_r = 1; kb_c = 0; return; }
  if (P(B_SELECT) && core_latest[0] && !core_updated && !job_running()) {
    job j;
    memset(&j, 0, sizeof(j));
    j.kind = JOB_CORE_UPDATE;
    snprintf(j.source, sizeof(j.source), "%s", core_latest);
    submit(&j);
    show_modal("Updating", "Installing %s. This takes a minute; keep YouTube open.", core_latest);
    return;
  }
  if (!P(OK_BTN)) return;
  const home_item *h = &home_items[v->sel];
  if (v->sel == 0) { push_view(V_SEARCH, "Search"); kb_r = 1; kb_c = 0; }
  else if (h->local) open_local_history();
  else if (home_api(h)) open_list(h->label, h->api);
  else if (h->cookie && (cookies_ok || h->needs == 0)) open_list(h->label, h->cookie);
  else if (h->api || h->cookie) {
    show_modal(h->label, google_ok() ? "This needs cookies.txt from your PC (see Sign in and help)."
                                     : "To see this, open Sign in and help and press A to sign in with a code from your phone.");
  } else { import_cookies(); push_view(V_HELP, "Sign in and help"); }
}

static void query_add(const char *s)
{
  size_t l = strlen(query), k = strlen(s);
  if (l + k < sizeof(query) - 1) memcpy(query + l, s, k + 1);
}
static void query_del(void)
{
  size_t l = strlen(query);
  if (l) query[l - 1] = 0;
}

static void search_input(void)
{
  uint32_t ch;
  while (key_next(&ch)) {
    if (ch == 8) query_del();
    else if (ch == 13) { if (query[0]) { run_search(query); return; } }
    else if (ch == 27) { pop_view(); return; }
    else if (ch >= 32 && ch < 127) { char s[2] = { (char)ch, 0 }; query_add(s); }
  }
  if (P(BACK_BTN)) { pop_view(); return; }
  if (P(B_START)) { if (query[0]) run_search(query); return; }
  if (P(ALT1_BTN)) query_del();
  if (P(ALT2_BTN)) query_add(" ");
  if (kb_r == 5) {                                     /* recent searches */
    if (P(B_UP)) { if (kb_recent > 0) kb_recent--; else { kb_r = 4; kb_c = 3; } }
    if (P(B_DOWN) && kb_recent < st.nsearch - 1) kb_recent++;
    if (P(B_SELECT)) { store_forget_search(&st, kb_recent); store_save(&st); if (kb_recent >= st.nsearch) kb_recent = st.nsearch - 1; if (st.nsearch == 0) kb_r = 4; }
    if (P(OK_BTN) && kb_recent >= 0 && kb_recent < st.nsearch) {
      snprintf(query, sizeof(query), "%s", st.searches[kb_recent]);
      run_search(query);
    }
    return;
  }
  int cols = kb_r == 4 ? KB_SPECIALS : 10;
  if (P(B_LEFT)) kb_c = (kb_c + cols - 1) % cols;
  if (P(B_RIGHT)) kb_c = (kb_c + 1) % cols;
  if (P(B_UP) && kb_r > 0) {
    if (kb_r == 4) kb_c = kb_c * 10 / KB_SPECIALS + 1;
    kb_r--;
  }
  if (P(B_DOWN)) {
    if (kb_r < 3) kb_r++;
    else if (kb_r == 3) { kb_r = 4; kb_c = kb_c * KB_SPECIALS / 10; }
    else if (kb_r == 4 && st.nsearch) { kb_r = 5; kb_recent = 0; }
  }
  if (kb_c >= (kb_r == 4 ? KB_SPECIALS : 10)) kb_c = (kb_r == 4 ? KB_SPECIALS : 10) - 1;
  if (P(OK_BTN)) {
    if (kb_r < 4) { char s[2] = { kb_rows[kb_r][kb_c], 0 }; query_add(s); }
    else if (kb_c == 0) query_add(" ");
    else if (kb_c == 1) query_del();
    else if (kb_c == 2) query[0] = 0;
    else if (query[0]) run_search(query);
  }
}

static void list_input(view *v)
{
  if (P(BACK_BTN)) { pop_view(); return; }
  if (P(B_START)) {
    if (v->local) { pop_view(); open_local_history(); return; }
    yt_list_free(&v->list);
    v->sel = v->top = 0;
    v->more = 0;
    if (ytapi_is_source(v->source)) ytapi_flush(api, v->source);
    load_list(v, 0);
    return;
  }
  int shown = v->list.n + (v->more ? 1 : 0);
  if (!shown) return;
  int rows = (H - 34 - 178) / 24;
  if (P(B_UP)) v->sel = v->sel > 0 ? v->sel - 1 : shown - 1;
  if (P(B_DOWN)) v->sel = v->sel < shown - 1 ? v->sel + 1 : 0;
  if (P(B_L) || P(B_LEFT)) { v->sel -= rows; if (v->sel < 0) v->sel = 0; }
  if (P(B_R) || P(B_RIGHT)) { v->sel += rows; if (v->sel > shown - 1) v->sel = shown - 1; }
  /* "Load more" loads by itself when you reach it */
  if (v->sel == v->list.n && v->more && !v->loading) load_list(v, 1);
  if (v->sel >= v->list.n) return;
  yt_item *it = &v->list.items[v->sel];
  /* thumbnails: this one first, then its neighbours */
  for (int d = 3; d >= 1; d--) {
    if (v->sel + d < v->list.n) thumbs_want(th, v->list.items[v->sel + d].id);
    if (v->sel - d >= 0) thumbs_want(th, v->list.items[v->sel - d].id);
  }
  if (!it->is_list) thumbs_want(th, it->id);
  if (P(ALT2_BTN) && !it->is_list) { open_channel(it->channel, it->channel_id); return; }
  if (P(OK_BTN)) {
    if (it->is_list) open_list(it->title[0] ? it->title : "Playlist", it->url);
    else if (it->live == 2) show_toast("Not live yet");
    else start_playback(it, (int)(v - views), v->sel);
  }
}

static void help_input(void)
{
  pthread_mutex_lock(&au.mu);
  int state = au.state;
  pthread_mutex_unlock(&au.mu);
  if (state == AU_DONE) {
    auth_stop();
    au.state = AU_IDLE;
    show_toast("Signed in as %s", google_account[0] ? google_account : "your Google account");
  }
  if (P(BACK_BTN)) {
    if (state == AU_WAITING || state == AU_STARTING) { auth_stop(); au.state = AU_IDLE; return; }
    pop_view();
    return;
  }
  if (state == AU_WAITING || state == AU_STARTING) return;
  if (P(B_START)) {
    import_cookies();
    show_toast(cookies_ok ? "cookies.txt loaded" : "No cookies.txt yet - run the PC helper");
  }
  if (P(OK_BTN) && ytapi_has_client(api) && !google_ok()) auth_start();
  if (P(ALT2_BTN) && google_ok()) {
    ytapi_sign_out(api);
    google_account[0] = 0;
    show_toast("Signed out");
  }
  if (P(ALT1_BTN)) {
    job j;
    memset(&j, 0, sizeof(j));
    j.kind = JOB_UPDATE;
    submit(&j);
    show_toast("Updating yt-dlp...");
  }
}

static void apply_seek_now(void)
{
  if (pv.seek_target >= 0) player_seek(pl, pv.seek_target);
  pv.seek_target = -1;
}

/* Move the volume one notch along volume_steps (the X menu, L2/R2). */
static void step_volume(int dir)
{
  int best = 0;
  for (int i = 1; i < NVOL; i++)
    if (abs(volume_steps[i] - cur_volume) < abs(volume_steps[best] - cur_volume)) best = i;
  int i = best + dir;
  if (i < 0) i = 0;
  if (i >= NVOL) i = NVOL - 1;
  cur_volume = volume_steps[i];
  show_toast("Volume %d%%", cur_volume);
}

static void player_input(void)
{
  int osd = cfg.refresh * cfg.osd_seconds;
  if (pv.menu) {
    if (P(B_UP)) pv.menu_sel = (pv.menu_sel + 4) % 5;
    if (P(B_DOWN)) pv.menu_sel = (pv.menu_sel + 1) % 5;
    if (P(BACK_BTN) || P(B_X) || P(B_Y)) { pv.menu = 0; return; }
    int lr = P(B_LEFT) || P(B_RIGHT);
    if (P(OK_BTN) || ((pv.menu_sel == 0 || pv.menu_sel == 1) && lr)) {
      switch (pv.menu_sel) {
      case 0: step_volume(P(B_LEFT) ? -1 : 1); break;
      case 1:
        pv.aspect = (aspect_mode)((pv.aspect + (P(B_LEFT) ? ASPECT_COUNT - 1 : 1)) % ASPECT_COUNT);
        player_set_aspect(pl, pv.aspect);
        break;
      case 2: pv.menu = 0; player_seek(pl, 0); break;
      case 3: {
        yt_item it = pv.item;
        pv.menu = 0;
        stop_playback(1);
        open_channel(it.channel, it.channel_id);
        break;
      }
      case 4: pv.menu = 0; stop_playback(1); break;
      }
    }
    return;
  }
  if (P(BACK_BTN)) { stop_playback(1); return; }
  if (pv.resolving) return;
  pstate s = player_state(pl);
  if (s == PS_ERROR) {
    char e[200];
    player_error(pl, e, sizeof(e));
    stop_playback(1);
    show_modal("Can't play this video", "%s", e[0] ? e : "The stream stopped.");
    return;
  }
  if (P(OK_BTN) || (P(B_START) && !pv.live)) {
    player_pause(pl, !player_paused(pl));
    pv.osd_until = frame_no + osd;
  }
  if (P(ALT2_BTN)) {
    pv.aspect = (aspect_mode)((pv.aspect + 1) % ASPECT_COUNT);
    player_set_aspect(pl, pv.aspect);
    show_toast("Picture: %s", aspect_name(pv.aspect));
  }
  if (P(ALT1_BTN)) { pv.menu = 1; pv.menu_sel = 0; }
  if (P(B_UP)) pv.osd_until = frame_no + osd;
  if (P(B_DOWN)) pv.osd_until = 0;
  if (P(B_SELECT) && !pv.live) { player_seek(pl, 0); pv.osd_until = frame_no + osd; }
  if (P(B_L2)) { step_volume(-1); pv.osd_until = frame_no + osd; }
  if (P(B_R2)) { step_volume(1); pv.osd_until = frame_no + osd; }
  if (!pv.live) {
    double step = 0;
    if (P(B_LEFT)) step = held[B_LEFT] > 60 ? -30 : -10;
    if (P(B_RIGHT)) step = held[B_RIGHT] > 60 ? 30 : 10;
    if (P(B_L)) step = -60;
    if (P(B_R)) step = 60;
    if (step != 0) {
      double base = pv.seek_target >= 0 ? pv.seek_target : player_position(pl);
      double dur = player_duration(pl);
      double t = base + step;
      if (t < 0) t = 0;
      if (dur > 0 && t > dur - 1) t = dur - 1;
      pv.seek_target = t;
      pv.seek_at = frame_no + cfg.refresh * 2 / 5;     /* gather presses, then seek once */
      pv.osd_until = frame_no + osd;
    }
  }
  if (pv.seek_target >= 0 && frame_no >= pv.seek_at && !held[B_LEFT] && !held[B_RIGHT] && !held[B_L] && !held[B_R])
    apply_seek_now();
}

/* ---------- content files ---------- */

/* roms/youtube/<name>.txt: empty (or comments) opens the menu. A line can
 * also be a search ("search: lofi"), a YouTube link (video, playlist or
 * channel) or one of :ytsubs :ytrec :ythistory :ytwatchlater :ytfav. */
static void open_content(const char *path)
{
  FILE *f = path && *path ? fopen(path, "r") : NULL;
  char line[600] = "";
  if (f) {
    char buf[600];
    while (fgets(buf, sizeof(buf), f)) {
      char *s = buf;
      while (*s == ' ' || *s == '\t') s++;
      s[strcspn(s, "\r\n")] = 0;
      if (!*s || *s == '#' || *s == ';') continue;
      snprintf(line, sizeof(line), "%s", s);
      break;
    }
    fclose(f);
  }
  if (!line[0]) return;
  char name[256] = "List";
  if (path) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    snprintf(name, sizeof(name), "%s", basename(tmp));
    char *dot = strrchr(name, '.');
    if (dot) *dot = 0;
  }
  if (!strncasecmp(line, "search:", 7)) {
    char *q = line + 7;
    while (*q == ' ') q++;
    snprintf(query, sizeof(query), "%s", q);
    run_search(query);
  } else if (strstr(line, "watch?v=") || strstr(line, "youtu.be/") || strstr(line, "/shorts/")) {
    yt_item it;
    memset(&it, 0, sizeof(it));
    const char *id = strstr(line, "watch?v=") ? strstr(line, "watch?v=") + 8
                   : strstr(line, "youtu.be/") ? strstr(line, "youtu.be/") + 9 : strstr(line, "/shorts/") + 8;
    size_t n = strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-");
    if (n >= sizeof(it.id)) n = sizeof(it.id) - 1;
    memcpy(it.id, id, n);
    snprintf(it.title, sizeof(it.title), "%s", name);
    it.views = -1;
    start_playback(&it, -1, -1);
  } else if (line[0] == ':' || strstr(line, "youtube.com/")) {
    open_list(name, line);
  }
}

/* ---------- libretro API ---------- */

static int loaded;
static int geometry_240;
static int16_t abuf[AUDIO_RATE / 50 * 2 + 16];

RETRO_API unsigned retro_api_version(void) { return RETRO_API_VERSION; }

RETRO_API void retro_set_environment(retro_environment_t cb)
{
  env_cb = cb;
  bool no_game = true;
  cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &no_game);
  cb(RETRO_ENVIRONMENT_SET_VARIABLES, (void *)variables);
  struct retro_log_callback lc;
  if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &lc)) log_cb = lc.log;
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t cb) { (void)cb; }
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }

RETRO_API void retro_get_system_info(struct retro_system_info *info)
{
  memset(info, 0, sizeof(*info));
  info->library_name = "YouTube";
  info->library_version = CORE_VERSION;
  info->valid_extensions = "txt";
  info->need_fullpath = true;
  info->block_extract = true;
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info)
{
  memset(info, 0, sizeof(*info));
  info->geometry.base_width = W;
  info->geometry.base_height = cfg.out240 ? H / 2 : H;
  info->geometry.max_width = W;
  info->geometry.max_height = H;
  info->geometry.aspect_ratio = 4.0f / 3.0f;
  info->timing.fps = cfg.refresh;
  info->timing.sample_rate = AUDIO_RATE;
}

RETRO_API void retro_init(void)
{
  fb = calloc((size_t)W * H, 4);
  out240 = calloc((size_t)W * (H / 2), 4);
  fbshrink = calloc((size_t)W * H, 4);
  pthread_mutex_init(&wk.mu, NULL);
  pthread_cond_init(&wk.cv, NULL);
}

RETRO_API void retro_deinit(void)
{
  free(fb);
  free(out240);
  free(fbshrink);
  fb = out240 = fbshrink = NULL;
}

RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device) { (void)port; (void)device; }
RETRO_API void retro_reset(void) {}

RETRO_API bool retro_load_game(const struct retro_game_info *game)
{
  enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
  if (!env_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt)) { logf_(RETRO_LOG_ERROR, "XRGB8888 not supported"); return false; }
  struct retro_keyboard_callback kcb = { keyboard_cb };
  env_cb(RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK, &kcb);
  read_settings();
  cur_volume = cfg.volume;
  geometry_240 = cfg.out240;

  char err[256];
  if (ffapi_load(err, sizeof(err)) != 0) {
    logf_(RETRO_LOG_ERROR, "FFmpeg: %s", err);
    return false;
  }
  p_av_log_set_level(AV_LOG_ERROR);
  p_avformat_network_init();

  content_path[0] = 0;
  if (game && game->path) snprintf(content_path, sizeof(content_path), "%s", game->path);
  setup_paths(content_path);
  import_cookies();
  const char *sd = NULL;
  if (env_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &sd) && sd && *sd) snprintf(save_dir, sizeof(save_dir), "%s", sd);
  else snprintf(save_dir, sizeof(save_dir), "%s", data_dir);
  store_init(&st, save_dir);
  store_load(&st);
  logf_(RETRO_LOG_INFO, "core %s: storage %s, yt-dlp %s, deno %s, cookies %s, saves %s", CORE_VERSION,
        storage_dir, yenv.ytdlp, yenv.deno[0] ? yenv.deno : "-", cookies_ok ? yenv.cookies : "-", save_dir);

  {
    char cf[600], tf[600];
    gclient gc;
    snprintf(cf, sizeof(cf), "%s/google-client.txt", data_dir);
    gauth_client_load(&gc, cf);
    snprintf(tf, sizeof(tf), "%s/%s", exists(home_dir) ? home_dir : data_dir, gc.tv ? "youtube-tv-token" : "google-token");
    api = ytapi_create(&gc, tf);
    google_account[0] = 0;
    logf_(RETRO_LOG_INFO, "sign-in: %s, %s", gc.tv ? "YouTube on TV" : ytapi_has_client(api) ? "own Google client" : "no client",
          ytapi_signed_in(api) ? "signed in" : "not signed in");
  }
  pthread_mutex_init(&au.mu, NULL);
  au.state = AU_IDLE;
  pl = player_create();
  th = thumbs_create();
  if (!pl) return false;
  wk.stop = 0;
  wk.live = pthread_create(&wk.th, NULL, worker, NULL) == 0;
  bg_cancel = 0;
  bg_live = pthread_create(&bg_th, NULL, background, NULL) == 0;

  nviews = 0;
  push_view(V_HOME, "YouTube");
  open_content(content_path);
  loaded = 1;
  return true;
}

RETRO_API bool retro_load_game_special(unsigned type, const struct retro_game_info *info, size_t num)
{
  (void)type; (void)info; (void)num;
  return false;
}

RETRO_API void retro_unload_game(void)
{
  if (!loaded) return;
  stop_playback(1);
  store_save(&st);
  pthread_mutex_lock(&wk.mu);
  wk.stop = 1;
  wk.cancel = 1;
  pthread_cond_broadcast(&wk.cv);
  pthread_mutex_unlock(&wk.mu);
  if (wk.live) pthread_join(wk.th, NULL);
  wk.live = 0;
  if (wk.has_ready) { result_free(&wk.ready); wk.has_ready = 0; }
  bg_cancel = 1;
  if (bg_live) pthread_join(bg_th, NULL);
  bg_live = 0;
  auth_stop();
  thumbs_destroy(th);
  th = NULL;
  player_destroy(pl);
  pl = NULL;
  while (nviews) view_free(&views[--nviews]);
  store_free(&st);
  ytapi_destroy(api);
  api = NULL;
  loaded = 0;
}

RETRO_API unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }
RETRO_API void *retro_get_memory_data(unsigned id) { (void)id; return NULL; }
RETRO_API size_t retro_get_memory_size(unsigned id) { (void)id; return 0; }
RETRO_API size_t retro_serialize_size(void) { return 0; }
RETRO_API bool retro_serialize(void *data, size_t size) { (void)data; (void)size; return false; }
RETRO_API bool retro_unserialize(const void *data, size_t size) { (void)data; (void)size; return false; }
RETRO_API void retro_cheat_reset(void) {}
RETRO_API void retro_cheat_set(unsigned index, bool enabled, const char *code) { (void)index; (void)enabled; (void)code; }

static void handle_results(void)
{
  result r;
  if (!take_result(&r)) return;
  if (r.kind == JOB_LIST) {
    view *v = r.view >= 0 && r.view < nviews ? &views[r.view] : NULL;
    if (v && v->loading && v->job_gen == r.gen) {
      v->loading = 0;
      if (r.ok) {
        if (!r.append) { yt_list_free(&v->list); v->sel = v->top = 0; }
        for (int i = 0; i < r.list.n; i++) {
          if (v->list.n == v->list.cap) {
            int cap = v->list.cap ? v->list.cap * 2 : 64;
            yt_item *ni = realloc(v->list.items, sizeof(yt_item) * (size_t)cap);
            if (!ni) break;
            v->list.items = ni;
            v->list.cap = cap;
          }
          v->list.items[v->list.n++] = r.list.items[i];
        }
        v->more = r.list.n >= PAGE_ITEMS;
        if (!v->list.n) snprintf(v->err, sizeof(v->err), "This list is empty.");
        if (v->sel > v->list.n) v->sel = v->list.n ? v->list.n - 1 : 0;
      } else {
        v->more = 0;
        if (v->list.n) show_toast("%s", r.err);
        else snprintf(v->err, sizeof(v->err), "%s", r.err);
      }
    }
  } else if (r.kind == JOB_RESOLVE) {
    if (pv.active && pv.resolving && r.gen == pv.job_gen) {
      if (r.ok) got_stream(&r);
      else {
        pv.active = 0;
        pv.resolving = 0;
        show_modal("Can't play this video", "%s", r.err);
      }
    }
  } else if (r.kind == JOB_CORE_UPDATE) {
    if (r.ok) {
      core_updated = 1;
      show_modal("Update installed", "Close YouTube and open it again to use %s.", core_latest);
    } else {
      show_modal("Update failed", "%s", r.err[0] ? r.err : "The installer stopped.");
    }
  } else if (r.kind == JOB_UPDATE) {
    show_toast("%s", r.err[0] ? r.err : "Update finished");
    snprintf(update_note, sizeof(update_note), "%s", r.err);
    yt_env e = yenv;
    char v[64];
    if (yt_version(&e, v, sizeof(v)) == 0) snprintf(ytdlp_version, sizeof(ytdlp_version), "%s", v);
  }
  result_free(&r);
}

static void apply_settings_change(void)
{
  bool upd = false;
  if (!env_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &upd) || !upd) return;
  int old_refresh = cfg.refresh;
  aspect_mode old_aspect = cfg.aspect;
  int old_volume = cfg.volume;
  read_settings();
  if (cfg.volume != old_volume) cur_volume = cfg.volume;
  if (cfg.refresh != old_refresh) {
    struct retro_system_av_info av;
    retro_get_system_av_info(&av);
    env_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av);
    geometry_240 = cfg.out240;
  } else if (cfg.out240 != geometry_240) {
    struct retro_system_av_info av;
    retro_get_system_av_info(&av);
    env_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &av.geometry);
    geometry_240 = cfg.out240;
  }
  if (cfg.aspect != old_aspect && pv.active) { pv.aspect = cfg.aspect; player_set_aspect(pl, pv.aspect); }
  if (pl) player_set_margin(pl, cfg.margin);
}

/* Scale S16 stereo by percent, clamping at the limits (a simple boost for quiet
 * videos; above 100% loud parts may clip, quiet ones just get louder). */
static void apply_volume(int16_t *buf, size_t frames, int percent)
{
  if (percent == 100) return;
  for (size_t i = 0; i < frames * 2; i++) {
    int v = buf[i] * percent / 100;
    buf[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
  }
}

RETRO_API void retro_run(void)
{
  frame_no++;
  apply_settings_change();
  poll_input();
  handle_results();

  if (modal[0]) {
    if (P(OK_BTN) || P(BACK_BTN) || P(B_START)) modal[0] = 0;
  } else if (pv.active) {
    player_input();
  } else {
    view *v = top_view();
    if (v) {
      switch (v->type) {
      case V_HOME: home_input(v); break;
      case V_SEARCH: search_input(); break;
      case V_LIST: list_input(v); break;
      case V_HELP: help_input(); break;
      }
    }
  }

  /* the video ended: back to the list, or on to the next one */
  if (pv.active && !pv.resolving && player_state(pl) == PS_ENDED) {
    stop_playback(0);
    if (cfg.autoplay) play_next_in_list();
  }
  /* remember the position now and then, in case the power goes. Save on a
   * background thread: the file lives on the network share, and a slow write
   * from inside this loop would hitch audio and video. */
  if (pv.active && !pv.resolving && !pv.live && frame_no >= pv.save_at && player_state(pl) == PS_PLAYING) {
    store_touch(&st, &pv.item, player_position(pl), (long long)time(NULL));
    store_save_async(&st);
    pv.save_at = frame_no + cfg.refresh * 30;
  }
  if (pv.active && !pv.resolving && !pv.announced && player_state(pl) == PS_PLAYING) {
    pv.announced = 1;
    if (pv.start >= 15) {
      char t[16];
      fmt_time(t, sizeof(t), pv.start);
      show_toast("Resumed at %s - Select starts over", t);
    }
  }

  /* Every ~2 s while playing, log the pipeline's health so a freeze shows its
   * cause in /tmp/youtube-core.log: audio buffered ahead, pictures queued, and
   * running counts of late (dropped) frames, audio underruns and reconnects. */
  if (pv.active && !pv.resolving && player_state(pl) == PS_PLAYING && frame_no % (cfg.refresh * 2) == 0) {
    player_stats ps;
    player_get_stats(pl, &ps);
    logf_(RETRO_LOG_INFO, "play %.0fs: audio %.1fs ahead, %d pics queued, late %ld, underruns %ld, reconnects %ld",
          player_position(pl), ps.abuffered, ps.vqueue, ps.late, ps.underruns, ps.reopens);
  }
  /* Log stalls so /tmp/youtube-core.log shows whether the buffer drains (too
   * little bandwidth) or never fills (the stream is being throttled). */
  {
    static pstate prev_ps = PS_IDLE;
    static int stall_frame = 0, stalls = 0;
    if (pv.active && !pv.resolving) {
      pstate ps = player_state(pl);
      if (ps != prev_ps) {
        if (prev_ps == PS_PLAYING && ps == PS_BUFFERING) {
          stall_frame = frame_no;
          logf_(RETRO_LOG_INFO, "stall #%d at %.0fs: buffered only %.1fs ahead",
                ++stalls, player_position(pl), player_buffered(pl));
        } else if (prev_ps == PS_BUFFERING && ps == PS_PLAYING && stall_frame) {
          logf_(RETRO_LOG_INFO, "resumed after %.1fs paused (now %.1fs buffered)",
                (frame_no - stall_frame) / (double)cfg.refresh, player_buffered(pl));
        }
        prev_ps = ps;
      }
    } else { prev_ps = PS_IDLE; stall_frame = 0; stalls = 0; }
  }
  /* audio */
  size_t frames = (size_t)(AUDIO_RATE / cfg.refresh);
  if (pv.active && !pv.resolving) player_audio(pl, abuf, frames, 1.0 / cfg.refresh);
  else memset(abuf, 0, frames * 4);
  apply_volume(abuf, frames, cur_volume);

  /* picture */
  canvas c = { fb, W, H };
  if (pv.active) draw_player(&c);
  else {
    draw_bg(&c);
    view *v = top_view();
    if (v) {
      switch (v->type) {
      case V_HOME: draw_home(&c, v); break;
      case V_SEARCH: draw_search(&c, v); break;
      case V_LIST: draw_list(&c, v); break;
      case V_HELP: draw_help(&c, v); break;
      }
    }
  }
  draw_toast(&c);
  if (modal[0]) draw_modal(&c);

  if (cfg.screen_pct < 100) shrink_frame(fb, cfg.screen_pct);

  if (geometry_240) {
    /* 240p: average each pair of lines (text sits on even lines, two tall, so
     * it comes out sharp) */
    for (int y = 0; y < H / 2; y++) {
      const uint32_t *a = fb + (size_t)(2 * y) * W, *b = a + W;
      uint32_t *o = out240 + (size_t)y * W;
      for (int x = 0; x < W; x++) o[x] = (((a[x] ^ b[x]) & 0xFEFEFEFEu) >> 1) + (a[x] & b[x]);
    }
    video_cb(out240, W, H / 2, (size_t)W * 4);
  } else {
    video_cb(fb, W, H, (size_t)W * 4);
  }
  size_t done = 0;
  while (done < frames) done += audio_batch_cb(abuf + done * 2, frames - done);
}
