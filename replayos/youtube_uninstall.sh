#!/usr/bin/env bash
# YouTube for ReplayOS - remove the core and its programs. Keeps your saves,
# cookies.txt and the roms/youtube shortcuts.
set -uo pipefail
[[ "${1:-}" == "NULL" ]] && shift
say() { echo "[youtube] $*"; }
[[ $EUID -eq 0 ]] || { echo "[youtube] ERROR: run as root" >&2; exit 1; }
rm -f /opt/replay/cores/youtube_libretro.so /opt/replay/cores/youtube_libretro.cfg
rm -rf /media/sd/youtube/bin /media/sd/youtube/cache /media/sd/youtube/tmp /opt/replay/youtube
rm -f /media/sd/youtube/google-token /media/sd/youtube/youtube-tv-token /media/sd/youtube/cookies.txt /media/sd/youtube/cookies.imported /media/sd/youtube/last-update /media/sd/youtube/tmpdir
rmdir /media/sd/youtube 2>/dev/null || true
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
rm -f "$HERE/youtube_install.sh" "$HERE/youtube_update.sh"
say "removed. Your cookies.txt, saves and roms/youtube files are kept."
cd /
systemd-run --quiet --on-active=3 --unit="youtube-restart-$(date +%s)" systemctl restart replay.service 2>/dev/null ||
  ( sleep 3; systemctl restart replay.service ) </dev/null >/dev/null 2>&1 &
rm -f "$HERE/youtube_uninstall.sh"
