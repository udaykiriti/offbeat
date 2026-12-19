# offbeat changelog

Offline music player that learns your taste from sound and listening history.

## 1. Skeleton and decoder
Shared interfaces for the library, analysis, recommender and player; CMake build with pinned SQLite and
TagLib; mp3, flac, wav and ogg decoding through miniaudio and stb_vorbis. Checked against ffmpeg.

## 2. Every format through ffmpeg
mp3, flac, wav and ogg Vorbis are still read without help. Everything else (m4a, m4b, opus, wma, ape, wv,
aiff, tta and more) goes through the ffmpeg program when it is installed, which also gets a second try at
files the built-in readers refuse. ffmpeg may only open local files. Test: `decode`.
