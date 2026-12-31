#!/usr/bin/env python3
"""Runs the built engine for about a minute on made-up music, with stand-ins for the hardware.

  python3 tests/run.py                (after build.sh; needs numpy)
  python3 tests/run.py --cpu-model    (after cpu-model/build.sh too: with the model for the processor)

Checks: microphone, line input taking over and letting go, quiet room going dark, and the
link to the separation model with a stand-in for it: gray bars until it answers, a crash, a restart
and six stems. A busy or slow PC can fail on timing alone.
"""
import json, os, signal, socket, subprocess, sys, tempfile, time
from pathlib import Path
if len(sys.argv) != 4: import numpy as np  # the player must start quickly
ROOT = Path(__file__).resolve().parent.parent
CPU = "--cpu-model" in sys.argv
PORT = 5032 if CPU else 5031

def music(seconds, rate):
    t = np.arange(int(seconds * rate)) / rate; rng = np.random.default_rng(1)
    beat = t % .5; kick = np.sin(2 * np.pi * (50 * beat + 4 * (1 - np.exp(-beat * 30)))) * np.exp(-beat * 9)
    note = 55 * 2 ** (np.array([0, 3, 5, 7])[(t // 1).astype(int) % 4] / 12)
    phase = 2 * np.pi * np.cumsum(note) / rate
    chord = sum(np.sin(phase * k) / k for k in (4, 5, 6, 8)) * .3
    hat = rng.normal(size=len(t)) * np.exp(-((t + .25) % .5) * 60) * .3
    x = .3 * (kick + .7 * np.sin(phase) + chord + hat)
    return np.stack([x, x * .9 + .03 * chord], 1)

def recording(path, mic, gain, on, off, seconds=60):
    """Writes 24-bit 48 kHz like the microphone, or float 44.1 kHz. Music from `on` to `off` seconds."""
    rate = 48000 if mic else 44100
    x = music(seconds, rate) * gain; t = np.arange(len(x)) / rate
    x[(t < on) | (t >= off)] = 0; x += np.random.default_rng(2).normal(0, 1e-5, x.shape)
    if mic: path.write_bytes((np.clip(x, -1, 1) * 8388607).astype("<i4").view("u1").reshape(-1, 4)[:, :3].tobytes())
    else: path.write_bytes(x.astype("<f4").tobytes())

def play(path, frame, rate):
    """Plays a file into the engine at the right speed. Starts fast: the engine gives up on slow devices."""
    raw = open(path, "rb").read(); start = time.monotonic(); out = sys.stdout.buffer
    try:
        for i in range(0, len(raw), 128 * frame):
            out.write(raw[i:i + 128 * frame]); out.flush()
            wait = start + i / frame / rate - time.monotonic()
            if wait > 0: time.sleep(wait)
    except BrokenPipeError: os._exit(0)

def main():
    me, py = Path(__file__).resolve(), sys.executable
    with tempfile.TemporaryDirectory(dir="/dev/shm") as d:  # in memory like on the Orin: a slow disk would stall the engine
        d = Path(d); cfg, status, big = d / "config.json", d / "status.json", d / "big"
        def settings(**k):
            (d / "new").write_text(json.dumps({"source": "auto", "brightness": 1.0, **k})); (d / "new").rename(cfg)
        def helper():
            if CPU: return subprocess.Popen([ROOT / "build/cpu_model", ROOT / "cpu-model/native/network.dat", ROOT / "cpu-model/native/head.dat", "--big", big])
            return subprocess.Popen([py, ROOT / "engine/big_model.py", big], env={**os.environ, "BIG_FAKE": ".12", "OMP_NUM_THREADS": "1"}, preexec_fn=lambda: os.nice(10))
        recording(d / "mic", True, .05, 0, 60); recording(d / "line", False, .3, 6, 11)
        settings()
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); sock.bind(("127.0.0.1", PORT)); sock.settimeout(.2)
        engine = subprocess.Popen([ROOT / "build/engine",
            "--mic-command", f"exec {py} -S {me} {d}/mic 6 48000", "--line-command", f"exec {py} -S {me} {d}/line 8 44100",
            "--config", cfg, "--status", status, "--big", big, "--port", str(PORT), "--seconds", "50"], stdout=subprocess.PIPE, text=True)
        worker = None
        def start_model():
            nonlocal worker
            worker = helper()
        start, image, seen, fails = time.monotonic(), np.zeros((32, 128, 3), "u1"), {}, []
        plan = {15: lambda: settings(source="mic"), 18: lambda: settings(source="line"), 6: start_model, 23: lambda: settings(source="mic"),
                34: lambda: worker.send_signal(signal.SIGKILL), 38: start_model, 44: lambda: settings(source="mic", model="accurate_6")}
        second = 0
        while engine.poll() is None:
            try:
                p = sock.recv(2000); y, w = p[8] | p[9] << 8, p[10] | p[11] << 8; rows = (len(p) - 16) // (3 * w)
                image[y:y + rows] = np.frombuffer(p[16:], "u1").reshape(rows, w, 3)
            except TimeoutError: pass
            if time.monotonic() - start < second + 1: continue
            second += 1
            if second in plan: plan[second]()
            if status.exists():
                s = json.loads(status.read_text()); seen[second] = {**s, "lit": int((image.max(2) > 20).sum()),
                                "color": int((np.ptp(image.astype(int), 2) > 20).sum())}
                print(f"{second:3d} s  {s['source']:5s} {s['model']:10s} {s['delay_ms']:4d} ms late, {s['fps']:.0f} fps, late blocks {s['late_blocks']}, lit pixels {seen[second]['lit']}, colored {seen[second]['color']}")
        if worker: worker.kill()
        text = engine.stdout.read(); print(text)
    def check(name, ok): print("ok  " if ok else "FAIL", name); fails.append(name) if not ok else None
    check("the microphone plays first", seen[5]["source"] == "mic" and seen[5]["lit"] > 200)
    check("music on the line input takes over", seen[10]["source"] == "line" and seen[10]["lit"] > 200)
    check("a quiet line input goes dark", seen[21]["lit"] < 60)
    check("gray bars before the model answers", seen[5]["model"] == "loading" and seen[5]["color"] == 0)
    check("the model takes over, in color", seen[33]["model"] == "accurate" and (seen[33]["delay_ms"] > 200) != CPU and seen[33]["color"] > 100)
    check("gray again after a crash", seen[37]["model"] == "loading" and seen[37]["color"] == 0 and seen[37]["lit"] > 200)
    check("the model comes back", seen[43]["model"] == "accurate")
    check("six stems", seen[49]["model"] == "accurate_6" and len(seen[49]["stems"]) == 6)
    late = seen[33]["late_blocks"]
    check(f"no sound missed by the model ({late} blocks of 128 samples; 0 on the Orin)", late < 60)
    sys.exit(bool(fails))

if __name__ == "__main__":
    if len(sys.argv) == 4: play(sys.argv[1], int(sys.argv[2]), int(sys.argv[3]))
    else: main()
