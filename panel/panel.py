#!/usr/bin/env python3
"""Talks to the panel board over its own network.

  python3 panel/panel.py info                 its counters
  python3 panel/panel.py reset                clears the counters
  python3 panel/panel.py pattern 5            0 red, 1 green, 2 blue, 3 dim white, 4 moving line, 5 layout; for a minute
  python3 panel/panel.py say 1                speaks "connected" (0: "no connection")
  python3 panel/panel.py frames               back to frames
  python3 panel/panel.py test 1800 [fps]      sends moving bars and checks the link (stop the engine's --panel first)
"""
import json, os, socket, struct, sys, time
HOST = os.environ.get("PANEL_HOST", "192.168.4.1"); W, H = 128, 32

def ask(text, tries=5):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.settimeout(.5)
        for _ in range(tries):
            try: s.sendto(text.encode(), (HOST, 5006)); return json.loads(s.recv(1500))
            except (TimeoutError, OSError): time.sleep(.2)
    raise SystemExit(f"No answer from the panel board at {HOST}")

def packets(number, rgb):
    row = W * 3; rows = 1400 // row
    for y in range(0, H, rows):
        yield struct.pack("<2sBBIHHHH", b"BS", 1, 0, number & 0xffffffff, y, W, H, 0) + rgb[y * row:(y + rows) * row]

def picture(n):
    """Dim colored bars that move, so that skipped frames are visible."""
    out = bytearray(W * H * 3)
    for x in range(W):
        height = abs((n + 3 * x) % (2 * H) - H)
        color = ((40, 4, 10), (6, 10, 44), (34, 6, 40), (10, 34, 40))[x * 4 // W]
        for y in range(H - height, H): i = (y * W + x) * 3; out[i:i + 3] = bytes(color)
    return bytes(out)

def test(seconds, fps):
    pictures = [picture(n) for n in range(2 * H)]
    ask("reset"); s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    start = time.monotonic(); n = 0; shown = start; refused = 0
    while (now := time.monotonic()) - start < seconds:
        for p in packets(n, pictures[n % len(pictures)]):
            try: s.sendto(p, socket.MSG_DONTWAIT, (HOST, 5005))
            except OSError: refused += 1
        n += 1
        if now - shown >= 30: shown = now; print(json.dumps(ask("info")), flush=True)
        time.sleep(max(0, start + n / fps - time.monotonic()))
    time.sleep(.1); r = ask("info"); s.close()
    seen = r["frames"] + r["partial"]
    ok = r["lost_percent"] < 1 and r["longest_gap_ms"] <= 100 and seen >= .99 * n and r["shown"] >= .98 * n
    print(json.dumps(r))
    print(f"{n} frames sent ({refused} packets refused here), {seen} arrived, {r["shown"]} drawn, {r['partial']} incomplete, {r['lost_percent']}% of rows lost, "
          f"longest gap {r['longest_gap_ms']} ms: {'PASS' if ok else 'FAIL'}")
    return 0 if ok else 1

if __name__ == "__main__":
    a = sys.argv[1:]
    if a and a[0] == "test": sys.exit(test(float(a[1]) if len(a) > 1 else 60, float(a[2]) if len(a) > 2 else 60))
    if not a or a[0] not in ("info", "reset", "pattern", "say", "frames"): sys.exit(__doc__)
    print(json.dumps(ask(" ".join(a)), indent=1))
