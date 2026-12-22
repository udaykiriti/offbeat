# Phone history and likes

Folded into `docs/protocol.md` at merge. Same server, same pairing: both calls need
`Authorization: Bearer <token>` from a paired device, otherwise `401`.

## POST /api/history

The phone sends what it played while away from offbeat, at most 500 entries a request. This call
alone takes bodies up to 256 KiB (the 2 KiB limit holds for every other call).

```json
{"entries": [
  {"event_id": "3f9c0a1e7b2d4c58", "id": 1234, "title": "Song", "artist": "Artist", "album": "Album",
   "duration_ms": 215000, "played_at": 1766400000000, "ms_played": 214000, "end": "finished",
   "chosen": true, "liked_change": null}
]}
```

- `event_id`: random, made once on the phone. offbeat keeps the ids it has taken and answers a repeat
  as a duplicate, so the phone can resend a batch after a lost answer.
- `id`: offbeat's library id when the phone knows it (songs synced from offbeat). Otherwise offbeat
  matches `artist` + `title` (case and spaces folded), then `duration_ms` within 2 s; an entry that
  matches nothing is accepted and dropped.
- `played_at`: unix milliseconds, UTC, when the song started. `ms_played`: really heard, without pauses
  or seeks. `end`: `finished`, `skipped` or `stopped`, and `chosen`: picked by the user rather than by
  the queue running on. These are offbeat's own play fields, so a phone play counts exactly like a
  local one: every play heard for more than 0 ms is kept, and the recommender weighs it by how much
  was heard and how it ended. `ms_played` 0 is a like change only.
- `liked_change`: `"like"`, `"unlike"` or `null`. Applied in `played_at` order.
- `sent_at` (next to `entries`, optional): the phone's clock in unix ms when it sent the batch. When it differs from
  offbeat's by more than 5 minutes, every `played_at` moves by the difference. A `played_at` still in the future
  counts as now, so a wrong clock never makes a play the latest one for ever.

Answer `200 {"accepted": 12, "duplicate": 3}`. The phone deletes the entries it sent only after this
answer; on any error it keeps them and tries again later. `400` for a batch over 500 or bad JSON
(nothing is taken).

## GET /api/likes

`200 {"ids": [1234, 99]}`: offbeat's liked songs, so the phone shows the same hearts.

The phone asks after it sent all its waiting entries, so offbeat's answer already holds every heart changed on
the phone before it asked. It then sets the hearts of the songs Wi-Fi sync put there to offbeat's answer,
except a heart changed on the phone after it asked: the newest change wins. Songs not from Wi-Fi sync keep
the phone's own hearts.
