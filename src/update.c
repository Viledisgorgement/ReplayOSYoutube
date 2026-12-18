#include "update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ytdlp.h"

static int parse(const char *v, int out[3])
{
  if (!v) return -1;
  if (*v == 'v' || *v == 'V') v++;
  char tail[8] = "";
  int n = sscanf(v, "%d.%d.%d%7s", &out[0], &out[1], &out[2], tail);
  if (n < 3 || tail[0]) return -1;            /* "-beta", "-dirty", a git hash: not a release */
  return 0;
}

int update_is_newer(const char *a, const char *b)
{
  int x[3], y[3];
  if (parse(a, x) < 0 || parse(b, y) < 0) return 0;
  for (int i = 0; i < 3; i++) if (x[i] != y[i]) return y[i] > x[i];
  return 0;
}

int update_latest(char *out, size_t n, volatile int *cancel)
{
  out[0] = 0;
  const char *argv[] = { "/usr/bin/curl", "-fsSL", "--max-time", "20",
                         "https://github.com/" YT_REPO "/releases/latest/download/VERSION", NULL };
  char buf[128];
  if (yt_exec(argv, 30, cancel, buf, sizeof(buf)) != 0) return -1;
  size_t l = strcspn(buf, " \r\n");
  if (l == 0 || l >= n || buf[0] != 'v') return -1;
  memcpy(out, buf, l);
  out[l] = 0;
  return 0;
}

int update_install(const char *version, char *msg, size_t n, volatile int *cancel)
{
  int v[3];
  if (parse(version, v) < 0) { snprintf(msg, n, "bad version"); return -1; }
  char cmd[600];
  /* the installer of that very release, so it fetches and checks its own files */
  snprintf(cmd, sizeof(cmd),
           "set -o pipefail; curl -fsSL --max-time 60 https://github.com/" YT_REPO "/releases/download/%s/install.sh"
           " | bash -s -- --version %s --no-restart 2>&1 | tail -n 3",
           version, version);
  const char *argv[] = { "/bin/bash", "-c", cmd, NULL };
  int rc = yt_exec(argv, 600, cancel, msg, n);
  for (char *p = msg; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
  /* 3 = installed, but ReplayOS needs a restart to see a changed system list */
  return rc == 0 || rc == 3 ? 0 : -1;
}
