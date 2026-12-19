# offbeat changelog

Offline music player that learns your taste from sound and listening history.

## 1. Skeleton and decoder
Shared interfaces for the library, analysis, recommender and player; CMake build with pinned SQLite and
TagLib; mp3, flac, wav and ogg decoding through miniaudio and stb_vorbis. Checked against ffmpeg.

## 2. Every format through ffmpeg
mp3, flac, wav and ogg Vorbis are still read without help. Everything else (m4a, m4b, opus, wma, ape, wv,
aiff, tta and more) goes through the ffmpeg program when it is installed, which also gets a second try at
files the built-in readers refuse. ffmpeg may only open local files. Test: `decode`.

## 3. Lyrics reader
Reads lyrics from a `Song.lrc` or `Song.txt` file next to the song, or from its tags. Timed lyrics (LRC,
also with word times and offsets) know the line being sung. UTF-8, UTF-16 and Latin-1. Nothing is
downloaded. Test: `lyrics`.
