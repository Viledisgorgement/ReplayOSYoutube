# Privacy policy

This is the privacy policy of the ReplayOS video core in this repository (a libretro core
that plays YouTube videos on a Raspberry Pi running ReplayOS), including its "Sign in with
Google" feature.

## What it accesses

When you sign in with Google, the core asks for one permission: **read-only access to your
YouTube account** (`youtube.readonly`). It uses it only to show you, on your own TV:

- the channels you subscribe to and their newest videos,
- the videos you liked,
- your playlists and the videos in them,
- your channel name, to show who is signed in.

It cannot change anything in your account: it can't subscribe, like, comment, upload or
delete.

## Where your data goes

- **Everything stays on your device.** The sign-in token is saved on your Raspberry Pi's SD
  card (`/media/sd/youtube/google-token`, readable only by the system). Lists are kept in
  memory for a few minutes and are not saved. Your watch positions and recent searches are
  saved in the ReplayOS saves folder on your own storage.
- **Nothing is sent to the author of this core or to anyone else.** There are no analytics,
  no tracking and no server of ours. The core only talks to Google and YouTube
  (`oauth2.googleapis.com`, `www.googleapis.com`, `youtube.com` and its video and thumbnail
  servers) to sign in, read the lists above and play videos, and to GitHub to check for
  updates of the core.
- If you also give the core a `cookies.txt`, it stays on your storage and SD card and is
  only sent to YouTube, the same way your browser sends it.

## Your control

- Sign out on the TV with **Sign in and help → Y**, which deletes the token from the Pi.
- You can also remove the core's access at any time at
  [myaccount.google.com/permissions](https://myaccount.google.com/permissions).
- Uninstalling (**Extra → youtube_uninstall.sh**) deletes the token and the programs.

The use of information received from Google APIs follows the
[Google API Services User Data Policy](https://developers.google.com/terms/api-services-user-data-policy),
including its Limited Use requirements, and the
[YouTube API Services Terms of Service](https://www.youtube.com/t/terms).

Questions: open an issue in this repository.
