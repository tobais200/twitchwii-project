# TwitchWii
Unofficial Twitch client for the Nintendo Wii (homebrew). Browse live streams, categories and channels, watch live streams and recent VODs, play a channel's most popular clips, and use live chat (read anonymously, or write when signed in) directly from the Wii with a Twitch-style interface. Active channel polls appear at the top of the live chat (read-only); you pick an option with the D-Pad and open a QR code with A to vote on twitch.tv from your phone — the Wii does not vote. Installs as a Wii Menu channel (WAD) or a Homebrew Channel app. Since v1.4 it has a new 16:9 interface and runs on Wii, vWii (Wii U) and Wii mini (IOS58); see below.

## What's new in v1.8

Channel points on live streams. The Homebrew Channel app still lives in `apps/TwitchWii/`; the WAD (Title ID `TTVW`) replaces the earlier channel.

- **Channel points balance.** While you watch a live stream signed in with the TV login, your points balance in that channel is shown on the player.
- **Claim bonus chests by hand.** When a chest is ready, a button appears and you claim it with the pointer or A. It is never claimed automatically.
- **Watch time.** The app now reports the minutes you watch to Twitch, so watching from the Wii counts towards points and chests.
- **Small fixes.** Mashing A while a chest is being claimed no longer triggers other actions, the Japanese, Chinese and Korean texts are polished, and very large balances are shown correctly.
- Version 1.8 in `meta.xml` and on screen.

## What's new in v1.7

A second way to sign in and a smoother login screen. The Homebrew Channel app still lives in `apps/TwitchWii/`; the WAD (Title ID `TTVW`) replaces the earlier channel.

- **Two ways to sign in.** **QR de TV** (TV login) gives chat, Following and video and uses your account benefits (Turbo, subscriptions, subscriber-only VODs). **Login de la app** is the app-style login from v1.6 at `twitch.tv/activate`, for chat and Following. Switch between them on the login screen.
- **Login runs in the background.** Requesting and checking the code no longer freezes the screen, so buttons keep working while the QR loads.
- **D-Pad on the login screens.** You can move between the buttons and press A without the pointer. Holding a button no longer repeats it.
- **Keeps your session.** Asking for a new QR no longer signs you out before the new one is approved.
- **Smaller fixes.** The status text after a network error no longer mentions a relay (that was left over from KickWii), and the new texts are translated into all 11 languages.
- Version 1.7 in `meta.xml` and on screen.

## What's new in v1.6

Smoother playback, chat replay on VODs, a faster emote picker and a more reliable exit. The Homebrew Channel app lives in `apps/TwitchWii/`; the WAD (Title ID `TTVW`) replaces the earlier channel.

- **Less stutter in live streams and VODs.** The network and demux threads now yield the CPU in short slices, so a large segment download or demux burst no longer starves the video thread. Decoded frames moved to MEM2 (8 instead of 4), and after the audio runs dry the player waits for a ~2 s cushion before it resumes, instead of resuming with the first block and running dry again on every segment.
- **The pointer no longer slows the video.** Moving the Wii Remote pointer over the player used to redraw the whole player screen on every move; now only the cursor is redrawn.
- **Chat replay on VODs.** Past broadcasts show their original live chat in the chat panel, synced to the playback position. It follows seeks and pauses, with the same names, colors and emotes as live chat. + shows or hides it. If a VOD has no chat data, a short message says so. Clips have no chat.
- **Faster emote picker.** While the picker is open, emote downloads run on up to six download threads at a higher priority, and their connections are opened while the channel's emote list is still loading. The next rows are prefetched, and images are saved to the SD/USB cache in the background, so a page that was seen before fills almost at once.
- **Reliable exit.** Leaving the app stops the player, chat and download threads with time limits instead of waiting forever for them. If the exit still takes more than 6 s, it is forced. The app returns to the Homebrew Channel, or to the Wii Menu from the WAD.
- **Ad breaks no longer freeze live streams.** Twitch restarts the stream clock when it inserts an ad; the player now keeps a continuous timeline across those jumps (it used to drop frames for ~3 s and fall to 160p). The audio buffer is bigger, the live playlist is polled faster at the live edge, and live playback starts further behind the edge (up to ~12 s when the playlist has enough segments) so the few seconds Twitch takes to publish the stream again after an ad come out of that cushion. The trade-off is latency: live streams now play about 5 s further behind real time than in 1.5 (roughly 10-12 s instead of 5-6 s; after a pre-roll ad it is closer to 5-6 s, because the ad itself is the start of the playlist). While a Twitch ad plays, the ad (and only the ad) is played 8-12% slower with pitch-preserving time-stretch to win that cushion back; the pitch never changes and the stream itself always plays at normal speed.
- **VOD chat waits for the video.** After a seek, if the video stalls the chat stays at the requested point instead of running ahead of the picture.
- **More free memory.** About 15 MB of MEM2 that was reserved for FFmpeg transform tables this build never uses is now available, and the audio buffer moved to MEM2.
- Version 1.6 in `meta.xml` and on screen.

> Measured in the Dolphin emulator, not on a real console. Real Wii timings (especially network and emote downloads) will differ.

## What's new in v1.5

A featured carousel on Home, a visible pointer in the player and a WAD that saves to the Wii's internal memory. The Homebrew Channel app lives in `apps/TwitchWii/`; the WAD (Title ID `TTVW`) replaces the v1.4 channel.

- **Featured carousel on Home, like twitch.tv.** At the very top of Home there is now a carousel built from the same featured streams as twitch.tv's front page: a big center card with the stream's still image and a red **EN DIRECTO / LIVE** pill, and a white side panel with the streamer's avatar, name (in Twitch purple), game, viewer count and a language chip. The neighbouring cards peek out behind it, with arrows on both sides. Move with the D-Pad (Left/Right rotate, A opens the channel) or click the side cards and arrows with the Wii Remote pointer. The Wii shows the stream's still image, not moving video. It replaces the old "Watch now" featured channel, which showed nearly the same thing. Works in 16:9 and 4:3.
- **Pointer visible in the player.** The Wii Remote pointer was not drawn over the video, chat and control band in the player (the buttons reacted to hover, but no cursor was shown). It is now drawn on top in Twitch purple, and it hides after a few seconds without movement.
- **WAD saves to the Wii's internal memory (NAND).** With no SD card and no USB drive (Wii mini), the channel keeps its settings and session in the Wii's internal memory, so the only USB port can be used for the network adapter.
- Local favorites are saved to SD or USB with the same code as KickWii (with a Twitch account connected, the Twitch account's follows are used instead).
- Version 1.5 in `meta.xml` and on screen. The Homebrew Channel icon is new.

> The WAD still shows the v1.4 picture in the Wii Menu; only the app inside is v1.5. The Wii Remote pointer on the carousel was tested in Dolphin only, not on a real console.

## What's new in v1.4

New 16:9 interface, vWii / Wii mini compatibility and network handling. The Homebrew Channel app lives in `apps/TwitchWii/` (zip only, no WAD for v1.4).

> **Not tested on real hardware yet:** the Wii U GamePad (VC inject), the USB LAN adapter on a Wii mini, and the vWii register handling (console detection and 16:9 output). These were only exercised in Dolphin, so please report what you see on a real console.

- **New interface (16:9).** A top bar (Home, Browse, Following, Search, and the sign-in button), a featured channel, rows of recommended categories and live channels, a search screen with a side keyboard that follows the interface language, and a player with a bottom control band (pause, volume, progress bar, button hints). Everything can be done with the Wii Remote pointer or with the D-Pad; the buttons do the same actions as before. A loading/seeking indicator shows while a stream or VOD opens or seeks.
- **VOD and clip seek bar, and 10 s skip.** Click or drag the progress bar to seek anywhere in the video (a time bubble shows the target), or press **1 / 2** to go back/forward **10 s**. VODs still start from the beginning: the playback position is **not remembered** (no resume).
- **vWii (Wii U) and Wii mini compatibility.** The app detects the console (Wii, vWii or Wii mini). On vWii the picture is set to 16:9 and restored on exit. **Needs IOS58**, which is part of System Menu 4.3 and is also present on the vWii and on the Wii mini; the Homebrew Channel starts the app on IOS58 (`meta.xml` now says so and asks for AHB access). Wii mini users: IOS58 must be present, so do not replace it with a regular Wii IOS. On the Wii mini there is no SD slot, so settings, session and log are saved on **USB**; the network works only with a **USB LAN adapter** enabled once with *Ethernet Enabler* (the app adds no driver of its own; without a network it says so).
- **Wii U GamePad (VC inject only).** Through libwiidrc by FIX94 (MIT, see `LICENSE-libwiidrc`) the GamePad buttons and left stick work, but only when the app runs as a Wii VC inject; in a normal vWii Homebrew Channel launch the GamePad does not deliver buttons (it only mirrors the TV).
- **No-network handling.** If the network is not up, the intro waits at most **20 seconds in total** and then continues. A failed network start is remembered for 15 s. A **persistent notice** stays on the home screen (it is not a short toast) until you press Refresh or the network comes up; on the Wii mini it explains the USB LAN adapter. While the notice is shown, the "network error" toast is suppressed; the error text stays on the page.
- **Translations.** The new texts are translated into all 11 interface languages (English, Spanish, French, German, Italian, Dutch, Portuguese (Brazil), Japanese, Simplified and Traditional Chinese, Korean), including the CJK glyphs they need. Long labels were fixed: the search keyboard's bottom keys are sized by label width (German and French used to cut off the Search key), and the Twitch top bar now fits in every language (the French *Connexion* button used to cover *Chercher*).
- Removed the "Unofficial · v1.3" text from the bottom bar and intro (it stays in Settings → About).
- Version 1.4 in `meta.xml` and on screen. The companion server mentions were already removed from the repository on `main`.

## What's new in v1.3

Performance and stability release (no new screens).

- **Smoother video (30 fps first):** the player now reads each variant's `FRAME-RATE` and prefers 30 fps over 60 fps at the same height (360p30 beats 360p60; 270p30 beats 360p60).
- **Lighter decoding:** the H.264 deblocking (loop) filter is skipped from 240p up (360p/270p) and restored on 160p.
- **TwitchWii playback fluency and recovery:** video thread priority raised, a frame-store timeout, a picture-lock with starvation fallback, quality drop after 8 s of heavy dropping, tighter network timeouts, a watchdog that restarts stalled/frozen playback with back-off, and automatic master-playlist reload. Mid-stream the demuxer is reopened every ~90 segments (only with a healthy buffer) to stop a slow memory leak.
- **Chat:** animated emotes freeze while the video is struggling (not during the first seconds or right after closing a QR) and resume when it recovers. Polling is paused when the chat column is hidden.
- Version 1.3 in `meta.xml` and the on-screen version.

## What's new in v1.2

- **Clips:** on a channel page, open **Clips** to browse that channel's most popular clips (periods: 24 hours, 7 days, 30 days, or all time). The list is paged with + / −. A on a card plays it immediately. B returns to the clips list.
- **Channel VODs:** the channel page keeps the **Videos recientes** row of up to four recent videos (thumbnail, title, duration and how long ago it was published). A on a card starts that VOD from the beginning (there is no seek or resume in v1.3; v1.4 adds a seek bar and a 10 s skip, still without resume). B returns to the channel page.
- **Polls:** while you watch a live stream with the chat column visible, an active Twitch poll is shown at the top of the chat, using at most the upper third of the screen. Up to four options are listed, with a `v 1/5` (or ▼) indicator when there are more; you can scroll. The hint **Tocá A para votar** appears under the overlay. D-Pad selects an option; A opens a QR code so you can finish the vote on twitch.tv from your phone. The overlay hides itself when the poll ends. Clips and VODs have no chat or poll.
- **Watching clips or VODs:** + shows a toast ("Los clips no tienen chat." / "Los VODs no tienen chat.") and does not open the chat or poll view. Follow, Subscribe and write-in-chat are hidden and ignored. A toggles the on-screen bar; Left/Right change volume; B goes back.

## License

This project is licensed under the [GNU General Public License v3.0](LICENSE).

FFmpeg and the other vendored libraries keep their own licenses; see `wii-client/licenses/`. The Wii U GamePad code is libwiidrc by FIX94 (MIT), see `LICENSE-libwiidrc`. FFmpeg is licensed under the GNU Lesser General Public License v2.1.

Intro music: Claude Debussy, *Rêverie* (arr. soprano saxophone and piano), performed by David Hernando Vitores (2015), licensed under [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/), via [Wikimedia Commons](https://commons.wikimedia.org/wiki/File:Claude_Debussy_-_R%C3%AAverie_-_Arr_for_Soprano_saxophone_and_piano_-_David_Hernando_Vitores.ogg).

## Languages

The interface is available in 11 languages: English, Spanish (Español), French (Français), German (Deutsch), Italian (Italiano), Dutch (Nederlands), Portuguese – Brazil (Português), Japanese (日本語), Simplified Chinese (简体中文), Traditional Chinese (繁體中文) and Korean (한국어).

- The language is picked automatically from the Wii system language (Spanish, French, German, Italian, Dutch, Japanese, Simplified Chinese, Traditional Chinese and Korean map directly; any other console language falls back to English). Portuguese can be chosen manually.
- It can be changed at any time in **Settings → Interface language** (also reachable with the Classic and GameCube controllers); each language is listed under its own name.
- The choice is saved on the SD card (or USB) next to the account configuration, in `idioma-interfaz.txt`. The stream language filter (`idioma.txt`) is separate.
- All strings live in one table (`wii-client/source/i18n_table.c`, generated by `wii-client/tools/i18n/gen.py`); translations were written without native review, so corrections are welcome.

### CJK font

The built-in UI font only covers Latin characters, so Japanese, Chinese and Korean use a tiny bitmap subset of **Noto Sans CJK** (Regular and Bold; Copyright Google / Adobe, licensed under the [SIL Open Font License 1.1](wii-client/licenses/NotoSansCJK-OFL-1.1.txt)). Only the glyphs actually used by the JA/ZH/KO string tables and the language names are rasterised (4-bit alpha, at the UI font sizes, `wii-client/tools/i18n/gen_cjk.py`) and stored zlib-compressed; the set for a language is inflated into memory only while that language is active, and freed when you switch to a Latin one.

Limitation: only UI text is covered. Twitch stream titles, chat messages and channel names written in Japanese, Chinese or Korean can still show missing glyphs.
