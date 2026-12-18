/* update.h - the core updates itself from the GitHub releases of this repo:
 * a daily check of the latest release's VERSION file, and an install that runs
 * the release's own installer (it checks SHA-256 sums) without restarting
 * ReplayOS. The new core starts the next time YouTube is opened. */
#ifndef YT_UPDATE_H
#define YT_UPDATE_H

#include <stddef.h>

#ifndef YT_REPO
#define YT_REPO "Viledisgorgement/ReplayOSYoutube"
#endif

/* 1 if b is a newer version than a ("v0.2.0" vs "v0.1.3"; anything that
 * isn't vX.Y.Z, like a dev build, is never offered an update). */
int update_is_newer(const char *a, const char *b);

/* The latest release's version ("" on failure). Blocks; runs curl. */
int update_latest(char *out, size_t n, volatile int *cancel);
/* Download and run the installer with --no-restart. 0 on success; the
 * installer's last words in msg. Blocks. */
int update_install(const char *version, char *msg, size_t n, volatile int *cancel);

#endif
