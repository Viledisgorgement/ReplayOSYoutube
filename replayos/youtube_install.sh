#!/usr/bin/env bash
# YouTube for ReplayOS 2.1.0 or newer - register the core as its own system:
# "YouTube" in the system list, with roms/youtube/YouTube.txt as its first entry.
#
#   youtube_install.sh [--no-restart]
#
# install.sh runs this for you. It can also be run from Extra (or over SSH as root)
# after copying a core to <storage>/youtube/youtube_libretro.so by hand.
#
# What it changes:
#   /opt/replay/cores/youtube_libretro.so    the core
#   /opt/replay/cores/youtube_libretro.cfg   the manifest that makes it a system (read at start-up)
#   <storage>/roms/youtube/YouTube.txt       opens the YouTube menu (when the folder has no .txt yet)
#   <storage>/youtube/README.txt             how to sign in (cookies.txt) and make shortcuts
set -euo pipefail
[[ "${1:-}" == "NULL" ]] && shift

CORES=${YOUTUBE_CORES:-/opt/replay/cores}
CFG=$CORES/cores.cfg
MANIFEST=$CORES/youtube_libretro.cfg
NORESTART=0

say() { echo "[youtube] $*"; }
die() { echo "[youtube] ERROR: $*" >&2; exit 1; }

while [[ $# -gt 0 ]]; do
  case "$1" in
    --no-restart) NORESTART=1 ;;
    NULL) ;;
    *) die "unknown option: $1" ;;
  esac
  shift
done

restart_replay() {
  cd /
  systemd-run --quiet --on-active=3 --unit="youtube-restart-$(date +%s)" systemctl restart replay.service 2>/dev/null ||
    ( sleep 3; systemctl restart replay.service ) </dev/null >/dev/null 2>&1 &
}

[[ $EUID -eq 0 ]] || die "run as root"
[[ -f $CFG ]] || die "$CFG not found - is this ReplayOS?"

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
STORAGE=""
[[ -f "$HERE/../../youtube/youtube_libretro.so" ]] && STORAGE=$(cd "$HERE/../.." && pwd)
if [[ -z $STORAGE ]]; then
  for r in /media/nfs /media/usb /media/nvme /media/sd; do
    [[ -f "$r/youtube/youtube_libretro.so" ]] && { STORAGE=$r; break; }
  done
fi
[[ -n $STORAGE ]] || die "youtube/youtube_libretro.so not found on any storage"
SRC=$STORAGE/youtube/youtube_libretro.so
say "core: $SRC"

startup_files() { { cat "$CFG"; cat "$MANIFEST" 2>/dev/null || true; } | md5sum; }
before=$(startup_files)

# a new file renamed over the old one: a running core keeps its own copy
install -m 0644 "$SRC" "$CORES/youtube_libretro.so.new"
mv -f "$CORES/youtube_libretro.so.new" "$CORES/youtube_libretro.so"
say "installed $CORES/youtube_libretro.so"

printf '%s\n' '# YouTube as its own system (ReplayOS 2.1.0+). Written by youtube_install.sh.' \
  'id = "youtube"' 'name = "YouTube"' 'extensions = "txt"' 'devices = "pi5"' >"$MANIFEST.new"
chmod 0644 "$MANIFEST.new"
mv -f "$MANIFEST.new" "$MANIFEST"
say "registered YouTube as a system ($MANIFEST)"

SYSDIR=$STORAGE/roms/youtube
mkdir -p "$SYSDIR"
if ! find "$SYSDIR" -maxdepth 1 -type f -iname '*.txt' ! -name '.*' | grep -q .; then
  printf '%s\n' '# Opens the YouTube menu. Leave this file empty (comments are fine).' \
    '# Make more files like it for shortcuts - see youtube/README.txt on your storage.' >"$SYSDIR/YouTube.txt"
  say "added $SYSDIR/YouTube.txt"
fi

cat >"$STORAGE/youtube/README.txt" <<'TXT'
YouTube for ReplayOS
====================

SIGN IN WITH GOOGLE (QR code)
-----------------------------
YouTube > Sign in and help > A shows a QR code and a code to enter on your
phone. That gives you Subscriptions, Liked videos, Playlists and Subscribed
channels.

It needs a free Google "app ID" once (about 5 minutes), saved in
google-client.txt in this folder. The steps are in the README on GitHub:
https://github.com/Viledisgorgement/ReplayOSYoutube#sign-in-with-google-qr-code-like-a-smart-tv

COOKIES.TXT (for Watch history and Watch later, which Google doesn't give apps)
--------------------------------------------------------------------------------
The core can also use your browser's YouTube cookies, saved as a file named
cookies.txt in this folder (the "youtube" folder on your ReplayOS storage).

1. On your PC, open a PRIVATE / incognito window and sign in to youtube.com.
2. Export the cookies for youtube.com in "Netscape" format with a browser
   extension, for example:
     - Firefox: "cookies.txt" (by Lennon Hill)
     - Chrome/Edge: "Get cookies.txt LOCALLY"
3. Close the private window straight away (if it stays open, YouTube changes
   the cookies and the exported ones stop working).
4. Save the file here as cookies.txt.
5. On the TV: YouTube > Sign-in and help > A (reload), or just reopen YouTube.

When it says your sign-in expired, do it again. The core keeps the cookies
fresh while you use it, so this shouldn't be often.

Your cookies are a key to your Google account: don't share this file. They stay
on your storage and the Pi's SD card and only go to YouTube.

SHORTCUTS
---------
Every .txt file in roms/youtube shows up in the YouTube system. An empty file
opens the menu. A file with one of these on its first line opens it directly:
  search: lofi hip hop
  https://www.youtube.com/watch?v=VIDEO_ID
  https://www.youtube.com/playlist?list=PLAYLIST_ID
  https://www.youtube.com/@SomeChannel/videos
  :ytsubs   (subscriptions)   :ytwatchlater   :ythistory   :ytfav (liked)

SETTINGS
--------
In-game menu > System Settings: video quality (480p default), picture (Auto
crops the black bars that 4:3 videos often have, so they fill your CRT; 16:9 is
letterboxed), 240p output, overscan margin, 50/60 Hz, resume, autoplay.

TROUBLESHOOTING
---------------
- A log is written to /tmp/youtube-core.log on the Pi.
- yt-dlp updates itself once a day. YouTube > Sign-in and help > X updates it now.
- Updates for the core itself appear on the YouTube home screen (Select installs).
- Extra > youtube_update.sh reinstalls the latest version.
TXT
say "wrote $STORAGE/youtube/README.txt"
if [[ ! -f $STORAGE/youtube/google-client.txt ]]; then
  printf '%s\n' '# Your Google "TVs and Limited Input devices" app ID, for Sign in with Google.' \
    '# How to get one: see README.txt. Paste the two values after the = signs.' \
    'client_id =' 'client_secret =' >"$STORAGE/youtube/google-client.txt"
  say "added $STORAGE/youtube/google-client.txt (a template for Sign in with Google)"
fi

if [[ $NORESTART -eq 1 ]]; then
  if [[ $(startup_files) != "$before" ]]; then
    say "done - restart ReplayOS to finish (the system list changed)"
    exit 3
  fi
  say "done - the new version starts the next time you open YouTube"
  exit 0
fi
say "done - restarting ReplayOS in 3 s. Then open YouTube in the system list."
restart_replay
