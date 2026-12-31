#!/usr/bin/env python3
"""Spectrum display: admin page, settings and browser preview. Standard library only.

Frames come from the display engine as UDP on 127.0.0.1:5005. Little-endian 16-byte header:
"BS", u8 version 1, u8 format 0 (RGB888), u32 frame, u16 first row, u16 width, u16 height, u16 reserved 0,
then whole rows of 3 bytes per pixel, linear light. Test patterns are drawn in the browser.

There is no password: anyone on the home network can open this page.
"""
import base64, hashlib, ipaddress, json, math, os, re, select, shutil, socket, struct, subprocess, tempfile, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

WEB_PORT = int(os.environ.get("SPECTRUM_WEB_PORT", 8080))
FEED_PORT = int(os.environ.get("SPECTRUM_FEED_PORT", 5005))
CONFIG = Path(os.environ.get("SPECTRUM_CONFIG", "/var/lib/spectrum-web/config.json"))
STATUS_FILES = [Path(os.environ.get("SPECTRUM_STATUS", "/dev/shm/spectrum-status.json")), Path("/dev/shm/spectrum-demo-status.json")]  # engine, demo
MAX_VIEWERS, MAX_CONNECTIONS, MAX_BODY = 4, 32, 4096
MAX_W, MAX_H, HOLD_S = 512, 256, 0.012
SEND_BUFFER = 16384  # bytes a viewer's connection may hold back; Linux doubles it
MODEL_WAIT_S = float(os.environ.get("SPECTRUM_MODEL_WAIT", 60))  # how long the chosen separation may take to start before the page says that it couldn't

# The one list of looks. Add a line here when the engine gains one.
# scale: "full" = one 20 Hz-20 kHz axis, "zones" = one per stem, None = no frequency scale.
LAYOUTS = [
    {"id": "layers", "label": "Layers (see-through)", "scale": "full"},
    {"id": "outline", "label": "Outline", "scale": "full"},
    {"id": "mirror", "label": "Mirror", "scale": "full"},
    {"id": "split", "label": "Split", "scale": "full"},
    {"id": "ridges", "label": "Ridges", "scale": "full"},
    {"id": "flames", "label": "Flames", "scale": "full"},
    {"id": "sparks", "label": "Sparks", "scale": "full"},
    {"id": "blended", "label": "Blended", "scale": "full"},
    {"id": "stacked", "label": "Stacked", "scale": "full"},
    {"id": "retro", "label": "Retro", "scale": "full"},
    {"id": "waterfall", "label": "Waterfall", "scale": "full"},
    {"id": "lanes", "label": "Lanes", "scale": "full"},
    {"id": "sections", "label": "Sections", "scale": "zones"},
]
MODELS = ["accurate", "accurate_6"]  # four or six stems; same names as in the engine
# Ready-made stem colors. Add a line here for another set; the page shows them in this order.
COLOR_SETS = [
    {"id": "clean", "label": "Clean mix", "colors": {"drums": "#FF1048", "bass": "#1830FF", "vocals": "#D818FF", "other": "#70FFF0", "guitar": "#00A8FF", "piano": "#FFA8F0"}},
    {"id": "original", "label": "Original", "colors": {"drums": "#FFB000", "bass": "#2060FF", "vocals": "#FF2D95", "other": "#20E070", "guitar": "#00E0FF", "piano": "#A040FF"}},
]
LINE_MODES = ["live", "max", "slow"]
SOURCES = ["auto", "line", "mic", "file", "demo", "off"]
DEFAULTS = {
    "source": "auto", "model": "accurate", "layout": "layers", "band_width": 1, "bass_width": 5, "brightness": 0.4,
    "fill": 0.25, "total_line": False, "total_line_mode": "live", "total_line_reset": 0,
    "auto_scale": True, "scale_seconds": 10,
    "stem_focus": 50,  # 0 soft to 100 sharp; same default as the engine
    "colors": {"vocals": "#FF2D95", "drums": "#FFB000", "bass": "#2060FF", "other": "#20E070"},
}
# Saved only once accurate_6 is chosen: the engine reads the colors of its extra stems from the settings file.
EXTRA_COLORS = {"guitar": "#00E0FF", "piano": "#A040FF"}
ALL_COLORS = {**DEFAULTS["colors"], **EXTRA_COLORS}
UNITS = ("spectrum-engine", "spectrum-big", "spectrum-demo", "claude-rc", "ssh", "nvpmodel", "orin-clocks", "nvfancontrol")
# These exact commands are also the only ones in /etc/sudoers.d/spectrum-web.
ACTIONS = {
    "reboot": ["/usr/bin/sudo", "-n", "/usr/bin/systemctl", "reboot"],
    "poweroff": ["/usr/bin/sudo", "-n", "/usr/bin/systemctl", "poweroff"],
    "restart-engine": ["/usr/bin/sudo", "-n", "/usr/bin/systemctl", "restart", "spectrum-big.service", "spectrum-engine.service"],
    "restart-web": None,  # exits; systemd starts it again
}
HTML = Path(__file__).with_name("index.html").read_bytes()
HOST = socket.gethostname().lower()
NAMES = {"localhost", HOST, HOST + ".local"}


# ---------- settings ----------
def color(v):
    return isinstance(v, str) and re.fullmatch(r"#[0-9A-Fa-f]{6}", v) is not None


def number(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v)


CHECKS = {
    "source": lambda v: v in SOURCES,
    "model": lambda v: v in MODELS,
    "layout": lambda v: v in [x["id"] for x in LAYOUTS],
    "band_width": lambda v: type(v) is int and v in (1, 2),
    "bass_width": lambda v: number(v) and 2 <= v <= 10,
    "brightness": lambda v: number(v) and 0 <= v <= 1,
    "fill": lambda v: number(v) and 0 <= v <= 1,
    "total_line": lambda v: type(v) is bool,
    "auto_scale": lambda v: type(v) is bool,
    "scale_seconds": lambda v: type(v) is int and 2 <= v <= 60,
    "stem_focus": lambda v: type(v) is int and 0 <= v <= 100,
    "total_line_mode": lambda v: v in LINE_MODES,
    "total_line_reset": lambda v: type(v) is int and 0 <= v < 2**31,
    "colors": lambda v: isinstance(v, dict) and v.keys() <= ALL_COLORS.keys() and all(map(color, v.values())),
}
config_lock = threading.Lock()


def valid(key, value):
    try:
        return CHECKS[key](value)
    except TypeError:  # e.g. an unhashable value
        return False


def load_raw():
    try:
        raw = json.loads(CONFIG.read_text())
        return raw if isinstance(raw, dict) else {}
    except FileNotFoundError:
        return {}
    except ValueError:
        # Keep an unreadable file for a person to look at instead of losing it on the next save.
        shutil.copyfile(CONFIG, CONFIG.with_suffix(".unreadable"))
        return {}


def settings(raw):
    out = {k: raw[k] if k in raw and valid(k, raw[k]) else d for k, d in DEFAULTS.items()}
    # Color by color, so that one bad or unknown entry does not reset the others.
    given = raw["colors"] if isinstance(raw.get("colors"), dict) else {}
    four = {k: given[k] if color(given.get(k)) else d for k, d in DEFAULTS["colors"].items()}
    extra = {k: given[k] for k in EXTRA_COLORS if color(given.get(k))}
    # Guitar and piano that are not saved yet come from the set that the other colors belong to, if any.
    fits = [s["colors"] for s in COLOR_SETS if all(s["colors"][k].upper() == v.upper() for k, v in {**four, **extra}.items())]
    out["colors"] = {**four, **{k: (fits or [EXTRA_COLORS])[0][k] for k in EXTRA_COLORS}, **extra}
    return out


def save(change):
    """Merge known, valid keys into the file. Keys we do not know stay as they are."""
    if not isinstance(change, dict) or not change:
        raise ValueError("expected an object with settings")
    for key, value in change.items():
        if key not in CHECKS or not valid(key, value):
            raise ValueError(f"invalid setting: {key[:40]}")
    with config_lock:
        raw = load_raw()
        old = {**(raw["colors"] if isinstance(raw.get("colors"), dict) else {}), **change.get("colors", {})}
        now = settings({**raw, "colors": old})
        new = {**raw, **now, **change}
        extra = new["model"] == "accurate_6"
        new["colors"] = {**old, **{k: v for k, v in now["colors"].items() if k in DEFAULTS["colors"] or k in old or extra}}
        fd, tmp = tempfile.mkstemp(dir=CONFIG.parent, prefix=".config-")
        try:
            with os.fdopen(fd, "w") as f:
                json.dump(new, f, indent=2)
                f.write("\n")
                f.flush()
                os.fsync(f.fileno())
            os.chmod(tmp, 0o644)
            os.replace(tmp, CONFIG)
        except BaseException:
            os.unlink(tmp)
            raise
        if "model" in change:
            waiting.clear()  # a new choice gets the full time to start
        return settings(new)


# ---------- frames from the engine ----------
class Feed:
    """Puts UDP datagrams together into frames. Reads the socket only while someone is watching."""

    def __init__(self):
        self.cond = threading.Condition()
        self.viewers = 0
        self.frame, self.serial, self.at = None, 0, 0.0  # (width, height, bytes), count, when
        self.number = None
        self.canvas, self.size, self.rows, self.deadline = None, None, set(), None

    def show(self):
        with self.cond:
            self.frame = (*self.size, bytes(self.canvas))
            self.serial += 1
            self.at = time.monotonic()
            self.cond.notify_all()
        self.deadline = None

    def packet(self, data, now):
        if len(data) < 19:
            return False
        magic, version, fmt, number, first, w, h, reserved = struct.unpack_from("<2sBBIHHHH", data)
        body = len(data) - 16
        if (magic, version, fmt, reserved) != (b"BS", 1, 0, 0) or not (1 <= w <= MAX_W and 1 <= h <= MAX_H):
            return False
        if body % (w * 3) or first + body // (w * 3) > h:
            return False
        if self.number is not None and number != self.number:
            behind = (self.number - number) & 0xFFFFFFFF
            if behind <= 60:
                return False  # late packet of an older frame
        elif len(self.rows) == h and self.size == (w, h):
            return False  # repeat of a finished frame
        if number != self.number or self.size != (w, h):
            if self.deadline is not None:
                self.show()  # the previous frame lost packets; show what arrived
            if self.size != (w, h):
                self.size, self.canvas = (w, h), bytearray(w * h * 3)
            self.number, self.rows, self.deadline = number, set(), now + HOLD_S
        self.canvas[first * w * 3:first * w * 3 + body] = data[16:]
        self.rows.update(range(first, first + body // (w * 3)))
        if len(self.rows) == h:
            self.show()
        elif self.deadline is None:
            self.deadline = now + HOLD_S
        return True

    def run(self):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 18)
        sock.bind(("127.0.0.1", FEED_PORT))
        while True:
            if not self.viewers:
                with self.cond:
                    self.cond.wait_for(lambda: self.viewers)
                sock.setblocking(False)
                try:
                    while True:
                        sock.recv(65535)  # throw away what queued up while nobody watched
                except BlockingIOError:
                    pass
                self.number, self.rows, self.deadline = None, set(), None
            wait = 1.0 if self.deadline is None else self.deadline - time.monotonic()
            if wait <= 0:
                self.show()
                continue
            sock.settimeout(wait)
            try:
                data = sock.recv(65535)
            except TimeoutError:
                continue
            self.packet(data, time.monotonic())


feed = Feed()


# ---------- status ----------
cache, cache_lock = {}, threading.RLock()  # re-entrant: machine() uses cached() inside


def cached(seconds, name, make):
    with cache_lock:
        at, value = cache.get(name, (-1e9, None))
        if time.monotonic() - at >= seconds:
            value = make()
            cache[name] = (time.monotonic(), value)
        return value


def run(*cmd):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, timeout=5).stdout.strip()
    except (OSError, subprocess.TimeoutExpired):
        return ""


def read(path):
    try:
        return Path(path).read_text().strip()
    except OSError:
        return ""


def reading(pattern, divide=1):
    values = [int(t) for p in Path("/sys").glob(pattern) if (t := read(p)).lstrip("-").isdigit()]
    return max(values) / divide if values else None


def report(path):
    try:
        with path.open("rb") as f:
            raw = json.loads(f.read(4096))
        if not number(raw["time"]) or abs(time.time() - raw["time"]) > 3:
            return None
        out = {k: raw[k] for k in ("fps", "late_blocks", "level_db", "peak_db", "delay_ms", "pass_ms", "filled_blocks") if number(raw.get(k))}
        out["source"] = str(raw.get("source", ""))[:20]
        if isinstance(raw.get("model"), str):
            out["model"] = raw["model"][:20]  # what really runs, or "loading" or "failed"
        out["resting"] = raw.get("resting") is True
        if isinstance(raw.get("stems"), list):
            out["stems"] = len(raw["stems"])
        return raw["time"], out
    except (OSError, ValueError, KeyError, TypeError):
        return None


def engine():
    """The newer of the engine's and the demo's status; the engine wins a tie. None if neither is running."""
    found = [r for r in map(report, STATUS_FILES) if r]
    now = max(found, key=lambda r: r[0])[1] if found else None
    state = model_state(now)
    if state:
        now["model_state"] = state
    if state == "ok" and "delay_ms" in now:
        last["delay_ms"] = now["delay_ms"]
    return now


last = {}  # delay_ms while the separation last ran
waiting = {}  # the chosen separation that is not running yet: since when


def model_state(now):
    """ok, resting, loading or failed. None while no sound is being separated, because the engine rests the model then."""
    with config_lock:
        if not now or "model" not in now or now["source"] not in ("line", "mic", "file"):
            waiting.clear()
            return None
        if now["model"] == "failed":
            return "failed"  # the engine's own verdict; it keeps trying
        if now["resting"]:
            waiting.clear()  # nothing loads in silence; the wait starts when sound returns
            return "resting"
        chosen = settings(load_raw())["model"]
        if now["model"] == chosen:
            waiting.clear()
            return "ok"
        if chosen not in waiting:
            waiting.clear()
            waiting[chosen] = time.monotonic()
        return "failed" if time.monotonic() - waiting[chosen] >= MODEL_WAIT_S else "loading"


def machine():
    mem = {k: int(v) for k, v in re.findall(r"^(\w+):\s+(\d+)", read("/proc/meminfo"), re.M)}
    disk = shutil.disk_usage("/")
    units = cached(5, "units", lambda: run("systemctl", "is-active", *(u + ".service" for u in UNITS)).splitlines())
    mode = cached(60, "mode", lambda: (run("nvpmodel", "-q").splitlines() or ["unknown"])[0].replace("NV Power Mode: ", ""))
    return {
        "host": socket.gethostname(), "uptime_s": int(float(read("/proc/uptime").split()[0])),
        "load": os.getloadavg()[0], "cores": os.sysconf("SC_NPROCESSORS_ONLN"),
        "mem_used_mb": (mem["MemTotal"] - mem["MemAvailable"]) // 1024, "mem_total_mb": mem["MemTotal"] // 1024,
        "disk_free_gb": disk.free // 10**9,
        "temp_c": reading("class/thermal/thermal_zone*/temp", 1000),
        "gpu_load_pct": reading("devices/platform/gpu.0/load", 10),
        "gpu_mhz": reading("devices/platform/17000000.gpu/devfreq_dev/cur_freq", 10**6),
        "cpu_mhz": reading("devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", 1000),
        "fan_rpm": reading("class/hwmon/hwmon*/rpm"),
        "power_mode": mode, "units": dict(zip(UNITS, units)),
    }


# ---------- web ----------
class Handler(BaseHTTPRequestHandler):
    server_version, sys_version, timeout = "spectrum", "", 10

    def log_message(self, *args):
        pass

    def allowed(self, page=False):
        """Home network only, under our own names, and not from another website (which may link to the page)."""
        host = re.sub(r":\d+$", "", self.headers.get("Host", "")).lower()
        try:
            ipaddress.ip_address(host.strip("[]"))
            known = True
        except ValueError:
            known = host in NAMES
        return (known and ipaddress.ip_address(self.client_address[0]).is_private
                and (page or self.headers.get("Sec-Fetch-Site", "none") in ("none", "same-origin")))

    def send(self, code, body, kind="application/json"):
        body = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        for k, v in (("Content-Type", kind), ("Content-Length", len(body)), ("Cache-Control", "no-store"),
                     ("X-Frame-Options", "DENY"), ("X-Content-Type-Options", "nosniff"), ("Referrer-Policy", "no-referrer"),
                     ("Content-Security-Policy", "default-src 'self'; connect-src 'self' ws:; script-src 'unsafe-inline'; style-src 'unsafe-inline'")):
            self.send_header(k, str(v))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = self.path.split("?")[0]
        if not self.allowed(page=path == "/"):
            return self.send(403, {"error": "refused"})
        if path == "/":
            return self.send(200, HTML, "text/html; charset=utf-8")
        if path == "/api/status":
            return self.send(200, {"machine": cached(2, "machine", machine), "engine": engine(), "last_delay_ms": last.get("delay_ms")})
        if path == "/api/settings":
            with config_lock:
                now = settings(load_raw())
            return self.send(200, {"settings": now, "layouts": LAYOUTS, "sources": SOURCES, "models": MODELS, "color_sets": COLOR_SETS})
        if path == "/api/frames":
            return self.frames()
        self.send(404, {"error": "not found"})

    def do_POST(self):
        origin = self.headers.get("Origin", "")
        if not self.allowed() or self.headers.get("X-Spectrum") != "1" or origin.lower() != "http://" + self.headers["Host"].lower():
            return self.send(403, {"error": "refused"})
        length = self.headers.get("Content-Length", "")
        if not re.fullmatch(r"\d{1,9}", length):
            return self.send(411, {"error": "length required"})
        if int(length) > MAX_BODY:
            return self.send(413, {"error": "too large"})
        body = self.rfile.read(int(length))
        if self.path == "/api/settings":
            try:
                return self.send(200, {"settings": save(json.loads(body))})
            except (ValueError, RecursionError) as e:
                return self.send(400, {"error": str(e)[:100]})
            except OSError:
                return self.send(500, {"error": "could not save the settings"})
        name = self.path.removeprefix("/api/action/")
        if self.path != "/api/action/" + name or name not in ACTIONS:
            return self.send(404, {"error": "unknown action"})
        if ACTIONS[name] is None:
            self.send(202, {"ok": True})
            self.wfile.flush()
            os._exit(1)  # systemd starts it again
        done = subprocess.run(ACTIONS[name], capture_output=True, timeout=30)
        self.send(202 if done.returncode == 0 else 500, {"ok": done.returncode == 0})

    def frames(self):
        """Endless frames: u16 width, u16 height, then width*height*3 bytes. 0x0 is a keep-alive.

        The page asks for a WebSocket, one message a frame. Plain GET gives the same bytes in one stream, for scripts;
        some browsers hold back the end of a frame there until the next one comes."""
        key = self.headers.get("Sec-WebSocket-Key") if self.headers.get("Upgrade", "").lower() == "websocket" else None
        # Browsers let any website open a WebSocket, so this one must come from our own page.
        if key and self.headers.get("Origin", "").lower() != "http://" + self.headers["Host"].lower():
            return self.send(403, {"error": "refused"})
        with feed.cond:
            if feed.viewers >= MAX_VIEWERS:
                full = True
            else:
                full = False
                feed.viewers += 1
                feed.cond.notify_all()
                serial = feed.serial
        if full:
            return self.send(503, {"error": "too many viewers"})
        try:
            # Send each frame at once, and let only about two wait inside the system. A slow connection then skips
            # frames; with the usual buffers it would show every frame, seconds late.
            self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            self.connection.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, SEND_BUFFER)
            if key:
                self.protocol_version = "HTTP/1.1"
                self.send_response(101)
                self.send_header("Upgrade", "websocket")
                self.send_header("Connection", "Upgrade")
                self.send_header("Sec-WebSocket-Accept", base64.b64encode(
                    hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode())
            else:
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Cache-Control", "no-store")
            self.end_headers()
            while True:
                with feed.cond:
                    feed.cond.wait_for(lambda: feed.serial != serial, timeout=1)
                    new, serial, frame = feed.serial != serial, feed.serial, feed.frame
                body = struct.pack("<HH", frame[0], frame[1]) + frame[2] if new else b"\0\0\0\0"
                if key:  # one unmasked binary message
                    n = len(body)
                    body = (struct.pack(">BB", 130, n) if n < 126 else struct.pack(">BBH", 130, 126, n) if n < 65536
                            else struct.pack(">BBQ", 130, 127, n)) + body
                self.wfile.write(body)
                if select.select([self.connection], [], [], 0)[0]:
                    said = self.connection.recv(4096)
                    if not said or key and said[0] & 15 == 8:  # hung up, or a WebSocket goodbye
                        break
        except OSError:
            pass  # viewer left
        finally:
            with feed.cond:
                feed.viewers -= 1


class Server(ThreadingHTTPServer):
    daemon_threads, request_queue_size = True, 16
    slots = threading.BoundedSemaphore(MAX_CONNECTIONS)

    def process_request(self, request, address):
        if not self.slots.acquire(blocking=False):
            return self.shutdown_request(request)
        super().process_request(request, address)

    def process_request_thread(self, request, address):
        try:
            super().process_request_thread(request, address)
        finally:
            self.slots.release()

    def handle_error(self, request, address):
        pass  # dropped connections are normal


if __name__ == "__main__":
    if not CONFIG.exists():
        save(DEFAULTS)
    threading.Thread(target=feed.run, daemon=True).start()
    Server(("0.0.0.0", WEB_PORT), Handler).serve_forever()
