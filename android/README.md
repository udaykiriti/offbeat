# offbeat for Android

A phone app for offbeat. A remote control: see what offbeat plays on the computer, play, pause, skip,
seek, change the volume, look at the queue and remove songs from it, and search the library to play or add
songs. Wi-Fi sync (Sync tab): tick Liked songs and playlists and copy them into the phone's Music/ folder,
laid out as offbeat's USB "Send to phone…" does. And a player of its own (Player tab): the music in the
phone's Music folder, by song, album, artist, playlist (.m3u8) or heart, gapless, with lock-screen and
Bluetooth controls. It never changes or deletes a music file. What it plays goes back to offbeat's history
when the phone is paired and on Wi-Fi, and offbeat's hearts come back to the songs sync put here (a heart
changed on the phone after offbeat was asked stays). Sync also brings each song's lyrics, which the player
shows with the current line marked, and keeps the playlists it wrote, so the Player lists them even where
Android 13 and later hide .m3u8 files.

It talks only to offbeat on your own Wi-Fi, over the protocol in [../docs/protocol.md](../docs/protocol.md).
No account, no internet, no Google services, no analytics. It refuses any address that is not a home
network address (10.x, 172.16-31.x, 192.168.x).

## Build

Needs a JDK (17 or newer) and the Android SDK with platform 36 and build-tools 36.0.0.

```sh
echo "sdk.dir=$HOME/Android/Sdk" > local.properties
./gradlew assembleDebug testDebugUnitTest
```

The APK is `app/build/outputs/apk/debug/app-debug.apk`. It is a debug build, signed with the SDK's
debug key; there is no release signing yet.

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

On the computer, open offbeat's Settings and choose "Pair phone". Type the address and the 6-digit code
it shows. "Forget this computer" on the Remote tab removes the pairing from the phone and from offbeat; when
offbeat cannot be reached it says so, and the phone is then removed in offbeat's Settings.

Sync runs in the background with a notification and Cancel, only on Wi-Fi. Songs already on the phone
with the same size are skipped, a broken download goes on where it stopped, and nothing on the phone is
ever deleted. On Android 8 and 9 it asks for storage access, on 13 and later for notifications.

In offbeat, turn on Settings → Phone app and press "Pair phone" to get the code.
