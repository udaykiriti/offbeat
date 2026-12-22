# Phone protocol

How the offbeat phone app talks to offbeat on the computer. HTTP/1.1 and JSON, served by the same LAN
server as party mode: private IPv4 addresses only, peers on the same subnet only, headers up to 8 KiB,
bodies up to 2 KiB, 10 s timeout per request. API version 1.

## Hello

`GET /api/hello` → `{"app":"offbeat","version":"0.1.0","api":1}`

No token needed. The app calls it to check that the address it was given really is offbeat.

## Pairing

Settings in offbeat has "Pair phone", which shows a 6-digit code. It is not the party guest code.

`POST /api/pair` `{"code":"123456","device":"Pixel 8"}` → `{"token":"<32 hex>","host_name":"desk"}`

The token is 128 random bits. offbeat keeps it until the user removes that device in Settings. The
phone sends it on every other call as `Authorization: Bearer <token>`. A wrong code answers 401; after
5 wrong codes in 60 s pairing answers 429 until the minute is over, as party join does. A party guest's
cookie never gives remote rights.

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
on as the song plays (a seek does count). The phone polls with `?since=<rev>` once a second; while
`rev` is unchanged the answer is `{"changed":false}`, and the phone moves its own position on by the
time that has passed.

`POST /api/remote/cmd` `{"cmd":"…","value":…}` → `{"ok":true}`

| cmd | value |
|---|---|
| `play`, `pause`, `toggle`, `next`, `prev` | none |
| `seek` | position in ms |
| `volume` | 0 to 1 |
| `play_id`, `queue_add` | song id |
| `queue_remove` | queue index |
| `queue_move` | `{"from":i,"to":j}` |

`GET /api/remote/search?q=…` → `{"results":[{"id":…,"title":…,"artist":…,"album":…}]}`, at most 50,
the same shape as party search.

`GET /api/cover?id=<song id>&size=256` → JPEG, paired phones only. 404 when the song has no cover.

## Reserved for later

- `/api/sync/*`: Wi-Fi sync of songs and playlists to the phone (feature 12).
- `/api/history`: likes and plays from the phone's own player sent back (feature 13).

## Errors

`{"error":"<short text>"}` with 400 (bad request), 401 (no or unknown token: pair again), 404 (no such
song or path), 413 (headers or body too big), 429 (too many wrong codes).

## Security

Plain HTTP, meant only for the user's own Wi-Fi. WPA keeps people outside the network out, but anyone
else on the same Wi-Fi who can read its traffic could read a token and control the player until the
device is removed in Settings. Tokens only control playback and read the library; they never change
music files. The phone app refuses any address outside 10.0.0.0/8, 172.16.0.0/12 and 192.168.0.0/16,
and offbeat answers only peers on its own subnet.
