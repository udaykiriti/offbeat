# Releasing

## Desktop

1. Set the new version in `CMakeLists.txt` (`project(offbeat VERSION X.Y.Z ...)`) and commit.
2. Tag and push the tag:

   ```sh
   git tag vX.Y.Z
   git push origin main vX.Y.Z
   ```

The Release workflow builds and tests offbeat, makes `offbeat-X.Y.Z-x86_64.AppImage` with its `.sha256`,
checks that the AppImage starts, and publishes the release. Its notes are the CHANGELOG sections that the
previous `v*` tag did not have (`packaging/release-notes.sh`). A tag that does not match the version in
`CMakeLists.txt` fails the build. Running the workflow by hand (Actions → Release → Run workflow) builds the
same files as a workflow artifact and publishes nothing.

## Phone app

Built on the laptop, because the signing key never leaves it.

1. In `android/app/build.gradle.kts`, raise `versionCode` by one and set `versionName` to X.Y.Z. Commit.
2. Build and check:

   ```sh
   cd android
   ./gradlew --no-daemon lintRelease testDebugUnitTest assembleRelease
   cd app/build/outputs/apk/release
   cp app-release.apk offbeat-X.Y.Z.apk
   sha256sum offbeat-X.Y.Z.apk > offbeat-X.Y.Z.apk.sha256
   ```

   `apksigner verify --print-certs offbeat-X.Y.Z.apk` (in the SDK's build-tools) should name your key, not
   "Android Debug".
3. Tag and publish as a pre-release, so it is not the "latest" desktop release:

   ```sh
   git tag android-vX.Y.Z && git push origin android-vX.Y.Z
   gh release create android-vX.Y.Z --prerelease --title "offbeat for Android X.Y.Z" \
     --notes "..." offbeat-X.Y.Z.apk offbeat-X.Y.Z.apk.sha256
   ```

## Back up the signing key

Keep a copy of `~/.android-keys` (the keystore and its password; `~/.gradle/gradle.properties` points to
them) somewhere other than this laptop, such as an encrypted USB stick. Lose it and no phone will accept an
update: people would have to uninstall the app, and lose its pairing and play history, to install a new one.
