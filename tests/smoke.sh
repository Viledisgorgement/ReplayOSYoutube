#!/usr/bin/env bash
# A headless run of the host build with a fake yt-dlp and two generated videos:
# opens a list, plays a pillarboxed 4:3 video (video and sound as separate
# streams, like YouTube) and checks that it fills the screen and makes sound.
set -euo pipefail
cd "$(dirname "$0")/.."
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/home/bin" "$T/store/roms/youtube" "$T/store/youtube" "$T/save" "$T/media"
: >"$T/store/roms/youtube/YouTube.txt"
ffmpeg -loglevel error -y -f lavfi -i "smptebars=size=960x720:rate=30:duration=8" -vf "pad=1280:720:160:0:black" \
  -c:v libx264 -preset ultrafast -pix_fmt yuv420p -an "$T/media/v.mp4"
ffmpeg -loglevel error -y -f lavfi -i "sine=frequency=440:duration=8" -c:a aac "$T/media/a.m4a"
S=$'\x1f'
cat >"$T/home/bin/yt-dlp" <<FAKE
#!/bin/bash
case " \$* " in
  *" --version "*) echo 2099.01.01; exit 0 ;;
  *" --update "*) echo "yt-dlp is up to date"; exit 0 ;;
  *" --flat-playlist "*) echo "pillar00001${S}Pillarbox${S}Chan${S}UC1${S}8${S}100${S}not_live${S}Youtube${S}https://www.youtube.com/watch?v=pillar00001"; exit 0 ;;
esac
echo "Pillarbox${S}Chan${S}UC1${S}8${S}not_live${S}$T/media/v.mp4${S}$T/media/a.m4a${S}{}${S}720"
FAKE
chmod +x "$T/home/bin/yt-dlp"
export YOUTUBE_HOME="$T/home" SAVE_DIR="$T/save" REALTIME=1 ASAN_OPTIONS=detect_leaks=0
# Recommended (third item), the first video, then a screenshot 4 s in
out=$(timeout 90 build/host/frontend build/host/youtube_libretro.so "$T/store/roms/youtube/YouTube.txt" 600 \
  30:down 40:down 50:a 150:a 500:down 520:shot="$T/play.ppm")
echo "$out"
python3 - "$T/play.ppm" <<'PY'
import sys
d = open(sys.argv[1], 'rb').read()
hdr, px = d.split(b'\n', 3)[:3], d.split(b'\n', 3)[3]
w, h = map(int, hdr[1].split())
def at(x, y):
    i = (y * w + x) * 3
    return px[i], px[i + 1], px[i + 2]
# the 4:3 picture fills the screen: no black bars at the left/right edges
left, right = at(4, h // 2), at(w - 5, h // 2)
assert sum(left) > 60 and sum(right) > 60, f"black bars left in: {left} {right}"
print("picture fills the 4:3 screen:", left, right)
PY
loud=$(echo "$out" | sed -n 's/.*audio \([0-9]*\)\/.*/\1/p' | tail -1)
[[ ${loud:-0} -gt 10000 ]] || { echo "no sound"; exit 1; }
echo "smoke test passed"
