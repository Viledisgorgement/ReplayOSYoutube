/* ytapi.h - your YouTube account through the YouTube Data API, after "Sign in
 * with Google" (gauth.h): subscriptions (as a feed of their newest videos, and
 * as a channel list), liked videos and your playlists. The API has no watch
 * history, watch later or home feed; those still need cookies.txt.
 *
 * Signed in as "YouTube on TV" (the default, gclient.tv), the same lists come
 * from YouTube's TV API instead, plus home, watch history and watch later.
 *
 * Sources (the list's "source" string):
 *   api:subs        newest videos from your subscriptions
 *   api:channels    the channels you subscribe to
 *   api:liked       videos you liked
 *   api:playlists   your playlists
 *   api:playlist:ID one playlist's videos
 *   api:home        home / recommended (TV sign-in only)
 *   api:history     watch history (TV sign-in only)
 *   api:wl          watch later (TV sign-in only)
 * Calls block (curl); run them on a worker thread. */
#ifndef YT_YTAPI_H
#define YT_YTAPI_H

#include <stddef.h>

#include "gauth.h"
#include "ytdlp.h"

typedef struct ytapi ytapi;

/* token_file: where the refresh token lives (SD card). */
ytapi *ytapi_create(const gclient *client, const char *token_file);
void ytapi_destroy(ytapi *a);

int ytapi_has_client(ytapi *a);
int ytapi_signed_in(ytapi *a);
/* Keep a new refresh token (after the device flow). */
int ytapi_set_refresh(ytapi *a, const char *refresh, const char *access, int expires_in);
void ytapi_sign_out(ytapi *a);
const gclient *ytapi_client(ytapi *a);

/* The signed-in channel's name. */
int ytapi_account(ytapi *a, char *name, size_t n, char *err, size_t errlen, volatile int *cancel);

int ytapi_is_source(const char *source);
/* 1 when this sign-in can give that source. */
int ytapi_supports(ytapi *a, const char *source);
/* 1 when signed in through YouTube's TV client. */
int ytapi_is_tv(ytapi *a);
/* Items first..last (1-based) of a source; whole lists are cached a few minutes. */
int ytapi_list(ytapi *a, const char *source, int first, int last, yt_list *out, char *err, size_t errlen,
               volatile int *cancel);
/* Forget cached lists (Start = reload). */
void ytapi_flush(ytapi *a, const char *source);

/* Items (and the list's continuation token) from a TV API reply (for the tests). */
int ytapi_tv_parse(const char *json, yt_list *out, char *cont, size_t cn);

/* "PT1H2M3S" -> 3723 (exposed for the tests). */
int ytapi_iso_duration(const char *s);

#endif
