/* store.h - what the core remembers between runs, as small text files in the
 * ReplayOS save folder: watch history with resume positions, and recent
 * searches. One record per line, fields separated by 0x1f. */
#ifndef YT_STORE_H
#define YT_STORE_H

#include "ytdlp.h"

#define HISTORY_MAX 200
#define SEARCHES_MAX 20

typedef struct {
  yt_item item;
  double position;      /* seconds watched; 0 = finished or not started */
  long long when;       /* unix time */
} hist_entry;

typedef struct {
  char dir[512];
  hist_entry *hist;
  int nhist;
  char searches[SEARCHES_MAX][128];
  int nsearch;
  int dirty;
} store;

void store_init(store *s, const char *dir);
void store_free(store *s);
void store_load(store *s);
int store_save(store *s);
/* Like store_save, but returns at once and writes on a background thread.
 * Use during playback so a slow network write never hitches audio/video. */
void store_save_async(store *s);

/* Played (or still playing) at position; moves it to the top. */
void store_touch(store *s, const yt_item *it, double position, long long now);
/* The resume position for a video (0 = start). */
double store_resume_at(const store *s, const char *id);
void store_add_search(store *s, const char *q);
void store_forget_search(store *s, int i);

#endif
