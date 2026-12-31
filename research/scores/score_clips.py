"""Right-color score of the live model: score_clips.py SEPARATE NET HEAD BANDS_TOOL CLIPS_DIR

Of the lit cells (60 frames a second x 128 bands, within 45 dB of the loudest) where one true stem
holds over 60% of the energy, how many does the model give to that stem? Needs numpy and ffmpeg.
"""
import subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import numpy as np
SEP, NET, HEAD, TOOL, CLIPS = sys.argv[1:]
def load(p, s):
    return np.frombuffer(subprocess.run(["ffmpeg", "-v", "error", "-i", str(p), "-map", f"0:{s}", "-f", "f32le", "-"], capture_output=True, check=True).stdout, "<f4").reshape(-1, 2)
def bank(x):  # samples x stems x 2 at 44.1 kHz -> frames x stems x 128 bands
    q = subprocess.run([TOOL, "128", str(x.shape[1] * 2), "5"], input=np.ascontiguousarray(x.reshape(len(x), -1), "<f4").tobytes(), capture_output=True, check=True).stdout
    return np.frombuffer(q, "<f4").reshape(-1, x.shape[1], 2, 128).sum(2)
def separate(x):  # stereo at 44.1 kHz -> drums, bass, vocals, other, with the model's 127-sample delay removed
    return np.frombuffer(subprocess.run([SEP, NET, HEAD], input=np.ascontiguousarray(x, "<f4").tobytes(), capture_output=True, check=True).stdout, "<f4").reshape(-1, 4, 2)[127:]
def tally(true, guess):
    T, E = bank(true), bank(guess)
    n = min(len(T), len(E))
    T, E = T[:n], np.concatenate([E[:1], E[:n - 1]])  # drawn one frame late
    total = T.sum(1); S = T / (total[:, None] + 1e-20)
    clear = (total > total.max() * 10 ** -4.5) & (S.max(1) > .6)
    clear[:60] = 0  # skip the first second
    C = np.zeros((4, 4))
    np.add.at(C, (S.argmax(1)[clear], E.argmax(1)[clear]), 1)
    return C
def one(p):
    true = np.stack([load(p, s) for s in (1, 2, 4, 3)], 1)  # file order: mix, drums, bass, other, vocals
    return tally(true, separate(load(p, 0)))
with ThreadPoolExecutor(4) as ex: C = sum(ex.map(one, sorted(Path(CLIPS).glob("*.mp4"))))
r = np.diag(C) / C.sum(1)
print(f"{np.trace(C) / C.sum():.3f}  drums {r[0]:.2f} bass {r[1]:.2f} vocals {r[2]:.2f} other {r[3]:.2f}")
