#!/usr/bin/env python3
"""Tests the admin page on a private copy of the server, so the real page, its settings and its viewers are left alone.
Run on the Orin: flock ~/spectrum/orin.lock python3 test_web.py
It never presses the engine, restart or shutdown buttons."""
import atexit, base64, hashlib, http.client, json, os, random, shutil, socket, struct, subprocess, sys, tempfile, time
from pathlib import Path

PORT, FEED = 8181, 5105
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
    s.connect(("192.0.2.1", 9))  # sends nothing; shows which of our addresses faces the network
    IP = s.getsockname()[0]
HOST = socket.gethostname().lower()
CONFIG = tempfile.mkdtemp(prefix="spectrum-test-") + "/config.json"
ME = f"{IP}:{PORT}"
bad = 0


def start(wait="60"):
    p = subprocess.Popen([sys.executable, "-I", str(Path(__file__).with_name("server.py"))],
                         env={**os.environ, "SPECTRUM_WEB_PORT": str(PORT), "SPECTRUM_FEED_PORT": str(FEED), "SPECTRUM_CONFIG": CONFIG, "SPECTRUM_MODEL_WAIT": wait, "SPECTRUM_STATUS": CONFIG + ".status"})
    atexit.register(p.kill)  # also when a test crashes
    time.sleep(1.2)
    return p


server = start()


def check(name, ok, extra=""):
    global bad
    bad += not ok
    print("PASS" if ok else "FAIL", name, extra)


def ask(method, path, body=None, **headers):
    c = http.client.HTTPConnection(IP, PORT, timeout=5)
    h = {"X-Spectrum": "1", "Origin": f"http://{ME}", "Host": ME, **{k.replace("_", "-"): v for k, v in headers.items()}}
    c.request(method, path, body if body is None or isinstance(body, (str, bytes)) else json.dumps(body),
              {k: v for k, v in h.items() if v is not None})
    r = c.getresponse()
    data = r.read()
    c.close()
    return r.status, data


def setting(**body):
    return ask("POST", "/api/settings", body)[0]


class Viewer:
    """The page's way in is a WebSocket; plain=True reads the same frames as one long reply. receive: size of a small buffer."""
    def __init__(self, plain=False, origin=f"http://{ME}", receive=None):
        self.plain, self.s = plain, socket.socket()
        self.s.settimeout(5)
        if receive:
            self.s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, receive)
        self.s.connect((IP, PORT))
        key = base64.b64encode(os.urandom(16)).decode()
        ws = "" if plain else f"Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: {key}\r\nOrigin: {origin}\r\n"
        self.s.sendall(f"GET /api/frames HTTP/1.1\r\nHost: {ME}\r\n{ws}\r\n".encode())
        self.f = self.s.makefile("rb")
        self.status = int(self.f.readline().split()[1])
        head = b""
        while (line := self.f.readline()) not in (b"\r\n", b""):
            head += line
        self.accepted = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()) in head

    def message(self):
        if self.plain:
            head = self.f.read(4)
            w, h = struct.unpack("<HH", head)
            return head + self.f.read(w * h * 3)
        kind, n = self.f.read(2)
        assert kind == 130 and n < 128  # one whole binary message, not masked
        n = struct.unpack(">H", self.f.read(2))[0] if n == 126 else struct.unpack(">Q", self.f.read(8))[0] if n == 127 else n
        return self.f.read(n)

    def frame(self, seconds=3):
        end = time.time() + seconds
        while time.time() < end:
            m = self.message()
            w, h = struct.unpack("<HH", m[:4])
            assert len(m) == 4 + w * h * 3
            if w:
                return w, h, m[4:]
        return None

    def close(self):
        self.f.close()
        self.s.close()


out = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
W, H = 128, 32


def packets(n, px, w=W, h=H, rows=3, **o):
    return [struct.pack("<2sBBIHHHH", o.get("magic", b"BS"), o.get("version", 1), o.get("fmt", 0), n % 2**32, y, w, h, 0)
            + px[y * w * 3:min(h, y + rows) * w * 3] for y in range(0, h, rows)]


def send(ps):
    for p in ps:
        out.sendto(p, ("127.0.0.1", FEED))


def picture(seed, w=W, h=H):
    return random.Random(seed).randbytes(w * h * 3)


# Pages and refusals
check("page from the LAN address", ask("GET", "/")[0] == 200)
check("page by name", ask("GET", "/", Host=HOST + ".local:8080")[0] == 200)
check("wrong Host refused (page)", ask("GET", "/", Host="evil.example")[0] == 403)
check("wrong Host refused (change)", ask("POST", "/api/settings", {"source": "off"}, Host="evil.example", Origin="http://evil.example")[0] == 403)
check("foreign Origin refused", ask("POST", "/api/settings", {"source": "off"}, Origin="http://evil.example")[0] == 403)
check("missing Origin refused", ask("POST", "/api/settings", {"source": "off"}, Origin=None)[0] == 403)
check("missing header refused", ask("POST", "/api/settings", {"source": "off"}, X_Spectrum=None)[0] == 403)
check("foreign site refused (frames)", ask("GET", "/api/frames", Sec_Fetch_Site="cross-site")[0] == 403)
check("restart without header refused", ask("POST", "/api/action/reboot", X_Spectrum=None)[0] == 403)
check("restart from foreign Origin refused", ask("POST", "/api/action/reboot", Origin="http://evil.example")[0] == 403)
check("unknown action refused", all(ask("POST", "/api/action/" + a)[0] == 404 for a in ("rm", "", "reboot;id", "../reboot")))
check("GET cannot trigger an action", ask("GET", "/api/action/reboot")[0] == 404)
check("oversized body refused", ask("POST", "/api/settings", "x" * 5000)[0] == 413)

# The sudo rule and the buttons must name exactly the same commands
sys.path.insert(0, str(Path(__file__).parent))
sys.dont_write_bytecode = True
import server as page  # noqa: E402
rule = Path(__file__).with_name("sudoers").read_text().splitlines()[-1]
check("sudoers allows exactly the page's commands", rule.startswith("spectrumweb ALL=(root) NOPASSWD: ") and "*" not in rule
      and sorted(rule.split("NOPASSWD: ")[1].split(", ")) == sorted(" ".join(c[2:]) for c in page.ACTIONS.values() if c), rule)

# Settings
before = json.loads(Path(CONFIG).read_text())
wrong = [dict(model="fast"), dict(model="instant"), dict(model="loading"), dict(model="failed"), dict(model=None), dict(model=["instant"]), dict(model=1), dict(colors={"guitar": "blue"}), dict(source="usb"), dict(source=[1]), dict(layout="x"), dict(layout={}), dict(band_width=3), dict(band_width=True), dict(band_width="1"),
         dict(brightness=1.1), dict(fill=1.1), dict(auto_scale=1), dict(auto_scale="on"), dict(scale_seconds=1), dict(stem_focus=-1), dict(stem_focus=101), dict(stem_focus=0.5), dict(stem_focus=True), dict(scale_seconds=61), dict(scale_seconds=10.5), dict(scale_seconds=True), dict(fill="x"), dict(total_line=1), dict(total_line="on"), dict(total_line_mode="fast"), dict(total_line_reset=-1), dict(total_line_reset=1.5), dict(total_line_reset=True), dict(bass_width=1.9), dict(bass_width=11), dict(bass_width="5"), dict(brightness=-0.1), dict(brightness="1"), dict(brightness=True), dict(colors={"vocals": "red"}),
         dict(colors={"vocals": "#FF2D95;"}), dict(colors={"x": "#000000"}), dict(colors=[]), dict(unknown=1), dict(brightness=0.9, layout="x")]
check("invalid settings refused", all(setting(**w) == 400 for w in wrong))
check("broken JSON refused", all(ask("POST", "/api/settings", b)[0] == 400 for b in ("{", "[]", "{}", '{"brightness":NaN}', "[" * 4000)))
check("refused settings changed nothing", json.loads(Path(CONFIG).read_text()) == before)
Path(CONFIG).write_text(json.dumps({**before, "future_key": {"a": 1}}))
check("every valid value saves", all(setting(**v) == 200 for v in [dict(source=s) for s in ("auto", "line", "mic", "file", "demo", "off")]
      + [dict(layout=s) for s in ("layers", "outline", "mirror", "split", "ridges", "flames", "sparks", "blended", "stacked", "retro", "waterfall", "lanes", "sections")] + [dict(band_width=2), dict(fill=0), dict(auto_scale=False), dict(auto_scale=True), dict(scale_seconds=2), dict(scale_seconds=60), dict(stem_focus=100), dict(stem_focus=0), dict(fill=0.6), dict(total_line=True), dict(total_line_mode="slow"), dict(total_line_mode="live"), dict(total_line_mode="max"), dict(total_line_reset=3), dict(bass_width=2), dict(bass_width=7.5), dict(brightness=0), dict(brightness=1)]))
check("one colour saves, others stay", setting(brightness=0.25, colors={"bass": "#123456"}) == 200)
check("restart button works", ask("POST", "/api/action/restart-web", {})[0] == 202 and server.wait(5) == 1)
server = start()
got = json.loads(ask("GET", "/api/settings")[1])["settings"]
check("settings survive a restart", got["brightness"] == 0.25 and got["band_width"] == 2 and got["total_line"] is True and got["total_line_mode"] == "max" and got["total_line_reset"] == 3 and got["auto_scale"] is True and got["scale_seconds"] == 60 and got["stem_focus"] == 0 and got["layout"] == "sections"
      and got["colors"]["bass"] == "#123456" and got["colors"]["vocals"] == before["colors"]["vocals"])
disk = json.loads(Path(CONFIG).read_text())
check("unknown keys are kept", disk.get("future_key") == {"a": 1})

# Separation and its extra colors
def on_disk():
    return json.loads(Path(CONFIG).read_text())


four = {"vocals": "#010203", "drums": "#040506", "bass": "#070809", "other": "#0A0B0C"}
Path(CONFIG).write_text(json.dumps({"source": "mic", "colors": four}))
got = json.loads(ask("GET", "/api/settings")[1])
check("settings without the new keys still work", got["settings"]["model"] == "accurate" and got["models"] == ["accurate", "accurate_6"]
      and got["settings"]["colors"] == {**four, "guitar": "#00E0FF", "piano": "#A040FF"})
Path(CONFIG).write_text(json.dumps({"source": "mic", "layout": "outline", "stem_focus": 70, "model": "instant", "colors": four}))
got = json.loads(ask("GET", "/api/settings")[1])["settings"]
check("a saved instant is read as accurate, the rest stays", [got[k] for k in ("model", "source", "layout", "stem_focus")] == ["accurate", "mic", "outline", 70]
      and got["colors"] == {**four, "guitar": "#00E0FF", "piano": "#A040FF"})
check("the next save replaces instant on disk, the rest stays", setting(brightness=0.3) == 200
      and [on_disk()[k] for k in ("model", "source", "layout", "stem_focus", "colors")] == ["accurate", "mic", "outline", 70, four])
check("accurate saves no extra colors", setting(model="accurate") == 200 and on_disk()["model"] == "accurate" and on_disk()["colors"] == four)
check("accurate_6 saves the two default colors, others stay", setting(model="accurate_6") == 200 and on_disk()["colors"] == {**four, "guitar": "#00E0FF", "piano": "#A040FF"})
check("own extra color is kept", setting(colors={"guitar": "#111111"}) == 200 and setting(model="accurate") == 200 and setting(model="accurate_6") == 200
      and on_disk()["colors"] == {**four, "guitar": "#111111", "piano": "#A040FF"})
Path(CONFIG).write_text(json.dumps({"colors": {**four, "guitar": "bad", "strings": "#222222"}}))
check("a bad or unknown color leaves the others alone", setting(model="accurate_6") == 200 and on_disk()["colors"] == {**four, "guitar": "#00E0FF", "piano": "#A040FF", "strings": "#222222"})

# Color sets
clean, original = ({k: v for k, v in s["colors"].items()} for s in json.loads(ask("GET", "/api/settings")[1])["color_sets"])
check("two complete color sets", all(list(s) == ["drums", "bass", "vocals", "other", "guitar", "piano"] and all(len(c) == 7 for c in s.values()) for s in (clean, original)))
Path(CONFIG).write_text("{}")
check("a set saves all six colors", all(setting(colors=s) == 200 and on_disk()["colors"] == s for s in (clean, original)))
def fills(colors):  # guitar and piano, as shown and as saved with accurate_6, for a file with only these colors
    Path(CONFIG).write_text(json.dumps({"colors": colors}))
    shown = json.loads(ask("GET", "/api/settings")[1])["settings"]["colors"]
    ok = "piano" not in on_disk()["colors"] and setting(model="accurate_6") == 200 and on_disk()["colors"] == shown
    return ok and (shown["guitar"], shown["piano"])
four_of = lambda s: {k: s[k] for k in ("drums", "bass", "vocals", "other")}
got = [fills(four_of(clean)), fills({k: v.lower() for k, v in four_of(clean).items()}), fills({**four_of(clean), "guitar": clean["guitar"]}), fills(four_of(original)),
       fills({**four_of(clean), "drums": "#123456"}), fills({**four_of(clean), "guitar": "#123456"}), fills({})]
mix, old = (clean["guitar"], clean["piano"]), (original["guitar"], original["piano"])
check("guitar and piano are filled in from the matching set", got == [mix, mix, mix, old, old, ("#123456", old[1]), old], got)
Path(CONFIG).write_text(json.dumps({"colors": four_of(original)}))
check("a set and accurate_6 in one save", setting(model="accurate_6", colors=four_of(clean)) == 200 and on_disk()["colors"] == clean)

# Engine status
def engine_says(**fields):
    Path(CONFIG + ".status").write_text(json.dumps({"time": int(time.time()) + 1, "source": "line", "fps": 60.0, "level_db": -20.5, **fields}))
    return json.loads(ask("GET", "/api/status")[1])["engine"]


check("input peak is passed on", engine_says(peak_db=-0.4) == {"source": "line", "fps": 60.0, "level_db": -20.5, "peak_db": -0.4, "resting": False})
check("missing or broken input peak is left out", all("peak_db" not in engine_says(**v) for v in ({}, {"peak_db": "x"}, {"peak_db": None}, {"peak_db": float("nan")}, {"peak_db": True})))

new = dict(model="accurate_6", delay_ms=288, pass_ms=76, filled_blocks=3)
got = engine_says(**new, stems=list("abcdef"))
check("separation, delay and diagnostics are passed on", all(got[k] == v for k, v in new.items()) and got["stems"] == 6 and got["model_state"] == "ok")
check("an engine without these fields is fine", not engine_says().keys() & {"model", "model_state", "delay_ms", "stems"})
units = json.loads(ask("GET", "/api/status")[1])["machine"]["units"]
if shutil.which("systemctl") and os.path.isdir("/run/systemd/system"):
    check("the GPU model's service is listed", {"spectrum-engine", "spectrum-big"} <= units.keys(), units)
else:
    check("no systemd here: status works without services", units == {})
check("only a true resting counts", [engine_says(resting=v)["resting"] for v in (True, False, 1, "true", None)] == [True] + [False] * 4)
check("the engine's old timing fields are not passed on", not engine_says(behind_ms=1, block_ms_p99=2).keys() & {"behind_ms", "block_ms_p99"})
check("broken values are left out", not engine_says(model=5, delay_ms="x", pass_ms=None, filled_blocks=True, stems=6).keys() & {"model", "model_state", "delay_ms", "pass_ms", "filled_blocks", "stems"})
server.terminate(); server.wait(5)
server = start("3")  # wait 3 seconds here instead of 60
state = lambda **f: engine_says(**{"model": "loading", **f}).get("model_state")
for name in ("loading", "instant", "accurate"):  # instant: an older engine; accurate: not the chosen one
    setting(model="accurate_6")
    got = [state(model=name), time.sleep(1.5) or state(model=name), time.sleep(2) or state(model=name)]
    check(f"engine says {name}: loading, then failed after the wait", got == ["loading", "loading", "failed"], got)
setting(model="accurate_6")
got = [state(), state(model="failed"), state(model="accurate_6"), state()]
check("engine says failed: shown at once, and back to normal by itself", got == ["loading", "failed", "ok", "loading"], got)
setting(model="accurate")
got = [state(), time.sleep(3.2) or state(resting=True), state(resting=True, model="accurate"), state(), state(model="failed", resting=True),
       state(source="none", model="accurate", resting=True), state(model="accurate")]
check("resting is shown, and the wait starts again after it", got == ["loading", "resting", "resting", "loading", "failed", None, "ok"], got)
setting(model="accurate_6"); state(); time.sleep(3.2)
check("choosing again starts the wait again", setting(model="accurate") == 200 and state() == "loading")
time.sleep(3.2)
got = [state(), state(model="accurate"), state()]
check("a late start counts, and a later drop waits again", got == ["failed", "ok", "loading"], got)
time.sleep(3.2)
got = [state(source="none"), state(source="off"), state(source="demo"), state(source="none", model="failed"), state(source="none", model="accurate_6"), state()]
check("no verdict without sound, and the wait starts again", got == [None] * 5 + ["loading"], got)

# The last known delay
def known(**f):
    engine_says(model="accurate", **f)
    return json.loads(ask("GET", "/api/status")[1])["last_delay_ms"]


server.terminate(); server.wait(5)
server = start("3")
setting(model="accurate")
got = [known(resting=True, delay_ms=12), known(), known(delay_ms=293), known(), known(resting=True, delay_ms=12), known(source="none", delay_ms=12), known(delay_ms=151.6)]
engine_says(model="loading", delay_ms=12); engine_says(model="failed", delay_ms=12)
got.append(json.loads(ask("GET", "/api/status")[1])["last_delay_ms"])
Path(CONFIG + ".status").unlink()
got.append(json.loads(ask("GET", "/api/status")[1])["last_delay_ms"])
check("the last delay is kept while the separation isn't running", got == [None, None, 293, 293, 293, 293, 151.6, 151.6, 151.6], got)

# Frames
v = Viewer()
time.sleep(0.2)
a, b, c = picture(1), picture(2), picture(3)
ps = packets(1, a)
check("128x32 is 11 datagrams", len(ps) == 11)
send(ps)
check("whole frame shows correctly", v.frame() == (W, H, a))
send([p for i, p in enumerate(packets(2, b)) if i != 4])
mixed = b[:12 * W * 3] + a[12 * W * 3:15 * W * 3] + b[15 * W * 3:]
t = time.time()
check("lost datagram: those rows keep the old picture", v.frame() == (W, H, mixed), f"after {1000 * (time.time() - t):.0f} ms")
good = packets(3, c)
junk = [b"", b"BS", b"x" * 400, good[0][:-1], good[0][:16], packets(3, a, magic=b"XX")[0], packets(3, a, version=2)[0], packets(3, a, fmt=1)[0],
        struct.pack("<2sBBIHHHH", b"BS", 1, 0, 3, 31, W, H, 0) + bytes(3 * W * 3), struct.pack("<2sBBIHHHH", b"BS", 1, 0, 3, 0, 60000, 60000, 0) + bytes(300),
        struct.pack("<2sBBIHHHH", b"BS", 1, 0, 3, 0, 0, 0, 0) + bytes(300)]
send(junk + good)
check("malformed datagrams ignored", v.frame() == (W, H, c))
random.Random(4).shuffle(ps := packets(4, a))
send(ps)
check("datagrams out of order", v.frame() == (W, H, a))
send(packets(4, b))
check("repeat of a finished frame ignored", v.frame(1.5) is None)
send(packets(2, b) + packets(5, c))
check("older frame dropped", v.frame() == (W, H, c))
send(packets(500, a)); v.frame()
send(packets(0, b))
check("engine restart (number jumps back)", v.frame() == (W, H, b))
send(packets(2**31, a)); v.frame(1)
got = []
for n, p in ((2**32 - 2, a), (2**32 - 1, b), (2**32, c), (2**32 + 1, a)):
    send(packets(n, p))
    got.append(v.frame(1) == (W, H, p))
check("frame number wraps round", got == [True] * 4, got)
e = picture(5, 64, 64)
send(packets(10, e, 64, 64, 7))
check("size follows the header", v.frame() == (64, 64, e))
v.close()
time.sleep(2.5)
v = Viewer()
time.sleep(0.2)
send(packets(11, e, 64, 64, 7))
check("next viewer gets frames too", v.frame() == (64, 64, e))
more = [Viewer() for _ in range(4)]
got = [x.status for x in more]
check("fifth viewer refused", got == [101, 101, 101, 503], got)
for x in more + [v]:
    x.close()
time.sleep(1.3)
check("frames refused to another website's WebSocket", [Viewer(origin=o).status for o in ("http://evil.example", "null", "")] == [403] * 3)
v = [Viewer() for _ in range(4)]
check("WebSocket handshake", all(x.status == 101 and x.accepted for x in v))
for x in v:
    x.s.sendall(b"\x88\x80abcd")  # goodbye, as a browser sends it; the connection itself stays open
time.sleep(1.3)
got = [Viewer(plain=True) for _ in range(4)]
check("a goodbye frees the place at once", [x.status for x in got] == [200] * 4)
time.sleep(0.2)
big = picture(6, 300, 100)
send(packets(12, big, 300, 100, 1))
check("plain stream gives the same frames, also big ones", [x.frame() for x in got] == [(300, 100, big)] * 4)
for x in v + got:
    x.s.close(); x.f.close()
time.sleep(1.3)
v = Viewer()
time.sleep(0.2)
send(packets(13, big, 300, 100, 1))
check("big frame in one WebSocket message", v.frame() == (300, 100, big))
v.close()


# Falling behind: every frame carries its number, so its age is known
def ages(rate=None, pause=0, seconds=4, **how):
    """Ages in ms of the frames a viewer gets that reads rate bytes a second, or first stops reading for a while."""
    time.sleep(1.3)
    x, sent, out, start, n, got = Viewer(**how), {}, [], time.time(), 0, 0
    x.s.settimeout(0.005)
    data = b""
    while time.time() - start < pause + seconds:
        if time.time() - start >= n / 60:
            n += 1
            sent[n] = time.time()
            send(packets(20000 + n, struct.pack("<I", n) + bytes(W * H * 3 - 4)))
        if time.time() - start < pause or rate and got > rate * (time.time() - start):
            time.sleep(0.001)
            continue
        try:
            d = x.s.recv(4096 if rate else 65536)
        except TimeoutError:
            continue
        got += len(d)
        data += d
        while len(data) >= (skip := 4) + 4 + W * H * 3 or data[:2] == b"\x82\x04" and len(data) >= 6:
            if data[1] == 4:  # keep-alive
                data = data[6:]
                continue
            number = struct.unpack("<I", data[skip + 4:skip + 8])[0]
            out.append((time.time() - start - pause, 1000 * (time.time() - sent[number])))
            data = data[skip + 4 + W * H * 3:]
    x.close()
    return out


got = [a for _, a in ages(seconds=3)]
check("a normal viewer gets frames at once", len(got) > 170 and sorted(got)[len(got) // 2] < 10, f"median {sorted(got)[len(got) // 2]:.1f} ms")
got = [a for t, a in ages(rate=400e3, seconds=6, receive=8192) if t > 3]
check("a slow connection skips frames instead of falling behind", len(got) > 60 and max(got) < 250, f"oldest {max(got):.0f} ms, {len(got) / 3:.0f} fps")
got = ages(pause=4, seconds=1)
fresh = next((t for t, a in got if a < 50), 9)
check("after a pause the newest frame is there at once", fresh < 0.1, f"first frame {got[0][1]:.0f} ms old, a fresh one {1000 * fresh:.0f} ms later, {sum(a >= 50 for _, a in got)} old ones before it")

# Load at 60 frames a second
pid = server.pid


def cpu():
    f = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
    return (int(f[11]) + int(f[12])) / 100


def memory():
    return int(Path(f"/proc/{pid}/status").read_text().split("VmRSS:")[1].split()[0]) / 1024


def load(viewers, seconds=10):
    time.sleep(2.5)  # let old viewers go
    vs, n, seen = [Viewer() for _ in range(viewers)], 0, 0
    start, used = time.time(), cpu()
    frames = [packets(0, picture(i)) for i in range(4)]
    while time.time() - start < seconds:
        n += 1
        send([p[:4] + struct.pack("<I", 1000 + n) + p[8:] for p in frames[n % 4]])
        seen += sum(x.frame() is not None for x in vs)
        time.sleep(max(0, start + n / 60 - time.time()))
    took = time.time() - start
    result = 100 * (cpu() - used) / took
    print(f"     {viewers} viewer(s): {result:.1f}% of one core, {memory():.0f} MB, sent {n / took:.0f} fps, seen {seen / took:.0f}")
    for x in vs:
        x.close()
    return seen >= n * viewers * 0.98


check("60 fps with nobody watching", load(0))
check("60 fps with one viewer", load(1))
server.terminate()
print("ALL PASSED" if not bad else f"{bad} FAILED")
