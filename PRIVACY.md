# Privacy policy

This is the privacy policy of the ReplayOS video core in this repository (a libretro core
that plays YouTube videos on a Raspberry Pi running ReplayOS), including its sign-in.

## What it accesses

The normal sign-in (a code you enter on your phone) uses the same Google client as YouTube's
own TV app, so Google shows it as *YouTube on TV* and asks for access to your YouTube account.
The core uses that access only to **read** and show you, on your own TV:

- your home feed, watch history and watch later,
- the channels you subscribe to and their newest videos,
- the videos you liked,
- your playlists and the videos in them,
- your account name, to show who is signed in.

The core never changes anything in your account: it doesn't subscribe, like, comment, upload
or delete. (If you use the advanced "own Google app" sign-in instead, it asks only for
read-only access, `youtube.readonly`.)

## Where your data goes

- **Everything stays on your device.** The sign-in token is saved on your Raspberry Pi's SD
  card (`/media/sd/youtube/youtube-tv-token`, readable only by the system). Lists are kept in
  memory for a few minutes and are not saved. Your watch positions and recent searches are
  saved in the ReplayOS saves folder on your own storage.
- **Nothing is sent to the author of this core or to anyone else.** There are no analytics,
  no tracking and no server of ours. The core only talks to Google and YouTube
  (`oauth2.googleapis.com`, `www.googleapis.com`, `youtubei.googleapis.com`, `youtube.com`
  and its video and thumbnail servers) to sign in, read the lists above and play videos, and to GitHub to check for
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
