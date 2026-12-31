"""Speed of untrained models, one live step at a time: speed.py [SECONDS]"""
import sys, time, torch
torch.backends.cuda.matmul.allow_tf32 = True
from model import Colors, HOP, SR
dev = "cuda" if torch.cuda.is_available() else "cpu"
secs = float(sys.argv[1]) if len(sys.argv) > 1 else 10
for dim, depth in ((64, 4), (128, 6), (192, 8), (256, 10)):
    m = Colors(dim, depth).to(dev).eval()
    win = torch.hann_window(2048, device=dev)
    x = torch.randn(2048) * .05
    state, t = None, []
    with torch.inference_mode():
        begin = time.perf_counter()
        for k in range(int(secs * SR / HOP)):
            a = time.perf_counter()
            s = torch.fft.rfft(x.to(dev) * win)[None, None, None]
            with torch.autocast(dev, dtype=torch.float16, enabled=dev == "cuda"):
                y, state = m(s, state)
            y.float().cpu()
            t.append((time.perf_counter() - a) * 1000)
            if dev == "cuda": time.sleep(max(0, begin + (k + 1) * HOP / SR - time.perf_counter()))  # at live pace
    t = sorted(t[20:])
    if dev == "cuda" and depth in (4, 8):  # where the time goes
        from torch.profiler import profile, ProfilerActivity as P
        with torch.inference_mode(), profile(activities=[P.CPU, P.CUDA]) as pr:
            for _ in range(20):
                s = torch.fft.rfft(x.to(dev) * win)[None, None, None]
                with torch.autocast(dev, dtype=torch.float16): y, state = m(s, state)
                y.float().cpu()
        print(pr.key_averages().table(sort_by="self_cpu_time_total", row_limit=12, max_name_column_width=40))
    n = sum(p.numel() for p in m.parameters()) / 1e6
    print(f"width {dim}, depth {depth}, {n:.1f} M weights: median {t[len(t)//2]:.2f} ms, p99 {t[int(len(t)*.99)]:.2f}, worst {t[-1]:.2f} (a step is {HOP/SR*1000:.1f} ms)", flush=True)
