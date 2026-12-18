#include "ffapi.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#define YT_FF_DEFINE(lib, fn) __typeof__(&fn) p_##fn;
YT_FF_FUNCS(YT_FF_DEFINE)
#undef YT_FF_DEFINE

#define STR2(x) #x
#define STR(x) STR2(x)
/* The sonames that match the headers this file was compiled against. */
static const struct { const char *name; const char *soname; } libs[] = {
  { "avutil",     "libavutil.so." STR(LIBAVUTIL_VERSION_MAJOR) },
  { "swresample", "libswresample.so." STR(LIBSWRESAMPLE_VERSION_MAJOR) },
  { "swscale",    "libswscale.so." STR(LIBSWSCALE_VERSION_MAJOR) },
  { "avcodec",    "libavcodec.so." STR(LIBAVCODEC_VERSION_MAJOR) },
  { "avformat",   "libavformat.so." STR(LIBAVFORMAT_VERSION_MAJOR) },
};
#define NLIBS (sizeof(libs) / sizeof(libs[0]))
static void *handles[NLIBS];

static void *handle_for(const char *name)
{
  for (size_t i = 0; i < NLIBS; i++)
    if (!strcmp(libs[i].name, name)) return handles[i];
  return NULL;
}

int ffapi_load(char *err, size_t errlen)
{
  for (size_t i = 0; i < NLIBS; i++) {
    if (handles[i]) continue;
    handles[i] = dlopen(libs[i].soname, RTLD_NOW | RTLD_LOCAL);
    if (!handles[i]) {
      snprintf(err, errlen, "cannot load %s: %s", libs[i].soname, dlerror());
      ffapi_unload();
      return -1;
    }
  }
#define YT_FF_RESOLVE(lib, fn)                                      \
  p_##fn = (__typeof__(&fn))dlsym(handle_for(#lib), #fn);           \
  if (!p_##fn) {                                                    \
    snprintf(err, errlen, "missing symbol %s in lib%s", #fn, #lib); \
    ffapi_unload();                                                 \
    return -1;                                                      \
  }
  YT_FF_FUNCS(YT_FF_RESOLVE)
#undef YT_FF_RESOLVE
  return 0;
}

void ffapi_unload(void)
{
  for (size_t i = NLIBS; i-- > 0;) {
    if (handles[i]) dlclose(handles[i]);
    handles[i] = NULL;
  }
}
