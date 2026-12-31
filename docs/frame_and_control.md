# Frame and control interface, version 1

Shared by the display engine, the admin web page and the ESP32 firmware.

## Frames (UDP)

Every frame goes to `127.0.0.1:5005` for the browser preview, and the same bytes go to the ESP32 once it exists. 60 frames a second. For 128×32, one frame is 11 datagrams: ten with 3 rows and a last one with 2 rows.

Header, 16 bytes, little-endian:

| Offset | Type | Meaning |
|---|---|---|
| 0 | 2 bytes | `BS` |
| 2 | u8 | Version, 1 |
| 3 | u8 | Pixel format, 0 = RGB, 8 bits each |
| 4 | u32 | Frame number, wraps |
| 8 | u16 | First row in this datagram, top = 0 |
| 10 | u16 | Width in pixels, 128 |
| 12 | u16 | Height in pixels, 32 |
| 14 | u16 | Reserved, 0 |

Then complete rows, left to right, 3 bytes per pixel. Row count = (length − 16) ÷ (width × 3).

- Drop datagrams from an older frame, unless the number jumped back by more than 60 (the engine restarted).
- A missing datagram leaves its rows unchanged. Show the frame when all rows are in, or after 12 ms.
- **Values are linear light, ready for the panels.** The engine has already applied gamma and brightness. The browser must convert linear to sRGB before drawing, or the preview looks too dark. The ESP32 must not apply its own brightness curve.
- Read the size from the header. Do not hard-code 128×32.

Test patterns come from whichever program is sending. Only one program sends at a time: the web server sends its patterns only while the engine is stopped or `source` is `off`. The demo program sends only while `source` is `demo`, and the engine is silent then.

## Panel board (UDP)

The board hosts the Wi-Fi network `beautiful-spectrum` and is always `192.168.4.1`. It takes frames on port 5005, only at its own size, and fades to black after 1 s without them. On port 5006 it answers short text commands with JSON: `info`, `reset` (clears the counters), `pattern 0` to `pattern 5` (test patterns for a minute), `say 1` or `say 0` (speaks the connected or missing message) and `frames`. The answer holds `version`, `width`, `height`, `formats` (list of pixel formats), `frames`, `partial` (shown with rows missing), `lost_percent`, `longest_gap_ms`, `refresh_hz`, `rssi`, `limited` (frames dimmed to stay under the current limit) and more. `panel/panel.py` does all of this.

## Settings

`~/spectrum/config.json`, written by the web page to a temporary file and then renamed. The engine re-reads it within a second and ignores a file it cannot parse. Missing keys use the default.

| Key | Values | Default |
|---|---|---|
| `source` | `auto`, `line` (USB line input), `mic`, `file`, `demo`, `off` | `auto` |
| `layout` | `layers`, `outline`, `mirror`, `split`, `ridges`, `flames`, `sparks`, `blended`, `stacked`, `retro`, `waterfall`, `lanes`, `sections` | `layers` |
| `band_width` | 1 or 2, pixels per band | 1 |
| `bass_width` | 2 to 10, in Hz. Lower separates the lowest notes better but reacts more slowly | 5 |
| `model` | `accurate` (HTDemucs on the graphics chip, whole display about 0.2 s late) or `accurate_6` (the same with guitar and piano as own stems). Anything else counts as `accurate` | `accurate` |
| `auto_scale` | true or false: fit the height to the music's recent loudness | true |
| `scale_seconds` | 2 to 60, how slowly that fit follows | 10 |
| `stem_focus` | 0 to 100, how strongly weak stems give way to the strongest in each band | 50 |
| `brightness` | 0.0 to 1.0 | 0.4 |
| `colors` | `{"vocals":"#FF2D95","drums":"#FFB000","bass":"#2060FF","other":"#20E070"}`, and with six stems also `"guitar":"#00E0FF"`, `"piano":"#A040FF"` | as shown |

## Status

The engine writes `/dev/shm/spectrum-status.json` once a second, by rename: `time` (Unix seconds), `source` (what is really playing: `line`, `mic`, `file`, `none` when nothing is available, or `off`), `fps`, `late_blocks` (sound blocks the model missed), `level_db`, `scale_db` (level at the top of the bars), `peak_db` (loudest input sample in that second; 0 is clipping, keep line input peaks below -6), `model` (the one really running; `loading` until it answers; `failed` after 30 s of sound without an answer, while it keeps trying; the bars are gray meanwhile), `delay_ms` (sound to picture), `pass_ms`, `resting` (true while the model waits in a silent room, about 15 s after the music stops; it wakes by itself), `stems` (list of stem names). It writes nothing while `source` is `demo`. `auto` uses a line input while it has music (it lets go after 5 s of silence), then the microphone, then the test songs. `line` never falls back: the display goes dark when nothing plays, and the source reads `none` if no line input is plugged in. `file` always plays the test songs. Treat it as stopped if `time` is over 3 s old.

## Sharing the Orin

- Separation runs on the graphics chip. Cores 3–5 are free. The web server and the display programs stay on cores 0–2 at normal or lower priority (`AllowedCPUs=0-2` in its service).
- Timing runs hold the lock `~/spectrum/orin.lock`. Take the same lock with `flock` before anything heavy: installs, builds, load tests, restarts, or power and fan changes. If it is busy, wait. Editing and reading files needs no lock.
