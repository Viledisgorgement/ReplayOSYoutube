# Optional: QR sign-in with Google

Most people sign in with the PC helper (see the main README). This is the other way: a QR
code on the TV that you approve on your phone, like a smart-TV app, with no PC at all.

It gives you **Subscriptions** (newest uploads from channels you follow), **Liked videos**,
**Your playlists** and **Subscribed channels**, through the official YouTube Data API. It
**can't** give you watch history, watch later or home recommendations — YouTube doesn't
share those with apps, and Google blocked the login YouTube's own TV app uses. For those,
use the PC helper's cookies.txt.

Because Google only lets *registered* apps into YouTube accounts, you create a free Google
Cloud "app ID" once (about 5–10 minutes). You only do this once.

1. Go to [console.cloud.google.com](https://console.cloud.google.com) and create a project
   (any name, e.g. *ReplayOS Video*).
2. **APIs & Services → Library**, find **YouTube Data API v3**, press **Enable**.
3. **Google Auth Platform** (the OAuth consent screen) → **Get started**: an app name, your
   email, audience **External**, then create it. The app name **can't contain "YouTube" or
   "Google"** (Google rejects those); something like *ReplayOS Video* or *CRT Tube Player*
   works.
4. **Branding**: fill in the fields Google needs before it will let you publish:
   - Application home page: `https://github.com/Viledisgorgement/ReplayOSYoutube`
   - Application privacy policy link:
     `https://github.com/Viledisgorgement/ReplayOSYoutube/blob/main/PRIVACY.md`
   - Leave *Authorized domains* empty if it lets you; if it insists, add `github.com`.
5. **Audience → Publish app.** Don't skip this: in *Testing* mode Google signs the TV out
   every 7 days. The app stays "unverified", which is fine for personal use (up to 100
   users): when you sign in, Google warns it hasn't verified the app; choose **Advanced →
   Go to (your app)**. You don't need to submit it for verification.
6. **Clients → Create client**, type **TVs and Limited Input devices**, create, and copy
   the **Client ID** and **Client secret**.
7. Put them on your ReplayOS storage in `youtube/google-client.txt`
   (e.g. `X:\Games\replayos\youtube\google-client.txt`; the installer leaves a template there):
   ```
   client_id = 1234-abcd.apps.googleusercontent.com
   client_secret = GOCSPX-...
   ```

Then on the TV: **Sign in and help → Start** shows the QR code. Scan it, approve on your
phone, and you're signed in until you sign out (**Y**) or remove access at
[myaccount.google.com/permissions](https://myaccount.google.com/permissions).

Keep the client in `google-client.txt` rather than in the repository. (You *can* instead add
it as Actions secrets `GOOGLE_CLIENT_ID` and `GOOGLE_CLIENT_SECRET` so every release has it
built in and no file is needed — but then it's inside the public core file, where anyone who
digs it out could use your app's daily allowance or get your app flagged.)

The free YouTube API allowance is 10,000 units a day. The subscriptions feed costs about one
unit per channel you follow and is cached for 10 minutes, so normal use stays well under it.
