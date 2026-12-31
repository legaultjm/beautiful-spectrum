<div align="center">

# Beautiful Spectrum

**A live music spectrum that knows who is playing.**

Drums, bass, vocals and everything else are pulled apart as the music plays,<br>and each gets its own color on a 128 × 32 LED display.

<img src="docs/images/hero.gif" width="896" alt="Animated 128 by 32 LED spectrum with drums in amber, bass in blue, vocals in pink and other instruments in green">

[How it works](#how-it-works) · [Looks](#looks) · [Admin page](#admin-page) · [How well it works](#how-well-it-works) · [Build one](#build-one) · [Try it on a PC](#try-it-on-a-pc)

</div>

---

A normal spectrum display shows how loud each pitch is. This one also shows **what is making it**. A neural network separates the sound 344 times a second on a [Jetson Orin Nano](https://developer.nvidia.com/embedded/learn/get-started-jetson-orin-nano-devkit), and the result is drawn at 60 frames a second.

- **One band per pixel.** 128 bands on a logarithmic scale, from 20 Hz to 20 kHz.
- **See-through stems.** Where drums, bass, vocals and other overlap, you see all of them.
- **Two brains.** *Instant* answers in about 15 ms. *Accurate* uses a much bigger model on the graphics chip and shows the picture about 0.3 s late.
- **Plug in anything.** A USB line input, or a measurement microphone that hears the room. It switches by itself.
- **Always fills the display.** The height follows the music, so quiet songs look as good as loud ones. A silent room goes dark.

> **Status, December 2026:** sound in, separation, spectrum and drawing run live on the Orin. The LED panels and their ESP32 driver aren't built yet, so the picture shows on the admin page for now. The pictures here come from the real drawing code, playing made-up music.

## How it works

```mermaid
flowchart LR
  A[Line input] --> C[Capture]
  B[Microphone] --> C
  C --> D["Live model<br>StemgenRT, CPU cores 3–5<br>every 2.9 ms"]
  C --> E["Bigger model<br>HTDemucs, graphics chip<br>optional"]
  D --> F["128 bands<br>per stem"]
  E --> F
  F --> G["Drawing<br>60 frames a second"]
  G --> H["Admin page<br>live preview"]
  G -. planned .-> I["ESP32-S3<br>and HUB75 panels"]
```

1. **Capture.** Sound arrives in blocks of 128 samples. The microphone is corrected with its own calibration file, and steady room noise is learned and removed.
2. **Separate.** The live model runs on three reserved processor cores with code written for the Orin's Arm chip. A buffer of three blocks hides rare stalls. In accurate mode, HTDemucs works on the newest 2 seconds again and again, and the live model fills any gap.
3. **Measure.** A filter bank, not an FFT, gives sharp bass and fast treble at once. The bars show the real sound. The stems only decide how each bar is shared out, so a separation mistake changes a color but never the shape of the music.
4. **Draw.** One header file, [`looks.hpp`](render/looks.hpp), holds every look.

## Looks

<img src="docs/images/looks.png" alt="Twelve looks: layers, outline, mirror, split, ridges, flames, sparks, blended, stacked, retro, waterfall and lanes">

Drums are amber, bass is blue, vocals are pink and the rest is green. All colors can be changed.

## Admin page

<img src="docs/images/admin-page.png" width="820" alt="Admin page with a live preview of the display, settings for source, look and separation, and the Orin's readings">

A small web server on the Orin shows the display live at 60 frames a second, on a computer or a phone. It changes the look, colors, source and model, shows temperature and load, and restarts the engine. It uses only Python's standard library.

> [!WARNING]
> The page has no password. Anyone on your network can change settings or shut down the Orin. Use it on a home network only, and never open it to the internet.

## How well it works

How often a band gets the color of the instrument that is really loudest there, on 17 clips from the MUSDB18 test songs, with all models run on the Orin:

| Model | Picture is late by | Clean stereo | Simulated room and microphone |
|---|---|---|---|
| `instant`: StemgenRT | about 15 ms | 72% | 65% |
| **`accurate`: HTDemucs** | about 0.3 s | **86%** | **77%** |
| `accurate_6`: adds guitar and piano | about 0.3 s | 84% ¹ | 74% ¹ |

¹ Counts guitar and piano as "other". How well it tells them apart hasn't been measured.

A direct stereo feed always beats a microphone: one microphone in a room hears echo, and can't tell left from right.

**Speed on the Orin:** a block takes about 1.8 ms of the 2.9 ms it has, with no late blocks and 60 frames a second. With the bigger model running beside it, that rises to about 2.4 ms at worst (99th percentile), still with none late, at about 65 °C.

## Build one

**[The build guide](docs/build.md)** goes from an Orin in its box to a running display: parts, firmware, JetPack, sound and settings. Once the Orin is prepared, it comes down to:

```bash
git clone https://github.com/legaultjm/beautiful-spectrum
cd beautiful-spectrum
bash install.sh --accurate
```

## Try it on a PC

The engine also runs on an x86 Linux PC with g++ 13 or newer. This builds it and tests it for a minute with made-up music and simulated devices:

```bash
sudo apt install -y g++ git curl unzip python3-numpy
bash build.sh
python3 tests/run.py
```

## What's where

| Folder | Contents |
|---|---|
| [`engine/`](engine) | The live engine: sound input, separation, bands, levels. Start with [`engine.cpp`](engine/engine.cpp) |
| [`render/`](render) | The looks, and the demo with made-up music |
| [`web/`](web) | The admin page: one server file and one page |
| [`models/`](models) | The Arm code that makes the live model fast enough, and its speed test |
| [`setup/`](setup) | Prepares a new Orin. [`claude_access.sh`](setup/claude_access.sh) is optional: it lets Claude run the Orin, with full administrator rights |
| [`tests/`](tests) | The one-minute self-test |
| [`research/`](research) | How the accuracy numbers were made, and an untrained model of our own |
| [`docs/`](docs) | [Build guide](docs/build.md), [frames, settings and status](docs/frame_and_control.md), [design notes](docs/design.md) |

## Still to come

- The panels: ESP32-S3 firmware and its own Wi-Fi link
- A shorter delay in accurate mode
- Scores for guitar and piano

## Credits and license

Built on [StemgenRT](https://github.com/sweetspotsoundsystem/StemgenRT-5.8) by Axel Delafosse and [Demucs](https://github.com/adefossez/demucs) by Alexandre Défossez and others. **StemgenRT's model weights are for noncommercial use only.** They aren't stored here; the build script downloads them. Details are in [THIRD_PARTY.md](THIRD_PARTY.md).

This project's own code is under the [MIT license](LICENSE).

Designed and written with Claude.
