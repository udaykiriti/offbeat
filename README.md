# offbeat

An offline music player for Linux that learns your taste. A music library and player in the spirit of
Clementine and Strawberry, with recommendations worked out on your own computer: from what your songs
sound like, and from what you play, finish and skip. No account, no streaming, no tracking.

**In development: the parts below are being built, and there is no release yet.**

- Library of your own mp3, flac, wav and ogg files. Your music files are only ever read.
- Song radio, daily mixes, discover and rediscover, smart shuffle
- Gapless playback, crossfade, even loudness between songs
- Media keys and desktop integration through MPRIS

## Build

Needs CMake 3.20+, a C++20 compiler and Qt 6.4+ (openSUSE: `qt6-base-devel`; Debian and Ubuntu:
`qt6-base-dev`). CMake downloads SQLite and TagLib, checked by SHA256.

```sh
cmake -S . -B build -G Ninja
cmake --build build -j4
ctest --test-dir build --output-on-failure
```

## License

[MIT](LICENSE). Includes [miniaudio](https://miniaud.io) and stb_vorbis, both public domain or MIT-0 / MIT.
