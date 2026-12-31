#!/usr/bin/env python3
"""HTDemucs on the Orin's GPU: speed, and how right the colors are at the moment they show.

  gpu_demucs.py time  MODEL...                      time one pass for several window lengths
  gpu_demucs.py score MODEL WINDOW PASS_S CLIPS SEPARATE NET HEAD BANDS_TOOL

MODEL is htdemucs or htdemucs_6s, or random4 / random6 for a dry run without weights.
PASS_S is the measured time of one pass in seconds. It sets how often the model can run and
how old its answer is when drawn. Scores need the MUSDB18 test clips folder in CLIPS.
"""
import os, subprocess, sys, time
from pathlib import Path
import numpy as np
import torch

SR, FRAME = 44100, 735
DEV = "cuda" if torch.cuda.is_available() else "cpu"
HALF = DEV == "cuda"

def model(name):
    if name.startswith("random"):
        from demucs.htdemucs import HTDemucs
        extra = ["guitar", "piano"] if name.endswith("6") else []
        m = HTDemucs(["drums", "bass", "other", "vocals"] + extra, bottom_channels=0 if extra else 512)
    else:
        from demucs.pretrained import get_model
        m = get_model(name)
        m = m.models[0] if hasattr(m, "models") else m
    m.use_train_segment = False
    return m.to(DEV).eval()

@torch.inference_mode()
def run(m, x):  # x: channels x samples, numpy
    t = torch.from_numpy(np.ascontiguousarray(x)).to(DEV)[None]
    with torch.autocast(DEV, dtype=torch.float16, enabled=HALF):
        y = m(t)[0]
    y = y.float().cpu().numpy()  # stems x channels x samples
    order = [m.sources.index(k) for k in ("drums", "bass", "vocals", "other")]
    extra = [i for i in range(len(m.sources)) if i not in order]
    out = y[order]
    if extra:
        out[3] = out[3] + y[extra].sum(0)
    return out

def timing(names):
    for name in names:
        m = model(name)
        for sec in (1, 2, 4, 7.8):
            x = np.random.default_rng(0).normal(0, .1, (2, int(sec * SR))).astype("f4")
            for _ in range(3): run(m, x)
            t = []
            for _ in range(20):
                a = time.perf_counter(); run(m, x); t.append(time.perf_counter() - a)
            t = np.sort(t)
            mem = torch.cuda.max_memory_allocated() / 2**20 if DEV == "cuda" else 0
            print(f"{name} window {sec} s: median {t[10]*1000:.0f} ms, worst {t[-1]*1000:.0f} ms, GPU memory {mem:.0f} MB", flush=True)

def load(p, s):
    raw = subprocess.run([os.environ.get("FFMPEG", "ffmpeg"), "-v", "error", "-i", str(p), "-map", f"0:{s}", "-ac", "2", "-ar", "44100", "-f", "f32le", "-"], capture_output=True, check=True).stdout
    return np.frombuffer(raw, "<f4").reshape(-1, 2)

def score(name, window, pass_s, clips, sep, net, head, tool):
    m, W = model(name), int(float(window) * SR)
    pass_s = float(pass_s)
    step = max(FRAME, int(np.ceil(pass_s * SR / FRAME)) * FRAME)  # the model runs back to back
    looks = [0, .1, .25, .5]  # seconds of sound after the part we use; more is cleaner but later
    looks = [L for L in looks if int(L * SR) + step <= W]
    if not looks: sys.exit('One pass takes longer than the window, so it cannot keep up')
    def bank(x):  # samples x stems x 2 -> frames x stems x bands
        q = subprocess.run([tool, "128", str(x.shape[1] * 2), "5"], input=np.ascontiguousarray(x.reshape(len(x), -1), "<f4").tobytes(), capture_output=True, check=True).stdout
        return np.frombuffer(q, "<f4").reshape(-1, x.shape[1], 2, 128).sum(2)
    share = lambda e: e / (e.sum(1, keepdims=True) + 1e-20)
    tally = {}
    for p in sorted(Path(clips).glob("*.mp4"))[::3]:  # 17 of the 50 songs
        mix = load(p, 0)
        true = np.stack([load(p, s) for s in (1, 2, 4, 3)], 1)
        fast = np.frombuffer(subprocess.run([sep, net, head], input=mix.tobytes(), capture_output=True, check=True).stdout, "<f4").reshape(-1, 4, 2)[127:]
        n = min(len(true), len(fast)) // FRAME * FRAME
        parts = {L: np.zeros((n, 4, 2), "f4") for L in looks}
        for end in range(2 * SR // FRAME * FRAME, n + 1, step):
            a = max(0, end - W)
            y = run(m, np.pad(mix[a:end], ((W - (end - a), 0), (0, 0))).T.astype("f4"))
            for L in looks:
                hi = end - int(L * SR) // FRAME * FRAME
                lo = max(0, hi - step)
                parts[L][lo:hi] = y[:, :, W - (end - lo):W - (end - hi) or None].transpose(2, 0, 1)
        T = bank(true[:n]); F = share(bank(fast[:n]))
        total = T.sum(1); lit = total > total.max() * 10 ** -4.5
        S = T / (total[:, None] + 1e-20); clear = lit & (S.max(1) > .6)
        begin = 60 * 3 + 30  # skip the start, where older answers do not exist yet
        want = S.argmax(1)
        def add(key, e):
            c = clear[begin:].copy()
            C = tally.setdefault(key, np.zeros((4, 4)))
            np.add.at(C, (want[begin:][c], e[begin:].argmax(1)[c]), 1)
        late = lambda x, k: np.concatenate([np.repeat(x[:1], k, 0), x[:len(x) - k]]) if k else x
        add("current engine, 1 frame late", late(F, 1))
        for L in looks:
            D = share(bank(parts[L]))
            # Age when drawn: the part we skip, one pass to compute, and on average half a step of waiting.
            age = int(round((L + pass_s + step / SR / 2) * 60))
            add(f"GPU model, {L} s after-sound, if it took no time", D)
            add(f"GPU model, {L} s after-sound, as drawn {age / 60 * 1000:.0f} ms late", late(D, age))
            # Both: the current engine's answer now, corrected by what the GPU model said about that recent sound.
            k = 1 - np.exp(-1 / 60 / .25)
            f, d = late(F, age), late(D, age)
            sf, sd = np.zeros_like(F), np.zeros_like(D); u, v = f[0].copy(), d[0].copy()
            for i in range(len(f)):
                u += k * (f[i] - u); v += k * (d[i] - v); sf[i] = u; sd[i] = v
            for w in (.5, 1):
                add(f"both, {L} s after-sound, strength {w}", late(F, 1) * ((sd + .02) / (sf + .02)) ** w)
    for key, C in tally.items():
        r = np.diag(C) / C.sum(1)
        print(f"{np.trace(C) / C.sum():.3f}  drums {r[0]:.2f} bass {r[1]:.2f} vocals {r[2]:.2f} other {r[3]:.2f}  {key}", flush=True)

if len(sys.argv) > 2 and sys.argv[1] == "time": timing(sys.argv[2:])
elif len(sys.argv) == 10 and sys.argv[1] == "score": score(*sys.argv[2:])
else: sys.exit(__doc__)
