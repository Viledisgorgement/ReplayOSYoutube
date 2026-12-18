/* ytdlp.h - everything YouTube goes through yt-dlp, run as a child process.
 *
 * yt-dlp does the hard part (sign-in cookies, YouTube's JavaScript challenges
 * with Deno, picking formats); the core only reads the few fields it asks for
 * with --print, one line per item, fields separated by 0x1f. All calls block,
 * so they run on the core's worker thread, never in retro_run. */
#ifndef YT_YTDLP_H
#define YT_YTDLP_H

#include <stddef.h>

typedef struct {
  char ytdlp[512];      /* the yt-dlp program */
  char deno[512];       /* Deno, for YouTube's JavaScript challenges ("" = let yt-dlp look) */
  char cookies[512];    /* Netscape cookies.txt ("" = not signed in) */
  char cache[512];      /* yt-dlp's cache folder ("" = its default) */
  char tmpdir[256];     /* TMPDIR for yt-dlp's one-file program ("" = /tmp) */
  int mark_watched;     /* add what we play to the YouTube watch history */
} yt_env;

typedef struct {
  char id[64];          /* video id, or playlist/channel id */
  char title[256];
  char channel[128];
  char channel_id[64];
  char url[320];
  int duration;         /* seconds, 0 = unknown */
  long long views;      /* -1 = unknown */
  int live;             /* 1 = live now, 2 = upcoming */
  int is_list;          /* a playlist or channel, not a video */
  int is_short;         /* a YouTube Short (vertical, short clip) */
} yt_item;

typedef struct {
  yt_item *items;
  int n, cap;
} yt_list;

typedef struct {
  char *video_url;
  char *audio_url;      /* NULL when the video stream has the sound too */
  char *user_agent;
  char title[256];
  char channel[128];
  char channel_id[64];
  double duration;
  int live;
  int height;
} yt_stream;

/* Cancellation: another thread sets *cancel to stop a running call (the child
 * is killed). */
typedef struct {
  volatile int *cancel;
  int timeout_s;
} yt_ctl;

/* A list: source is anything yt-dlp takes (ytsearchN:query, :ytsubs, a
 * playlist or channel URL). Items first..last (1-based). 0 on success; on
 * failure a short reason for the TV goes in err. */
int yt_list_fetch(const yt_env *env, const yt_ctl *ctl, const char *source, int first, int last,
                  yt_list *out, char *err, size_t errlen);
void yt_list_free(yt_list *l);

/* Stream URLs for one video, at most max_height lines tall. */
int yt_stream_resolve(const yt_env *env, const yt_ctl *ctl, const char *video, int max_height,
                      yt_stream *out, char *err, size_t errlen);
void yt_stream_free(yt_stream *s);

/* yt-dlp's version ("" when it won't run). */
int yt_version(const yt_env *env, char *out, size_t n);
/* yt-dlp -U: update yt-dlp itself. 0 = ran (out says what happened). */
int yt_self_update(const yt_env *env, const yt_ctl *ctl, char *out, size_t n);

/* Run any program (curl, bash): exit status, or -1; its output (stdout, else
 * the end of stderr) in out. */
int yt_exec(const char *const argv[], int timeout_s, volatile int *cancel, char *out, size_t n);

/* The same, with all of stdout (malloc'd, NUL-terminated) in *out. */
int yt_exec_full(const char *const argv[], int timeout_s, volatile int *cancel, char **out);

/* The curl program (YOUTUBE_CURL overrides it, for the tests). */
const char *yt_curl(void);

/* Parsing, separate so the tests can feed it canned output. */
int yt_parse_item(char *line, yt_item *it);
int yt_parse_stream(char *line, yt_stream *s);
/* A short message for the TV from yt-dlp's stderr. */
void yt_friendly_error(const char *stderr_text, char *err, size_t errlen);

/* The --print templates (exposed for the tests). */
extern const char *const YT_ITEM_TEMPLATE;
extern const char *const YT_STREAM_TEMPLATE;
/* The -f format choice for a height limit. */
void yt_format_for(int max_height, char *out, size_t n);

#endif
