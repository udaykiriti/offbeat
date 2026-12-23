# Phone protocol

How the offbeat phone app talks to offbeat on the computer. HTTP/1.1 and JSON, served by the same LAN
server as party mode: private IPv4 addresses only, peers on the same subnet only, at most 16 connections from one
address and 32 in all, headers up to 8 KiB, bodies up to 2 KiB, 10 s for a whole request. API version 1.

## Hello

`GET /api/hello` → `{"app":"offbeat","version":"0.1.0","api":1,"features":["wait","gzip","etag","digest","keep-alive","sent_at","strip","handoff"]}`

No token needed. The app calls it to check that the address it was given really is offbeat. `api` stays 1: every
call answers as it always did, and each feature below is only used by a phone that asks for it (an older offbeat has
no `features` and ignores what it does not know, so a newer phone works with it too):

- `wait`: long poll on `/api/remote/state`.
- `gzip`: JSON answers of 1 KiB and more come with `Content-Encoding: gzip` when the request says
  `Accept-Encoding: gzip`. Songs, covers and lyrics never.
- `etag`: catalog and covers have an `ETag`; `If-None-Match` with it answers `304` and no body.
- `digest`: `/api/sync/file` sends `Repr-Digest: sha-256=:<base64>:` (RFC 9530), the whole song's SHA-256.
- `keep-alive`: a paired phone (valid token) keeps its connection for more requests, HTTP/1.1, answered in order,
  closed after 10 s without traffic. Everyone else, and every song or waiting answer, gets `Connection: close`.
- `sent_at`: `/api/history` takes the phone's clock (see protocol-history.md).
- `strip`: `/api/sync/strip` gives a song's colour strip for the seek bar (see protocol-sync.md).
- `handoff`: `/api/handoff` carries the queue and the place in the song between the computer and the phone
  (see protocol-handoff.md).

## Pairing

Settings in offbeat has "Pair phone", which shows a 6-digit code. It is not the party guest code.

`POST /api/pair` `{"code":"123456","device":"Pixel 8"}` → `{"token":"<32 hex>","host_name":"desk"}`

The token is 128 random bits. offbeat keeps it until the user removes that device in Settings, also across restarts. The
phone sends it on every other call as `Authorization: Bearer <token>`. A wrong code answers 401; after
5 wrong codes in 60 s pairing answers 429 until the minute is over, as party join does. After 10 wrong codes from
any addresses together the code is spent and Settings must show a new one. A party guest's cookie never gives remote rights.

`POST /api/unpair` (Bearer) → `{"ok":true}`. offbeat forgets this phone, as "Remove" in Settings does; the
token stops working at once.

## Remote control

`GET /api/remote/state` →

```json
{"rev":42, "playing":true, "position_ms":61000, "duration_ms":215000, "volume":0.8,
 "shuffle":false, "repeat":"off",
 "track":{"id":17,"title":"…","artist":"…","album":"…"},
 "queue":[{"id":18,"title":"…","artist":"…"}]}
```

`repeat` is `off`, `all` or `one`. `track` is `null` when nothing is loaded. The queue holds the songs
after the current one, at most 200. `rev` goes up whenever anything changes except the position moving
on as the song plays (a seek does count). It starts from offbeat's clock in milliseconds, so a `rev` from before a
restart never matches. With `?since=<rev>`, while `rev` is unchanged the answer is `{"changed":false}`, and the
phone moves its own position on by the time that has passed.

Long poll: `?since=<rev>&wait=<s>` (1 to 30) holds the answer until `rev` changes, then sends the new state within
20 ms; after `wait` seconds unchanged it is `{"changed":false}`. The phone asks with `wait=25` and asks again at once,
so a change on the computer shows at once and an idle remote costs one request in 25 s. Against an older offbeat
(an unchanged answer that came back at once) it asks once a second, as before; after failures it waits 1, 2, 4...
at most 30 s, each a random part of that (full jitter).

`POST /api/remote/cmd` `{"cmd":"…","value":…}` → `{"ok":true}`

| cmd | value |
|---|---|
| `play`, `pause`, `toggle`, `next`, `prev` | none |
| `seek` | position in ms |
| `volume` | 0 to 1 |
| `play_id`, `queue_add` | song id |
| `queue_remove` | queue index |
| `queue_move` | `{"from":i,"to":j}` |
| `shuffle` | `true` or `false` |
| `repeat` | `"off"`, `"all"` or `"one"` |

`GET /api/remote/search?q=…` → `{"results":[{"id":…,"title":…,"artist":…,"album":…}]}`, at most 50,
the same shape as party search.

`GET /api/cover?id=<song id>&size=256` → JPEG, paired phones only. 404 when the song has no cover. `ETag` (made from
the picture and the size) and `Cache-Control: private, no-cache`: the phone keeps covers in its HTTP cache and asks
with `If-None-Match`; an unchanged one is `304` before any decoding.

## Sync and history

- `/api/sync/*`: Wi-Fi sync of songs and playlists to the phone (feature 12), in `protocol-sync.md`.
- `/api/history`, `/api/likes`: plays and likes from the phone's own player (feature 13), in `protocol-history.md`.
- `/api/handoff`: carry on playing on the other device, in `protocol-handoff.md`.

## Finding offbeat

While party mode or the phone app is on, offbeat publishes a DNS-SD service `_offbeat._tcp` through Avahi,
IPv4 only, on the Wi-Fi or cable it listens on (never a VPN or Docker), named "offbeat on <host name>", with
" (2)", " (3)"... after a name clash. The port is the server's, usually 8642. TXT keys: `api=1`, `app=offbeat`,
`version=<offbeat's version>`, and `party=1` and `phone=1` for what is on; nothing about the user or the library.
The name is cut to 63 bytes (one DNS label), never inside a character; a longer one was refused by Avahi.
After Avahi restarts offbeat publishes again. When the computer's address changes (DHCP, another Wi-Fi) offbeat
listens on the new one within 10 s, on the same port when it is free. When the paired address stops answering,
the phone looks for "offbeat on <host_name from pairing>" for 6 s; an address found must answer `/api/hello` as
offbeat and take the phone's token before the phone keeps it. Two computers on one Wi-Fi have two names, and only
the paired one takes the token.
The app must still check that the resolved address is private, as for a typed one. Without Avahi nothing is
published and typing the address still works. With firewalld, the Wi-Fi's zone must let mDNS and the port in;
Settings shows the commands when firewalld runs.

## Errors

`{"error":"<short text>"}` with 400 (bad request), 401 (no or unknown token: pair again), 404 (no such
song or path), 413 (headers or body too big), 429 (too many wrong codes, or too many connections).
A request is 400 when a header name has a space or anything but token characters (no folded lines, no
`Content-Length : 5`), or `Content-Length`, `Host` or `Authorization` comes twice: no two readers can see two
different requests. Chunked bodies are 400.

## Security

Plain HTTP, meant only for the user's own Wi-Fi. WPA keeps people outside the network out, but anyone
else on the same Wi-Fi who can read its traffic could read a token and control the player until the
device is removed in Settings. Tokens only control playback and read the library; they never change
music files. The phone app refuses any address outside 10.0.0.0/8, 172.16.0.0/12 and 192.168.0.0/16,
and offbeat answers only peers on its own subnet.

## How offbeat answers (feature 14)
- A pairing code serves one phone and is gone after it pairs or after 5 minutes. A wrong or old code is 401;
  5 wrong codes from one address make pairing answer 429 for 60 s. The device name is cut to 40 characters.
- `/api/hello` answers whenever the server runs, also with only party mode on.
- `queue_remove` and `queue_move` count from the first song after the current one, as `queue` does.
  Out of range is 400; a value that is not a number is 400; an unknown song id is 404. `seek` and `volume`
  are clamped. `play_id` puts the song next and starts it. `shuffle` that is not true or false, or `repeat`
  that is not off, all or one, is 400; both work as the buttons on the computer do and raise `rev`.
- A queue entry whose song left the library has empty title, artist and album.
- Also 500 (library unreadable) and 416 with `Content-Range: bytes */size`.
- Range: only `bytes=N-`. Any other form, or an If-Range that does not match the quoted
  `ETag: "<size>-<mtime>"`, gets the whole file with 200.
- Catalog paths are unique across all lists, made by the same code as USB sync.
- History: an `id` that is null or unknown is matched by artist, title and length within 2 s, and only
  when exactly one song fits; otherwise it counts for nothing but its `event_id` is still kept.
  A bad `end`, `liked_change` or `event_id`, more than 500 entries or bad JSON make the batch 400.
- `/api/history` alone takes bodies up to 256 KiB, and `/api/handoff` up to 64 KiB, only with a valid token,
  checked before the body is read.
