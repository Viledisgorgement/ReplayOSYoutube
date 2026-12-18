# Advanced: sign in with your own Google app

**You don't need this.** The normal sign-in (Sign in and help → A, then enter the code on your
phone) works with no setup and gives more. This page is for people who want the official
YouTube Data API with a Google Cloud app of their own instead.

It gives you **Subscriptions** (newest uploads from channels you follow), **Liked videos**,
**Your playlists** and **Subscribed channels**. It **can't** give you the home feed, watch
history or watch later, because the Data API doesn't have them.

You create a free Google Cloud "app ID" once (about 5–10 minutes):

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
   (e.g. `X:\Games\replayos\youtube\google-client.txt`; the installer leaves a template there),
   and turn them on with `use_own_client = yes`:
   ```
   use_own_client = yes
   client_id = 1234-abcd.apps.googleusercontent.com
   client_secret = GOCSPX-...
   ```

Then reopen YouTube, and on the TV: **Sign in and help → A** shows the QR code. Scan it, approve on your
phone, and you're signed in until you sign out (**Y**) or remove access at
[myaccount.google.com/permissions](https://myaccount.google.com/permissions).

Keep the client in `google-client.txt` rather than in the repository. (A client built in at
compile time with `GOOGLE_CLIENT_ID` / `GOOGLE_CLIENT_SECRET` is also used only with
`use_own_client = yes`.)

The free YouTube API allowance is 10,000 units a day. The subscriptions feed costs about one
unit per channel you follow and is cached for 10 minutes, so normal use stays well under it.
