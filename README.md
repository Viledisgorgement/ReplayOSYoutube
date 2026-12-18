# YouTube for ReplayOS

Browse and watch YouTube on your CRT from **ReplayOS on a Raspberry Pi 5**. It's a
libretro core that shows up as its own **YouTube** system: search with the gamepad,
your subscriptions, watch history, watch later, liked videos and playlists, and
"continue watching" that remembers where you stopped.

- **Made for 4:3 screens.** *Auto* finds the black bars that old 4:3 videos usually
  have on YouTube and crops them, so 4:3 fills your CRT; real 16:9 is letterboxed.
  Y cycles Auto, Fit, Zoom and Stretch (for 4:3 that was uploaded stretched).
- **240p or 480-line output**, overscan margin, 50/60 Hz.
- **Sign in with a QR code** on your phone, like a smart TV app (or with cookies.txt).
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

Without signing in you can search and watch. There are two ways to sign in, and you
can use both.

### Sign in with Google (QR code, like a smart TV)

**Sign in and help → A** shows a QR code and a short code. Scan it with your phone (or go
to google.com/device), enter the code, approve, and the TV is signed in. This gives you
**Subscriptions** (the newest videos from the channels you follow), **Liked videos**,
**Your playlists** and **Subscribed channels**. It stays signed in until you sign out
(Y on that screen) or remove access in your Google account.

It needs a free Google "app ID" once, because Google only gives YouTube access to
registered apps. About 5 minutes:

1. Go to [console.cloud.google.com](https://console.cloud.google.com), create a project
   (any name, e.g. *ReplayOS Video*).
2. **APIs & Services → Library**, find **YouTube Data API v3**, press **Enable**.
3. **Google Auth Platform** (the OAuth consent screen) → **Get started**: an app name, your
   email, audience **External**, then create it. The app name **can't contain "YouTube" or
   "Google"** (Google rejects it); something like *ReplayOS Video* or *CRT Tube Player* works.
4. **Branding**: fill in the fields Google needs before it lets you publish:
   - Application home page: `https://github.com/Viledisgorgement/ReplayOSYoutube`
   - Application privacy policy link:
     `https://github.com/Viledisgorgement/ReplayOSYoutube/blob/main/PRIVACY.md`
   - Leave *Authorized domains* empty if it lets you; if it insists, add `github.com`.

   (These links only work once the repository is public.)
5. **Audience → Publish app.** Don't skip this: in *Testing* mode Google signs the TV out
   every 7 days. The app stays "unverified", which is fine for you (up to 100 people may use
   it): when you sign in, Google warns that it hasn't verified the app; choose
   **Advanced → Go to (your app)**. You don't need to submit it for verification.
6. **Clients → Create client**, type **TVs and Limited Input devices**, create, and copy
   the **Client ID** and **Client secret**.
7. Put them on your ReplayOS storage in `youtube/google-client.txt`
   (e.g. `X:\Games\replayos\youtube\google-client.txt`; the installer leaves a template there):
   ```
   client_id = 1234-abcd.apps.googleusercontent.com
   client_secret = GOCSPX-...
   ```
   Then on the TV: **Sign in and help → A**.

   Keep them in this file rather than in the repository. (You *can* add them as Actions
   secrets `GOOGLE_CLIENT_ID` and `GOOGLE_CLIENT_SECRET` so every release has them built
   in, but then they're inside the public core file, and anyone who digs them out could use
   your app's daily allowance or get your app flagged.)

The YouTube API allows 10,000 units a day for free. The subscriptions feed costs about one
unit per channel you follow and is kept for 10 minutes, so normal use stays far below it.

**What the API can't do:** YouTube doesn't give apps your **watch history**, **watch
later** or **home recommendations**, and Google has blocked the login YouTube's own TV app
uses. For those, add cookies.txt too. ("Continue watching" on the home screen is this TV's
own history and always works.)

### cookies.txt (for watch history and watch later)

1. On your PC, open a **private/incognito window** and sign in to youtube.com.
2. Export the youtube.com cookies in Netscape format with an extension such as
   **cookies.txt** (Firefox) or **Get cookies.txt LOCALLY** (Chrome/Edge).
3. **Close the private window** right away (otherwise YouTube rotates the cookies and
   the exported ones stop working).
4. Save the file as `youtube/cookies.txt` on your ReplayOS storage.
5. On the TV: **Sign in and help → A** reloads it.

The cookies file is a key to your Google account: keep it to yourself. It only goes to
YouTube. Using your account with yt-dlp is against YouTube's terms; Google rarely acts on
it for normal viewing, but it's your call.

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
| | Y | picture: Auto, Fit, Zoom, Stretch |
| | X | menu: picture, from the start, channel, stop |
| | Up / Down | show / hide the info bar |
| | Select | from the start |
| | B | stop (it remembers where you were) |

## Settings

In-game menu → **System Settings**: video quality (240p–720p, 480p default), picture
(default mode), output (480 lines or 240p), overscan margin, refresh rate, resume, play the
next video, add what you watch to your YouTube history, daily yt-dlp update, info bar
timeout.

## Shortcuts

Every `.txt` in `roms/youtube/` is an entry in the YouTube system. Empty opens the menu;
otherwise its first line can be `search: something`, a video, playlist or channel link, or
`:ytsubs`, `:ytwatchlater`, `:ythistory`, `:ytfav`. Favourite them in ReplayOS like games.

## Troubleshooting

- The core logs to `/tmp/youtube-core.log` on the Pi.
- "YouTube changed something" or videos stop playing: **Sign-in and help → X** updates
  yt-dlp now.
- "Your sign-in expired": export cookies.txt again.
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
