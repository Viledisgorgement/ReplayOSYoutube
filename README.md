# YouTube for ReplayOS

Browse and watch YouTube on your CRT from **ReplayOS on a Raspberry Pi 5**. It's a
libretro core that shows up as its own **YouTube** system: search with the gamepad,
your subscriptions, watch history, watch later, liked videos and playlists, and
"continue watching" that remembers where you stopped.

- **Made for 4:3 screens.** *Auto* finds the black bars that old 4:3 videos usually
  have on YouTube and crops them, so 4:3 fills your CRT; real 16:9 is letterboxed.
  Y cycles Auto, Fit, Zoom and Stretch (for 4:3 that was uploaded stretched).
- **240p or 480-line output**, overscan margin, 50/60 Hz.
- **Sign in like a smart TV:** the TV shows a code and a QR, you enter it on your phone, done.
  Home, subscriptions, history, watch later, liked videos and playlists.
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

Without signing in you can search and watch. To get your **Home** feed, **Subscriptions**,
**Watch history**, **Watch later**, **Liked videos** and **Your playlists**, sign in once:

1. On the TV, open **Sign in and help** and press **A**.
2. The TV shows a code and a QR code. On your phone, scan the QR code (or go to
   **google.com/device**), enter the code, pick your account and press **Allow**.

That's it: the TV notices by itself, and stays signed in until you sign out (**Y** on the same
screen) or remove "YouTube on TV" at
[myaccount.google.com/permissions](https://myaccount.google.com/permissions).

**How it works, and the fine print.** This is the same sign-in YouTube's own TV app uses
(and SmartTube and other TV players), so there is nothing to set up and Google shows it as
*YouTube on TV*. It's unofficial: the core borrows the TV app's identity rather than having
its own Google-approved one, which is against YouTube's terms, and Google could stop it
working some day. If it does, use the PC helper below until an update fixes it. Videos are
still played without your account, so age-restricted and members-only videos may not play.

"Continue watching" on the home screen is this TV's own history and always works, signed in
or not.

### Fallback: the PC helper (cookies.txt)

The installer leaves a little Windows tool on your storage, at
`youtube\pc-signin\Get-YouTube-Cookies.cmd` (e.g.
`X:\Games\replayos\youtube\pc-signin\`). Make sure you're signed in to youtube.com in
**Firefox** on that PC (Chrome and Edge lock their cookies on current Windows), then
double-click it. It copies your YouTube sign-in into `youtube\cookies.txt`; on the TV, open
**Sign in and help** and press **Start**. Run it again when the TV says it expired (every
couple of weeks). `cookies.txt` is a key to your account, so keep it to yourself.

When you're signed in both ways, the code sign-in is used for your lists. Shortcuts like
`:ythistory` use it too.

### Advanced: your own Google app

If you'd rather use the official YouTube Data API with a Google Cloud app of your own, see
[docs/GOOGLE_SIGNIN.md](docs/GOOGLE_SIGNIN.md). It's more work and gives less (no home,
history or watch later).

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

In-game menu → **System Settings**: video quality (240p–720p, 360p default — lower it to
240p on a weak connection, raise it to 480p/720p on a strong one), screen size (shrink the
whole picture from Full down to 80% if your CRT cuts off the edges), picture
(default mode), volume (50%–300%, 100% default), hide Shorts (on by default), output (480
lines or 240p), overscan margin, refresh rate, resume, play the next video, add what you
watch to your YouTube history, daily yt-dlp update, info bar timeout.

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
