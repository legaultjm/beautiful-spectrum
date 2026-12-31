<div align="center">

# Beautiful Spectrum

**A live music spectrum that knows who is playing.**

Drums, bass, vocals and everything else are pulled apart as the music plays,<br>and each gets its own color on a 128 × 32 LED display.

<img src="docs/images/hero.gif" width="896" alt="Animated 128 by 32 LED spectrum with drums in amber, bass in blue, vocals in pink and other instruments in green">

[How it works](#how-it-works) · [Looks](#looks) · [Admin page](#admin-page) · [How well it works](#how-well-it-works) · [Build one](#build-one) · [Try it on a PC](#try-it-on-a-pc)

</div>

---

A normal spectrum display shows how loud each pitch is. This one also shows **what is making it**. A neural network separates the sound on the graphics chip of a [Jetson Orin Nano](https://developer.nvidia.com/embedded/learn/get-started-jetson-orin-nano-devkit), and the result is drawn at 60 frames a second.

- **One band per pixel.** 128 bands on a logarithmic scale, from 20 Hz to 20 kHz.
- **See-through stems.** Where drums, bass, vocals and other overlap, you see all of them.
- **Separation on the graphics chip.** HTDemucs runs live there, with four stems, or six with guitar and piano. The picture is about 0.2 s behind the sound.
- **Plug in anything.** A USB line input, or a measurement microphone that hears the room. It switches by itself.
- **Always fills the display.** The height follows the music, so quiet songs look as good as loud ones. A silent room goes dark, and the graphics chip rests.

> **Status, December 2026:** sound in, separation, spectrum and drawing run live on the Orin. The LED panels and their ESP32 driver aren't built yet, so the picture shows on the admin page for now. The pictures here come from the real drawing code, playing made-up music.

## How it works

```mermaid
flowchart LR
  A[Line input] --> C[Capture]
  B[Microphone] --> C
  C --> D["Separation<br>HTDemucs, graphics chip"]
  D --> F["128 bands<br>per stem"]
  F --> G["Drawing<br>60 frames a second"]
  G --> H["Admin page<br>live preview"]
  G -. planned .-> I["ESP32-S3<br>and HUB75 panels"]
```

1. **Capture.** Sound arrives in blocks of 128 samples. The microphone is corrected with its own calibration file, and steady room noise is learned and removed.
2. **Separate.** HTDemucs works on the newest 2 seconds of sound again and again, and gives back the part it hasn't given yet. The picture waits for it, so colors and heights belong to the same moment. While the model loads, the bars are gray.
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
| **`accurate`: HTDemucs** | about 0.2 s | **86%** | **77%** |
| `accurate_6`: adds guitar and piano | about 0.2 s | 84% ¹ | 74% ¹ |
| Optional: [StemgenRT on the processor](cpu-model) | about 15 ms | 72% | 65% |

¹ Counts guitar and piano as "other". How well it tells them apart hasn't been measured.

A direct stereo feed always beats a microphone: one microphone in a room hears echo, and can't tell left from right.

**Speed on the Orin:** one pass over 2 seconds of sound takes about 0.05 s, and the display holds 60 frames a second at about 60 °C.

## Build one

**[The build guide](docs/build.md)** goes from an Orin in its box to a running display: parts, firmware, JetPack, sound and settings. Once the Orin is prepared, it comes down to:

```bash
git clone https://github.com/legaultjm/beautiful-spectrum
cd beautiful-spectrum
bash install.sh
```

## Try it on a PC

The engine also runs on an x86 Linux PC with g++ 13 or newer. This builds it and tests it for a minute with made-up music and simulated devices:

```bash
sudo apt install -y g++ git python3-numpy
bash build.sh
python3 tests/run.py
```

## What's where

| Folder | Contents |
|---|---|
| [`engine/`](engine) | The live engine: sound input, separation, bands, levels. Start with [`engine.cpp`](engine/engine.cpp) |
| [`render/`](render) | The looks, and the demo with made-up music |
| [`web/`](web) | The admin page: one server file and one page |
| [`cpu-model/`](cpu-model) | Optional: a faster but less accurate model that runs on the processor |
| [`setup/`](setup) | Prepares a new Orin. [`claude_access.sh`](setup/claude_access.sh) is optional: it lets Claude run the Orin, with full administrator rights |
| [`tests/`](tests) | The one-minute self-test |
| [`research/`](research) | How the accuracy numbers were made, and an untrained model of our own |
| [`docs/`](docs) | [Build guide](docs/build.md), [frames, settings and status](docs/frame_and_control.md), [design notes](docs/design.md) |

## Still to come

- The panels: ESP32-S3 firmware and its own Wi-Fi link
- The delay, now 0.2 s, could still shrink a little
- Scores for guitar and piano

## Credits and license

Built on [Demucs](https://github.com/adefossez/demucs) by Alexandre Défossez and others. Its weights aren't stored here; the installer downloads them. Details are in [THIRD_PARTY.md](THIRD_PARTY.md).

This project's own code is under the [MIT license](LICENSE).

Designed and written with Claude.
