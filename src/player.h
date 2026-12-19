/* player.h - plays one YouTube video: FFmpeg demux/decode on background
 * threads, pulled by the libretro core once per frame.
 *
 * YouTube serves video and audio as separate streams (DASH), so the player
 * opens up to two inputs, each on its own thread. Audio is the master clock.
 * Decoded pictures are scaled straight onto a 640x480 canvas, cropped and
 * letterboxed by the aspect mode (see aspect.h). */
#ifndef YT_PLAYER_H
#define YT_PLAYER_H

#include <stddef.h>
#include <stdint.h>

#include "aspect.h"

#define CANVAS_W 640
#define CANVAS_H 480
#ifndef AUDIO_RATE
#define AUDIO_RATE 48000          /* output audio: S16 stereo */
#endif

typedef enum {
  PS_IDLE = 0,
  PS_OPENING,     /* connecting, probing */
  PS_BUFFERING,   /* waiting for enough audio and a picture */
  PS_PLAYING,
  PS_ENDED,
  PS_ERROR,
} pstate;

typedef struct {
  const char *video_url;    /* video, or video+audio in one stream */
  const char *audio_url;    /* separate audio stream, or NULL */
  const char *user_agent;   /* HTTP User-Agent, or NULL */
  double start;             /* seconds to start at (resume) */
  double duration;          /* from yt-dlp, used until the stream says (0 = unknown) */
  int live;                 /* a live stream: no seeking, no duration */
} player_source;

typedef struct {
  int width, height;        /* decoded frame */
  int bars_top, bars_left;  /* detected black bars */
  rect crop, dst;           /* what is shown, and where */
  char vcodec[24], acodec[24];
  double fps;
} player_info;

typedef struct player player;

player *player_create(void);
void player_destroy(player *p);

/* Start playing (returns at once; the work happens on threads). */
int player_open(player *p, const player_source *src);
/* Stop and join the threads. Safe when idle. */
void player_close(player *p);

pstate player_state(player *p);
/* The reason for PS_ERROR, copied into buf. */
void player_error(player *p, char *buf, size_t n);
void player_get_info(player *p, player_info *info);

void player_pause(player *p, int on);
int player_paused(player *p);
/* Seek to t seconds (clamped). The last picture stays up until the new one. */
void player_seek(player *p, double t);
double player_position(player *p);
double player_duration(player *p);
/* Seconds of audio decoded ahead of the clock. */
double player_buffered(player *p);

/* Running diagnostics, for the log, to tell apart freeze causes. */
typedef struct {
  int vqueue;        /* decoded pictures queued right now */
  double abuffered;  /* seconds of audio ahead of the clock */
  long late;         /* video frames dropped for arriving late (slow decode / behind) */
  long underruns;    /* times the audio ran dry while playing (rebuffers) */
  long reopens;      /* times an input reconnected mid-video */
} player_stats;
void player_get_stats(player *p, player_stats *s);

void player_set_aspect(player *p, aspect_mode m);
void player_set_margin(player *p, int percent);

/* Fill exactly `frames` stereo frames (silence when there is nothing to play)
 * and advance the clock. Call once per retro_run, before player_video. */
void player_audio(player *p, int16_t *out, size_t frames, double frame_seconds);
/* Copy the picture due now onto the canvas (CANVAS_W x CANVAS_H XRGB8888).
 * Returns 1 if the canvas holds a picture, 0 if there is none yet. */
int player_video(player *p, uint32_t *canvas);

#endif
