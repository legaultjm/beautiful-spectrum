#!/usr/bin/env python3
"""Makes the README pictures from the real drawing code: make_images.py SPECTRUM_DEMO_PROGRAM"""
import subprocess, sys, tempfile
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
DEMO, OUT = sys.argv[1], Path(__file__).parent / "images"
def frames(look, count, *more):
    with tempfile.NamedTemporaryFile() as f:
        subprocess.run([DEMO, "--dump", look, "1", "8", str(count), f.name, *more], check=True)
        return np.fromfile(f.name, "u1").reshape(-1, 32, 128, 3)
def panel(rgb, size=8):
    """Linear light to a picture of round LEDs with a soft glow."""
    light = np.clip(rgb / 255 * 2.2, 0, 1) ** (1 / 2.2)  # as at full brightness
    yy, xx = np.mgrid[:size, :size] - (size - 1) / 2
    dot = np.clip(size * .44 - np.hypot(xx, yy) + .5, 0, 1)[None, :, None, :, None]
    big = light[:, None, :, None, :] * dot + .045 * dot * (light.max(-1) < .03)[:, None, :, None, None]
    glow = np.asarray(Image.fromarray((light * 255).astype("u1")).resize((128 * size, 32 * size), Image.BICUBIC)) / 255
    return Image.fromarray((np.clip(big.reshape(32 * size, 128 * size, 3) + .22 * glow, 0, 1) * 255).astype("u1"))
OUT.mkdir(exist_ok=True)
hero = [panel(f, 7) for f in np.concatenate([frames("outline", 180, "live")[::3], frames("layers", 180)[::3]])]
master = Image.new("RGB", (hero[0].width, hero[0].height * 4)); [master.paste(hero[i * 30], (0, i * hero[0].height)) for i in range(4)]
pal = master.quantize(48)
hero = [h.quantize(palette=pal, dither=0) for h in hero]
hero[0].save(OUT / "hero.gif", save_all=True, append_images=hero[1:], duration=50, loop=0, optimize=True)
looks = ["layers", "outline", "mirror", "split", "ridges", "flames", "sparks", "blended", "stacked", "retro", "waterfall", "lanes"]
W, H = 128 * 5, 32 * 5
sheet = Image.new("RGB", (2 * W + 30, 6 * (H + 34) + 10), (13, 17, 23)); draw = ImageDraw.Draw(sheet)
for i, look in enumerate(looks):
    x, y = 10 + i % 2 * (W + 10), 10 + i // 2 * (H + 34)
    draw.text((x, y), look.capitalize(), (230, 237, 243), font_size=18); sheet.paste(panel(frames(look, 60)[-1], 5), (x, y + 26))
sheet.save(OUT / "looks.png", optimize=True)
