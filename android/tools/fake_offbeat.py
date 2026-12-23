#!/usr/bin/env python3
"""A fake offbeat for working on the phone app in an emulator. Python 3 standard library only.

It answers the calls of docs/protocol*.md with made-up data: hello, pair, unpair, remote state/cmd/search,
cover, sync catalog/file/lyrics/strip, history, likes and handoff. Loudness (lufs, peak) and colour strips are made up. It listens on 127.0.0.1 only; the Android emulator
reaches it at 10.0.2.2:<port> ("Enter address instead" while pairing). The pairing code is 123456.

  python3 tools/fake_offbeat.py                    # made-up tone songs (WAV), generated covers
  python3 tools/fake_offbeat.py --music DIR        # songs from DIR/<Artist>/<Album>/<NN Title>.<ext>
  python3 tools/fake_offbeat.py --self-test        # checks the routes against itself and exits

Never point --music at real music you care about: the files are only read, but this is a test tool.
"""
import argparse, base64, hashlib, json, math, os, random, re, secrets, struct, subprocess, sys, tempfile, threading, time, wave, zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

CODE = "123456"
HOST = "studio-desk"
DEMO = {
    "Hollow Pines": {"Cabin Fever": ["Woodsmoke", "Frost Line", "Lantern Light", "Thaw"]},
    "Neon Arcade": {"High Score": ["Insert Coin", "Pixel Rain", "Bonus Round"]},
    "Lumen Drift": {"Night Bus": ["Last Stop", "Window Seat", "Sodium Lamps"]},
    "Ada Venn": {"Diagrams": ["Overlap", "Intersection", "Union"]},
}
WORDS = "light river slow glass night ember tide over under morning hollow signal falling quiet open window paper".split()


def png(seed, size):
    """A gradient with a circle, as PNG bytes; the phone decodes it like the JPEG offbeat sends."""
    r = random.Random(seed)
    h = r.random()
    def hsv(h, s, v):
        i = int(h * 6) % 6; f = h * 6 - int(h * 6); p, q, t = v * (1 - s), v * (1 - f * s), v * (1 - (1 - f) * s)
        return [(v, t, p), (q, v, p), (p, v, t), (p, q, v), (t, p, v), (v, p, q)][i]
    a, b, c = hsv(h, .65, .9), hsv((h + .15) % 1, .8, .35), hsv((h + .5) % 1, .5, .95)
    cx, cy, rad = r.uniform(.3, .7) * size, r.uniform(.3, .7) * size, r.uniform(.15, .3) * size
    rows = bytearray()
    for y in range(size):
        rows.append(0)
        t = y / max(1, size - 1)
        for x in range(size):
            col = c if (x - cx) ** 2 + (y - cy) ** 2 < rad * rad else [a[i] * (1 - t) + b[i] * t for i in range(3)]
            rows += bytes(int(v * 255) for v in col)
    def chunk(k, d): return struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d) & 0xffffffff)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)) + \
        chunk(b"IDAT", zlib.compress(bytes(rows), 6)) + chunk(b"IEND", b"")


def strip(seed, slices=512):
    """A made-up colour strip as offbeat sends it: slices x (red, green, blue), quiet at both ends, sections in between."""
    r = random.Random(seed)
    cuts = sorted(r.sample(range(40, slices - 40), 5))
    looks = [(r.random(), r.random(), r.random()) for _ in range(6)]
    out = bytearray()
    for i in range(slices):
        part = sum(i >= c for c in cuts)
        swell = min(1, i / 25, (slices - 1 - i) / 25) * (0.75 + 0.25 * math.sin(i / 3.0 + seed))
        out += bytes(int(255 * min(1, max(0, v * swell + r.uniform(-.05, .05)))) for v in looks[part])
    return bytes(out)


def duration(path):
    if path.endswith(".wav"):
        with wave.open(path) as w: return w.getnframes() // w.getframerate()
    try:
        out = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", path],
                             capture_output=True, text=True, timeout=10).stdout
        return int(float(out))
    except (OSError, ValueError, subprocess.SubprocessError):
        return 180


def demo_library(folder):
    n = 0
    for artist, albums in DEMO.items():
        for album, titles in albums.items():
            d = os.path.join(folder, artist, album); os.makedirs(d, exist_ok=True)
            for i, title in enumerate(titles, 1):
                n += 1
                with wave.open(os.path.join(d, f"{i:02d} {title}.wav"), "wb") as w:
                    w.setnchannels(1); w.setsampwidth(2); w.setframerate(8000)
                    f = 220 * 2 ** (n % 12 / 12)
                    w.writeframes(b"".join(struct.pack("<h", int(6000 * math.sin(2 * math.pi * f * k / 8000)))
                                           for k in range(8000 * (20 + n % 30))))


def read_library(folder):
    songs = []
    for root, _, files in sorted(os.walk(folder)):
        for f in sorted(files):
            if not re.search(r"\.(mp3|flac|ogg|opus|m4a|wav)$", f, re.I): continue
            full = os.path.join(root, f)
            rel = os.path.relpath(full, folder).replace(os.sep, "/")
            parts = rel.split("/")
            artist, album = (parts[0], parts[1]) if len(parts) >= 3 else ("Unknown artist", "")
            title = re.sub(r"^\d+[ .-]*", "", os.path.splitext(f)[0])
            st = os.stat(full)
            i = 100 + len(songs)
            songs.append({"id": i, "path": rel, "full": full, "size": st.st_size, "mtime": int(st.st_mtime),
                          "duration": duration(full), "title": title, "artist": artist, "album": album})
            if i % 5 != 4:  # every fifth not analysed yet: no loudness, plays as it is
                r = random.Random(i)
                songs[-1].update(lufs=round(r.uniform(-20, -7), 2), peak=round(r.uniform(.6, 1.0), 4))
    return songs


class Fake:
    def __init__(self, songs):
        self.songs = {s["id"]: s for s in songs}
        ids = list(self.songs)
        self.lock = threading.Condition()  # notify_all when rev changes: long polls wake
        # Pairings survive a restart, so the app need not pair again after each change to this file.
        self.token_file = os.path.join(tempfile.gettempdir(), "fake-offbeat-tokens.txt")
        self.tokens = set(open(self.token_file).read().split()) if os.path.exists(self.token_file) else set()
        self.liked = ids[::3]
        self.playlists = [{"name": "Late night", "ids": ids[1::4]}, {"name": "Road trip", "ids": ids[::2][:8]},
                          {"name": "Focus", "ids": ids[-5:]}]
        self.rev, self.playing, self.volume, self.shuffle, self.repeat = 1, True, 0.7, False, "off"
        self.current, self.queue = ids[0], ids[1:9]
        self.pos_ms, self.at = 12000, time.monotonic()
        self.history = 0

    def position(self):
        if not self.playing: return self.pos_ms
        return min(self.pos_ms + int((time.monotonic() - self.at) * 1000), self.songs[self.current]["duration"] * 1000)

    def save_tokens(self):
        with open(self.token_file, "w") as f: f.write("\n".join(self.tokens))

    def tick(self):
        """Moves on to the next song when one ends, as the player on the computer would."""
        if self.playing and self.queue and self.position() >= self.songs[self.current]["duration"] * 1000:
            self.queue.append(self.current); self.current = self.queue.pop(0); self.changed(0)

    def track(self, i): s = self.songs[i]; return {"id": i, "title": s["title"], "artist": s["artist"], "album": s["album"]}

    def state(self):
        return {"rev": self.rev, "playing": self.playing, "position_ms": self.position(),
                "duration_ms": self.songs[self.current]["duration"] * 1000, "volume": self.volume, "shuffle": self.shuffle,
                "repeat": self.repeat, "track": self.track(self.current), "queue": [self.track(i) for i in self.queue]}

    def changed(self, pos=None):
        self.pos_ms = self.position() if pos is None else pos
        self.at = time.monotonic()
        self.rev += 1
        self.lock.notify_all()

    def cmd(self, c, v):
        if c in ("play", "pause", "toggle"):
            self.changed(); self.playing = {"play": True, "pause": False}.get(c, not self.playing)
        elif c == "next" and self.queue:
            self.queue.append(self.current); self.current = self.queue.pop(0); self.changed(0)
        elif c == "prev":
            self.changed(0)
        elif c == "seek": self.changed(max(0, int(v)))
        elif c == "volume": self.volume = min(1.0, max(0.0, float(v))); self.changed()
        elif c in ("play_id", "queue_add"):
            if int(v) not in self.songs: return 404
            if c == "play_id": self.queue.insert(0, self.current); self.current = int(v); self.playing = True; self.changed(0)
            else: self.queue.append(int(v)); self.changed()
        elif c == "queue_remove":
            if not isinstance(v, int) or not 0 <= v < len(self.queue): return 400
            self.queue.pop(v); self.changed()
        elif c == "queue_move":
            f, t = v.get("from"), v.get("to")
            if not all(isinstance(x, int) and 0 <= x < len(self.queue) for x in (f, t)): return 400
            self.queue.insert(t, self.queue.pop(f)); self.changed()
        elif c == "shuffle" and isinstance(v, bool): self.shuffle = v; self.changed()
        elif c == "repeat" and v in ("off", "all", "one"): self.repeat = v; self.changed()
        else: return 400
        return 200

    def handoff(self, b):
        """The phone's queue replaces this one, as offbeat does (docs/protocol-handoff.md); returns (status, answer)."""
        q, i = b.get("queue"), b.get("index")
        if not isinstance(q, list) or not 0 < len(q) <= 2000 or not isinstance(i, int) or isinstance(i, bool) or not 0 <= i < len(q):
            return 400, {"error": "bad queue or index"}
        if not all(isinstance(x, int) and not isinstance(x, bool) for x in q): return 400, {"error": "song ids, please"}
        pos = b.get("position_ms", 0)
        if not isinstance(pos, (int, float)) or b.get("repeat", "off") not in ("off", "all", "one") or not isinstance(b.get("shuffle", False), bool):
            return 400, {"error": "bad position, shuffle or repeat"}
        here = [(k, x) for k, x in enumerate(q) if x in self.songs]
        start = next((n for n, (k, _) in enumerate(here) if k >= i), None)
        if start is None: return 404, {"error": "None of these songs are on this computer"}
        same = here[start][0] == i
        self.current, self.queue = here[start][1], [x for _, x in here[start + 1:]]
        self.shuffle, self.repeat, self.playing = b.get("shuffle", False), b.get("repeat", "off"), True
        self.changed(min(max(0, int(pos)), self.songs[self.current]["duration"] * 1000) if same else 0)
        return 200, {"ok": True, "index": start, "skipped": len(q) - len(here)}

    def lyrics(self, s):
        lrc = os.path.splitext(s["full"])[0] + ".lrc"
        if os.path.exists(lrc): return True, open(lrc, encoding="utf-8").read()
        if s["id"] % 3: return None
        r, t, lines = random.Random(s["id"]), 0.0, []
        while t < s["duration"]:
            lines.append("[%02d:%05.2f]%s" % (t // 60, t % 60, " ".join(r.sample(WORDS, r.randint(3, 6))).capitalize()))
            t += r.uniform(2.5, 4.5)
        return True, "\n".join(lines) + "\n"


def handler(fake):
    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *a): sys.stderr.write("%s %s\n" % (self.command, self.path))

        def send(self, status, body=b"", ctype="application/json", headers=()):
            if isinstance(body, (dict, list)): body = json.dumps(body).encode()
            self.send_response(status)
            self.send_header("Content-Type", ctype); self.send_header("Content-Length", str(len(body)))
            for k, v in headers: self.send_header(k, v)
            self.end_headers()
            if self.command != "HEAD": self.wfile.write(body)

        def err(self, status, text): self.send(status, {"error": text})

        def body(self):
            n = int(self.headers.get("Content-Length") or 0)
            try: return json.loads(self.rfile.read(n) or b"{}")
            except ValueError: return None

        def authed(self):
            a = self.headers.get("Authorization", "")
            if a.startswith("Bearer ") and a[7:] in fake.tokens: return True
            self.err(401, "pair again"); return False

        def do_GET(self): self.route("GET")
        def do_POST(self): self.route("POST")

        def route(self, method):
            u = urlparse(self.path); q = {k: v[0] for k, v in parse_qs(u.query).items()}; p = u.path
            with fake.lock:
                if (method, p) == ("GET", "/api/hello"):
                    return self.send(200, {"app": "offbeat", "version": "0.3.0", "api": 1, "features": ["wait", "etag", "digest", "sent_at", "strip", "handoff"]})
                if (method, p) == ("POST", "/api/pair"):
                    b = self.body() or {}
                    if b.get("code") != CODE: return self.err(401, "wrong code")
                    t = secrets.token_hex(16); fake.tokens.add(t); fake.save_tokens()
                    return self.send(200, {"token": t, "host_name": HOST})
                if not self.authed(): return
                fake.tick()
                if (method, p) == ("POST", "/api/unpair"):
                    fake.tokens.discard(self.headers["Authorization"][7:]); fake.save_tokens(); return self.send(200, {"ok": True})
                if (method, p) == ("GET", "/api/remote/state"):
                    if q.get("since") == str(fake.rev):
                        # Long poll, as offbeat: hold until rev changes or `wait` seconds passed.
                        fake.lock.wait_for(lambda: q.get("since") != str(fake.rev), timeout=min(30, max(0, int(q.get("wait", "0") or 0))))
                        if q.get("since") == str(fake.rev): return self.send(200, {"changed": False})
                    return self.send(200, fake.state())
                if (method, p) == ("POST", "/api/remote/cmd"):
                    b = self.body()
                    if not isinstance(b, dict): return self.err(400, "bad json")
                    st = fake.cmd(b.get("cmd"), b.get("value"))
                    return self.send(200, {"ok": True}) if st == 200 else self.err(st, "bad command")
                if (method, p) == ("GET", "/api/remote/search"):
                    words = q.get("q", "").lower().split()
                    hits = [fake.track(i) for i, s in fake.songs.items()
                            if words and all(w in (s["title"] + " " + s["artist"] + " " + s["album"]).lower() for w in words)]
                    return self.send(200, {"results": hits[:50]})
                if (method, p) == ("GET", "/api/cover"):
                    s = fake.songs.get(int(q.get("id", "0") or 0))
                    if s is None: return self.err(404, "no such song")
                    etag = '"%s-%s"' % (hashlib.sha1((s["artist"] + s["album"]).encode()).hexdigest()[:24], q.get("size", "256"))
                    head = [("ETag", etag), ("Cache-Control", "private, no-cache")]
                    if self.headers.get("If-None-Match") == etag: return self.send(304, b"", "image/png", head)
                    return self.send(200, png(s["artist"] + s["album"], min(512, max(16, int(q.get("size", "256"))))), "image/png", head)
                if (method, p) == ("GET", "/api/sync/catalog"):
                    ids = set(fake.liked).union(*(l["ids"] for l in fake.playlists))
                    songs = [{k: v for k, v in fake.songs[i].items() if k not in ("full", "sha")} for i in sorted(ids)]
                    body = json.dumps({"playlists": fake.playlists, "liked": fake.liked, "songs": songs}).encode()
                    etag = '"%s"' % hashlib.sha1(body).hexdigest()[:32]
                    head = [("ETag", etag), ("Cache-Control", "private, no-cache")]
                    if self.headers.get("If-None-Match") == etag: return self.send(304, b"", headers=head)
                    return self.send(200, body, headers=head)
                if (method, p) == ("GET", "/api/sync/file"): return self.file(fake.songs.get(int(q.get("id", "0") or 0)))
                if (method, p) == ("GET", "/api/sync/lyrics"):
                    s = fake.songs.get(int(q.get("id", "0") or 0))
                    l = s and fake.lyrics(s)
                    if not l: return self.err(404, "no lyrics")
                    return self.send(200, l[1].encode(), "text/plain; charset=utf-8", [("X-Lyrics", "timed" if l[0] else "plain")])
                if (method, p) == ("GET", "/api/sync/strip"):
                    i = int(q.get("id", "0") or 0)
                    if i not in fake.songs or i % 7 == 6: return self.err(404, "no strip")  # every seventh: none yet
                    b = strip(i)
                    head = [("ETag", '"%s"' % hashlib.sha1(b).hexdigest()[:24]), ("X-Strip-Slices", str(len(b) // 3)), ("Cache-Control", "private, no-cache")]
                    if self.headers.get("If-None-Match") == head[0][1]: return self.send(304, b"", "application/octet-stream", head)
                    return self.send(200, b, "application/octet-stream", head)
                if (method, p) == ("POST", "/api/history"):
                    b = self.body()
                    if not isinstance(b, dict) or len(b.get("entries", [])) > 500: return self.err(400, "bad batch")
                    fake.history += len(b["entries"]); return self.send(200, {"accepted": len(b["entries"]), "duplicate": 0})
                if (method, p) == ("GET", "/api/likes"): return self.send(200, {"ids": fake.liked})
                if (method, p) == ("GET", "/api/handoff"):
                    return self.send(200, {"queue": [fake.current] + fake.queue, "index": 0, "position_ms": fake.position(), "playing": fake.playing,
                                           "shuffle": fake.shuffle, "repeat": fake.repeat})
                if (method, p) == ("POST", "/api/handoff"):
                    if int(self.headers.get("Content-Length") or 0) > 64 << 10: return self.err(413, "Body too large")
                    b = self.body()
                    if not isinstance(b, dict): return self.err(400, "bad json")
                    st, answer = fake.handoff(b)
                    if st == 200: sys.stderr.write("toast: Continued from a phone\n")
                    return self.send(st, answer)
            self.err(404, "no such path")

        def file(self, s):
            if s is None: return self.err(404, "no such song")
            size, etag = s["size"], '"%d-%d"' % (s["size"], s["mtime"])
            start, m = 0, re.fullmatch(r"bytes=(\d+)-", self.headers.get("Range", ""))
            if m and self.headers.get("If-Range", etag) == etag:
                start = int(m.group(1))
                if start >= size: return self.send(416, b"", headers=[("Content-Range", "bytes */%d" % size)])
            self.send_response(206 if start else 200)
            self.send_header("Content-Type", "application/octet-stream"); self.send_header("ETag", etag)
            if "sha" not in s:
                with open(s["full"], "rb") as f: s["sha"] = "sha-256=:%s:" % base64.b64encode(hashlib.sha256(f.read()).digest()).decode()
            self.send_header("Repr-Digest", s["sha"])
            self.send_header("Content-Length", str(size - start))
            if start: self.send_header("Content-Range", "bytes %d-%d/%d" % (start, size - 1, size))
            self.end_headers()
            with open(s["full"], "rb") as f:
                f.seek(start)
                while chunk := f.read(64 << 10):
                    self.wfile.write(chunk)
                    time.sleep(0.05)  # slow enough to see the progress card
    return H


def self_test(fake):
    import urllib.request
    srv = ThreadingHTTPServer(("127.0.0.1", 0), handler(fake)); threading.Thread(target=srv.serve_forever, daemon=True).start()
    base = "http://127.0.0.1:%d" % srv.server_port
    def call(path, body=None, token=None, headers=None):
        r = urllib.request.Request(base + path, json.dumps(body).encode() if body is not None else None, headers or {})
        if token: r.add_header("Authorization", "Bearer " + token)
        try:
            with urllib.request.urlopen(r) as a: return a.status, a.read(), a.headers
        except urllib.error.HTTPError as e: return e.code, e.read(), e.headers
    assert json.loads(call("/api/hello")[1])["app"] == "offbeat"
    assert call("/api/pair", {"code": "000000", "device": "x"})[0] == 401
    t = json.loads(call("/api/pair", {"code": CODE, "device": "x"})[1])["token"]
    assert call("/api/remote/state")[0] == 401
    st = json.loads(call("/api/remote/state", token=t)[1])
    assert json.loads(call("/api/remote/state?since=%d" % st["rev"], token=t)[1]) == {"changed": False}
    t0 = time.monotonic()
    assert json.loads(call("/api/remote/state?since=%d&wait=1" % st["rev"], token=t)[1]) == {"changed": False} and time.monotonic() - t0 >= 0.9
    threading.Timer(0.3, lambda: call("/api/remote/cmd", {"cmd": "volume", "value": 0.5}, t)).start()
    t0 = time.monotonic()
    woke = json.loads(call("/api/remote/state?since=%d&wait=10" % st["rev"], token=t)[1])
    assert woke["rev"] == st["rev"] + 1 and time.monotonic() - t0 < 3
    st = woke
    assert call("/api/remote/cmd", {"cmd": "toggle"}, t)[0] == 200
    assert json.loads(call("/api/remote/state", token=t)[1])["rev"] == st["rev"] + 1
    assert call("/api/remote/cmd", {"cmd": "queue_remove", "value": 999}, t)[0] == 400
    assert call("/api/remote/cmd", {"cmd": "repeat", "value": "sometimes"}, t)[0] == 400
    assert json.loads(call("/api/remote/search?q=" + st["track"]["title"].split()[0], token=t)[1])["results"]
    assert call("/api/cover?id=%d&size=32" % st["track"]["id"], token=t)[1].startswith(b"\x89PNG")
    code, raw, h = call("/api/sync/catalog", token=t)
    cat = json.loads(raw)
    assert call("/api/sync/catalog", token=t, headers={"If-None-Match": h["ETag"]})[0] == 304
    code, _, ch = call("/api/cover?id=%d&size=32" % st["track"]["id"], token=t)
    assert call("/api/cover?id=%d&size=32" % st["track"]["id"], token=t, headers={"If-None-Match": ch["ETag"]})[0] == 304
    s = cat["songs"][0]
    code, whole, h = call("/api/sync/file?id=%d" % s["id"], token=t)
    assert code == 200 and len(whole) == s["size"]
    assert h["Repr-Digest"] == "sha-256=:%s:" % base64.b64encode(hashlib.sha256(whole).digest()).decode()
    code, part, h = call("/api/sync/file?id=%d" % s["id"], token=t, headers={"Range": "bytes=10-", "If-Range": h["ETag"]})
    assert code == 206 and part == whole[10:] and h["Content-Range"] == "bytes 10-%d/%d" % (s["size"] - 1, s["size"])
    assert call("/api/sync/file?id=%d" % s["id"], token=t, headers={"Range": "bytes=10-", "If-Range": '"0-0"'})[0] == 200
    assert call("/api/sync/file?id=%d" % s["id"], token=t, headers={"Range": "bytes=%d-" % s["size"]})[0] == 416
    assert call("/api/history", {"entries": [{"event_id": "a"}]}, t)[0] == 200
    assert "strip" in json.loads(call("/api/hello")[1])["features"]
    assert any("lufs" in x and "peak" in x for x in cat["songs"]) and any("lufs" not in x for x in fake.songs.values())
    code, rgb, h = call("/api/sync/strip?id=%d" % s["id"], token=t)
    assert code == 200 and len(rgb) == 512 * 3 and h["X-Strip-Slices"] == "512"
    assert call("/api/sync/strip?id=%d" % s["id"], token=t, headers={"If-None-Match": h["ETag"]})[0] == 304
    assert call("/api/sync/strip?id=99999", token=t)[0] == 404
    assert "ids" in json.loads(call("/api/likes", token=t)[1])
    assert "handoff" in json.loads(call("/api/hello")[1])["features"]
    h = json.loads(call("/api/handoff", token=t)[1])
    assert h["queue"][h["index"]] == fake.current and h["position_ms"] >= 0 and h["repeat"] in ("off", "all", "one")
    ids = list(fake.songs)
    code, raw, _ = call("/api/handoff", {"queue": [ids[3], 99999, ids[5]], "index": 1, "position_ms": 10 ** 12, "repeat": "one"}, t)
    assert code == 200 and json.loads(raw)["skipped"] == 1 and fake.current == ids[5] and fake.queue == [] and fake.pos_ms == 0
    assert call("/api/handoff", {"queue": [ids[2]], "index": 0, "position_ms": 10 ** 12}, t)[0] == 200
    assert fake.current == ids[2] and fake.pos_ms == fake.songs[ids[2]]["duration"] * 1000  # clamped to the end
    assert call("/api/handoff", {"queue": [ids[2]], "index": 1}, t)[0] == 400 and call("/api/handoff", {"queue": [99999], "index": 0}, t)[0] == 404
    assert call("/api/handoff", {"queue": [ids[2]] * 20000, "index": 0}, t)[0] == 413 and call("/api/handoff", {"queue": [ids[2]], "index": 0})[0] == 401
    assert call("/api/unpair", {}, t)[0] == 200 and call("/api/likes", token=t)[0] == 401
    srv.shutdown()
    print("self-test ok")


def main():
    a = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    a.add_argument("--port", type=int, default=8642)
    a.add_argument("--music", help="folder of <Artist>/<Album>/<NN Title>.<ext> songs; default: made-up tones")
    a.add_argument("--self-test", action="store_true")
    o = a.parse_args()
    folder = o.music
    if not folder:
        folder = tempfile.mkdtemp(prefix="fake-offbeat-"); demo_library(folder)
    songs = read_library(folder)
    if not songs: sys.exit("no songs in " + folder)
    fake = Fake(songs)
    if o.self_test:
        fake.token_file = os.devnull
        fake.tokens = set()
        return self_test(fake)
    print("fake offbeat on 127.0.0.1:%d (emulator: 10.0.2.2:%d), %d songs, pairing code %s" % (o.port, o.port, len(songs), CODE))
    ThreadingHTTPServer(("127.0.0.1", o.port), handler(fake)).serve_forever()


if __name__ == "__main__":
    main()
