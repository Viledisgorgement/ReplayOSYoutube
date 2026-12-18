# YouTube libretro core for ReplayOS (Raspberry Pi 5)
#
#   make deps    fetch FFmpeg 7.1 headers (once) - matches ReplayOS's libavformat.so.61
#   make         cross-build build/youtube_libretro.so for the Pi 5 (aarch64, zig cc)
#   make host    build for this machine against its own FFmpeg (for the tests)
#   make test    unit tests + a headless run of the host build

VERSION ?= $(shell git describe --tags --always --dirty 2>/dev/null || echo dev)
ZIG     ?= python3 -m ziglang
TARGET  ?= aarch64-linux-gnu.2.36
HOSTCC  ?= cc
FFINC   := deps/ffmpeg
# a Google "TVs and Limited Input devices" OAuth client built in (release builds
# get it from the repo secrets); google-client.txt on the storage overrides it
GOOGLE_CLIENT_ID ?=
GOOGLE_CLIENT_SECRET ?=
GOOGLE_DEFS := $(if $(GOOGLE_CLIENT_ID),-DGOOGLE_CLIENT_ID=\"$(GOOGLE_CLIENT_ID)\" -DGOOGLE_CLIENT_SECRET=\"$(GOOGLE_CLIENT_SECRET)\")

WARN    := -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation
CFLAGS  := -std=gnu11 -O2 -g $(WARN) -fPIC -fvisibility=hidden -Iinclude -DCORE_VERSION=\"$(VERSION)\" $(GOOGLE_DEFS)
SRCS    := src/core.c src/player.c src/aspect.c src/osd.c src/thumb.c src/ytdlp.c src/store.c src/update.c src/ffapi.c src/gauth.c src/ytapi.c src/vendor/cJSON.c src/vendor/qrcodegen.c

all: build/youtube_libretro.so

deps: $(FFINC)/.tag
$(FFINC)/.tag:
	scripts/fetch-deps.sh

build/youtube_libretro.so: $(SRCS) src/*.h Makefile $(FFINC)/.tag | build
	$(ZIG) cc -target $(TARGET) $(CFLAGS) -I$(FFINC) -shared -o $@ $(SRCS) -ldl -lpthread -lm

host: build/host/youtube_libretro.so build/host/frontend

build/host/youtube_libretro.so: $(SRCS) src/*.h Makefile | build
	mkdir -p build/host
	$(HOSTCC) $(CFLAGS) -fsanitize=address,undefined -shared -o $@ $(SRCS) -ldl -lpthread -lm

build/host/frontend: tests/frontend.c | build
	mkdir -p build/host
	$(HOSTCC) -std=gnu11 -O1 -g $(WARN) -Iinclude -fsanitize=address,undefined -o $@ $< -ldl -lm

test: | build
	$(HOSTCC) -std=gnu11 -O1 -g $(WARN) -fsanitize=address,undefined -o build/test_aspect tests/test_aspect.c src/aspect.c
	$(HOSTCC) -std=gnu11 -O1 -g $(WARN) -fsanitize=address,undefined -o build/test_ytdlp tests/test_ytdlp.c src/ytdlp.c
	$(HOSTCC) -std=gnu11 -O1 -g $(WARN) -fsanitize=address,undefined -o build/test_store tests/test_store.c src/store.c
	$(HOSTCC) -std=gnu11 -O1 -g $(WARN) -fsanitize=address,undefined -o build/test_osd tests/test_osd.c src/osd.c
	build/test_aspect
	build/test_ytdlp
	build/test_store
	build/test_osd
	$(HOSTCC) -std=gnu11 -O1 -g $(WARN) -fsanitize=address,undefined -o build/test_google tests/test_google.c src/gauth.c src/ytapi.c src/ytdlp.c src/vendor/cJSON.c -lpthread
	build/test_google

build:
	mkdir -p build

clean:
	rm -rf build

.PHONY: all deps host test clean
