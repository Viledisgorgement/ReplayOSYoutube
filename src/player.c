#define _GNU_SOURCE                   /* pthread_setname_np */
#include "player.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ffapi.h"

#define VQ 60                                 /* decoded pictures held (canvas size each): ~2 s at 30 fps */
#define AQ_FRAMES (AUDIO_RATE * 30)           /* 30 s of audio: a deep cushion for a weak Wi-Fi link */
#define NANCHOR 64
#define PREROLL 3.0                           /* seconds of audio before playing: ride out early dips */
#define REBUFFER 6.0                          /* ... after running dry: refill well so it doesn't re-stall at once */
#define MEASURE_EVERY 6                       /* bar detection: every n-th picture */
#define REOPEN_TRIES 3

typedef struct { uint32_t *px; double pts; } vslot;
typedef struct { uint64_t pos; double pts; } anchor;

typedef struct input input;

struct player {
  pthread_mutex_t mu;
  pthread_cond_t cv;
  atomic_int abort;
  atomic_int state;
  char err[200];

  input *in[2];
  int nin;
  int has_audio, has_video;     /* some input carries it */
  int live;
  double duration;              /* seconds, 0 = unknown */

  /* seeking: inputs compare their generation with this */
  int seek_gen;
  double seek_target;

  /* pictures */
  vslot vq[VQ];
  int vhead, vcount;
  int veof;                     /* the video input reached the end */
  uint32_t *shown;
  int have_shown;
  player_info info;
  atomic_int aspect, margin;
  atomic_int layout_gen;        /* bumps when aspect/margin change */

  /* audio */
  int16_t *aq;
  uint64_t awrite, aread;
  anchor anc[NANCHOR];
  int nanc;
  int aeof;
  double clock;                 /* seconds: the audio being played now */
  int paused;
  int rebuffering;

  /* diagnostics */
  atomic_long st_late;
  atomic_long st_underruns;
  atomic_long st_reopens;
};

struct input {
  player *p;
  pthread_t th;
  int th_live;
  char *url;
  char *ua;
  int want_v, want_a;
  int gen;
  double start;
  AVFormatContext *fmt;
  int vi, ai;
  AVCodecContext *vdec, *adec;
  AVRational vtb, atb;
  struct SwsContext *sws;
  SwrContext *swr;
  int swr_rate, swr_ch, swr_fmt;
  aspect_tracker bars;
  long vframes;
  int layout_seen;
  double skip_until;            /* after a seek: drop what comes before */
  double next_apts;             /* audio without timestamps continues from here */
  double last_pts;              /* for reopening after a dropped connection */
  int reopen_left;
};

static void timed_wait(player *p, long ms)
{
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  ts.tv_nsec += ms * 1000000L;
  if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
  pthread_cond_timedwait(&p->cv, &p->mu, &ts);
}

static void set_error(player *p, const char *what, int code)
{
  char buf[96] = "";
  if (code) p_av_strerror(code, buf, sizeof(buf));
  pthread_mutex_lock(&p->mu);
  if (atomic_load(&p->state) != PS_ERROR)
    snprintf(p->err, sizeof(p->err), "%s%s%s", what, code ? ": " : "", buf);
  atomic_store(&p->state, PS_ERROR);
  pthread_cond_broadcast(&p->cv);
  pthread_mutex_unlock(&p->mu);
}

static int interrupt_cb(void *opaque)
{
  input *in = opaque;
  return atomic_load(&in->p->abort);
}

/* ---------- inputs ---------- */

static void input_close_av(input *in)
{
  if (in->vdec) p_avcodec_free_context(&in->vdec);
  if (in->adec) p_avcodec_free_context(&in->adec);
  if (in->fmt) p_avformat_close_input(&in->fmt);
  in->vi = in->ai = -1;
}

static AVCodecContext *open_decoder(AVStream *st, int threads)
{
  const AVCodec *codec = p_avcodec_find_decoder(st->codecpar->codec_id);
  if (!codec) return NULL;
  AVCodecContext *c = p_avcodec_alloc_context3(codec);
  if (!c) return NULL;
  if (p_avcodec_parameters_to_context(c, st->codecpar) < 0) { p_avcodec_free_context(&c); return NULL; }
  c->thread_count = threads;
  c->pkt_timebase = st->time_base;
  if (p_avcodec_open2(c, codec, NULL) < 0) { p_avcodec_free_context(&c); return NULL; }
  return c;
}

/* Open the URL and its decoders. Returns 0 or an AVERROR. */
static int input_open_av(input *in, const char **what)
{
  AVDictionary *opt = NULL;
  p_av_dict_set(&opt, "reconnect", "1", 0);
  p_av_dict_set(&opt, "reconnect_streamed", "1", 0);
  p_av_dict_set(&opt, "reconnect_on_network_error", "1", 0);
  p_av_dict_set(&opt, "reconnect_delay_max", "4", 0);
  p_av_dict_set(&opt, "multiple_requests", "1", 0);   /* reuse the HTTP connection: googlevideo serves in chunks */
  p_av_dict_set(&opt, "rw_timeout", "15000000", 0);
  if (in->ua && *in->ua) p_av_dict_set(&opt, "user_agent", in->ua, 0);
  in->fmt = p_avformat_alloc_context();
  if (!in->fmt) { p_av_dict_free(&opt); *what = "out of memory"; return AVERROR(ENOMEM); }
  in->fmt->interrupt_callback.callback = interrupt_cb;
  in->fmt->interrupt_callback.opaque = in;
  int r = p_avformat_open_input(&in->fmt, in->url, NULL, &opt);
  p_av_dict_free(&opt);
  if (r < 0) { *what = "Can't open the video"; return r; }
  r = p_avformat_find_stream_info(in->fmt, NULL);
  if (r < 0) { *what = "Can't read the video"; return r; }

  in->vi = in->want_v ? p_av_find_best_stream(in->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0) : -1;
  in->ai = in->want_a ? p_av_find_best_stream(in->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0) : -1;
  if (in->vi < 0) in->vi = -1;
  if (in->ai < 0) in->ai = -1;
  if (in->vi < 0 && in->ai < 0) { *what = "No picture or sound in the stream"; return AVERROR_STREAM_NOT_FOUND; }
  for (unsigned i = 0; i < in->fmt->nb_streams; i++)
    if ((int)i != in->vi && (int)i != in->ai) in->fmt->streams[i]->discard = AVDISCARD_ALL;

  if (in->vi >= 0) {
    AVStream *st = in->fmt->streams[in->vi];
    in->vdec = open_decoder(st, 3);
    if (!in->vdec) { *what = "No decoder for this video format"; return AVERROR_DECODER_NOT_FOUND; }
    in->vtb = st->time_base;
  }
  if (in->ai >= 0) {
    AVStream *st = in->fmt->streams[in->ai];
    in->adec = open_decoder(st, 1);
    if (!in->adec) { *what = "No decoder for this audio format"; return AVERROR_DECODER_NOT_FOUND; }
    in->atb = st->time_base;
  }
  player *p = in->p;
  pthread_mutex_lock(&p->mu);
  if (in->fmt->duration > 0 && !p->live) {
    double d = (double)in->fmt->duration / AV_TIME_BASE;
    if (d > p->duration) p->duration = d;
  }
  if (in->vdec) {
    snprintf(p->info.vcodec, sizeof(p->info.vcodec), "%s", in->vdec->codec->name);
    AVRational fr = in->fmt->streams[in->vi]->avg_frame_rate;
    p->info.fps = fr.den ? (double)fr.num / fr.den : 0;
  }
  if (in->adec) snprintf(p->info.acodec, sizeof(p->info.acodec), "%s", in->adec->codec->name);
  pthread_mutex_unlock(&p->mu);
  return 0;
}

static void input_seek(input *in, double t)
{
  int64_t ts = (int64_t)(t * AV_TIME_BASE);
  if (in->fmt) p_avformat_seek_file(in->fmt, -1, INT64_MIN, ts, ts, 0);
  if (in->vdec) p_avcodec_flush_buffers(in->vdec);
  if (in->adec) p_avcodec_flush_buffers(in->adec);
  in->skip_until = t;
  in->next_apts = t;
  in->last_pts = t;
}

/* Has a seek come in since this input last looked? (call with mu held) */
static int seek_pending(input *in) { return in->gen != in->p->seek_gen; }


static int stopping(input *in) { return atomic_load(&in->p->abort) || seek_pending(in); }

/* ---------- video ---------- */

static int luma_plane(const AVFrame *f)
{
  const AVPixFmtDescriptor *d = p_av_pix_fmt_desc_get(f->format);
  if (!d || (d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL))) return 0;
  return d->comp[0].plane == 0 && d->comp[0].depth == 8 && d->comp[0].step == 1;
}

static void clear_outside(uint32_t *px, const rect *d)
{
  for (int y = 0; y < CANVAS_H; y++) {
    uint32_t *row = px + (size_t)y * CANVAS_W;
    if (y < d->y || y >= d->y + d->h) { memset(row, 0, CANVAS_W * 4); continue; }
    if (d->x > 0) memset(row, 0, (size_t)d->x * 4);
    int r = d->x + d->w;
    if (r < CANVAS_W) memset(row + r, 0, (size_t)(CANVAS_W - r) * 4);
  }
}

static void handle_video(input *in, AVFrame *f)
{
  player *p = in->p;
  int64_t ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
  double pts = ts != AV_NOPTS_VALUE ? ts * av_q2d(in->vtb) : in->last_pts + 1.0 / 30;
  in->last_pts = pts;
  if (pts < in->skip_until - 0.001) return;        /* before the seek target */

  /* bars: measure every picture until there's an answer, then every few */
  long nth = in->vframes++;
  if ((!in->bars.committed || nth % MEASURE_EVERY == 0) && luma_plane(f)) {
    int t, l;
    if (aspect_bars(f->data[0], f->linesize[0], f->width, f->height, &t, &l))
      aspect_track(&in->bars, t, l);
  }
  /* in Auto, hold back the first couple of pictures until the bars are known,
   * so the picture doesn't jump from boxed to full a moment after it starts */
  if (!in->bars.committed && nth < 10 && atomic_load(&p->aspect) == ASPECT_AUTO) return;

  pthread_mutex_lock(&p->mu);
  while (p->vcount >= VQ && !stopping(in)) timed_wait(p, 20);
  if (stopping(in)) { pthread_mutex_unlock(&p->mu); return; }
  /* already late (slow decode, or catching up after a stall): skip the scaling,
   * but keep at least one picture queued so something shows */
  int late = p->has_audio && p->vcount > 0 && atomic_load(&p->state) == PS_PLAYING && pts < p->clock - 0.08;
  int slot = (p->vhead + p->vcount) % VQ;
  uint32_t *dst = p->vq[slot].px;
  aspect_mode mode = (aspect_mode)atomic_load(&p->aspect);
  int margin = atomic_load(&p->margin);
  pthread_mutex_unlock(&p->mu);
  if (late) { atomic_fetch_add(&p->st_late, 1); return; }

  double sar = 1.0;
  AVRational r = f->sample_aspect_ratio;
  if (r.num > 0 && r.den > 0) sar = av_q2d(r);
  rect crop, d;
  aspect_layout(mode, f->width, f->height, sar, in->bars.top, in->bars.left,
                CANVAS_W, CANVAS_H, margin, &crop, &d);
  f->crop_left = crop.x;
  f->crop_top = crop.y;
  f->crop_right = f->width - crop.x - crop.w;
  f->crop_bottom = f->height - crop.y - crop.h;
  int fw = f->width, fh = f->height;
  if (p_av_frame_apply_cropping(f, AV_FRAME_CROP_UNALIGNED) < 0) return;
  in->sws = p_sws_getCachedContext(in->sws, f->width, f->height, f->format, d.w, d.h,
                                   AV_PIX_FMT_BGR0, SWS_BILINEAR, NULL, NULL, NULL);
  if (!in->sws) return;
  clear_outside(dst, &d);
  uint8_t *out[4] = { (uint8_t *)(dst + (size_t)d.y * CANVAS_W + d.x), NULL, NULL, NULL };
  int outls[4] = { CANVAS_W * 4, 0, 0, 0 };
  p_sws_scale(in->sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, out, outls);

  pthread_mutex_lock(&p->mu);
  if (!stopping(in) && p->vcount < VQ && (p->vhead + p->vcount) % VQ == slot) {
    p->vq[slot].pts = pts;
    p->vcount++;
    p->info.width = fw;
    p->info.height = fh;
    p->info.bars_top = in->bars.top;
    p->info.bars_left = in->bars.left;
    p->info.crop = crop;
    p->info.dst = d;
    pthread_cond_broadcast(&p->cv);
  }
  pthread_mutex_unlock(&p->mu);
}

/* ---------- audio ---------- */

static int ensure_swr(input *in, AVFrame *f)
{
  int ch = f->ch_layout.nb_channels;
  if (in->swr && in->swr_rate == f->sample_rate && in->swr_ch == ch && in->swr_fmt == f->format) return 0;
  if (in->swr) p_swr_free(&in->swr);
  AVChannelLayout out = AV_CHANNEL_LAYOUT_STEREO;
  AVChannelLayout inl;
  if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC || ch <= 0) {
    p_av_channel_layout_default(&inl, ch > 0 ? ch : 2);
  } else {
    inl = f->ch_layout;
  }
  int r = p_swr_alloc_set_opts2(&in->swr, &out, AV_SAMPLE_FMT_S16, AUDIO_RATE,
                                &inl, f->format, f->sample_rate, 0, NULL);
  if (r < 0 || p_swr_init(in->swr) < 0) { if (in->swr) p_swr_free(&in->swr); return -1; }
  in->swr_rate = f->sample_rate;
  in->swr_ch = ch;
  in->swr_fmt = f->format;
  return 0;
}

static void handle_audio(input *in, AVFrame *f)
{
  player *p = in->p;
  if (f->sample_rate <= 0 || ensure_swr(in, f) < 0) return;
  int64_t ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
  double pts = ts != AV_NOPTS_VALUE ? ts * av_q2d(in->atb) : in->next_apts;
  double dur = (double)f->nb_samples / f->sample_rate;
  in->next_apts = pts + dur;
  if (!in->vdec) in->last_pts = pts;
  if (pts + dur <= in->skip_until) return;

  int max_out = (int)((int64_t)f->nb_samples * AUDIO_RATE / f->sample_rate) + 256;
  int16_t stackbuf[8192 * 2];
  int16_t *buf = max_out <= 8192 ? stackbuf : malloc((size_t)max_out * 4);
  if (!buf) return;
  uint8_t *outp[1] = { (uint8_t *)buf };
  int n = p_swr_convert(in->swr, outp, max_out, (const uint8_t **)f->extended_data, f->nb_samples);
  int off = 0;
  if (n > 0 && pts < in->skip_until) {             /* trim the part before the seek target */
    off = (int)((in->skip_until - pts) * AUDIO_RATE);
    if (off > n) off = n;
    pts = in->skip_until;
  }
  int16_t *src = buf + off * 2;
  n -= off;

  pthread_mutex_lock(&p->mu);
  while (n > 0 && !stopping(in)) {
    uint64_t used = p->awrite - p->aread;
    int room = (int)(AQ_FRAMES - used);
    if (room <= 0) { timed_wait(p, 20); continue; }
    int k = n < room ? n : room;
    /* an anchor only where the timeline jumps: continuous sound needs none */
    int need = 1;
    if (p->nanc) {
      anchor *l = &p->anc[p->nanc - 1];
      double expect = l->pts + (double)(p->awrite - l->pos) / AUDIO_RATE;
      need = fabs(expect - pts) > 0.010;
    }
    if (need) {
      if (p->nanc == NANCHOR) {                     /* keep the oldest: it's the one being played */
        memmove(p->anc + 1, p->anc + 2, sizeof(anchor) * (NANCHOR - 2));
        p->nanc--;
      }
      p->anc[p->nanc++] = (anchor){ p->awrite, pts };
    }
    for (int i = 0; i < k; i++) {
      size_t at = (size_t)((p->awrite + i) % AQ_FRAMES) * 2;
      p->aq[at] = src[i * 2];
      p->aq[at + 1] = src[i * 2 + 1];
    }
    p->awrite += k;
    src += k * 2;
    n -= k;
    pts += (double)k / AUDIO_RATE;
    pthread_cond_broadcast(&p->cv);
  }
  pthread_mutex_unlock(&p->mu);
  if (buf != stackbuf) free(buf);
}

/* ---------- the input thread ---------- */

static void drain(input *in, AVCodecContext *dec, AVFrame *f, int video)
{
  while (!stopping(in)) {
    int r = p_avcodec_receive_frame(dec, f);
    if (r < 0) break;
    if (video) handle_video(in, f); else handle_audio(in, f);
    p_av_frame_unref(f);
  }
}

static void mark_eof(input *in, int eof)
{
  player *p = in->p;
  pthread_mutex_lock(&p->mu);
  if (!seek_pending(in)) {
    if (in->want_v) p->veof = eof;
    if (in->want_a) p->aeof = eof;
  }
  pthread_cond_broadcast(&p->cv);
  pthread_mutex_unlock(&p->mu);
}

static void *input_thread(void *arg)
{
  input *in = arg;
  player *p = in->p;
  pthread_setname_np(pthread_self(), in->want_v ? "yt-video" : "yt-audio");
  const char *what = "";
  int r = input_open_av(in, &what);
  if (r < 0) {
    if (!atomic_load(&p->abort)) set_error(p, what, r);
    input_close_av(in);
    return NULL;
  }
  pthread_mutex_lock(&p->mu);
  if (in->want_v && in->vi < 0) p->veof = 1;        /* muxed stream without the other half */
  if (in->want_a && in->ai < 0) { p->aeof = 1; p->has_audio = 0; }
  in->gen = p->seek_gen;
  double t = p->seek_target;
  pthread_mutex_unlock(&p->mu);
  if (t > 0.5) input_seek(in, t);

  AVPacket *pkt = p_av_packet_alloc();
  AVFrame *f = p_av_frame_alloc();
  int at_eof = 0;
  while (!atomic_load(&p->abort)) {
    pthread_mutex_lock(&p->mu);
    if (seek_pending(in)) {
      in->gen = p->seek_gen;
      t = p->seek_target;
      pthread_mutex_unlock(&p->mu);
      if (!in->fmt) {                               /* lost the connection earlier: open again */
        if (input_open_av(in, &what) < 0) { input_close_av(in); mark_eof(in, 1); at_eof = 1; continue; }
      }
      input_seek(in, t);                            /* the bars carry over: same video */
      at_eof = 0;
      mark_eof(in, 0);
      continue;
    }
    if (at_eof) { timed_wait(p, 100); pthread_mutex_unlock(&p->mu); continue; }
    pthread_mutex_unlock(&p->mu);

    r = p_av_read_frame(in->fmt, pkt);
    if (r == AVERROR(EAGAIN)) continue;
    if (r < 0) {
      if (atomic_load(&p->abort)) break;
      double dur = player_duration(p);
      if (r != AVERROR_EOF && in->reopen_left > 0 && !p->live && (dur <= 0 || in->last_pts < dur - 2)) {
        /* the connection dropped mid-video: open it again where we were */
        in->reopen_left--;
        atomic_fetch_add(&p->st_reopens, 1);
        double at = in->last_pts;
        input_close_av(in);
        if (input_open_av(in, &what) == 0) {
          input_seek(in, at);
          in->skip_until = at;
          continue;
        }
        input_close_av(in);
      }
      if (in->vdec) { p_avcodec_send_packet(in->vdec, NULL); drain(in, in->vdec, f, 1); }
      if (in->adec) { p_avcodec_send_packet(in->adec, NULL); drain(in, in->adec, f, 0); }
      if (in->vdec) p_avcodec_flush_buffers(in->vdec);
      if (in->adec) p_avcodec_flush_buffers(in->adec);
      mark_eof(in, 1);
      at_eof = 1;
      continue;
    }
    AVCodecContext *dec = pkt->stream_index == in->vi ? in->vdec : pkt->stream_index == in->ai ? in->adec : NULL;
    if (dec && p_avcodec_send_packet(dec, pkt) >= 0) drain(in, dec, f, dec == in->vdec);
    p_av_packet_unref(pkt);
  }
  p_av_frame_free(&f);
  p_av_packet_free(&pkt);
  if (in->sws) { p_sws_freeContext(in->sws); in->sws = NULL; }
  if (in->swr) p_swr_free(&in->swr);
  input_close_av(in);
  return NULL;
}

/* ---------- public API ---------- */

player *player_create(void)
{
  player *p = calloc(1, sizeof(*p));
  if (!p) return NULL;
  pthread_mutex_init(&p->mu, NULL);
  pthread_cond_init(&p->cv, NULL);
  for (int i = 0; i < VQ; i++) {
    p->vq[i].px = calloc((size_t)CANVAS_W * CANVAS_H, 4);
    if (!p->vq[i].px) { player_destroy(p); return NULL; }
  }
  p->shown = calloc((size_t)CANVAS_W * CANVAS_H, 4);
  p->aq = calloc(AQ_FRAMES * 2, sizeof(int16_t));
  if (!p->shown || !p->aq) { player_destroy(p); return NULL; }
  return p;
}

void player_destroy(player *p)
{
  if (!p) return;
  player_close(p);
  for (int i = 0; i < VQ; i++) free(p->vq[i].px);
  free(p->shown);
  free(p->aq);
  pthread_mutex_destroy(&p->mu);
  pthread_cond_destroy(&p->cv);
  free(p);
}

static input *input_new(player *p, const char *url, const char *ua, int v, int a)
{
  input *in = calloc(1, sizeof(*in));
  if (!in) return NULL;
  in->p = p;
  in->url = strdup(url);
  in->ua = ua ? strdup(ua) : NULL;
  in->want_v = v;
  in->want_a = a;
  in->vi = in->ai = -1;
  in->reopen_left = REOPEN_TRIES;
  aspect_track_reset(&in->bars);
  return in;
}

static void input_free(input *in)
{
  if (!in) return;
  free(in->url);
  free(in->ua);
  free(in);
}

int player_open(player *p, const player_source *src)
{
  player_close(p);
  if (!src->video_url || !*src->video_url) return -1;
  atomic_store(&p->abort, 0);
  p->err[0] = 0;
  memset(&p->info, 0, sizeof(p->info));
  p->vhead = p->vcount = 0;
  p->veof = p->aeof = 0;
  p->have_shown = 0;
  p->awrite = p->aread = 0;
  p->nanc = 0;
  p->paused = 0;
  p->rebuffering = 0;
  atomic_store(&p->st_late, 0);
  atomic_store(&p->st_underruns, 0);
  atomic_store(&p->st_reopens, 0);
  p->live = src->live;
  p->duration = src->live ? 0 : src->duration;
  p->seek_gen = 0;
  p->seek_target = src->start > 0 && !src->live ? src->start : 0;
  p->clock = p->seek_target;
  int sep = src->audio_url && *src->audio_url;
  p->nin = 0;
  p->in[p->nin++] = input_new(p, src->video_url, src->user_agent, 1, !sep);
  if (sep) p->in[p->nin++] = input_new(p, src->audio_url, src->user_agent, 0, 1);
  p->has_video = 1;
  p->has_audio = 1;
  atomic_store(&p->state, PS_OPENING);
  for (int i = 0; i < p->nin; i++) {
    if (!p->in[i]) { player_close(p); return -1; }
    if (pthread_create(&p->in[i]->th, NULL, input_thread, p->in[i]) != 0) { player_close(p); return -1; }
    p->in[i]->th_live = 1;
  }
  return 0;
}

void player_close(player *p)
{
  atomic_store(&p->abort, 1);
  pthread_mutex_lock(&p->mu);
  pthread_cond_broadcast(&p->cv);
  pthread_mutex_unlock(&p->mu);
  for (int i = 0; i < p->nin; i++) {
    if (p->in[i] && p->in[i]->th_live) pthread_join(p->in[i]->th, NULL);
    input_free(p->in[i]);
    p->in[i] = NULL;
  }
  p->nin = 0;
  atomic_store(&p->state, PS_IDLE);
}

pstate player_state(player *p) { return (pstate)atomic_load(&p->state); }

void player_error(player *p, char *buf, size_t n)
{
  pthread_mutex_lock(&p->mu);
  snprintf(buf, n, "%s", p->err);
  pthread_mutex_unlock(&p->mu);
}

void player_get_info(player *p, player_info *info)
{
  pthread_mutex_lock(&p->mu);
  *info = p->info;
  pthread_mutex_unlock(&p->mu);
}

void player_pause(player *p, int on)
{
  pthread_mutex_lock(&p->mu);
  p->paused = on;
  pthread_mutex_unlock(&p->mu);
}

int player_paused(player *p)
{
  pthread_mutex_lock(&p->mu);
  int v = p->paused;
  pthread_mutex_unlock(&p->mu);
  return v;
}

void player_seek(player *p, double t)
{
  pthread_mutex_lock(&p->mu);
  pstate s = (pstate)atomic_load(&p->state);
  if (p->live || p->nin == 0 || s == PS_ERROR || s == PS_IDLE) { pthread_mutex_unlock(&p->mu); return; }
  if (p->duration > 0 && t > p->duration - 1) t = p->duration - 1;
  if (t < 0) t = 0;
  p->seek_gen++;
  p->seek_target = t;
  p->vhead = p->vcount = 0;
  p->awrite = p->aread = 0;
  p->nanc = 0;
  p->clock = t;
  p->veof = p->aeof = 0;
  p->rebuffering = 0;
  atomic_store(&p->state, PS_BUFFERING);
  pthread_cond_broadcast(&p->cv);
  pthread_mutex_unlock(&p->mu);
}

double player_position(player *p)
{
  pthread_mutex_lock(&p->mu);
  double c = p->clock;
  pthread_mutex_unlock(&p->mu);
  return c;
}

double player_duration(player *p)
{
  pthread_mutex_lock(&p->mu);
  double d = p->duration;
  pthread_mutex_unlock(&p->mu);
  return d;
}

double player_buffered(player *p)
{
  pthread_mutex_lock(&p->mu);
  double b = (double)(p->awrite - p->aread) / AUDIO_RATE;
  pthread_mutex_unlock(&p->mu);
  return b;
}

void player_get_stats(player *p, player_stats *s)
{
  pthread_mutex_lock(&p->mu);
  s->vqueue = p->vcount;
  s->abuffered = (double)(p->awrite - p->aread) / AUDIO_RATE;
  pthread_mutex_unlock(&p->mu);
  s->late = atomic_load(&p->st_late);
  s->underruns = atomic_load(&p->st_underruns);
  s->reopens = atomic_load(&p->st_reopens);
}

void player_set_aspect(player *p, aspect_mode m) { atomic_store(&p->aspect, (int)m); }
void player_set_margin(player *p, int percent) { atomic_store(&p->margin, percent < 0 ? 0 : percent > 15 ? 15 : percent); }

/* clock at the current read position (mu held) */
static void update_clock(player *p)
{
  int k = -1;
  for (int i = 0; i < p->nanc; i++) if (p->anc[i].pos <= p->aread) k = i;
  if (k < 0) return;
  p->clock = p->anc[k].pts + (double)(p->aread - p->anc[k].pos) / AUDIO_RATE;
  if (k > 0) { memmove(p->anc, p->anc + k, sizeof(anchor) * (size_t)(p->nanc - k)); p->nanc -= k; }
}

void player_audio(player *p, int16_t *out, size_t frames, double frame_seconds)
{
  memset(out, 0, frames * 4);
  pthread_mutex_lock(&p->mu);
  pstate s = (pstate)atomic_load(&p->state);
  if (s == PS_IDLE || s == PS_ERROR || s == PS_ENDED || p->nin == 0) { pthread_mutex_unlock(&p->mu); return; }
  uint64_t have = p->awrite - p->aread;
  int audio = p->has_audio;
  int vready = p->vcount > 0 || p->veof || p->have_shown;

  if (s == PS_OPENING || s == PS_BUFFERING) {
    double need = p->rebuffering ? REBUFFER : PREROLL;
    int aready = !audio || p->aeof || have >= (uint64_t)(need * AUDIO_RATE) || (p->vcount >= VQ && have > 0);
    if (aready && vready && (have > 0 || !audio || p->aeof)) {
      atomic_store(&p->state, PS_PLAYING);
      s = PS_PLAYING;
      p->rebuffering = 0;
    } else if (s == PS_OPENING && (have > 0 || p->vcount > 0)) {
      atomic_store(&p->state, PS_BUFFERING);
    }
  }
  if (s == PS_PLAYING && !p->paused) {
    if (audio && !p->aeof) {
      if (have == 0) {
        atomic_store(&p->state, PS_BUFFERING);      /* ran dry: wait for more */
        p->rebuffering = 1;
        atomic_fetch_add(&p->st_underruns, 1);
      } else {
        size_t n = have < frames ? (size_t)have : frames;
        for (size_t i = 0; i < n; i++) {
          size_t at = (size_t)((p->aread + i) % AQ_FRAMES) * 2;
          out[i * 2] = p->aq[at];
          out[i * 2 + 1] = p->aq[at + 1];
        }
        p->aread += n;
        update_clock(p);
      }
    } else if (audio && p->aeof && have > 0) {
      size_t n = have < frames ? (size_t)have : frames;
      for (size_t i = 0; i < n; i++) {
        size_t at = (size_t)((p->aread + i) % AQ_FRAMES) * 2;
        out[i * 2] = p->aq[at];
        out[i * 2 + 1] = p->aq[at + 1];
      }
      p->aread += n;
      update_clock(p);
    } else {
      p->clock += frame_seconds;                    /* no sound left: run on time */
    }
    /* the end: sound done and no pictures left */
    if ((p->aeof || !audio) && p->awrite == p->aread && p->veof && p->vcount == 0)
      atomic_store(&p->state, PS_ENDED);
    else if (p->aeof && p->awrite == p->aread && p->vcount == 0 && p->duration > 0 && p->clock >= p->duration - 0.5)
      atomic_store(&p->state, PS_ENDED);
  }
  pthread_cond_broadcast(&p->cv);
  pthread_mutex_unlock(&p->mu);
}

int player_video(player *p, uint32_t *canvas)
{
  pthread_mutex_lock(&p->mu);
  pstate s = (pstate)atomic_load(&p->state);
  int popped = 0;
  /* before playing starts, show the first picture as soon as it exists */
  if (!p->have_shown && p->vcount > 0) {
    vslot *v = &p->vq[p->vhead];
    uint32_t *tmp = p->shown; p->shown = v->px; v->px = tmp;
    p->vhead = (p->vhead + 1) % VQ;
    p->vcount--;
    p->have_shown = 1;
    popped = 1;
  }
  while (s == PS_PLAYING && p->vcount > 0 && p->vq[p->vhead].pts <= p->clock + 0.008) {
    vslot *v = &p->vq[p->vhead];
    uint32_t *tmp = p->shown; p->shown = v->px; v->px = tmp;
    p->vhead = (p->vhead + 1) % VQ;
    p->vcount--;
    p->have_shown = 1;
    popped = 1;
  }
  if (popped) pthread_cond_broadcast(&p->cv);
  int have = p->have_shown;
  if (have) memcpy(canvas, p->shown, (size_t)CANVAS_W * CANVAS_H * 4);
  pthread_mutex_unlock(&p->mu);
  return have;
}
