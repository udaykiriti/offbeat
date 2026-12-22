# offbeat for Android

A phone app for offbeat. For now it is a remote control: see what offbeat plays on the computer, play,
pause, skip, seek, change the volume, look at the queue and remove songs from it, and search the library
to play or add songs. Wi-Fi sync (Sync tab) and a player of its own (Player tab) come later.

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

## Install

With USB debugging on: `adb install app/build/outputs/apk/debug/app-debug.apk`. Or copy the APK to the
phone and open it there; Android asks once to allow installs from that app.

## Use

On the computer, open offbeat's Settings and choose "Pair phone". Type the address and the 6-digit code
it shows. "Forget this computer" on the Remote tab removes the pairing from the phone; remove the phone
in offbeat's Settings too.

The offbeat side of this protocol is not in offbeat yet, so the app has nothing to talk to until it is.
