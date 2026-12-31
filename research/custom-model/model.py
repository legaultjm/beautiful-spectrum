"""Live model for stem colors: sound in, each stem's share of 128 bands out, one step per 11.6 ms."""
import torch, torch.nn as nn, torch.nn.functional as F

STEMS = ("drums", "bass", "vocals", "guitar", "piano", "other")
SR, HOP, BINS, BANDS = 44100, 512, 1025, 128

class Block(nn.Module):
    """Looks across frequency within one step, then at each frequency's own past."""
    def __init__(self, dim, heads=4):
        super().__init__()
        self.n1, self.n2, self.n3 = nn.LayerNorm(dim), nn.LayerNorm(dim), nn.LayerNorm(dim)
        self.att = nn.MultiheadAttention(dim, heads, batch_first=True)
        self.gru = nn.GRU(dim, dim, batch_first=True)
        self.ff = nn.Sequential(nn.Linear(dim, 3 * dim), nn.GELU(), nn.Linear(3 * dim, dim))
    def forward(self, x, h=None):  # x: batch, time, groups, dim
        B, T, G, D = x.shape
        y = self.n1(x).reshape(B * T, G, D)
        x = x + self.att(y, y, y, need_weights=False)[0].reshape(B, T, G, D)
        y = self.n2(x).transpose(1, 2).reshape(B * G, T, D)
        y, h = self.gru(y, h)
        x = x + y.reshape(B, G, T, D).transpose(1, 2)
        return x + self.ff(self.n3(x)), h

class Colors(nn.Module):
    def __init__(self, dim=128, depth=6, groups=64, mics=1):
        super().__init__()
        # Overlapping groups of spectrum lines, evenly spaced to the ear, finer in the bass.
        f = torch.linspace(0, 1, groups + 1)
        edge = (BINS - 1) * (torch.exp(f * 4.2) - 1) / (torch.exp(torch.tensor(4.2)) - 1)
        parts = [(max(0, int(edge[i]) - 1), min(BINS, max(int(edge[i + 1]) + 2, int(edge[i]) + 4))) for i in range(groups)]
        wide = max(b - a for a, b in parts)
        pick, used = torch.zeros(groups, wide, dtype=torch.long), torch.zeros(groups, wide)
        for i, (a, b) in enumerate(parts):
            pick[i, :b - a] = torch.arange(a, b)
            used[i, :b - a] = 1
        self.register_buffer("pick", pick)
        self.register_buffer("used", used)
        # One matrix per group, multiplied in a single GPU job.
        self.inp = nn.Parameter(torch.stack([torch.randn(3 * mics * wide, dim) / (3 * mics * (b - a)) ** .5 for a, b in parts]))
        self.bias = nn.Parameter(torch.zeros(groups, dim))
        self.blocks = nn.ModuleList(Block(dim) for _ in range(depth))
        self.norm = nn.LayerNorm(dim)
        self.out = nn.Linear(groups * dim // 8, BANDS * len(STEMS))
        self.squeeze = nn.Linear(dim, dim // 8)
    def forward(self, spec, state=None):  # spec: batch, time, mics, BINS, complex
        mag = spec.abs().clamp_min(1e-7)
        x = torch.cat([mag.log(), spec.real / mag, spec.imag / mag], 2)
        B, T = x.shape[:2]
        x = (x[..., self.pick] * self.used).permute(3, 0, 1, 2, 4).reshape(len(self.pick), B * T, -1)  # groups first
        x = (torch.bmm(x, self.inp) + self.bias[:, None]).transpose(0, 1).reshape(B, T, len(self.pick), -1)
        new = []
        for i, b in enumerate(self.blocks):
            x, h = b(x, None if state is None else state[i])
            new.append(h)
        x = self.out(F.gelu(self.squeeze(self.norm(x))).flatten(2))
        return x.unflatten(-1, (len(STEMS), BANDS)).softmax(2), new
