#!/usr/bin/env bash
# YouTube for ReplayOS - one-line installer (ReplayOS 2.1.0 or newer, Raspberry Pi 5).
# Run on the Pi as root:
#
#   curl -fsSL https://raw.githubusercontent.com/Viledisgorgement/ReplayOSYoutube/main/install.sh | bash
#
# Options (after "bash -s --"):
#   --version vX.Y.Z   install that release instead of the latest
#   --storage DIR      ReplayOS storage root (default: the one ReplayOS uses)
#   --no-restart       don't restart ReplayOS (the core's own updater; exit 3 = restart still needed)
#   --uninstall        remove it
#
# What it does: downloads the release (core, scripts, Deno) and checks its SHA-256
# sums, downloads yt-dlp from its own releases and checks those too, puts the
# programs on the SD card (/media/sd/youtube/bin), the core and README on your
# storage (<storage>/youtube/), the scripts in Extras, then runs youtube_install.sh,
# which registers "YouTube" as a ReplayOS system and restarts ReplayOS.
set -euo pipefail

REPO="Viledisgorgement/ReplayOSYoutube"
BASE="${YOUTUBE_BASE:-https://github.com/$REPO/releases/latest/download}"
YTDLP_BASE="https://github.com/yt-dlp/yt-dlp/releases/latest/download"
STORAGE=""
UNINSTALL=0
RESTARTARG=()

say() { echo "[youtube] $*"; }
die() { echo "[youtube] ERROR: $*" >&2; exit 1; }

while [[ $# -gt 0 ]]; do
  case "$1" in
    --uninstall) UNINSTALL=1 ;;
    --version) [[ $# -ge 2 ]] || die "--version needs a tag, e.g. v0.1.0"; BASE="https://github.com/$REPO/releases/download/$2"; shift ;;
    --storage) [[ $# -ge 2 ]] || die "--storage needs a directory"; STORAGE="$2"; shift ;;
    --no-restart) RESTARTARG=(--no-restart) ;;
    NULL) ;;                                             # ReplayOS passes NULL from the Extras menu
    *) die "unknown option: $1" ;;
  esac
  shift
done

[[ $EUID -eq 0 ]] || die "run as root (ReplayOS: ssh root@replay.local, password replayos)"
[[ -f /opt/replay/cores/cores.cfg ]] || die "this doesn't look like ReplayOS (/opt/replay/cores/cores.cfg missing)"
[[ "$(uname -m)" == "aarch64" ]] || die "built for the Raspberry Pi 5 (aarch64), not $(uname -m)"

if [[ -z $STORAGE ]]; then
  kind=$(sed -n 's/^system_storage *= *"\{0,1\}\([a-z]*\)"\{0,1\}.*/\1/p' /media/sd/config/replay.cfg 2>/dev/null | head -1)
  [[ -n $kind && -d /media/$kind/roms ]] && STORAGE=/media/$kind
fi
if [[ -z $STORAGE ]]; then
  for r in /media/nfs /media/usb /media/nvme /media/sd; do [[ -d $r/roms ]] && { STORAGE=$r; break; }; done
fi
[[ -n $STORAGE && -d $STORAGE/roms ]] || die "no ReplayOS storage found (looked for <storage>/roms); use --storage DIR"
EXTRA=$STORAGE/roms/_extra
say "storage: $STORAGE"

if [[ $UNINSTALL -eq 1 ]]; then
  [[ -f $EXTRA/youtube_uninstall.sh ]] || die "$EXTRA/youtube_uninstall.sh not found - is it installed?"
  exec bash "$EXTRA/youtube_uninstall.sh"
fi

v=$(dpkg-query -W -f='${Version}' replay-frontend 2>/dev/null || true)   # external systems arrived in 2.1.0
[[ -n $v && $(printf '%s\n' 2.1.0 "$v" | sort -V | head -1) == 2.1.0 ]] ||
  die "needs ReplayOS 2.1.0 or newer (this is ${v:-unknown}): update ReplayOS first"
command -v curl >/dev/null || die "curl is needed"
command -v tar >/dev/null || die "tar is needed"

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
FILES="youtube_libretro.so youtube_install.sh youtube_uninstall.sh youtube_update.sh deno-aarch64.tar.gz VERSION SHA256SUMS"
PCFILES="Get-YouTube-Cookies.cmd get-cookies.ps1"   # the PC sign-in helper, dropped on the storage
say "downloading from $BASE"
for f in $FILES; do
  curl -fsSL --connect-timeout 15 --retry 3 -o "$TMP/$f" "$BASE/$f" || die "download failed: $f (no internet, or the repo is still private?)"
done
for f in $PCFILES; do
  grep -q " $f\$" "$TMP/SHA256SUMS" && curl -fsSL --connect-timeout 15 --retry 3 -o "$TMP/$f" "$BASE/$f" || true
done
( cd "$TMP" && sha256sum -c --quiet --ignore-missing SHA256SUMS ) || die "checksum mismatch - download corrupted, not installing"
say "release $(cat "$TMP/VERSION"): checksums OK"

# Programs go on the SD card, not the storage: an NFS share is remounted when
# ReplayOS restarts, and running programs from it would keep it busy.
# Fall back to /opt/replay/youtube if the SD card won't run programs.
can_exec() { mkdir -p "$1" && cp /bin/true "$1/.exec-test" 2>/dev/null && "$1/.exec-test"; local r=$?; rm -f "$1/.exec-test"; return $r; }
BIN=/media/sd/youtube/bin
if ! can_exec "$BIN"; then
  BIN=/opt/replay/youtube/bin
  can_exec "$BIN" || die "no folder that can run programs (tried /media/sd/youtube/bin and $BIN)"
fi
say "programs: $BIN"

# yt-dlp, straight from its own releases, checked against its own sums
if [[ ! -x $BIN/yt-dlp ]] || ! "$BIN/yt-dlp" --version >/dev/null 2>&1; then
  say "downloading yt-dlp"
  curl -fsSL --connect-timeout 15 --retry 3 -o "$TMP/yt-dlp_linux_aarch64" "$YTDLP_BASE/yt-dlp_linux_aarch64" || die "download failed: yt-dlp"
  curl -fsSL --connect-timeout 15 --retry 3 -o "$TMP/SHA2-256SUMS" "$YTDLP_BASE/SHA2-256SUMS" || die "download failed: yt-dlp sums"
  ( cd "$TMP" && grep ' yt-dlp_linux_aarch64$' SHA2-256SUMS | sha256sum -c --quiet ) || die "yt-dlp checksum mismatch"
  install -m 0755 "$TMP/yt-dlp_linux_aarch64" "$BIN/yt-dlp.new" && mv -f "$BIN/yt-dlp.new" "$BIN/yt-dlp"
else
  say "updating yt-dlp"
  "$BIN/yt-dlp" --update 2>&1 | tail -n 1 | sed 's/^/[youtube] /' || true
fi
# yt-dlp's one-file program unpacks itself into /tmp; if /tmp won't run programs,
# point it somewhere that will (the core reads this file)
HOMEDIR=$(dirname "$BIN")
if "$BIN/yt-dlp" --version >/dev/null 2>&1; then
  rm -f "$HOMEDIR/tmpdir"
else
  mkdir -p "$HOMEDIR/tmp"
  TMPDIR="$HOMEDIR/tmp" "$BIN/yt-dlp" --version >/dev/null 2>&1 || die "yt-dlp won't run on this system"
  echo "$HOMEDIR/tmp" >"$HOMEDIR/tmpdir"
fi
say "yt-dlp $(TMPDIR=$(cat "$HOMEDIR/tmpdir" 2>/dev/null || echo /tmp) "$BIN/yt-dlp" --version)"

# Deno: yt-dlp needs a JavaScript runtime for YouTube's challenges
tar -xzf "$TMP/deno-aarch64.tar.gz" -C "$TMP" deno
install -m 0755 "$TMP/deno" "$BIN/deno.new" && mv -f "$BIN/deno.new" "$BIN/deno"
say "deno $("$BIN/deno" --version 2>/dev/null | head -1 | awk '{print $2}')"

mkdir -p "$STORAGE/youtube" "$EXTRA"
cp "$TMP/youtube_libretro.so" "$STORAGE/youtube/youtube_libretro.so"       # plain cp: NFS squashes root
cp "$TMP/VERSION" "$STORAGE/youtube/VERSION"
cp "$TMP/youtube_install.sh" "$TMP/youtube_uninstall.sh" "$TMP/youtube_update.sh" "$EXTRA/"
chmod 755 "$EXTRA/youtube_install.sh" "$EXTRA/youtube_uninstall.sh" "$EXTRA/youtube_update.sh" ||
  say "warning: could not mark the Extras scripts executable"
mkdir -p "$STORAGE/youtube/pc-signin"
for f in $PCFILES; do [[ -f $TMP/$f ]] && cp "$TMP/$f" "$STORAGE/youtube/pc-signin/$f"; done
say "core and scripts copied"

rc=0
bash "$EXTRA/youtube_install.sh" "${RESTARTARG[@]}" || rc=$?
if [[ ! -f $STORAGE/youtube/cookies.txt ]]; then
  say "to sign in: on your PC, run $STORAGE/youtube/pc-signin/Get-YouTube-Cookies.cmd (see README.txt)"
fi
say "update later from Extra > youtube_update.sh (or the core offers it), remove with Extra > youtube_uninstall.sh"
exit $rc
