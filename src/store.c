#define _GNU_SOURCE
#include "store.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void store_init(store *s, const char *dir)
{
  memset(s, 0, sizeof(*s));
  snprintf(s->dir, sizeof(s->dir), "%s", dir ? dir : "");
  s->hist = calloc(HISTORY_MAX, sizeof(hist_entry));
}

static void writer_stop(void);   /* defined with the background writer below */

void store_free(store *s)
{
  writer_stop();
  free(s->hist);
  s->hist = NULL;
  s->nhist = 0;
}

static void clean(char *d, size_t n, const char *src)
{
  size_t k = 0;
  for (const char *p = src; *p && k + 1 < n; p++) d[k++] = (*p == 0x1f || *p == '\n' || *p == '\r') ? ' ' : *p;
  d[k] = 0;
}

static void path(const store *s, const char *name, char *out, size_t n)
{
  snprintf(out, n, "%s/%s", s->dir, name);
}

void store_load(store *s)
{
  if (!s->dir[0] || !s->hist) return;
  char p[600], line[2048];
  path(s, "youtube-history.txt", p, sizeof(p));
  FILE *f = fopen(p, "r");
  s->nhist = 0;
  if (f) {
    while (s->nhist < HISTORY_MAX && fgets(line, sizeof(line), f)) {
      line[strcspn(line, "\r\n")] = 0;
      char *fld[8] = { 0 };
      int n = 0;
      char *c = line;
      while (n < 8) {
        fld[n++] = c;
        char *e = strchr(c, 0x1f);
        if (!e) break;
        *e = 0;
        c = e + 1;
      }
      if (n < 7 || !fld[0][0]) continue;
      hist_entry *h = &s->hist[s->nhist++];
      memset(h, 0, sizeof(*h));
      snprintf(h->item.id, sizeof(h->item.id), "%s", fld[0]);
      snprintf(h->item.title, sizeof(h->item.title), "%s", fld[1]);
      snprintf(h->item.channel, sizeof(h->item.channel), "%s", fld[2]);
      snprintf(h->item.channel_id, sizeof(h->item.channel_id), "%s", fld[3]);
      h->item.duration = atoi(fld[4]);
      h->position = atof(fld[5]);
      h->when = atoll(fld[6]);
      h->item.views = -1;
      snprintf(h->item.url, sizeof(h->item.url), "https://www.youtube.com/watch?v=%s", h->item.id);
    }
    fclose(f);
  }
  path(s, "youtube-searches.txt", p, sizeof(p));
  f = fopen(p, "r");
  s->nsearch = 0;
  if (f) {
    while (s->nsearch < SEARCHES_MAX && fgets(line, sizeof(line), f)) {
      line[strcspn(line, "\r\n")] = 0;
      if (line[0]) snprintf(s->searches[s->nsearch++], 128, "%s", line);
    }
    fclose(f);
  }
}

/* Serialize the two files to in-memory strings (fast, no I/O). Returns 0 and
 * sets hist and search to malloc'd buffers (either may be NULL on failure). */
static int serialize(store *s, char **hist, char **search)
{
  *hist = *search = NULL;
  size_t len = 0;
  FILE *f = open_memstream(hist, &len);
  if (f) {
    for (int i = 0; i < s->nhist; i++) {
      hist_entry *h = &s->hist[i];
      char t[256], ch[128];
      clean(t, sizeof(t), h->item.title);
      clean(ch, sizeof(ch), h->item.channel);
      fprintf(f, "%s\x1f%s\x1f%s\x1f%s\x1f%d\x1f%.1f\x1f%lld\n", h->item.id, t, ch, h->item.channel_id,
              h->item.duration, h->position, h->when);
    }
    fclose(f);
  }
  len = 0;
  f = open_memstream(search, &len);
  if (f) {
    for (int i = 0; i < s->nsearch; i++) fprintf(f, "%s\n", s->searches[i]);
    fclose(f);
  }
  return (*hist || *search) ? 0 : -1;
}

/* write a whole string via a temporary file, so a crash never leaves half a file */
static int write_atomic(const char *dir, const char *name, const char *data)
{
  char p[600], tmp[620];
  snprintf(p, sizeof(p), "%s/%s", dir, name);
  snprintf(tmp, sizeof(tmp), "%s.tmp", p);
  FILE *f = fopen(tmp, "w");
  if (!f) return -1;
  if (data && *data) fputs(data, f);
  if (fclose(f) != 0 || rename(tmp, p) != 0) { unlink(tmp); return -1; }
  return 0;
}

/* ---- background writer: the actual file I/O (slow on a network share) runs
 * here, off the main playback loop, so a slow write never hitches A/V. ---- */
static pthread_mutex_t wmu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wjob = PTHREAD_COND_INITIALIZER;
static pthread_cond_t wdone = PTHREAD_COND_INITIALIZER;
static pthread_t wth;
static int wstarted, wquit, wbusy;
static char *pend_hist, *pend_search, pend_dir[512];
static int pend_have;

static void do_write(const char *dir, char *hist, char *search)
{
  if (dir[0]) {
    mkdir(dir, 0755);
    if (hist) write_atomic(dir, "youtube-history.txt", hist);
    if (search) write_atomic(dir, "youtube-searches.txt", search);
  }
  free(hist);
  free(search);
}

static void *writer_thread(void *arg)
{
  (void)arg;
  pthread_mutex_lock(&wmu);
  for (;;) {
    while (!pend_have && !wquit) pthread_cond_wait(&wjob, &wmu);
    if (!pend_have && wquit) break;
    char *h = pend_hist, *s = pend_search, dir[512];
    snprintf(dir, sizeof(dir), "%s", pend_dir);
    pend_hist = pend_search = NULL;
    pend_have = 0;
    wbusy = 1;
    pthread_mutex_unlock(&wmu);
    do_write(dir, h, s);
    pthread_mutex_lock(&wmu);
    wbusy = 0;
    pthread_cond_broadcast(&wdone);
  }
  pthread_mutex_unlock(&wmu);
  return NULL;
}

/* Hand the latest state to the writer. The newest pending job wins (full-file
 * writes are idempotent), so saves never pile up. */
static void enqueue(store *s, char *hist, char *search)
{
  pthread_mutex_lock(&wmu);
  if (!wstarted) wstarted = (pthread_create(&wth, NULL, writer_thread, NULL) == 0);
  if (!wstarted) { pthread_mutex_unlock(&wmu); do_write(s->dir, hist, search); return; }
  free(pend_hist);
  free(pend_search);
  pend_hist = hist;
  pend_search = search;
  snprintf(pend_dir, sizeof(pend_dir), "%s", s->dir);
  pend_have = 1;
  pthread_cond_signal(&wjob);
  pthread_mutex_unlock(&wmu);
}

/* Block until the writer has no pending job and isn't mid-write. */
static void writer_flush(void)
{
  pthread_mutex_lock(&wmu);
  while (pend_have || wbusy) pthread_cond_wait(&wdone, &wmu);
  pthread_mutex_unlock(&wmu);
}

/* Flush any pending write, then stop and join the writer thread. */
static void writer_stop(void)
{
  writer_flush();
  pthread_mutex_lock(&wmu);
  if (wstarted) {
    wquit = 1;
    pthread_cond_signal(&wjob);
    pthread_mutex_unlock(&wmu);
    pthread_join(wth, NULL);
    pthread_mutex_lock(&wmu);
    wstarted = wquit = 0;
  }
  pthread_mutex_unlock(&wmu);
}

/* Save on a background thread; returns at once. Use during playback. */
void store_save_async(store *s)
{
  if (!s->dir[0] || !s->dirty) return;
  char *hist, *search;
  if (serialize(s, &hist, &search) == 0) { enqueue(s, hist, search); s->dirty = 0; }
}

/* Save and wait until it's on disk. Use when stopping or shutting down. */
int store_save(store *s)
{
  if (!s->dir[0] || !s->dirty) return 0;
  char *hist, *search;
  if (serialize(s, &hist, &search) != 0) return -1;
  enqueue(s, hist, search);
  writer_flush();
  s->dirty = 0;
  return 0;
}

void store_touch(store *s, const yt_item *it, double position, long long now)
{
  if (!s->hist || !it->id[0]) return;
  int at = -1;
  for (int i = 0; i < s->nhist; i++) if (!strcmp(s->hist[i].item.id, it->id)) { at = i; break; }
  hist_entry e;
  if (at >= 0) {
    e = s->hist[at];
    memmove(&s->hist[1], &s->hist[0], sizeof(hist_entry) * (size_t)at);
  } else {
    memset(&e, 0, sizeof(e));
    int n = s->nhist < HISTORY_MAX ? s->nhist : HISTORY_MAX - 1;
    memmove(&s->hist[1], &s->hist[0], sizeof(hist_entry) * (size_t)n);
    if (s->nhist < HISTORY_MAX) s->nhist++;
  }
  /* keep what we knew if this item knows less (a history entry played again) */
  if (it->title[0]) snprintf(e.item.title, sizeof(e.item.title), "%s", it->title);
  if (it->channel[0]) snprintf(e.item.channel, sizeof(e.item.channel), "%s", it->channel);
  if (it->channel_id[0]) snprintf(e.item.channel_id, sizeof(e.item.channel_id), "%s", it->channel_id);
  if (it->duration > 0) e.item.duration = it->duration;
  snprintf(e.item.id, sizeof(e.item.id), "%s", it->id);
  snprintf(e.item.url, sizeof(e.item.url), "https://www.youtube.com/watch?v=%s", it->id);
  e.item.views = -1;
  e.item.live = it->live;
  e.position = position;
  e.when = now;
  s->hist[0] = e;
  s->dirty = 1;
}

double store_resume_at(const store *s, const char *id)
{
  for (int i = 0; i < s->nhist; i++)
    if (!strcmp(s->hist[i].item.id, id)) return s->hist[i].position;
  return 0;
}

void store_add_search(store *s, const char *q)
{
  if (!q || !*q) return;
  int at = -1;
  for (int i = 0; i < s->nsearch; i++) if (!strcasecmp(s->searches[i], q)) { at = i; break; }
  int n = at >= 0 ? at : (s->nsearch < SEARCHES_MAX ? s->nsearch : SEARCHES_MAX - 1);
  memmove(s->searches[1], s->searches[0], (size_t)n * 128);
  if (at < 0 && s->nsearch < SEARCHES_MAX) s->nsearch++;
  clean(s->searches[0], 128, q);
  s->dirty = 1;
}

void store_forget_search(store *s, int i)
{
  if (i < 0 || i >= s->nsearch) return;
  memmove(s->searches[i], s->searches[i + 1], (size_t)(s->nsearch - i - 1) * 128);
  s->nsearch--;
  s->dirty = 1;
}
