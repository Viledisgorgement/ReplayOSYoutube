/* gauth.h - "Sign in with Google" the way TV apps do it (OAuth 2.0 device flow):
 * the TV shows a QR code and a short code, you approve on your phone, and the
 * core keeps a refresh token on the SD card. HTTP goes through curl.
 *
 * It needs an OAuth client of type "TVs and Limited Input devices" from a
 * Google Cloud project with the YouTube Data API enabled: built in at compile
 * time (GOOGLE_CLIENT_ID / GOOGLE_CLIENT_SECRET) or read from a file. */
#ifndef YT_GAUTH_H
#define YT_GAUTH_H

#include <stddef.h>

typedef struct {
  char id[256];
  char secret[128];
} gclient;

typedef struct {
  char device_code[512];
  char user_code[32];
  char url[160];
  int interval;          /* seconds between polls */
  int expires_in;        /* seconds the code is good for */
} gdevice;

#define GAUTH_SCOPE "https://www.googleapis.com/auth/youtube.readonly"

/* The built-in client, overridden by `client_id = ...` / `client_secret = ...`
 * lines in file (if it exists). 0 when there is a client. */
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
