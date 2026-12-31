#!/usr/bin/env python3
"""Score stem separation on MUSDB18 clips: score.py SEPARATE NET HEAD TEST_DIR OUT.json

Reports SDR, and what the display needs: how often the strongest stem in each
lit spectrum cell (64 log bands, 60 frames a second) is the right one.
"""
import json, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import numpy as np
SR, N, HOP, DELAY = 44100, 2048, 735, 127
NAMES = ["drums", "bass", "vocals", "other"]
STREAM = [1, 2, 4, 3]  # MUSDB order is mix, drums, bass, other, vocals
edges = np.geomspace(40, 16000, 65)
f = np.fft.rfftfreq(N, 1 / SR)
W = np.array([(f >= a) & (f < b) if ((f >= a) & (f < b)).any() else np.arange(len(f)) == np.argmin(abs(f - (a * b) ** .5))
              for a, b in zip(edges, edges[1:])], float)

def load(p, s):
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", p, "-map", f"0:{s}", "-f", "f32le", "-"], capture_output=True, check=True).stdout
    return np.frombuffer(raw, "<f4").reshape(-1, 2)

def bands(x):
    k = np.arange((len(x) - N) // HOP) * HOP
    fr = x[k[:, None] + np.arange(N)] * np.hanning(N)[None, :, None]
    return (np.abs(np.fft.rfft(fr, axis=1)) ** 2).sum(2) @ W.T

def one(p):
    mix = load(p, 0); true = np.stack([load(p, s) for s in STREAM], 1)
    out = subprocess.run(sys.argv[1:4], input=mix.tobytes(), capture_output=True, check=True).stdout
    est = np.frombuffer(out, "<f4").reshape(-1, 4, 2)
    n = min(len(est) - DELAY, len(true)); est, true = est[DELAY:DELAY + n], true[:n]
    est, true = est[SR:], true[SR:]  # skip the first second while the model settles
    sdr = [None if (t ** 2).mean() < 1e-7 else float(10 * np.log10((t ** 2).sum() / ((t - e) ** 2).sum()))
           for t, e in zip(true.swapaxes(0, 1).astype(float), est.swapaxes(0, 1).astype(float))]
    return p.name, sdr, np.stack([bands(true[:, s]) for s in range(4)]), np.stack([bands(est[:, s]) for s in range(4)])

with ThreadPoolExecutor(4) as ex:
    songs = list(ex.map(one, sorted(Path(sys.argv[4]).glob("*.mp4"))))
conf = np.zeros((4, 4)); prior = np.zeros((64, 4)); per = {}; err = []; cells = []
for name, sdr, T, E in songs:
    total = T.sum(0); lit = total > total.max() * 1e-5  # within 50 dB of the song's peak cell
    st, se = T / (total + 1e-20), E / (E.sum(0) + 1e-20)
    clear = lit & (st.max(0) > .6)  # one stem really dominates
    t, e = st.argmax(0), se.argmax(0)
    np.add.at(conf, (t[clear], e[clear]), 1)
    b = np.broadcast_to(np.arange(64), t.shape)
    np.add.at(prior, (b[clear], t[clear]), 1)
    err.append(abs(st - se).sum(0)[lit].mean() / 2)
    per[name] = {"sdr": sdr, "right_color": float((t == e)[clear].mean())}
R = {"songs": len(songs), "sdr_median": {n: float(np.median([s[1][i] for s in songs if s[1][i] is not None])) for i, n in enumerate(NAMES)},
     "right_color": float(np.trace(conf) / conf.sum()), "baseline_by_frequency_only": float(prior.max(1).sum() / prior.sum()),
     "right_color_by_true_stem": {n: float(conf[i, i] / conf[i].sum()) for i, n in enumerate(NAMES)},
     "confusion_rows_true": (conf / conf.sum(1, keepdims=True)).round(3).tolist(), "mean_share_error": float(np.mean(err)),
     "worst_songs": sorted(((v["right_color"], k) for k, v in per.items()))[:5], "per_song": per}
json.dump(R, open(sys.argv[5], "w"), indent=1)
print(json.dumps({k: v for k, v in R.items() if k != "per_song"}, indent=1))
