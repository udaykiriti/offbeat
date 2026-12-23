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

## 4. Analysis, recommendations, player
Analysis: loudness (BS.1770), tempo, key, energy, brightness and timbre, measured from the samples in
about 0.6 s per song. Recommendations from sound and listening history: similar songs, radio, daily
mixes, on repeat, rediscover, discover and smart shuffle, each pick with its reason. Player: gapless
joins, equal-power crossfade, seeking without clicks, and a callback that never locks or reads files.
Fixed: mono files read through ffmpeg were 3 dB too quiet. Tests: `analysis`, `recommend`, `player`.

## 5. Library, window, lyrics view, desktop integration
Library: scans folders, reads tags and covers, keeps playlists, likes and listening history in one SQLite
file, imports and exports M3U. Window: home, library, queue, liked songs, playlists, settings, and lyrics
that follow the song. Media keys and controls through MPRIS, one running copy that opens files, desktop
entry, icon and `cmake --install`. README with screenshots. Tests: `library`, `app`.

## 6. Playlist images
Edit playlist, or a right-click on one in the sidebar, has "Choose image…" and "Remove image". The picture
is cut to a square and kept in the library file, so the original may move or go. Without one, a playlist
shows the covers of its songs as before. Tests: in `library` and `app`.

## 7. Equaliser, new icon
Ten bands with the presets Flat, Bass boost, Vocal and Treble boost, on a page of its own. Speakers and
headphones each keep their curve, and offbeat switches when the sound server does. A curve that lifts some
bands turns everything down by as much, so nothing distorts; a flat one leaves the samples untouched.
New icon, also in the sidebar; README with badges. Tests: in `player` and `app`.

## 8. Duplicate finder
Settings has "Find duplicates…". Each song gets a fingerprint of its sound, kept in the library until the file
changes, and an index finds the pairs worth comparing. Copies are shown side by side with format, bit rate,
the length that really plays and size, the best one first. Files are never changed or deleted.
Measured on 398 songs and 240 altered copies: all copies found, no other songs mixed up. Tests: in `app`.

## 9. Phone sync
Settings, and the right-click menu of a playlist, have "Send to phone…". It copies liked songs and the ticked
playlists to an Android phone (MTP) or a USB disk as Music/Artist/Album/song, with names that FAT accepts and
an .m3u8 for each list. Songs already there with the same size are skipped. Each file is written as .part and
renamed when whole; a pulled cable or a full disk stops the copy, leaves no half file and says how many songs
made it. A file on the phone that offbeat did not put there is never replaced, and the library's own files are
never touched. Tests: in `app`.

## 10. Party mode
Settings has a "Party mode" switch, off at every start. Turned on, it shows an address on this Wi-Fi and a new
six-digit code. Friends open the address on a phone, type the code and a name, see what is playing, search
the library and add songs to the queue, where they read "Added by" and the name. offbeat listens only on Wi-Fi or a
cable at a private address, never a VPN, and answers only the same subnet; at most 64 guests; five wrong codes lock a phone out for a minute,
and a guest adds at most five songs a minute. Files, paths and covers are never served. Turning it off drops
every guest. Tests: in `app`.

## 11. Phone app: remote control
`android/` holds an Android app (Kotlin, plain Android views, no libraries) and `docs/protocol.md` the
protocol it speaks with offbeat over the home Wi-Fi: pairing with a 6-digit code, then a token. The app
shows what plays with its cover, has play, pause, skip, seek and volume, the queue with remove, and
search to play or add songs. It asks once a second while open and not at all in the background, and it
only talks to home network addresses. Sync and Player tabs are placeholders for what comes next. Tests: `./gradlew
testDebugUnitTest` (client against a fake server, addresses, state parsing, errors).

## 12. Phone app: Wi-Fi sync
The Sync tab lists Liked songs and offbeat's playlists to tick, and "Sync now" copies them into the phone's
Music/ folder as Artist/Album/song with an .m3u8 for each list, the same names and bytes as USB sync, so
either way of copying skips what the other did. It runs as a foreground service with progress and Cancel,
only on Wi-Fi and only to home network addresses. Songs already there with the same size are skipped; a
broken download resumes with Range, and a file is published only when every byte arrived, else removed. A
different file with the same name is left alone and nothing is ever deleted. sync-index.json remembers
which offbeat song is where, for the phone player. `docs/protocol-sync.md` has the calls. Tests: in `./gradlew testDebugUnitTest`
(catalog, plan, playlists against USB sync's, resume against a fake server, partials removed on a dropped
connection and on cancel, the index).

## 13. Phone app: player
The Player tab plays the music in the phone's Music folder: songs, albums, artists, the .m3u8 playlists
that sync writes there, and liked songs. Gapless through the platform player, a notification with
lock-screen and Bluetooth controls, pauses for calls and when headphones come out, queue, shuffle and
repeat. It asks to read music at first use, says why, and never changes or deletes a file; it also works
without pairing. Every play is kept the way offbeat keeps its own (time heard, how it ended) together
with heart changes, and sent in batches when the phone is paired and on Wi-Fi; entries leave the phone
only after offbeat takes them. `docs/protocol-history.md` has the calls; and
songs that sync put on the phone are reported by offbeat id, others by artist, title and length. No lyrics: Android
11 and later do not let an app read the .lrc files next to the songs. Tests: `./gradlew testDebugUnitTest`
(time heard, m3u8 reading, queue, shuffle and repeat, history batches against a fake server that fails once).

## 14. Phone app support
Settings has a "Phone app" switch, remembered, and "Pair phone", which shows a new six-digit code that works
once, for five minutes. A paired phone controls the player and the queue, searches the library, gets covers,
copies liked songs and playlists over Wi-Fi with the same folders and names as "Send to phone…", resumes a
broken download where it stopped, and sends back what it played and liked, counted like plays on this
computer. Each phone has its own token; the library keeps only a SHA-256 of it, and "Remove" ends it. A
party guest gets none of this, and party mode stays off unless switched on. The same limits hold as for
party mode; only a paired phone's play history may be larger than 2 KiB. Songs go by library id only, and
a phone gets only the songs of its lists. Tests: in `app`.

## 15. Phone app release build
`./gradlew assembleRelease` makes a signed APK of about 80 KB, shrunk with R8. The signing key and its password
stay outside the repo, in `~/.gradle/gradle.properties`; without them the APK is unsigned.

## Phone app: playlists, lyrics and likes
Wi-Fi sync keeps the playlists it wrote in the app's own storage, so the Player lists them on Android 13 and
later too, where .m3u8 files may be hidden; .m3u8 files of other names still show. It also fetches each song's
lyrics, the ones offbeat's own lyrics view finds, from the new `/api/sync/lyrics`, and the Player shows them
with the current line marked. When paired and on Wi-Fi the phone takes offbeat's hearts for the songs sync
put there, after sending its own; a heart changed on the phone after it asked stays. Tests: in `app`
(lyrics timed, plain, none, not in the catalog, guest refused) and `./gradlew testDebugUnitTest` (LRC,
playlist merge, likes merge, lyrics download against a fake server).

## Phone app: shuffle, repeat, forget
The Remote tab has Shuffle and Repeat buttons that show and set offbeat's, as the buttons on the computer do.
"Forget this computer" now also removes the phone in offbeat (`POST /api/unpair`); when offbeat cannot be
reached the phone forgets it anyway and says to remove it in Settings. Tests: in `app` (shuffle and repeat
change the player and `rev`, bad values 400, unpair removes the phone and ends its token, a guest cookie
cannot unpair) and `./gradlew testDebugUnitTest` (shuffle, repeat and unpair bodies).

## Found on the Wi-Fi
While party mode or the phone app is on, offbeat announces itself on the home Wi-Fi as `_offbeat._tcp` through
Avahi, so the phone app can list it instead of asking for an address. Only on the Wi-Fi or cable it listens on,
never a VPN or Docker; the name is "offbeat on <host name>", "(2)" after a clash, and the TXT says only the API,
version and what is on. It is removed when the server stops. Without Avahi, offbeat says so once and typing the
address still works. When firewalld runs, Settings has "Show how": the commands that put only the home Wi-Fi into
the home zone and open the port there, with a Copy button. offbeat never runs them. Tests: in `app` (TXT, names,
firewall commands, never on loopback, and publish, resolve and free when Avahi is there).

## Phone app: new look, finds offbeat by itself
The phone app is rebuilt in Jetpack Compose and Material 3, version 0.2.0. Colours come from the wallpaper on
Android 12 and later, offbeat's orange before that, light or dark with the system. Remote, Sync and Player sit
in a bar at the bottom and are always there; Back works as on any app. Pairing needs no address: the app lists
the offbeats it finds on the Wi-Fi (`_offbeat._tcp`), only at home network addresses and only after
`/api/hello` answers, then takes the 6-digit code in six big boxes. When it finds none it says what to check,
firewall included, and typing the address still works. The Remote has a large cover, a seek bar, shuffle,
repeat and volume, a queue with Play next, Move up, Move down and Remove, and search with covers. Sync shows
each list with its song count and size, progress with Cancel, and the last result. The Player has Songs,
Albums (a grid of covers), Artists, Playlists and Liked, a mini player above the bar, and a full player with
the heart and lyrics that follow the song. The only new libraries are Compose, Material 3, Activity and
Lifecycle, pinned by SHA-256 in `gradle/verification-metadata.xml`. Tests: `./gradlew testDebugUnitTest`
(TXT records, private addresses only, one entry per name, and everything before).

## Fixes
Phone app search finds songs for more than one word: a + in the address now counts as a space, as Android
sends it. A big answer, such as the sync catalog of a big library, gets 10 s without progress instead of 10 s
in all. A library file that cannot be read gives the phone an error instead of closing offbeat. Emoji stay
in guest and phone names. A queue place that is not a whole number is refused instead of removing the next
song. A guest's song that starts the queue now reads "Added by" too. "Send to phone…" and Wi-Fi sync cut
folder and file names longer than 240 bytes, keeping the extension, instead of stopping the copy.

## Phone app fixes
Plays with long or non-Latin tags no longer stop the history for good: batches stay under offbeat's 256 KiB, and the
upload never follows a redirect. Nothing leaves the phone off Wi-Fi or cable, so a home address over mobile data never
gets the token. Playlist names are cut to 240 bytes as USB sync cuts them. Sync stops in time when Android 15 ends a
long one. Pairing keeps its step and code when the phone turns, and a busy lookup before Android 14 is tried again. The
Remote stops asking while the full player covers it, and the full player no longer opens by itself at the next song.
After music access was refused twice the Player tab says where to allow it. A call ending no longer restarts a song
paused during it. A play is no longer lost after a crash in the middle of writing the history, and pairing with
another computer forgets the old library's song index and lyrics. Tests: `./gradlew testDebugUnitTest` (long names,
history size, redirects, off Wi-Fi, a half-written history line).

## Builds and releases
Every push and pull request builds and tests offbeat on Ubuntu 24.04 with Qt 6.4, and lints, tests and builds
the phone app, whose debug APK stays a week as a workflow artifact. A `v*` tag makes an AppImage with the xcb,
Wayland and image plugins, checks that it starts, and publishes it with its SHA-256 and the CHANGELOG sections
since the last release. Every action and linuxdeploy are pinned. The signed phone APK is still built on the
laptop, since its key never leaves it; `docs/releasing.md` has both steps. README has a Download section.
## Themes and polish
Settings has an Appearance section: System, Light, Dark or AMOLED black, and an accent of offbeat orange,
blue, teal, green, amber or rose, or "Cover colours", which takes the accent from the song that is playing
and moves to the next one in 300 ms. The accent also tints the surfaces. Changes show at once and are
remembered; System follows the desktop while offbeat runs. `docs/themes.md` has every colour and the
contrast rule (text at least 4.5:1), for the phone app too. Icons are drawn when shown, sharp at any scale
and in the colours of the moment. A first start shows a welcome with "Add music folder…" and what stays on
this computer; an empty library, no playlists and no search results each say what to do. Errors come as a
red note at the bottom in plain words, not a window to close. Shift+Left and Shift+Right seek 5 seconds;
F1 or Settings → Help lists every shortcut, and About shows the version and the licences of what offbeat
includes. Spacing follows an 8 px grid. Tests: in `app` (palettes and contrast for every mode and accent,
the cover colour of red, grey, black, white and nearly grey covers, settings kept and applied, icons
following the theme, what an empty library page says).
`tools/screenshots.sh` makes the README pictures again from a made-up library, offscreen and without sound,
with /home hidden so that nothing of yours is read.

## Phone app: themes and polish
The phone app, version 0.3.0, has the desktop's themes from `docs/themes.md`: Same as the phone, Light, Dark or
AMOLED black, and the six accents, Cover colours or, on Android 12 and later, the wallpaper's. They apply at
once, and the status bar follows. Cover colours take the cover's liveliest hue, keep 4.5:1 contrast and move
there in 300 ms; a grey cover keeps offbeat's orange. The first start shows three short pages, once. A gear
opens Settings: appearance, sync (Wi-Fi only, lyrics on or off), gapless, resume, the paired computer and
Forget, notifications, storage with Clear lyrics, and about with the licences. The queue and the place in the
song come back after a crash or a restart. Network trouble is said in plain words with Retry, a bar shows when
the phone is off Wi-Fi, and a failed command is a snackbar. Lists have empty states, placeholders while they
load and pull to refresh; the mini player grows into the full one, play and pause turn into each other, long
press and toggles tick. Every word is in `strings.xml`; the seek bar, code boxes and toggles speak to TalkBack.
History and queue files are written off the main thread, and debug builds run strict mode. Tests: `./gradlew
testDebugUnitTest` (every role of the theme table, contrast for every accent and mode, the cover pick, settings
and onboarding, the saved queue, network errors).

## Phone app: redesigned
The phone app looks and feels like a music player now. Four tabs: Home, Library, Remote and Sync. Home has Shuffle
all and Liked songs up top, then Recently played, Most played, albums, artists and playlists as shelves; plays are
counted on the phone for that. Library has Songs with an A to Z bar, a grid of albums, round artists, playlists as
cover mosaics and Liked; album, artist and playlist pages have a big cover that shrinks as you scroll, Play and
Shuffle, and numbered songs with their lengths. Search finds songs, albums and artists on the phone. Now playing
has the cover large over its own colour, a thin seek bar, big controls, the heart by the title and long titles that
glide: swipe the cover for the next or previous song, tap it for lyrics, swipe down to close. Lyrics and the queue
are sheets; lyrics are large with the sung line bright and the others dim, and a song in the queue plays on a tap.
The mini player floats in the cover's colour with a thin progress line and opens with a tap or a swipe up. The
Remote shows the computer's song in the same layout with "Playing on <computer>", the queue and search as sheets.
Sync lists the playlists with their covers, songs and size and a switch each, a progress card while it copies and
what it did after. Back previews where it goes on Android 14 and later. One type scale, a 4 dp grid, haptics on
the main buttons, and no motion when animations are off. `android/tools/fake_offbeat.py` stands in for offbeat for
design work in the emulator. Tests: `./gradlew testDebugUnitTest` (play counts, recently and most played, the queue
coming up and jumping in it, and everything before); `python3 android/tools/fake_offbeat.py --self-test`.

## Phone link: faster and sturdier
The phone's Remote now waits for offbeat to say what changed (long poll) instead of asking every second: a change on
the computer shows at once (under 50 ms on the test server instead of up to a second) and an idle remote makes one
request in 25 s instead of 25. Calls share one connection. Big JSON is gzipped (the party search in the tests is a
third of its size or less), and an unchanged catalog or cover is a 304 with no body; covers stay in the phone's HTTP
cache. Every synced song is checked against a SHA-256 offbeat sends, written to a pending file first and published
only when whole and right. A broken download goes on from where it stopped, also in the next run, but never onto a
part of another version of the song; retries wait longer each time, at random, at most 30 s. Leaving home Wi-Fi stops
the sync at once and keeps what came. A song deleted on the computer meanwhile is skipped, not the end of the sync.
When the computer gets a new address offbeat listens on it, and the phone finds it again by name. offbeat's name on
the Wi-Fi fits 63 bytes and comes back after Avahi restarts. A phone whose clock is off no longer puts plays in the
future. Pairing codes die after 10 wrong tries from any number of machines, party join takes 30 wrong codes a minute
in all, one machine may hold 16 connections, and header names are strict. api stays 1: older phones and an older
offbeat work as before. Tests: `ctest` (a fuzz loop of 300 broken requests, long poll, pipelined requests, gzip,
304s, SHA-256, deleted and empty songs, clock skew, guessing from many addresses, 63-byte names), `./gradlew
testDebugUnitTest` (resume after a cut and in the next run, damaged bytes, backoff, one connection for many calls,
the catalog's 304, finding the computer again), `python3 android/tools/fake_offbeat.py --self-test`.

## Smarter shuffle and mixes
Shuffle spreads each artist's songs evenly through the list, and an album's songs through the artist's, the
way Spotify described in 2014; on the computer it then smooths the steps in sound as before. Over 2,000 songs
the closest two songs of one artist are now 0.87 of the even gap, against 0.22 for a plain shuffle. The phone
shuffles the same way, also for Shuffle all and the Shuffle buttons. Taste fades with a half-life of 30 days
and keeps a tenth for good; a skip within 30 seconds counts against a song, and playing it again the same day
counts for it. Songs you play in one sitting are learned as pairs, so radio and autoplay follow your habits as
well as the sound ("you often play it with …"). Autoplay and the mixes choose between favourites, rarely played
and new songs with Thompson sampling, from how such picks went before. Even loudness keeps boosts 1 dB under
full scale, and an album played in order gets one gain for the whole album. Most played on the phone weighs
plays by how much was heard and lets old ones fade; old `plays.txt` files are read as before. How each of
these works, and where it comes from, is in `docs/algorithms.md`. Tests: in `recommend` (spread against
Fisher–Yates, fading and skips, session pairs with and without history, the bandit, 20,000 songs in about a
tenth of a second each for learning, lists and shuffle), in `app` (album gain and the -1 dB ceiling); `./gradlew
testDebugUnitTest` (balanced shuffle against a plain one, Most played fading and weighing, old stats files).

## Look and feel: rough edges

A pass over both apps with long, emoji, Arabic and Hebrew names, no covers, very light and very dark covers, an
empty library, a 900 × 600 window and 4K. With cover colours, the accent now stays readable on every surface, not
only the background: a mid-blue cover made a dim play button in dark mode. Keyboard focus shows everywhere in the
accent: the song row ring was two grey lines, and the sidebar playlists and music folders showed none. Long
playlist names and page titles show in full as a tooltip. On the phone, an artist's songs show their album instead
of the artist's name again, the pairing search looks like the app's other screens, and Cancel on the sync card sits
beside the status line instead of on a row of its own. Tests: `ctest --test-dir build` (the contrast rule for every
cover colour in every mode, a name for every icon-only button); `./gradlew lintDebug testDebugUnitTest`.

## Desktop: bugs and speed
Measured on a made-up library of 20,000 short songs. Albums and artists are now grouped by the background
worker with each library snapshot, not by the window, and each name is folded for searching once instead of
once per song. While offbeat listens to new songs it sends a new snapshot every 100 songs, and after every
play or like; each one used to freeze the window for 100 to 180 ms, and now takes 15 ms. In 30 seconds of
listening to new songs the window was stuck for 10.6 s, the worst wait 624 ms. Now it is never stuck, and
the worst wait is 48 ms. Other numbers were already fine: first scan 5 to 7 s, a scan with nothing changed
0.1 to 0.2 s, the window ready with the songs in 0.3 to 0.6 s, a search 3 to 11 ms a keystroke, 2.5 ms a
frame when scrolling the songs, 1.5 s to compare 20,000 fingerprints. Tests: in `app` (albums, artists,
various artists, accents and case in names) and in `library` (a folder of 150 songs, cancelled half-way).

## Phone app: bugs and speed
Version 0.3.1. Measured on the emulator with 10,000 made-up songs. Tapping a song no longer freezes the screen: the
song opens off the main thread (it held it 250 ms), and a file that breaks while playing, or is deleted while queued,
is passed over instead of stopping the music. Stop and then a quick tap on a song plays it instead of nothing; the
lock screen says "loading" while a song opens. The library is sorted and grouped off the main thread (500 to 900 ms
on it before) and artists are grouped in one pass; switching between Home and Library no longer reads every song
again, only when MediaStore says songs came or went. The A to Z bar showed "L # A … Z #": titles with leading spaces,
digits or other scripts now sort so that each letter shows once, # last. The playing position no longer redraws the
whole app four times a second, only the progress line and the full player. Covers already in memory show at once
without the fade, at most four load at a time, and the cover cache is an eighth of the app's memory instead of 24 MB.
Settings and hearts are loaded at start on another thread. The queue, play counts and history are flushed to storage
before they replace the old file. Cold start 2.0–4.4 s → 1.8–2.1 s; scroll of the songs, median frame 65 → 48 ms,
janky frames 59 % → 46 % (software-drawn emulator); memory 122 → 106 MB; strict-mode lines 367 → 243.
Tests: `./gradlew testDebugUnitTest` (letters each once, # last; a file written whole or left as it was; the saved
queue).

## Small gaps closed

- On the phone, Previous starts the song again once it has played past 3 seconds, and on the first song, as offbeat on the computer does. It no longer counts the song as skipped.
- On the phone, when the queue runs out, Play starts it again from the first song instead of replaying the last one.
- The phone's lock screen and media controls show the song's cover.
- On the computer, Settings shows the new address after a Wi-Fi change or a new DHCP lease. A pairing code already given out stays the same.
- On the computer, a damaged file whose header claims an impossible length is treated as having an unknown length.
- On the phone, a damaged song no longer closes the app when tapped, shuffled or queued next: it is passed over like a song that cannot be played.

## Discord: what you're listening to
A switch in Settings, "Show what I'm listening to on Discord", off by default: it is the only thing in offbeat that
tells another program what you play. When it is on and the Discord app runs on this computer, your friends see
"Listening to" with the title, the artist and the album, and a bar from the song's position and length. Pause and
stop clear it; a seek sends it again. offbeat talks to the Discord app's local socket (also the Flatpak and Snap
ones) with Qt alone, no Discord library and nothing over the network. If Discord is not running or quits, nothing
is shown and offbeat tries again after 15 s, then less often, up to every 2 minutes. Texts are cut to Discord's 128
bytes between characters, so an emoji or a CJK title is never broken. The switch is there only in builds given a
Discord application id: `-DOFFBEAT_DISCORD_CLIENT_ID=`. Tests: in `app` (frames, cutting emoji, CJK and 1-letter
titles, and a fake Discord that checks the handshake, the activity, a seek and a pause).

## Faster with SIMD
Song analysis and the duplicate finder's listening are faster, with the same results to the bit: the same
fingerprints, the same duplicates and the same features, so nothing is analysed again. The FFT's butterflies now run
over neighbouring values, so the compiler turns them into SSE2 vector code that every x86-64 has; stereo files run
both channels' loudness filters (BS.1770 K-weighting) as one vector of two. No AVX2 path: tried for the FFT, it was
slower than SSE2. Measured with `tools/bench.cpp` (`cmake --build build --target bench`) on 3 minutes of made-up
44.1 kHz stereo, Release build, Ryzen 5 5625U, median of 15 runs, middle of 3 sessions:

| | before | after | |
|---|---|---|---|
| FFT 1024 points, ×1000 | 4.5 ms | 2.7 ms | 1.7× |
| FFT 4096 points, ×1000 | 16.6 ms | 9.6 ms | 1.7× |
| FFT 8192 points, ×1000 | 48.0 ms | 27.4 ms | 1.75× |
| fingerprint of a song (decoding is 80–95 ms of it) | 174 ms | 140 ms | 1.25× |
| analysis of a song in memory | 288 ms | 209 ms | 1.38× |
| analysis of a song from a WAV file | 295 ms | 223 ms | 1.32× |
| K-weighting alone, stereo (by taking it out) | about 45 ms | about 15 ms | about 3× |

Unchanged, because it would not matter: comparing fingerprints (hash lookups, not bit counting: a `popcnt` version
was 4 % faster), the equaliser (11 ms for 10 s of sound) and the resampler (most of its 210 ms per song is decoding);
both play hundreds of times faster than real time. Tests: in `analysis` (the FFT gives the same bits as the textbook
loop at every size, stereo the same loudness as the one-channel-at-a-time way, and a known file the same fingerprint
as before).

## Phone app: sturdier files and a crash report

- Synced songs, their lyrics and the sync list are written to the storage before they replace the old ones, so a power cut right after a sync cannot leave them empty.
- Sending plays to the computer and opening Settings, Sync or pairing no longer read the disk on the main thread, which could make the app stutter.
- If the phone app ever closes by itself, the report is kept on the phone only and shown under Settings → About, with Copy and Clear. Nothing is sent anywhere.

## Sleep timer on the computer
A moon button in the player bar, next to Lyrics, opens the sleep timer: Off, 15, 30, 45 or 60 minutes, 2 hours, or
"End of this song". While it counts, a small label beside the button shows the time left, and the button's tooltip
says when it pauses. Over the last 10 s the volume fades down, then playback pauses (the song stays where it was)
and the volume goes back to where the slider is. "End of this song" pauses as the song ends, with the next song
waiting at its start: it is not started or faded in, also with crossfade on. Pausing by hand does not cancel the
timer; choosing Off does, and so does another choice. The timer is not kept across restarts, and it is not on MPRIS.
Tests: in `app` (the countdown, each fade step, the pause and the volume coming back, Off in the middle of the fade,
the end of a song with crossfade on, the last song in the queue, and the menu in the window), on a clock set by hand.

## Phone app: sleep timer and widget

- Sleep timer: the moon on Now playing opens a sheet with Off, 15, 30, 45 or 60 minutes, 2 hours, or End of this song. The time left shows beside the moon and in the notification. A timed stop fades out over its last 10 seconds, pauses, and puts the volume back for the next Play. End of this song pauses when the song ends, with the next one loaded but not started, gapless or not.
- Home-screen widget, 4 × 1 and resizable: the cover, title and artist, previous, play or pause, and next, in the dark colours; a tap elsewhere opens the app. With nothing playing it says offbeat, and Play picks up the saved queue where it was left. It is redrawn only when the song, play or pause, or the cover changes.

## Spectrum and colour seek bar

- The spectrum beside the volume has 28 bands spaced by pitch, each low band with an FFT bin of its own (they used
  to repeat each other), and a small peak above each bar that holds for half a second and then falls. It reads the
  samples really played from a lock-free tap in the player, so the audio thread never waits or allocates. It stops
  with no timer left when the music is paused or stopped, the window is minimised or hidden, or animations are off.
  Measured offscreen at 2× scale: about 30 µs a frame including the repaint, 0.1 % of one core at 30 frames a second.
- The seek bar paints the song's colours: red for the lows, green for the mids, blue for the highs, the played part
  bright and the rest dimmed, with a ringed playhead and a focus ring; arrows and Page keys still seek. On light
  pages the colours are darker. Songs without a strip keep the old look.
- Strips are made during analysis, in the same pass. Songs analysed before get one in the background at low
  priority, from a cheap decode of their own, without being analysed again. They live in the library (a new table,
  forgotten when the file changes); the analysis version is unchanged.
- Hovering the seek bar shows a small bubble in the accent colour with the time under the mouse and how far that is
  from now, like "3:50 · +3:46" or "0:52 · −0:12". It glides after the mouse.
- Settings → Appearance → Animations (on by default) turns off the spectrum and the bubble's glide. With Qt 6.12 the
  desktop's "reduce motion" does the same.
- The phone can fetch a song's strip: `GET /api/sync/strip?id=`, 512 RGB slices as raw bytes with an ETag (304 when
  unchanged), listed as `strip` in hello's features; the format is in docs/protocol-sync.md. api stays 1.

Tests: in `analysis` (low, middle and high tones give red, green and blue strips, in time order, short and silent
songs, the strip-only pass agrees, the band edges), `library` (stored and read back, asked for only for analysed
songs, forgotten on change), `player` (the tap with one writer and three readers), `app` (the bubble's text, every
song's strip after analysis, the lazy pass without re-analysis, the seek bar painted and hovered, the Animations
switch, and the route with its 304).

## Phone app: motion

- Now playing: a new cover slides in from the side the song came from (next from the right, previous from the left); after a swipe it does not slide twice. The big play button sinks and springs back under the finger; play and pause grow and fade into each other. The heart pops when you like a song.
- Song lists (songs, albums, artists, search, up next): the playing song has three small moving bars in the accent. They are only for show, not the sound, and stand still while paused.
- Mini player: slides up when a song starts, its line glides instead of jumping, and the title fades to the next song. Its colour and the Now playing background fade between covers.
- Library lists and grids fade in one after another when they first show, not while scrolling.
- Settings, Appearance: Animations (on by default). Off, or with the system's Remove animations, every change is instant.

## Phone app: colour seek bar and even volume

- Now playing (on the phone and in Remote) paints the song's colour strip in the seek bar, as offbeat does: the part
  already played at full strength, the rest dimmed, darker on light pages, and a white playhead with a dark ring that
  shows on any colour. The bar is thicker with a strip and fades it in when Animations is on. It is drawn as one small
  picture in the draw phase. Songs without a strip, and computers without the `strip` feature, keep the old bar.
- Wi-Fi sync fetches the strips of every song of the ticked lists, including songs synced before, into the app's
  own files next to the lyrics (`strips/<id>.rgb` with its ETag), so an unchanged strip is a 304 the next time.
- Settings → Player → Even volume (on by default): songs from the computer are turned down towards −14 LUFS from
  offbeat's own loudness measure, never up, so nothing clips; a decoded peak past full scale is brought under it.
  Songs not from the computer, or not analysed yet, play as they are. It multiplies with the sleep timer's fade and
  with ducking in one place, also for the gapless next song, and a change is heard at once.
- offbeat's sync catalog carries each analysed song's `lufs` (integrated loudness, EBU R128) and `peak` (highest
  sample); optional, api stays 1. Documented in docs/protocol-sync.md.
- tools/fake_offbeat.py serves made-up strips and loudness.

Tests: `app` (the catalog's `lufs` and `peak`, only for analysed songs), and on the JVM the strip fetch with its 304,
broken and missing strips, the strip colours, loudness kept by id, and the gain: cut only, the peak limit, missing
values, and multiplying with the fade and ducking.

## Cleaner sound on the computer

- The resampler's filter is a Kaiser-windowed sinc sized for its job: flat to 20 kHz (within 0.003 dB) and 115 dB
  down from the lower Nyquist frequency on. A 44.1 kHz song's images above 20 kHz fell from −6.6 dB to −122 dB, a
  96 kHz song's aliases from −12.7 dB to −119 dB, and the THD+N of a 1 kHz tone at −1 dBFS from −102 dB to −135 dB
  (44.1 kHz) and −145 dB to −143 dB (96 kHz, float rounding). It costs 2.0 ms of one core per second of 44.1 kHz audio
  with decoding, up from 1.3 ms; 2.3 ms for 96 kHz, up from 2.0.
- The sound card is no longer always opened at 48 kHz. play() opens it at the song's own rate when miniaudio lists
  that rate among the card's native ones, otherwise at the card's own rate, so a 44.1 kHz song on a 44.1 kHz card
  goes out bit for bit at full volume with no gain and the equaliser off. A song that follows, gapless or crossfaded,
  is resampled to the rate in use, so joins never wait for the card. On PulseAudio and PipeWire the card's rate is the
  server's, so there it means no second resampling when the server runs at 44.1 kHz.
- The limiter looks 2 ms ahead (the sound comes out 2.1 ms later), lowers the gain along a 2 ms ramp, lets it back
  over about 80 ms and finds peaks between the samples at four times the rate. A full scale 1 kHz tone turned up by
  6 dB used to have its peaks cut at 0 dBFS with −62 dB THD+N; it now stays at −1.03 dBTP with −151 dB THD+N, first
  sample included. It only acts when a song's gain is above 1 or the equaliser is on.
- A card that takes 16-bit integers gets triangular dither and rounding: miniaudio would cut towards zero, which left
  the harmonics of a 1 kHz tone at −87 dBFS at −12 dB; now −48 dB. Float and wider cards are left alone.
- The volume slider was already perceptual (cubed: half way is −18 dB) and ramped sample by sample over 10 ms; no
  change.

Tests: in `player` (passband, images, aliases and THD+N of both resampler paths, the card at 44.1 kHz bit for bit,
gapless and crossfade into a 48 kHz song on it, the limiter's ceiling and THD+N at 1 and 9 kHz, untouched when not
turned up, and the dither against miniaudio's).

## Vocal mode

- Equaliser → Sound mode on the computer: Off, Vocal mode, Night or Wide, with a Strength from 0 to 100 % (70 % to
  start), saved, off by default. Every part scales with the strength and glides over 300 ms, so switching does not
  click (largest step 0.008 on a 100 Hz tone at half scale, the equaliser's limit is 0.02); turned off, the music is
  bit for bit again after half a second. The limiter is on whenever a mode is.
- Vocal mode works on mid and side: the side down to 0.5 and without what lies under 150 Hz, so the bass stays
  centred; on mid −4 dB at 300 Hz, +5 dB at 3.2 kHz, +2 dB above 8 kHz and a soft-knee compressor (2.5:1 from
  −20 dBFS, 10 ms / 150 ms) that gives back on average what it takes away. A slow level match on K-weighted power keeps
  the loudness where it was. A mono song has no side, so only the mid part acts and left stays equal to right.
- Measured on a made-up song (a voice with formants at 700 Hz, 1.2 kHz and 2.6 kHz in the middle; a plucked tone hard
  left, keys and hi-hats hard right, a bass in the middle at 60 Hz), at full strength: voice against instruments from
  150 Hz to 8 kHz +2.91 → +7.07 dB (+4.2 dB; +2.2 dB at 50 %), over all frequencies −3.51 → −2.21 dB (+1.3 dB: the
  centred bass is left alone); the voice's 2–5 kHz +4.2 dB; true peak −2.00 → −1.44 dBTP; integrated loudness
  −14.13 → −14.02 LUFS; 3.0 ms of one core per second of audio.
- Night: a 3:1 compressor from −30 dBFS, level matched; a song that steps between two levels 20 dB apart comes out
  9.9 dB apart. Wide: the side up by 1.4 (+2.9 dB) above 150 Hz.
- On the phone, Settings → Player → Sound mode (Off, Vocal mode, and Night from Android 9) with a Strength slider, and
  a microphone on Now playing turns Vocal mode on and off. Android's effects see left and right only, so the phone
  cannot turn the sides down: it uses the same clarity curve and compressor through DynamicsProcessing, with the input
  turned down by the largest boost, the loudness given back and a limiter at −1 dBFS; on Android 8 the Equalizer's
  nearest bands, all lowered by the largest boost. Both players now share one audio session, so the effect covers the
  gapless next song and stays across songs.

Tests: in `player` (the measurements above, the parts of the mix adding up, night, wide, mono, switching, off bit for
bit, a strength that is not a number), in `app` (the mode buttons, the strength slider and their names), and on the
JVM the phone's curve at a strength, its headroom and level match, Equalizer's bands and the settings.

## Handoff between computer and phone

- On the phone, Continue here (on the Remote tab, and on Home as a card while the computer plays and the phone can reach
  it) takes offbeat's queue and the place in the song from `GET /api/handoff`, plays the songs that are synced to the
  phone in the same order from the same second, and then pauses the computer, which keeps its place. Songs that are
  not on the phone are left out; when the playing one is not there, the next one it has starts from the beginning,
  and a short note says so.
- On the phone's Now playing, a computer button (read out as "Continue on <computer>") sends the phone's queue,
  the songs that came from offbeat, with the place, shuffle and repeat, through `POST /api/handoff`; offbeat replaces
  its queue in that order, seeks, plays and shows "Continued from <phone>". Then the phone pauses.
- offbeat checks everything that comes in: a paired phone's token (401 without), bodies up to 64 KiB (413 above,
  checked before the body is read), at most 2000 whole-number ids, an index inside the queue, a position that is a
  number (clamped to the song), shuffle and repeat of the right kinds (400 otherwise, and nothing changes), and leaves
  out ids it does not have (404 when none from the current one on is left). `hello` lists `handoff`; api stays 1.
- Documented in docs/protocol-handoff.md. `android/tools/fake_offbeat.py` answers both routes.

Tests: in `app` both routes, unknown ids, a missing current song, an index out of range, wrong types, too many songs,
a body too big, no token, a position past the end, the order kept when shuffle goes off, the toast text and the
feature in hello; on the JVM the mapping with missing songs and a missing current one, the cut of a long queue,
parsing the answer and writing the request, and the phone's queue kept in order. Checked on the emulator against the
fake offbeat with made-up songs. Not done: an automatic offer when the phone leaves the home Wi-Fi.

## Your year in music

- A new page, Your year, in the sidebar: a year's listening summed up from the play history, the phone's plays
  included, all on this computer. Total time, songs, artists and artists new that year (first ever played then); the
  top 5 songs, artists and albums by time heard, not by plays, with covers; the song played most on one day; the
  busiest month (12 bars) and the hour you listen most (24 bars); the longest run of days with music; "your sound"
  (mostly calm, calm and lively by turns, or mostly upbeat, with the average tempo) only when at least half of the
  year's time has been analysed and, for the tempo, 30 % has a clear beat; and the song you fell for, the biggest
  rise in plays from January–June to July–December (3 or more). A play counts for those two when it was finished or
  heard for 30 seconds.
- Years run from local midnight on 1 January; days and hours are local time, so a day with a clock change is one
  day. Buttons above list only the years with plays; this year is shown first. Under an hour gives a short note
  instead.
- Save as picture: a 1080 × 1920 PNG of the highlights in the theme's colours, where you choose.
- Worked out off the GUI thread each time the page opens: 100 000 plays of 3000 songs in about 125 ms here.

Tests: in `library` (top lists by time, a streak across a month, the short day of a clock change in Berlin, the
year's edge at local midnight, an empty year, the year buttons, the rise, the sound, and the 100 000-play timing
under 300 ms), in `app` (the page offscreen, its year buttons and the empty note, and the picture's size).

## Phone app: the Previous icon

- The Previous button's triangle was drawn too low and cut off, on Now playing and in Remote; it now mirrors Next.
  The widget's icon has the same correction.
- The labels under the controls (Lyrics, Sleep timer, Up next) stay on one line on narrow phones.

## Phone app: songs without tags or a cover

- A song without a title tag was shown by its file's name; that name is now tidied on screen: underscores become
  spaces, and a leading track number, "320kbps", "(Official Video)", a web address and a YouTube id go. "99 Problems"
  and "(Live)" stay. A song with a title tag is never touched, and no file is ever changed.
- A song without a cover gets a drawn one, in the same eight palettes and five drawings as on the computer, instead
  of the grey note: in the lists, on Now playing, the lock screen and the widget. Untagged songs in one folder each
  get their own.

Tests: on the JVM the names that are tidied and those that must stay. The drawings were checked on the emulator.
