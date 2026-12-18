/* frontend.c - a headless libretro frontend for testing the core on a PC.
 *
 *   frontend CORE.so CONTENT.txt FRAMES [frame:action ...]
 *
 * Actions: up down left right a b x y start select l r (Xbox labels: a is
 * confirm), shot=FILE.ppm (a screenshot), key=TEXT (typed on a keyboard).
 * Audio is counted: it prints how many samples were not silence. */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "libretro.h"

static unsigned vw, vh;
static size_t vpitch;
static const void *vdata;
static long audio_total, audio_loud;
static unsigned buttons;
static retro_keyboard_event_t kbcb;
static const char *opts[64][2];
static int nopts;

static bool env(unsigned cmd, void *data)
{
  switch (cmd) {
  case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return *(enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888;
  case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char **)data = getenv("SAVE_DIR") ? getenv("SAVE_DIR") : "/tmp"; return true;
  case RETRO_ENVIRONMENT_SET_VARIABLES: return true;
  case RETRO_ENVIRONMENT_GET_VARIABLE: {
    struct retro_variable *v = data;
    for (int i = 0; i < nopts; i++) if (!strcmp(opts[i][0], v->key)) { v->value = opts[i][1]; return true; }
    return false;
  }
  case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool *)data = false; return true;
  case RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK: kbcb = ((struct retro_keyboard_callback *)data)->callback; return true;
  case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME: return true;
  case RETRO_ENVIRONMENT_SET_GEOMETRY: return true;
  case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO: return true;
  default: return false;
  }
}
static void video(const void *d, unsigned w, unsigned h, size_t pitch) { if (d) { vdata = d; vw = w; vh = h; vpitch = pitch; } }
static void audio1(int16_t l, int16_t r) { (void)l; (void)r; }
static size_t audio(const int16_t *d, size_t frames)
{
  for (size_t i = 0; i < frames * 2; i++) { audio_total++; if (d[i] > 200 || d[i] < -200) audio_loud++; }
  return frames;
}
static void poll(void) {}
static int16_t state(unsigned port, unsigned dev, unsigned idx, unsigned id)
{
  (void)idx;
  if (port || dev != RETRO_DEVICE_JOYPAD) return 0;
  return (buttons >> id) & 1;
}

static void shot(const char *file)
{
  if (!vdata) return;
  FILE *f = fopen(file, "wb");
  if (!f) return;
  fprintf(f, "P6\n%u %u\n255\n", vw, vh);
  for (unsigned y = 0; y < vh; y++) {
    const uint32_t *row = (const uint32_t *)((const char *)vdata + y * vpitch);
    for (unsigned x = 0; x < vw; x++) {
      unsigned char px[3] = { (row[x] >> 16) & 255, (row[x] >> 8) & 255, row[x] & 255 };
      fwrite(px, 1, 3, f);
    }
  }
  fclose(f);
  printf("frame shot %s (%ux%u), audio %ld/%ld loud\n", file, vw, vh, audio_loud, audio_total);
}

static unsigned id_of(const char *n)
{
  /* Xbox labels as ReplayOS maps them: A = libretro B, B = libretro A, X = libretro Y, Y = libretro X */
  if (!strcmp(n, "up")) return RETRO_DEVICE_ID_JOYPAD_UP;
  if (!strcmp(n, "down")) return RETRO_DEVICE_ID_JOYPAD_DOWN;
  if (!strcmp(n, "left")) return RETRO_DEVICE_ID_JOYPAD_LEFT;
  if (!strcmp(n, "right")) return RETRO_DEVICE_ID_JOYPAD_RIGHT;
  if (!strcmp(n, "a")) return RETRO_DEVICE_ID_JOYPAD_B;
  if (!strcmp(n, "b")) return RETRO_DEVICE_ID_JOYPAD_A;
  if (!strcmp(n, "x")) return RETRO_DEVICE_ID_JOYPAD_Y;
  if (!strcmp(n, "y")) return RETRO_DEVICE_ID_JOYPAD_X;
  if (!strcmp(n, "start")) return RETRO_DEVICE_ID_JOYPAD_START;
  if (!strcmp(n, "select")) return RETRO_DEVICE_ID_JOYPAD_SELECT;
  if (!strcmp(n, "l")) return RETRO_DEVICE_ID_JOYPAD_L;
  if (!strcmp(n, "r")) return RETRO_DEVICE_ID_JOYPAD_R;
  return 99;
}

int main(int argc, char **argv)
{
  if (argc < 4) { fprintf(stderr, "usage: %s core.so content frames [frame:action...]\n", argv[0]); return 2; }
  for (char *e = getenv("CORE_OPTS"); e && *e && nopts < 64;) {   /* key=value,key=value */
    char *c = strchr(e, ','), *eq = strchr(e, '=');
    if (!eq) break;
    if (c) *c = 0;
    *eq = 0;
    opts[nopts][0] = e;
    opts[nopts][1] = eq + 1;
    nopts++;
    e = c ? c + 1 : NULL;
  }
  void *h = dlopen(argv[1], RTLD_NOW);
  if (!h) { fprintf(stderr, "%s\n", dlerror()); return 1; }
#define SYM(n) __typeof__(&n) p_##n = (__typeof__(&n))dlsym(h, #n)
  SYM(retro_set_environment); SYM(retro_set_video_refresh); SYM(retro_set_audio_sample);
  SYM(retro_set_audio_sample_batch); SYM(retro_set_input_poll); SYM(retro_set_input_state);
  SYM(retro_init); SYM(retro_load_game); SYM(retro_run); SYM(retro_unload_game); SYM(retro_deinit);
  p_retro_set_environment(env);
  p_retro_set_video_refresh(video);
  p_retro_set_audio_sample(audio1);
  p_retro_set_audio_sample_batch(audio);
  p_retro_set_input_poll(poll);
  p_retro_set_input_state(state);
  p_retro_init();
  struct retro_game_info gi = { argv[2], NULL, 0, NULL };
  if (!p_retro_load_game(&gi)) { fprintf(stderr, "load failed\n"); return 1; }
  int frames = atoi(argv[3]);
  int realtime = getenv("REALTIME") != NULL;
  for (int f = 1; f <= frames; f++) {
    buttons = 0;
    for (int i = 4; i < argc; i++) {
      int at = atoi(argv[i]);
      const char *act = strchr(argv[i], ':');
      if (!act) continue;
      act++;
      /* "120-180:right" holds a button over a range */
      int end = at;
      const char *dash = strchr(argv[i], '-');
      if (dash && dash < act) end = atoi(dash + 1);
      if (f < at || f > end) continue;
      if (!strncmp(act, "shot=", 5)) { if (f == at) { p_retro_run(); shot(act + 5); goto ran; } }
      else if (!strncmp(act, "key=", 4)) { if (f == at && kbcb) for (const char *k = act + 4; *k; k++) kbcb(true, (unsigned)*k, (uint32_t)*k, 0); }
      else if (!strcmp(act, "enter")) { if (f == at && kbcb) kbcb(true, RETROK_RETURN, 0, 0); }
      else buttons |= 1u << id_of(act);
    }
    p_retro_run();
  ran:
    if (realtime) { struct timespec ts = { 0, 16666667 }; nanosleep(&ts, NULL); }
  }
  p_retro_unload_game();
  p_retro_deinit();
  printf("done: audio %ld/%ld loud\n", audio_loud, audio_total);
  return 0;
}
