#!/usr/bin/env python3
"""HTDemucs with the whole display delayed: right colors on clean songs and in a simulated den.

  delayed.py CLIPS BANDS_TOOL [MODEL ...]

Bars and colors are drawn together, late by: sound after the part used + one step + one pass.
Uses the first CLIP seconds (default 12) of each clip. Runs back to back like live use: pass times are measured first and set the step.
"""
import os, subprocess, sys, time
from pathlib import Path
import numpy as np, torch
SR, FRAME = 44100, 735
DEV = "cuda" if torch.cuda.is_available() else "cpu"
def model(name):
    if name.startswith("random"):
        from demucs.htdemucs import HTDemucs
        m = HTDemucs(["drums", "bass", "other", "vocals"] + (["guitar", "piano"] if name.endswith("6") else []), bottom_channels=0)
    elif name.startswith("scnet"):  # scnet:CODE_FOLDER:WEIGHTS, from github.com/starrytong/SCNet (MIT)
        _, code, weights = name.split(":"); sys.path.insert(0, code)
        from scnet.SCNet import SCNet
        m = SCNet(); m.load_state_dict(torch.load(weights, map_location="cpu", weights_only=True))
    else:
        from demucs.pretrained import get_model
        m = get_model(name); m = m.models[0] if hasattr(m, "models") else m
    m.use_train_segment = False
    return m.to(DEV).eval()
@torch.inference_mode()
def run(m, x):  # batch x channels x samples -> batch x all stems x channels x samples
    with torch.autocast(DEV, dtype=torch.float16, enabled=DEV == "cuda"):
        return m(torch.from_numpy(np.ascontiguousarray(x, "f4")).to(DEV)).float().cpu().numpy()
def load(p, s):
    raw = subprocess.run([os.environ.get("FFMPEG", "ffmpeg"), "-v", "error", "-i", str(p), "-map", f"0:{s}", "-ac", "2", "-ar", "44100", "-f", "f32le", "-"], capture_output=True, check=True).stdout
    return np.frombuffer(raw, "<f4").reshape(-1, 2)[:int(float(os.environ.get("CLIP", 12)) * SR) // FRAME * FRAME]
def bank(x):
    q = subprocess.run([TOOL, "128", str(x.shape[1] * 2), "5"], input=np.ascontiguousarray(x.reshape(len(x), -1), "<f4").tobytes(), capture_output=True, check=True).stdout
    return np.frombuffer(q, "<f4").reshape(-1, x.shape[1], 2, 128).sum(2)
# The simulated den: one mic, the room's tone, 0.45 s of echo, noise. G is the tone in dB per octave.
F0 = np.array([31.5, 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000])
G = np.array([17.7, 8.4, 2.9, -1.6, -3.3, -.9, -1.4, 4.3, 6.2, -.7])
def eq(x, g):
    f = np.fft.rfftfreq(len(x), 1 / SR); a = 10 ** (np.interp(np.log(f + 1e-3), np.log(F0), g) / 20)
    return np.fft.irfft(np.fft.rfft(x, axis=0) * a[(...,) + (None,) * (x.ndim - 1)], len(x), axis=0).astype("f4")
_r = np.random.default_rng(5); _t = np.arange(int(.6 * SR)) / SR
_h = _r.normal(size=len(_t)) * 10 ** (-3 * _t / .45); _h[:int(.004 * SR)] = 0; _h *= 1 / np.sqrt((_h ** 2).sum()); _h[0] = 1
def den(T):
    T = eq(np.repeat(T.mean(-1, keepdims=True), 2, -1), G)
    N = 2 ** int(np.ceil(np.log2(len(T) + len(_h))))
    T = np.fft.irfft(np.fft.rfft(T, N, axis=0) * np.fft.rfft(_h, N)[:, None, None], N, axis=0)[:len(T)]
    return (T * 10 ** (-51 / 20) / np.sqrt((T.sum(1).mean(-1) ** 2).mean())).astype("f4")
def noise(n):
    X = np.fft.rfft(np.random.default_rng(1).normal(size=n)); f = np.fft.rfftfreq(n, 1 / SR); X[1:] /= np.sqrt(f[1:]); X[f < 18] = 0
    y = np.fft.irfft(X, n); P = np.abs(np.fft.rfft(y)) ** 2; k = (f > 707) & (f < 1414)
    return np.repeat((y * 10 ** (-92 / 20) / np.sqrt(2 * P[k].sum() / n ** 2))[:, None], 2, 1).astype("f4")
TOOL = sys.argv[2]
songs = sorted(Path(sys.argv[1]).glob("*.mp4"))
if len(songs) > 17: songs = songs[::3]
if "QUICK" in os.environ: songs = songs[:2]
clean = [np.stack([load(p, s) for s in (1, 2, 4, 3)], 1) for p in songs]
rooms = [den(T) for T in clean]
sets = {"clean stereo": (clean, [load(p, 0)[:len(T)] for p, T in zip(songs, clean)]),
        "den mic, tone corrected": (rooms, [eq(T.sum(1) + noise(len(T)), -G) for T in rooms])}
truth = {k: [bank(T) for T in v[0]] for k, v in sets.items()}
for name in sys.argv[3:] or ["htdemucs", "htdemucs_6s"]:
    m = model(name); src = getattr(m, "sources"); order = [src.index(k) for k in ("drums", "bass", "vocals", "other")]
    extra = [i for i in range(len(src)) if i not in order]
    for sec in (1, 2, 4):
        W = int(sec * SR); z = np.random.default_rng(0).normal(0, .1, (1, 2, W))
        for _ in range(4): run(m, z)
        t = []
        for _ in range(20): a = time.perf_counter(); run(m, z); t.append(time.perf_counter() - a)
        t = sorted(t)[18] * 1.1  # a little slack
        step = int(np.ceil(t * SR / FRAME)) * FRAME
        after = [A for A in (0, 3 * FRAME, 6 * FRAME, 12 * FRAME) if A + step <= W]  # sound after the drawn part
        score = {A: {} for A in after}
        for k, (T_, X_) in sets.items():
            C = {A: np.zeros((4, 4)) for A in after}
            for x, true in zip(X_, truth[k]):
                n = len(x); got = {A: np.zeros((n, 4, 2), "f4") for A in after}
                pad = np.pad(x * (.1 / (np.sqrt((x ** 2).mean()) + 1e-9)), ((W, 0), (0, 0)))
                ends = list(range(step, n + 1, step))
                for b in range(0, len(ends), 4):
                    y = run(m, np.stack([pad[e:e + W].T for e in ends[b:b + 4]]))
                    if extra: y[:, order[3]] += y[:, extra].sum(1)
                    for e, o in zip(ends[b:b + 4], y):
                        for A in after:
                            if e - A - step >= 0: got[A][e - A - step:e - A] = o[order][:, :, W - A - step:W - A].transpose(2, 0, 1)
                for A in after:
                    E = bank(got[A]); q = min(len(E), len(true)) - (A + step) // FRAME - 1; T = true[:q]; E = E[:q]
                    s = T.sum(1); S = T / (s[:, None] + 1e-20); c = (s > s.max() * 10 ** -4.5) & (S.max(1) > .6); c[:120] = 0
                    np.add.at(C[A], (S.argmax(1)[c], E.argmax(1)[c]), 1)
            for A in after:
                r = np.diag(C[A]) / C[A].sum(1)
                score[A][k] = f"{k} {np.trace(C[A]) / C[A].sum():.3f} (d {r[0]:.2f} b {r[1]:.2f} v {r[2]:.2f} o {r[3]:.2f})"
        for A in after:
            print(f"{name.split(':')[0]} window {sec} s, pass {1000 * t:.0f} ms, after-sound {A / 44.1:.0f} ms, display {1000 * ((A + step) / SR + t):.0f} ms late:", "  ".join(score[A].values()), flush=True)
