## Sync

The phone copies liked songs and chosen playlists into its own `Music/` folder, laid out exactly as
"Send to phone…" (USB) does it: `Music/<Artist>/<Album>/<file>` and one `<playlist>.m3u8` next to them.
A song copied over USB is skipped over Wi-Fi and the other way round. All four calls need the token.

### GET /api/sync/catalog

```json
{
  "playlists": [{"name": "Running", "ids": [12, 40]}],
  "liked": [12, 7],
  "songs": [{"id": 12, "path": "Daft Punk/Discovery/One More Time.mp3", "size": 5347211,
             "mtime": 1734870000, "duration": 320, "title": "One More Time", "artist": "Daft Punk",
             "album": "Discovery"}]
}
```

`songs` holds every song named by `liked` or a playlist, nothing else. `path` is relative to `Music/` and
already made safe by offbeat with the same rules as USB sync (album artist, else artist, else "Unknown
artist"; FAT-safe names; "name (2).ext" when two songs would land on one name, compared without case).
The phone uses it as it is and never builds a path itself. `size` is bytes, `mtime` seconds since 1970,
`duration` whole seconds. Song order inside a playlist is the order of `ids`.

The catalog has an `ETag`; the phone keeps the last one and asks with `If-None-Match`, so an unchanged catalog is a
`304` of a few hundred bytes. It is gzipped when the phone takes it (about a fifth of the size).

### GET /api/sync/file?id=12

The song's bytes as `application/octet-stream`, with `Content-Length` and `ETag: "<size>-<mtime>"`.
`Range: bytes=N-` answers `206 Partial Content` with `Content-Range: bytes N-<size-1>/<size>`, so a broken
download goes on where it stopped; `If-Range` with the ETag makes offbeat send the whole file (200)
when the song changed in between. The call takes a library id only, never a path, and offbeat answers
404 for any id that is not in the catalog it would serve right now, or whose file is gone. A range past the end is 416.

`Repr-Digest: sha-256=:<base64>:` is the whole song's SHA-256, also on a 206. offbeat makes it once per song and
version (size and mtime), on a thread of its own, before the answer goes; a big file on a slow disk may take a
second. The phone hashes what it writes (and what it had of a resumed song) and publishes only a song of the right
size and hash; a wrong one is downloaded again from the start. From an offbeat without the header: size only.

How the phone downloads: into a pending MediaStore item (Android 10 and later) or `<file>.part`, published only
when whole and checked. A broken connection resumes with `Range` and `If-Range`, up to 5 tries with full-jitter
backoff (1, 2, 4... at most 30 s). Off Wi-Fi, cancelled or still broken, the part stays and the next run goes on from
there, but only for the same `ETag` the part was started with; any other version starts over. A 404 drops the part
and that song only; the rest still come. One song at a time: one TCP stream already fills home Wi-Fi, and offbeat
serves from one thread.

### GET /api/sync/lyrics?id=12

The song's lyrics as offbeat's own lyrics view finds them (Song.lrc, then lyrics in the tags, then Song.txt), as
`text/plain; charset=utf-8`. `X-Lyrics: timed` means LRC: one `[mm:ss.xx]text` line per time, in order, with
the file's offset already applied and word times removed. `X-Lyrics: plain` means plain lines. 404 when the
song has none, and, as for `/api/sync/file`, for any id not in the catalog offbeat would serve right now.

The phone fetches them for every song of the ticked lists after copying, into its own private storage
(`lyrics/<id>.lrc` or `.txt`): Android 11 and later do not let an app read files next to the songs.

### Playlists

There is no playlist call. The phone writes `<name>.m3u8` itself from the catalog:
`#EXTM3U`, `# offbeat`, then for each song `#EXTINF:<duration>,<artist> - <title>` and its `path`, UTF-8,
`\n` line ends, the same bytes USB sync writes. Only a file that starts with those two lines is replaced on the
next run. Liked songs become `Liked songs.m3u8`. Everything the text needs is already in the catalog, so
a playlist call would only send it twice; the phone then also writes a list only after its songs arrived.
It also keeps each list it wrote (name -> ids) in its private storage, because Android 13 and later may hide
.m3u8 files from an app that reads music only; the player shows those first and .m3u8 files of other names.

The phone never deletes a song offbeat did not put there, and in this version deletes none at all.
