<div align="center">

<img src="packaging/offbeat.svg" width="112" alt="offbeat icon">

# offbeat

<a href="https://github.com/udaykiriti/offbeat/actions/workflows/ci.yml"><img alt="CI" src="https://img.shields.io/github/actions/workflow/status/udaykiriti/offbeat/ci.yml?branch=main&style=for-the-badge&label=CI&labelColor=2a2733&logo=githubactions&logoColor=white"></a>
<a href="https://github.com/udaykiriti/offbeat/blob/main/LICENSE"><img alt="MIT license" src="https://img.shields.io/badge/license-MIT-e27d3c?style=for-the-badge&labelColor=2a2733&logo=opensourceinitiative&logoColor=white"></a>
<a href="https://isocpp.org"><img alt="C++20" src="https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&labelColor=2a2733&logo=cplusplus&logoColor=white"></a>
<a href="https://www.qt.io"><img alt="Qt 6.4 or newer" src="https://img.shields.io/badge/Qt-6.4%2B-41CD52?style=for-the-badge&labelColor=2a2733&logo=qt&logoColor=white"></a>
<a href="https://github.com/udaykiriti/offbeat#install"><img alt="Linux" src="https://img.shields.io/badge/platform-Linux-FCC624?style=for-the-badge&labelColor=2a2733&logo=linux&logoColor=black"></a>
<a href="https://github.com/udaykiriti/offbeat#formats"><img alt="ffmpeg optional" src="https://img.shields.io/badge/ffmpeg-optional-007808?style=for-the-badge&labelColor=2a2733&logo=ffmpeg&logoColor=white"></a>
<a href="https://github.com/udaykiriti/offbeat#how-it-picks-songs"><img alt="Works offline" src="https://img.shields.io/badge/works-100%25%20offline-2d5248?style=for-the-badge&labelColor=2a2733"></a>
<a href="https://github.com/udaykiriti/offbeat/commits/main"><img alt="Last commit" src="https://img.shields.io/github/last-commit/udaykiriti/offbeat?color=5a3348&style=for-the-badge&labelColor=2a2733&logo=git&logoColor=white"></a>
<a href="https://discord.gg/Gy8vqU5nF"><img alt="Discord" src="https://img.shields.io/badge/Discord-join-5a3348?style=for-the-badge&labelColor=2a2733&logo=discord&logoColor=white"></a>

</div>

An offline music player for Linux that learns your taste. A music library and player in the spirit of
Clementine and Strawberry, with recommendations worked out on your own computer: from what your songs
sound like, and from what you play, finish and skip. No account, no streaming, no tracking.

![Home: daily mixes and songs on repeat](docs/screenshot.png)

## Features

- **Daily mixes, discover, rediscover, on repeat:** made from your own library, with the reason for each pick
- **Song radio and autoplay:** similar songs from any starting point, or when the queue ends
- **Smart shuffle:** mixes the order and keeps songs by one artist apart
- **Lyrics:** follow the song line by line, and a click on a line jumps there
- **Playback:** gapless, or with a crossfade of up to 12 seconds, at an even loudness
- **Equaliser:** ten bands and presets, with one curve for speakers and one for headphones, switched when you plug them in
- **Library:** songs, albums, artists, liked songs, instant search, playlists with M3U import and export
- **Playlist images:** choose any picture under Edit playlist; offbeat keeps its own small copy
- **Duplicate finder:** compares how songs sound, so it finds copies with other names, tags or formats, and marks the best one
- **Send to phone:** copies liked songs and playlists to an Android phone or USB disk, with a playlist file for each
- **Themes:** light, dark or AMOLED black, as the desktop is or always, with six accents or the colours of the cover that is playing
- **Desktop:** media keys and player controls through MPRIS, one window that opens files from your file manager; F1 lists the keyboard shortcuts

Your music files are only ever read, never changed.

| Library | Playlist with its own image |
|---|---|
| ![Album covers in the library](docs/library.png) | ![A playlist with its own image](docs/playlist.png) |
| **Queue** | **Lyrics that follow the song** |
| ![The songs that play next](docs/queue.png) | ![Lyrics that follow the song](docs/lyrics.png) |
| **Light mode** | **Appearance: mode and accent** |
| ![Home in light mode](docs/light.png) | ![Settings, Appearance](docs/appearance.png) |
| **Equaliser** | **Duplicate finder** |
| ![The equaliser](docs/equaliser.png) | ![Copies of the same song side by side](docs/duplicates.png) |
| **Pairing the phone app** | **Party mode** |
| ![Settings, Phone app, with a pairing code](docs/phone-app.png) | ![Settings, Party mode on](docs/party.png) |

The songs, artists, lyrics, addresses and codes in the pictures are made up. `tools/screenshots.sh` makes them
again.

## On your phone

The phone app remote-controls offbeat, copies songs over Wi-Fi and plays them on the go. See [android/README.md](android/README.md).

| Home | Now playing | Album |
|:---:|:---:|:---:|
| <img src="docs/android-home.png" width="240" alt="Home with shelves of recently and most played songs"> | <img src="docs/android-now-playing.png" width="240" alt="Now playing with a large cover"> | <img src="docs/android-album.png" width="240" alt="An album page"> |
| **Lyrics** | **Remote** | **Sync** |
| <img src="docs/android-lyrics.png" width="240" alt="Synced lyrics following the song"> | <img src="docs/android-remote.png" width="240" alt="Controlling offbeat on the computer"> | <img src="docs/android-sync.png" width="240" alt="Choosing playlists to copy over Wi-Fi"> |

Songs, artists, covers and computer names in the pictures are made up.

## Formats

| Format | Needs |
|---|---|
| MP3, FLAC, WAV, Ogg Vorbis | nothing else |
| M4A and M4B (AAC, ALAC), Opus, WMA, WavPack, AIFF, TTA, APE, Musepack, DSF | `ffmpeg` installed |

APE, Musepack and DSF have not been tested with real files yet.

Switching the equaliser by itself needs `pactl` (package `pulseaudio-utils`), which works with PipeWire too.

**Lyrics** come from a `Song.lrc` or `Song.txt` next to `Song.mp3`, or from the song's tags. Lines light up
in time only when the lyrics have times, as `.lrc` files do. offbeat does not download lyrics.

## Download

**Computer:** the AppImage from [Releases](https://github.com/udaykiriti/offbeat/releases/latest) runs on most
Linux systems without installing anything:

```sh
chmod +x offbeat-*-x86_64.AppImage
./offbeat-*-x86_64.AppImage
```

`sha256sum -c offbeat-*.AppImage.sha256` checks the download.

**Phone:** the APK is in the `android-v*` [pre-releases](https://github.com/udaykiriti/offbeat/releases), with
its `.sha256`. Open it on the phone and allow installs from that app once. See [android/README.md](android/README.md).

To pair, the phone has to reach offbeat on TCP port 8642 and see it over mDNS. If your firewall blocks that,
Settings → Phone app shows the commands to let it through on your home Wi-Fi only.

## Install

To build it yourself: needs CMake 3.20+, Ninja, a C++20 compiler and Qt 6.4+ (openSUSE: `qt6-base-devel`; Debian and Ubuntu:
`qt6-base-dev`). While configuring, CMake downloads SQLite and TagLib and checks them by SHA256.

```sh
git clone https://github.com/udaykiriti/offbeat
cd offbeat
cmake -S . -B build -G Ninja
cmake --build build -j4
cmake --install build --prefix ~/.local
```

To show what you play on Discord ("Listening to"), offbeat needs a Discord application id, which each build brings
itself. Create one at <https://discord.com/developers/applications> (New Application, any name, such as "offbeat":
Discord shows that name), copy the Application ID from General Information, and configure with
`cmake -S . -B build -G Ninja -DOFFBEAT_DISCORD_CLIENT_ID=<that number>`. Settings then has a switch for it, off until
you turn it on. Without an id the switch is not there.

Then start offbeat from the application menu, or run `~/.local/bin/offbeat`. Choose your music folders in Settings.

On first start offbeat listens through your library in the background, at about half a second to a second
per song. Recommendations get better as it goes, and as you play and skip songs.

## Keys

| Key | Does |
|---|---|
| Space | Play or pause |
| Ctrl+Left, Ctrl+Right | Previous, next song |
| Ctrl+F | Search |
| L | Lyrics |
| Enter | Play the selected song |
| Delete | Remove from the queue or playlist |
| Alt+Up, Alt+Down | Move a song in the queue or playlist |
| Alt+Left | Back |
| Ctrl+Q | Quit |

## How it picks songs

Each song is measured once: loudness, tempo, key, energy, brightness and timbre. Songs that measure alike
count as similar. Finished songs, likes and quick skips add up to a taste score, in which old plays slowly
fade. Every list balances the two with variety, so that one artist does not take over.

Streaming services also compare you with millions of other listeners. offbeat cannot, because nothing leaves
your computer; instead it learns which of your songs you play together in one sitting. The methods and where
they come from are in [docs/algorithms.md](docs/algorithms.md).

Everything it learns is in one file, `~/.local/share/offbeat/offbeat.db`. Delete it to start afresh; your
playlists, their images and your likes are in there too.

## Finding duplicates

Settings → Find duplicates. The first search listens to each song for about half a second; later ones only
to what is new. It finds copies that were re-encoded, renamed, trimmed, cut short or made quieter, but not
live versions or covers, which are other recordings. offbeat deletes nothing: "Show in folder" opens the file
manager, and you decide.

## Tests

```sh
ctest --test-dir build --output-on-failure
```

They make no sound and open no window.

## License

[MIT](LICENSE). Includes [miniaudio](https://miniaud.io) and stb_vorbis, both public domain or MIT-0 / MIT.
CMake downloads [SQLite](https://sqlite.org) (public domain) and [TagLib](https://taglib.org) (LGPL or MPL).
