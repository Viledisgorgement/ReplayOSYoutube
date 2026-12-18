#define _GNU_SOURCE
#include "thumb.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ffapi.h"

#define NCACHE 48
#define NQUEUE 16

typedef struct {
  char id[64];
  int state;                  /* 0 empty, 1 ready, 2 failed */
  unsigned long used;
  uint32_t px[THUMB_W * THUMB_H];
} entry;

struct thumbs {
  pthread_t th;
  pthread_mutex_t mu;
  pthread_cond_t cv;
  atomic_int stop;
  entry *cache;
  unsigned long tick;
  char queue[NQUEUE][64];     /* a stack: newest on top */
  int nq;
  char busy[64];
};

static int interrupt_cb(void *o) { return atomic_load(&((thumbs *)o)->stop); }

/* Fetch and scale one thumbnail into px; 0 on success. */
static int fetch(thumbs *t, const char *id, uint32_t *px)
{
  char url[160];
  snprintf(url, sizeof(url), "https://i.ytimg.com/vi/%s/mqdefault.jpg", id);
  AVFormatContext *fmt = p_avformat_alloc_context();
  if (!fmt) return -1;
  fmt->interrupt_callback.callback = interrupt_cb;
  fmt->interrupt_callback.opaque = t;
  AVDictionary *opt = NULL;
  p_av_dict_set(&opt, "rw_timeout", "8000000", 0);
  int r = p_avformat_open_input(&fmt, url, NULL, &opt);
  p_av_dict_free(&opt);
  if (r < 0) return -1;
  int rc = -1;
  AVCodecContext *dec = NULL;
  AVPacket *pkt = p_av_packet_alloc();
  AVFrame *f = p_av_frame_alloc();
  struct SwsContext *sws = NULL;
  if (p_avformat_find_stream_info(fmt, NULL) < 0 || fmt->nb_streams < 1) goto out;
  AVStream *st = fmt->streams[0];
  const AVCodec *codec = p_avcodec_find_decoder(st->codecpar->codec_id);
  if (!codec) goto out;
  dec = p_avcodec_alloc_context3(codec);
  if (!dec || p_avcodec_parameters_to_context(dec, st->codecpar) < 0 || p_avcodec_open2(dec, codec, NULL) < 0) goto out;
  while (p_av_read_frame(fmt, pkt) >= 0) {
    if (pkt->stream_index == 0 && p_avcodec_send_packet(dec, pkt) >= 0 && p_avcodec_receive_frame(dec, f) >= 0) {
      p_av_packet_unref(pkt);
      break;
    }
    p_av_packet_unref(pkt);
  }
  if (f->width <= 0) {                     /* the decoder may hold the picture until flushed */
    p_avcodec_send_packet(dec, NULL);
    if (p_avcodec_receive_frame(dec, f) < 0) goto out;
  }
  sws = p_sws_getCachedContext(NULL, f->width, f->height, f->format, THUMB_W, THUMB_H,
                               AV_PIX_FMT_BGR0, SWS_BILINEAR, NULL, NULL, NULL);
  if (!sws) goto out;
  uint8_t *dst[4] = { (uint8_t *)px, NULL, NULL, NULL };
  int ls[4] = { THUMB_W * 4, 0, 0, 0 };
  p_sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, dst, ls);
  rc = 0;
out:
  if (sws) p_sws_freeContext(sws);
  p_av_frame_free(&f);
  p_av_packet_free(&pkt);
  if (dec) p_avcodec_free_context(&dec);
  p_avformat_close_input(&fmt);
  return rc;
}

static entry *find(thumbs *t, const char *id)
{
  for (int i = 0; i < NCACHE; i++)
    if (t->cache[i].state && !strcmp(t->cache[i].id, id)) return &t->cache[i];
  return NULL;
}

static void *thread(void *arg)
{
  thumbs *t = arg;
  pthread_setname_np(pthread_self(), "yt-thumbs");
  uint32_t *buf = malloc(sizeof(uint32_t) * THUMB_W * THUMB_H);
  if (!buf) return NULL;
  pthread_mutex_lock(&t->mu);
  while (!atomic_load(&t->stop)) {
    if (t->nq == 0) { pthread_cond_wait(&t->cv, &t->mu); continue; }
    char id[64];
    snprintf(id, sizeof(id), "%s", t->queue[--t->nq]);
    if (find(t, id)) continue;
    snprintf(t->busy, sizeof(t->busy), "%s", id);
    pthread_mutex_unlock(&t->mu);
    int ok = fetch(t, id, buf) == 0;
    pthread_mutex_lock(&t->mu);
    t->busy[0] = 0;
    entry *e = &t->cache[0];                  /* replace the least recently used */
    for (int i = 0; i < NCACHE; i++) {
      if (!t->cache[i].state) { e = &t->cache[i]; break; }
      if (t->cache[i].used < e->used) e = &t->cache[i];
    }
    snprintf(e->id, sizeof(e->id), "%s", id);
    e->state = ok ? 1 : 2;
    e->used = ++t->tick;
    if (ok) memcpy(e->px, buf, sizeof(uint32_t) * THUMB_W * THUMB_H);
  }
  pthread_mutex_unlock(&t->mu);
  free(buf);
  return NULL;
}

thumbs *thumbs_create(void)
{
  thumbs *t = calloc(1, sizeof(*t));
  if (!t) return NULL;
  t->cache = calloc(NCACHE, sizeof(entry));
  if (!t->cache) { free(t); return NULL; }
  pthread_mutex_init(&t->mu, NULL);
  pthread_cond_init(&t->cv, NULL);
  if (pthread_create(&t->th, NULL, thread, t) != 0) {
    free(t->cache);
    free(t);
    return NULL;
  }
  return t;
}

void thumbs_destroy(thumbs *t)
{
  if (!t) return;
  atomic_store(&t->stop, 1);
  pthread_mutex_lock(&t->mu);
  pthread_cond_broadcast(&t->cv);
  pthread_mutex_unlock(&t->mu);
  pthread_join(t->th, NULL);
  pthread_mutex_destroy(&t->mu);
  pthread_cond_destroy(&t->cv);
  free(t->cache);
  free(t);
}

void thumbs_want(thumbs *t, const char *id)
{
  if (!t || !id || !*id || strlen(id) > 20) return;
  for (const char *p = id; *p; p++)              /* video ids only: [A-Za-z0-9_-] */
    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-')) return;
  pthread_mutex_lock(&t->mu);
  entry *e = find(t, id);
  if (e) { e->used = ++t->tick; pthread_mutex_unlock(&t->mu); return; }
  if (!strcmp(t->busy, id)) { pthread_mutex_unlock(&t->mu); return; }
  for (int i = 0; i < t->nq; i++)                /* already asked: move it to the top */
    if (!strcmp(t->queue[i], id)) { memmove(t->queue[i], t->queue[i + 1], (size_t)(t->nq - i - 1) * 64); t->nq--; break; }
  if (t->nq == NQUEUE) { memmove(t->queue[0], t->queue[1], (NQUEUE - 1) * 64); t->nq--; }
  snprintf(t->queue[t->nq++], 64, "%s", id);
  pthread_cond_signal(&t->cv);
  pthread_mutex_unlock(&t->mu);
}

int thumbs_draw(thumbs *t, const char *id, canvas *c, int x, int y)
{
  if (!t || !id) return 0;
  pthread_mutex_lock(&t->mu);
  entry *e = find(t, id);
  int ok = e && e->state == 1;
  if (ok) { osd_image(c, x, y, e->px, THUMB_W, THUMB_H); e->used = ++t->tick; }
  pthread_mutex_unlock(&t->mu);
  return ok;
}

void thumbs_clear_queue(thumbs *t)
{
  if (!t) return;
  pthread_mutex_lock(&t->mu);
  t->nq = 0;
  pthread_mutex_unlock(&t->mu);
}
