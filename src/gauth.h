/* gauth.h - "Sign in with Google" the way TV apps do it (OAuth 2.0 device flow):
 * the TV shows a QR code and a short code, you approve on your phone, and the
 * core keeps a refresh token on the SD card. HTTP goes through curl.
 *
 * By default it signs in as "YouTube on TV" (the client YouTube's own TV app
 * uses, like SmartTube does): nothing to set up, and the token works with
 * YouTube's TV API (home, history, watch later...; see ytapi.h). A Google
 * Cloud "TVs and Limited Input devices" client of your own (built in at compile
 * time, or in google-client.txt with use_own_client = yes) switches to the
 * official YouTube Data API instead. */
#ifndef YT_GAUTH_H
#define YT_GAUTH_H

#include <stddef.h>

typedef struct {
  char id[256];
  char secret[128];
  char scope[200];
  int tv;                /* 1 = YouTube's TV client (TV API), 0 = your own (Data API) */
} gclient;

typedef struct {
  char device_code[512];
  char user_code[32];
  char url[160];
  int interval;          /* seconds between polls */
  int expires_in;        /* seconds the code is good for */
} gdevice;

#define GAUTH_SCOPE "https://www.googleapis.com/auth/youtube.readonly"
#define GAUTH_TV_SCOPE "http://gdata.youtube.com https://www.googleapis.com/auth/youtube"

/* YouTube's TV client, unless file (if it exists) has `use_own_client = yes`:
 * then the built-in client, overridden by `client_id = ...` /
 * `client_secret = ...` lines. 0 when there is a client. */
int gauth_client_load(gclient *c, const char *file);

/* Step 1: get a code to show. 0 on success. */
int gauth_device_start(const gclient *c, gdevice *d, char *err, size_t errlen, volatile int *cancel);

/* Step 2, every d->interval seconds: 1 = approved (tokens filled), 0 = not yet,
 * 2 = slow down (add 5 s), -1 = failed for good (err says why). */
int gauth_device_poll(const gclient *c, const gdevice *d, char *refresh, size_t rn, char *access, size_t an,
                      int *expires_in, char *err, size_t errlen, volatile int *cancel);

/* A fresh access token from the refresh token. 0 on success; -2 when the
 * sign-in was revoked or expired (sign in again). */
int gauth_refresh(const gclient *c, const char *refresh, char *access, size_t an, int *expires_in,
                  char *err, size_t errlen, volatile int *cancel);

/* The refresh token file (mode 0600). */
int gauth_save_token(const char *file, const char *refresh);
int gauth_load_token(const char *file, char *refresh, size_t n);

/* Form-encode one value (for the tests too). */
void gauth_urlencode(const char *in, char *out, size_t n);

#endif
