## Sync

The phone copies liked songs and chosen playlists into its own `Music/` folder, laid out exactly as
"Send to phone…" (USB) does it: `Music/<Artist>/<Album>/<file>` and one `<playlist>.m3u8` next to them.
A song copied over USB is skipped over Wi-Fi and the other way round. All three calls need the token.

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

### GET /api/sync/file?id=12

The song's bytes as `application/octet-stream`, with `Content-Length` and `ETag: "<size>-<mtime>"`.
`Range: bytes=N-` answers `206 Partial Content` with `Content-Range: bytes N-<size-1>/<size>`, so a broken
download goes on where it stopped; `If-Range` with the ETag makes offbeat send the whole file (200)
when the song changed in between. The call takes a library id only, never a path, and offbeat answers
404 for any id that is not in the catalog it would serve right now. A range past the end is 416.

### Playlists

There is no playlist call. The phone writes `<name>.m3u8` itself from the catalog:
`#EXTM3U`, `# offbeat`, then for each song `#EXTINF:<duration>,<artist> - <title>` and its `path`, UTF-8,
`\n` line ends, the same bytes USB sync writes. Only a file that starts with those two lines is replaced on the
next run. Liked songs become `Liked songs.m3u8`. Everything the text needs is already in the catalog, so
a third call would only send it twice; the phone then also writes a list only after its songs arrived.

The phone never deletes a song offbeat did not put there, and in this version deletes none at all.
