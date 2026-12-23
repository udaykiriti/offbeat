# Handoff

Carry on playing on the other device: the same queue, from the same second. Only for a paired phone (Bearer token,
see protocol.md), and only when `/api/hello` lists `handoff`. Songs go by offbeat's library id; the phone plays
only songs that Wi-Fi sync put on it (protocol-sync.md), and finds them through its sync index.

## Computer → phone

`GET /api/handoff` →

```json
{"queue":[17,18,19],"index":1,"position_ms":61500,"playing":true,"shuffle":false,"repeat":"all"}
```

- `queue`: the computer's queue in play order, song ids, at most 2000: from up to 200 songs before the current one on.
- `index`: the current song's place in `queue`; -1 when nothing is loaded (and `queue` may be empty).
- `position_ms`: the place in the current song. `shuffle`, `repeat` (`off`, `all`, `one`): as in the remote state.

The phone ("Continue here" on the Remote tab, and on Home while the computer plays):

1. maps each id to its own copy; songs it does not have are left out, the order stays;
2. when the current song is not on the phone it starts at the next one it has, from its start, and says so;
   when none from the current one on is there it plays nothing and says so;
3. plays from `position_ms`, with the same shuffle and repeat, the queue in the order it came;
4. sends `{"cmd":"pause"}` to `/api/remote/cmd`: pause only, so the computer keeps its queue and place.

## Phone → computer

`POST /api/handoff` (Bearer, body up to 64 KiB):

```json
{"queue":[17,18,19],"index":1,"position_ms":61500,"shuffle":true,"repeat":"one"}
```

The phone ("Continue on <computer>" in its Now playing) sends its queue in play order, only the songs that came
from offbeat, at most 2000 around the current one; `index` is the current song's place. When the current song
did not come from offbeat it sends the next one that did, with `position_ms` 0. After a 200 the phone pauses.

offbeat:

- checks the token before the body is read; no or an unknown token is 401, a bigger body 413;
- 400 for bad JSON, an empty `queue` or more than 2000, an id that is not a whole number, an `index` that is not a
  whole number in `queue`, a `position_ms` that is not a number, `shuffle` that is not true or false, or `repeat`
  that is not off, all or one; nothing changes then;
- leaves out ids it does not have (any more), in order, like the phone; starts at the song at `index`, or the next
  one it has, from its start; 404 when none from `index` on is there;
- replaces its queue with the songs as they came (shuffle on or off only sets the button: turning it off later
  keeps this order), sets repeat when given, seeks to `position_ms`, clamped to the song's length, and plays;
- shows "Continued from <phone name>" for a few seconds.

→ `{"ok":true,"index":1,"skipped":0}`: where it started in the songs it kept, and how many it left out.

## Not done

- No automatic handoff when the phone leaves the home Wi-Fi.
- The time between the phone's request and the other side starting (a fraction of a second on a home Wi-Fi) is not
  made up for.
- Songs that are only on the phone (not from offbeat) are not sent to the computer, and songs only on the computer
  are not copied to the phone: sync them first.
