# YouTube for ReplayOS

Browse and watch YouTube on your CRT from **ReplayOS on a Raspberry Pi 5**. It's a
libretro core that shows up as its own **YouTube** system: search with the gamepad,
your subscriptions, watch history, watch later, liked videos and playlists, and
"continue watching" that remembers where you stopped.

- **Made for 4:3 screens.** *Auto* finds the black bars that old 4:3 videos usually
  have on YouTube and crops them, so 4:3 fills your CRT; real 16:9 is letterboxed.
  Y cycles Auto, Fit, Zoom and Stretch (for 4:3 that was uploaded stretched).
- **240p or 480-line output**, overscan margin, 50/60 Hz.
- **One-click PC sign-in** for your account (subscriptions, history, watch later, liked, playlists), or an optional QR sign-in.
- **Updates itself:** yt-dlp once a day, and the core offers new releases of this
  repo on its home screen.

It uses [yt-dlp](https://github.com/yt-dlp/yt-dlp) (with [Deno](https://deno.com) for
YouTube's JavaScript challenges) to find videos and streams, and ReplayOS's own FFmpeg
to play them.

## Install

You need **ReplayOS 2.1.0 or newer on a Raspberry Pi 5** with internet access.

**One line over SSH** (ReplayOS's root password is `replayos` unless you changed it):

```bash
ssh root@replay.local
curl -fsSL https://raw.githubusercontent.com/Viledisgorgement/ReplayOSYoutube/main/install.sh | bash
```

**Or from the TV:** copy [`replayos/youtube_update.sh`](replayos/youtube_update.sh) to
`roms/_extra/` on your ReplayOS storage and run **Extra → youtube_update.sh**.

The installer checks every download's SHA-256 sum, puts yt-dlp and Deno on the SD card
(`/media/sd/youtube/bin`, never on an NFS share), registers the core
(`/opt/replay/cores/youtube_libretro.cfg`), adds `roms/youtube/YouTube.txt`, writes
`youtube/README.txt` on your storage, and restarts ReplayOS. Then open **YouTube** in the
system list.

## Sign in

Without signing in you can search and watch. To get **Subscriptions**, **Watch history**,
**Watch later**, **Liked videos** and **Your playlists**, sign in once with the PC helper.

### The easy way: the PC helper

The installer leaves a little Windows tool on your storage, at
`youtube\pc-signin\Get-YouTube-Cookies.cmd` (e.g.
`X:\Games\replayos\youtube\pc-signin\`). On your PC:

1. Make sure you're signed in to youtube.com in a browser on that PC.
2. **Double-click `Get-YouTube-Cookies.cmd`.**

It copies your YouTube sign-in into `youtube\cookies.txt` for you. Then on the TV, open
**Sign in and help** and press **A** (or just reopen YouTube).

It uses [yt-dlp](https://github.com/yt-dlp/yt-dlp)'s own browser-cookie reader, keeps only
your Google/YouTube cookies, and sends nothing anywhere. **Firefox works best:** Chrome and
Edge lock their cookies on current Windows, so if the helper can't read them, sign in to
youtube.com in Firefox once and run it again.

Run it again whenever the TV says your sign-in expired (every couple of weeks). The
`cookies.txt` is a key to your account, so keep it to yourself; it only ever goes to
YouTube, the same way your browser sends it. Using your account this way is against
YouTube's terms, though Google rarely acts on it for ordinary viewing — your call.

"Continue watching" on the home screen is this TV's own history and always works, signed in
or not.

### Optional: QR sign-in with Google (no PC)

If you'd rather not touch a PC, the core can also sign in with a QR code like a smart TV
app. It covers Subscriptions, Liked videos, Playlists and Channels, but **not** watch
history or watch later (YouTube doesn't give those to apps). It takes a one-time Google
Cloud setup, so most people just use the PC helper above. If you want it, see
[docs/GOOGLE_SIGNIN.md](docs/GOOGLE_SIGNIN.md).

## Controls

Xbox-style labels.

| Where | Button | Does |
|---|---|---|
| Menus | D-pad, A, B | move, open, back |
| Lists | L / R, Left / Right | page up / down |
| | Y | more from this channel |
| | Start | reload |
| Search | A types, X deletes, Y space, Start searches | a USB keyboard works too |
| Video | A (or Start) | pause |
| | Left / Right | 10 s back / forward (hold: 30 s) |
| | L / R | 1 minute back / forward |
| | L2 / R2 | volume down / up |
| | Y | picture: Auto, Fit, Zoom, Stretch |
| | X | menu: volume, picture, from the start, channel, stop |
| | Up / Down | show / hide the info bar |
| | Select | from the start |
| | B | stop (it remembers where you were) |

## Settings

In-game menu → **System Settings**: video quality (240p–720p, 480p default), picture
(default mode), volume (50%–300%, 100% default), output (480 lines or 240p), overscan
margin, refresh rate, resume, play the next video, add what you watch to your YouTube
history, daily yt-dlp update, info bar timeout.

## Shortcuts

Every `.txt` in `roms/youtube/` is an entry in the YouTube system. Empty opens the menu;
otherwise its first line can be `search: something`, a video, playlist or channel link, or
`:ytsubs`, `:ytwatchlater`, `:ythistory`, `:ytfav`. Favourite them in ReplayOS like games.

## Troubleshooting

- The core logs to `/tmp/youtube-core.log` on the Pi.
- "YouTube changed something" or videos stop playing: **Sign-in and help → X** updates
  yt-dlp now.
- "Your sign-in expired": run `Get-YouTube-Cookies.cmd` on your PC again.
- **Extra → youtube_update.sh** reinstalls the latest version; **Extra →
  youtube_uninstall.sh** removes it (your cookies, saves and shortcuts stay).

## Building

```bash
pip install ziglang
make deps && make            # build/youtube_libretro.so for the Pi 5
make test                    # unit tests
make host && tests/smoke.sh  # a headless run against generated videos
```

Changing `VERSION` on main (e.g. to `v0.1.1`) builds and publishes a release
(`.github/workflows/release.yml`); the
installer and the core's updater use the latest release.

Inspired by [RetroTV](https://github.com/chris-skitch/retrotv-libretro), which showed how
external cores fit into ReplayOS.
