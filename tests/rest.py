#!/usr/bin/env python3
"""The model rests in a silent room and wakes before the picture needs it. Takes 32 seconds.

  python3 tests/rest.py        (after build.sh; needs numpy)
"""
import json, os, socket, subprocess, sys, tempfile, time
from pathlib import Path
import numpy as np
sys.path.insert(0, str(Path(__file__).resolve().parent))
import run
PORT = 5033

def main():
    py, player, fails = sys.executable, Path(run.__file__).resolve(), []
    with tempfile.TemporaryDirectory(dir="/dev/shm") as d:  # in memory like on the Orin: a slow disk would stall the engine
        d = Path(d); cfg, status, big = d / "config.json", d / "status.json", d / "big"
        cfg.write_text(json.dumps({"source": "mic", "brightness": 1.0}))
        x = d / "mic"; run.recording(x, True, .05, 0, 6, 32)
        raw = np.fromfile(x, "u1"); y = d / "again"; run.recording(y, True, .05, 24, 32, 32)
        at = 24 * 48000 * 6; raw[at:] = np.fromfile(y, "u1")[at:]; raw.tofile(x)  # music, 18 s of silence, music
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); sock.bind(("127.0.0.1", PORT)); sock.settimeout(.2)
        engine = subprocess.Popen([run.ROOT / "build/engine", "--mic-command", f"exec {py} -S {player} {x} 6 48000",
            "--config", cfg, "--status", status, "--big", big, "--port", str(PORT), "--seconds", "31"], stdout=subprocess.PIPE, text=True)
        worker = subprocess.Popen([py, run.ROOT / "engine/big_model.py", big], env={**os.environ, "BIG_FAKE": ".11", "OMP_NUM_THREADS": "1"}, preexec_fn=lambda: os.nice(10))
        image, start, second, seen, gray, lit = np.zeros((32, 128, 3), "u1"), time.monotonic(), 0, {}, 0, 0
        while engine.poll() is None:
            try:
                p = sock.recv(2000); row, w = p[8] | p[9] << 8, p[10] | p[11] << 8; rows = (len(p) - 16) // (3 * w)
                image[row:row + rows] = np.frombuffer(p[16:], "u1").reshape(rows, w, 3)
                if time.monotonic() - start > 20 and row + rows == 32 and (n := (image.max(2) > 30).sum()) > 30:
                    lit += 1; gray += (np.ptp(image.astype(int), 2) > 20).sum() < n / 2
            except TimeoutError: pass
            if time.monotonic() - start < second + 1: continue
            second += 1
            if status.exists():
                answered = int(np.fromfile(big, "i8", 16 + 1024 + 512)[16 + 1024:].max())
                seen[second] = {**json.loads(status.read_text()), "answered": answered}
                print(second, {k: seen[second][k] for k in ("model", "resting", "late_blocks", "delay_ms", "level_db", "answered")})
        worker.kill()
    def check(name, ok): print("ok  " if ok else "FAIL", name); fails.append(name) if not ok else None
    check("works while music plays", not seen[5]["resting"] and seen[5]["model"] == "accurate")
    check("rests in silence, still loaded", seen[24]["resting"] and seen[24]["model"] == "accurate" and seen[24]["answered"] == seen[23]["answered"])
    check("wakes for music", not seen[28]["resting"] and seen[28]["answered"] > seen[24]["answered"])
    check(f"in color from the first bars ({gray} of {lit} frames gray)", lit > 200 and gray == 0)
    check("nothing missed", seen[30]["late_blocks"] <= seen[5]["late_blocks"] + 5)
    sys.exit(bool(fails))

if __name__ == "__main__": main()
