# offbeat for Android

A phone app for offbeat, in Jetpack Compose and Material 3: colours from the wallpaper on Android 12 and
later, light and dark with the system, three tabs at the bottom (Remote, Sync, Player) that are always there.
A remote control: see what offbeat plays on the computer, play, pause, skip,
seek, change the volume, look at the queue and remove songs from it, and search the library to play or add
songs, with a big cover and a queue whose songs can be moved, played next or removed. Wi-Fi sync (Sync tab): tick Liked songs and playlists and copy them into the phone's Music/ folder,
laid out as offbeat's USB "Send to phone…" does. And a player of its own (Player tab): the music in the
phone's Music folder, by song, album, artist, playlist (.m3u8) or heart, gapless, with lock-screen and
Bluetooth controls, a mini player above the tabs and a full player with lyrics. It never changes or deletes a music file. What it plays goes back to offbeat's history
when the phone is paired and on Wi-Fi, and offbeat's hearts come back to the songs sync put here (a heart
changed on the phone after offbeat was asked stays). Sync also brings each song's lyrics, which the player
shows with the current line marked, and keeps the playlists it wrote, so the Player lists them even where
Android 13 and later hide .m3u8 files.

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

The Player tab plays without pairing. It asks for access to music the first time, after a card says why.
