# offbeat for Android

A phone app for offbeat, in Jetpack Compose and Material 3, with four tabs at the bottom (Home, Library, Remote,
Sync) that are always there and Settings behind the gear. Themes follow [../docs/themes.md](../docs/themes.md), as the
desktop app does: Same as the phone, Light, Dark or AMOLED black, with offbeat's orange, Blue, Teal, Green, Amber,
Rose, Cover colours (from the playing song's cover) or, on Android 12 and later, the wallpaper's.

A player for the music in the phone's Music folder: Home has Shuffle all, Liked songs, Recently played, Most
played, albums, artists and playlists as shelves; Library has Songs (with an A to Z bar), Albums, Artists,
Playlists (.m3u8) and Liked, album and artist pages with Play and Shuffle, and search across all of it. Now
playing has the big cover over its own colour: swipe the cover for the next or previous song, tap it for the
lyrics, swipe down to fold it into the mini player; lyrics and the queue open as sheets. Gapless, with
lock-screen and Bluetooth controls. It never changes or deletes a music file.

A remote control (Remote tab): what offbeat plays on the computer in the same layout, with play, pause, skip,
seek, shuffle, repeat and volume, the queue (play next, move, remove) and search as sheets. Wi-Fi sync (Sync tab):
switch on Liked songs and playlists and copy them into the phone's Music/ folder, laid out as offbeat's USB
"Send to phone…" does. What the phone plays goes back to offbeat's history when the phone is paired and on
Wi-Fi, and offbeat's hearts come back to the songs sync put here (a heart changed on the phone after offbeat was
asked stays). Sync also brings each song's lyrics and keeps the playlists it wrote, so the Library lists them
even where Android 13 and later hide .m3u8 files.

| Home | Now playing | Album |
|---|---|---|
| ![Home with shelves of songs and albums](../docs/android-home.png) | ![Now playing, tinted by the cover](../docs/android-now-playing.png) | ![An album page](../docs/android-album.png) |

| Lyrics | Remote | Sync |
|---|---|---|
| ![Lyrics that follow the song](../docs/android-lyrics.png) | ![offbeat on the computer, from the phone](../docs/android-remote.png) | ![Sync copying playlists](../docs/android-sync.png) |

The songs, artists, covers and computer in the pictures are made up.

It talks only to offbeat on your own Wi-Fi, over the protocol in [../docs/protocol.md](../docs/protocol.md).
No account, no internet, no Google services, no analytics. Its only libraries are Compose, Material 3 and
AndroidX Activity and Lifecycle; `gradle/verification-metadata.xml` holds their SHA-256, so a swapped download
fails the build (after changing a dependency: `./gradlew --write-verification-metadata sha256 help assembleDebug`). It refuses any address that is not a home
network address (10.x, 172.16-31.x, 192.168.x).

## Build

Needs a JDK (17 or newer) and the Android SDK with platform 36 and build-tools 36.0.0.

```sh
echo "sdk.dir=$HOME/Android/Sdk" > local.properties
./gradlew assembleDebug testDebugUnitTest
```

The APK is `app/build/outputs/apk/debug/app-debug.apk`, a debug build signed with the SDK's debug key.

## Release build

```sh
./gradlew assembleRelease   # app/build/outputs/apk/release/app-release.apk
```

Shrunk with R8 and signed with the key named by `offbeatKeystore`, `offbeatKeyAlias` and `offbeatKeyPassword`
in `~/.gradle/gradle.properties`. The key is never in this repo. Keep a copy of it somewhere safe: an update
must be signed with the same key, or the phone refuses it. Without those settings the APK comes out
unsigned. A phone with the debug build has to uninstall it before installing the release one.

## Install

With USB debugging on: `adb install app/build/outputs/apk/debug/app-debug.apk`. Or copy the APK to the
phone and open it there; Android asks once to allow installs from that app.

## Use

In offbeat, turn on Settings → Phone app. On the phone, tap Pair on the Remote or Sync tab: the app looks for
offbeat on the Wi-Fi (offbeat announces itself as `_offbeat._tcp`) and lists each computer it finds, with its
version and whether the phone app is on. Tap yours, then press "Pair phone" in offbeat's Settings and type the
6-digit code it shows. Nothing found after a few seconds: check that both are on the same Wi-Fi and that
"Phone app" is on; the computer's firewall may block it, see the hint under Phone app in offbeat's Settings.
"Enter address instead" still takes a typed address, like 192.168.1.20:8642. A found computer is used only
at a home network address, as a typed one. "Forget this computer" in the Remote tab's ⋮ menu removes the pairing from the phone and from offbeat; when
offbeat cannot be reached it says so, and the phone is then removed in offbeat's Settings.

Sync runs in the background with a notification and Cancel, only on Wi-Fi. Songs already on the phone
with the same size are skipped, a broken download goes on where it stopped, and nothing on the phone is
ever deleted. On Android 8 and 9 it asks for storage access, on 13 and later for notifications.

Home and Library play without pairing. It asks for access to music the first time, after a card says why.
The queue and the place in the song are kept, so the app opens where it left off, even after a crash.

The first start shows three short pages (Skip on each), then never again. Settings has Appearance; Sync (Wi-Fi
only, lyrics on or off, reset what is ticked); Player (gapless, resume); the paired computer with Forget;
Notifications; Storage (lyrics and index sizes, clear lyrics); and About with the version, privacy and the
open-source licences. Every word the app shows is in `res/values/strings.xml`, ready for translation. Debug
builds turn on strict mode, which logs disk or network work on the main thread.

## Design work without offbeat

`tools/fake_offbeat.py` (Python 3, standard library only) answers every call of `docs/protocol*.md` with made-up
data: a player that moves on by itself, a queue, search, covers, a sync catalog with three playlists, files with
Range, lyrics, history and likes. It listens on 127.0.0.1 only, so in the Android emulator pair with "Enter
address instead", `10.0.2.2:8642`, code `123456`. Pairings survive a restart of the script.

```sh
python3 tools/fake_offbeat.py                  # made-up tone songs
python3 tools/fake_offbeat.py --music DIR      # DIR/<Artist>/<Album>/<NN Title>.<ext>, made-up songs only
python3 tools/fake_offbeat.py --self-test      # checks the routes and exits
```
