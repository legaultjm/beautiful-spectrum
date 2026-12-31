#!/usr/bin/env python3
"""HTDemucs on the graphics chip, for the live engine. Talks to big.h through shared memory.

  big_model.py [SHARED_MEMORY_FILE]
  big_model.py --prepare     compiles both models once and exits. Later starts are quicker, as long
                             as TORCHINDUCTOR_CACHE_DIR names a folder that is kept.

Works on the newest 2 s of sound, again and again, and answers with the part it hasn't given yet.
The last 50 ms are held back, because sound after a moment helps to separate it.
"""
import mmap, os, sys, time
import numpy as np
FAKE = float(os.environ.get("BIG_FAKE", 0))  # tests: seconds per pass; shares the sound out, no PyTorch needed
if not FAKE: import torch
PATH = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1] != "--prepare" else "/dev/shm/spectrum-big"
IN, OUT, STEMS, WINDOW, AFTER = 1024, 512, 6, 689, 17
NAMES = ("drums", "bass", "vocals", "other", "guitar", "piano")
SIZE = 128 + 8 * IN + 8 * OUT + 1024 * IN + 1024 * STEMS * OUT

class Link:
    def __init__(self):
        with open(PATH, "r+b") as f:
            self.id = os.fstat(f.fileno()).st_ino; m = mmap.mmap(f.fileno(), SIZE)
        at = 0
        def part(kind, *shape):
            nonlocal at
            a = np.ndarray(shape, kind, m, at); at += a.nbytes; return a
        self.head, self.in_stamp, self.out_stamp = part("i8", 16), part("i8", IN), part("i8", OUT)
        self.sound, self.out = part("f4", IN, 2, 128), part("f4", OUT, STEMS, 2, 128)
    def replaced(self):
        try: return os.stat(PATH).st_ino != self.id
        except OSError: return True

def network(m):
    """HTDemucs.forward (demucs 4.1.0) without the STFTs around it, which can't be compiled."""
    class Network(torch.nn.Module):
        def __init__(self):
            super().__init__(); self.m = m
        def forward(self, x, xt):  # spectrum, sound
            m, skips, skips_t, sizes, sizes_t = self.m, [], [], [], []
            for i, encode in enumerate(m.encoder):
                sizes.append(x.shape[-1]); inject = None
                if i < len(m.tencoder):
                    sizes_t.append(xt.shape[-1]); xt = m.tencoder[i](xt)
                    if m.tencoder[i].empty: inject = xt
                    else: skips_t.append(xt)
                x = encode(x, inject)
                if i == 0 and m.freq_emb is not None:
                    x = x + m.freq_emb_scale * m.freq_emb(torch.arange(x.shape[-2], device=x.device)).t()[None, :, :, None].expand_as(x)
                skips.append(x)
            b, _, f, t = x.shape
            if m.bottom_channels: x, xt = m.channel_upsampler(x.flatten(2)).reshape(b, -1, f, t), m.channel_upsampler_t(xt)
            x, xt = m.crosstransformer(x, xt)
            if m.bottom_channels: x, xt = m.channel_downsampler(x.flatten(2)).reshape(b, -1, f, t), m.channel_downsampler_t(xt)
            for i, decode in enumerate(m.decoder):
                x, pre = decode(x, skips.pop(), sizes.pop())
                j = i - m.depth + len(m.tdecoder)
                if j >= 0:
                    d = m.tdecoder[j]
                    xt, _ = d(pre[:, :, 0], None, sizes_t.pop()) if d.empty else d(xt, skips_t.pop(), sizes_t.pop())
            return x, xt
    return Network()

def load(stems):
    """Returns run(sound, n): the newest n samples of all six stems. Runs on the graphics chip only."""
    if FAKE:
        def fake(x, n):
            time.sleep(FAKE); return np.stack([x[:, -n:] * w for w in (.4, .3, .1, .2, 0, 0)])
        return fake
    if not torch.cuda.is_available(): sys.exit("PyTorch can't use the graphics chip")
    torch.cuda.empty_cache()
    from demucs.pretrained import get_model
    m = get_model("htdemucs" if stems == 4 else "htdemucs_6s"); m = m.models[0] if hasattr(m, "models") else m
    m.use_train_segment = False; m.to("cuda").eval()
    order = [m.sources.index(n) for n in NAMES if n in m.sources]
    torch.set_float32_matmul_precision("high")
    net = torch.compile(network(m), mode="default", dynamic=False, fullgraph=True)  # halves the time of a pass
    def scaled(v):
        mean, std = v.mean(), v.std(); return (v - mean) / (1e-5 + std), mean, std
    @torch.inference_mode()
    def run(x, n):
        x = torch.from_numpy(x).to("cuda")[None]
        (z, mean, std), (xt, mean_t, std_t) = scaled(m._magnitude(m._spec(x))), scaled(x)
        with torch.autocast("cuda", dtype=torch.float16): y, yt = net(z, xt)
        y = y.float().view(1, len(m.sources), -1, *z.shape[-2:]) * std + mean
        y = m._ispec(m._mask(None, y), x.shape[-1]) + yt.float().view(1, len(m.sources), 2, -1) * std_t + mean_t
        out = np.zeros((STEMS, 2, n), "f4"); out[:len(order)] = y[0, order][..., -n:].cpu().numpy()
        return out
    return run

def warm(model):
    """Runs the model a few times. Returns the times of the later passes; the first ones are slow."""
    took = []
    for i in range(16):
        a = time.monotonic(); model(np.random.default_rng(i).normal(0, .1, (2, WINDOW * 128)).astype("f4"), 6400)
        if i > 5: took.append(time.monotonic() - a)
    return took

def prepare():
    for stems in (4, 6):
        a = time.monotonic(); took = warm(load(stems))
        print(f"{stems} stems: ready after {time.monotonic() - a:.0f} s, {1000 * np.median(took):.0f} ms per pass", flush=True)

def main():
    link, model, have, tail, given, last, took = None, None, 0, None, 0, 0, []
    fade = np.arange(1, 129, dtype="f4") / 129
    blocks = np.arange(WINDOW)
    while True:
        if link is None or (time.monotonic() - checked > 1 and link.replaced()):
            try: link = Link()
            except (OSError, ValueError): time.sleep(1); continue
        checked = time.monotonic()
        want = int(link.head[1])
        if want not in (4, 6): time.sleep(.1); last = given = 0; tail = None; continue
        if want != have:
            model = None
            model, have = load(want), want
            took = warm(model)
            last = given = 0; tail = None
        end = int(link.head[2])
        if end < last: last = given = 0; tail = None  # the engine restarted
        if end == last: time.sleep(.002); continue
        if link.head[7] and link.head[4] == have:  # silence: let the graphics chip rest
            link.head[3] = time.monotonic_ns(); time.sleep(.005); continue
        start = time.monotonic(); last = end
        k = end - WINDOW + blocks
        x = link.sound[k % IN] * (link.in_stamp[k % IN] == k + 1)[:, None, None]
        x = x.transpose(1, 0, 2).reshape(2, -1)
        level = max(float(np.sqrt((x ** 2).mean())), 1e-6) * 10
        first, stop = max(given, end - AFTER - 200, 0), end - AFTER
        if stop <= first: time.sleep(.002); continue
        y = model((x / level).astype("f4"), (end - first) * 128) * level  # to the newest sample
        if not np.isfinite(y).all(): continue
        y = y.reshape(STEMS, 2, -1, 128).transpose(2, 0, 1, 3)
        if tail is not None and tail[0] == first: y[0] = tail[1] * (1 - fade) + y[0] * fade
        n = stop - first
        at = np.arange(first, stop)
        if int(link.head[2]) < end: continue
        link.out[at % OUT] = y[:n]
        link.out_stamp[at % OUT] = at + 1
        given, tail = stop, (stop, y[n].copy())
        took = (took + [time.monotonic() - start])[-50:]
        slow = sorted(took)[int(len(took) * .95)]
        # A block waits for the after-sound, the pass running when it arrives, and its own pass.
        link.head[5] = int(np.ceil((2 * slow + .012) / .00290249)) + AFTER
        link.head[6] = int(1e6 * np.median(took)); link.head[4] = have; link.head[3] = time.monotonic_ns()

if __name__ == "__main__": prepare() if "--prepare" in sys.argv else main()
