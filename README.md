# offbeat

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
- **Library:** songs, albums, artists, liked songs, instant search, playlists with M3U import and export
- **Playlist images:** choose any picture under Edit playlist; offbeat keeps its own small copy
- **Desktop:** media keys and player controls through MPRIS, one window that opens files from your file manager

Your music files are only ever read, never changed.

| Library | Queue |
|---|---|
| ![Album covers in the library](docs/library.png) | ![The songs that play next](docs/queue.png) |

![Lyrics that follow the song](docs/lyrics.png)

![A playlist with its own image](docs/playlist.png)

The songs, artists and lyrics in the pictures are made up.

## Formats

| Format | Needs |
|---|---|
| MP3, FLAC, WAV, Ogg Vorbis | nothing else |
| M4A and M4B (AAC, ALAC), Opus, WMA, WavPack, AIFF, TTA, APE, Musepack, DSF | `ffmpeg` installed |

APE, Musepack and DSF have not been tested with real files yet.

**Lyrics** come from a `Song.lrc` or `Song.txt` next to `Song.mp3`, or from the song's tags. Lines light up
in time only when the lyrics have times, as `.lrc` files do. offbeat does not download lyrics.

## Install

Needs CMake 3.20+, Ninja, a C++20 compiler and Qt 6.4+ (openSUSE: `qt6-base-devel`; Debian and Ubuntu:
`qt6-base-dev`). While configuring, CMake downloads SQLite and TagLib and checks them by SHA256.

```sh
git clone https://github.com/udaykiriti/offbeat
cd offbeat
cmake -S . -B build -G Ninja
cmake --build build -j4
cmake --install build --prefix ~/.local
```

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
your computer.

Everything it learns is in one file, `~/.local/share/offbeat/offbeat.db`. Delete it to start afresh; your
playlists, their images and your likes are in there too.

## Tests

```sh
ctest --test-dir build --output-on-failure
```

They make no sound and open no window.

## License

[MIT](LICENSE). Includes [miniaudio](https://miniaud.io) and stb_vorbis, both public domain or MIT-0 / MIT.
CMake downloads [SQLite](https://sqlite.org) (public domain) and [TagLib](https://taglib.org) (LGPL or MPL).
