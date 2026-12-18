/* thumb.h - video thumbnails (i.ytimg.com), fetched and decoded with FFmpeg
 * on a background thread and kept in a small cache. */
#ifndef YT_THUMB_H
#define YT_THUMB_H

#include "osd.h"

#define THUMB_W 192
#define THUMB_H 108

typedef struct thumbs thumbs;

thumbs *thumbs_create(void);
void thumbs_destroy(thumbs *t);
/* Ask for a video's thumbnail; the newest ask is fetched first. */
void thumbs_want(thumbs *t, const char *video_id);
/* Draw it at x, y if it's ready (returns 1), else nothing (0). */
int thumbs_draw(thumbs *t, const char *video_id, canvas *c, int x, int y);
/* Forget pending asks (a new list). */
void thumbs_clear_queue(thumbs *t);

#endif
