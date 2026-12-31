<div align="center">

# Beautiful Spectrum

**A live music spectrum that knows who is playing.**

Drums, bass, vocals and everything else are pulled apart as the music plays,<br>and each gets its own color on a 128 × 32 LED display.

<img src="docs/images/hero.gif" width="896" alt="Animated 128 by 32 LED spectrum with drums in amber, bass in blue, vocals in pink and other instruments in green">

[How it works](#how-it-works) · [Looks](#looks) · [Admin page](#admin-page) · [How well it works](#how-well-it-works) · [How fast it is](#how-fast-it-is) · [Build one](#build-one) · [Try it on a PC](#try-it-on-a-pc)

</div>

---

A normal spectrum display shows how loud each pitch is. This one also shows **what is making it**. A neural network separates the sound on the graphics chip of a [Jetson Orin Nano](https://developer.nvidia.com/embedded/learn/get-started-jetson-orin-nano-devkit), and the result is drawn at 60 frames a second.

- **One band per pixel.** 128 bands on a logarithmic scale, from 20 Hz to 20 kHz.
- **See-through stems.** Where drums, bass, vocals and other overlap, you see all of them.
- **Separation on the graphics chip.** HTDemucs runs live there, with four stems, or six with guitar and piano. The picture is about 0.2 s behind the sound.
- **Plug in anything.** A USB line input, or a measurement microphone that hears the room. It switches by itself.
- **Always fills the display.** The height follows the music, so quiet songs look as good as loud ones. A silent room goes dark, and the graphics chip rests.

> **Status, December 31, 2026:** the microphone, separation, spectrum and drawing run live on the Orin, with four or six stems. Two things are still open. The line input is built and passes its tests, but hasn't met a real device yet. The firmware for the LED panels' ESP32 board runs on the board and receives frames over its own Wi-Fi (`panel/`), but no panels are connected yet, so the picture shows on the admin page for now. The pictures here come from the real drawing code, playing made-up music.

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

By default, drums are amber, bass is blue, vocals are pink and the rest is green. With six stems, guitar is cyan and piano is purple. All colors can be changed. A thirteenth look, sections, gives each stem its own part of the display.

## Admin page

<img src="docs/images/admin-page.png" width="820" alt="Admin page with a live preview of the display, settings for source, look and separation, and the Orin's readings">

A small web server on the Orin shows the display live at 60 frames a second, on a computer or a phone. It changes the look, colors, source and model, shows temperature and load, and restarts the engine. **Measure delay** plays short tones on your phone and times them until they show up in the picture. The page uses only Python's standard library.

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

## How fast it is

Measured on a Jetson Orin Nano 8 GB in its fastest mode, MAXN SUPER:

| From the microphone to a finished frame | Time |
|---|---|
| Capture | about 2 ms |
| Following sound the model waits for, because it separates better with it | 49 ms |
| Two passes of the model: the one already running, then its own | about 110 ms |
| Safety margins | about 24 ms |
| Next frame, drawing, and the bars rising | about 30 ms |
| **Measured in one go, up to the web page's data** | **about 0.22 s** |

The browser and screen come on top. Low notes rise more slowly, by up to 0.1 s, because their bands are narrow. The panels will get their frames straight from the engine, so their delay replaces the browser's.

- **One pass** works through 2 seconds of sound in about 53 ms, with four or six stems. `torch.compile` halved that from 104 ms, with the same colors in 99.95% of cases.
- **Bars and colors wait for each other.** Drawing the bars at once with late colors got only about 60% of the colors right in a test, against 84%.
- **The graphics chip is the limit,** at 83 to 98% load. Memory isn't: about half of the 8 GB is free, and memory speed is 35% used.
- **60 frames a second,** at about 61 °C and 17 W. In a silent room the model rests, and the whole Orin drops to about 6 W.

## Build one

**[The build guide](docs/build.md)** goes from an Orin in its box to a running display: parts, firmware, JetPack, sound and settings. Once the Orin is prepared, it comes down to the lines below. The parts have run on one Orin, but this installer hasn't been run from start to finish on a blank one yet, so please [report](https://github.com/legaultjm/beautiful-spectrum/issues) what goes wrong.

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
python3 tests/run.py      # sound inputs, and the link to the model
python3 tests/rest.py     # resting in silence, and waking up
```

The tests use a stand-in for the model. The real one needs an NVIDIA graphics chip.

## What's where

| Folder | Contents |
|---|---|
| [`engine/`](engine) | The live engine: sound input, separation, bands, levels. Start with [`engine.cpp`](engine/engine.cpp) |
| [`render/`](render) | The looks, and the demo with made-up music |
| [`web/`](web) | The admin page: one server file and one page |
| [`cpu-model/`](cpu-model) | Optional: a faster but less accurate model that runs on the processor |
| [`setup/`](setup) | Prepares a new Orin. [`claude_access.sh`](setup/claude_access.sh) is optional: it lets Claude run the Orin, with full administrator rights |
| [`tests/`](tests) | Two self-tests of a minute or less. GitHub runs them, and the admin page's own tests, on every change |
| [`research/`](research) | How the accuracy numbers were made, and an untrained model of our own |
| [`docs/`](docs) | [Build guide](docs/build.md), [frames, settings and status](docs/frame_and_control.md), [design notes](docs/design.md) |

## Still to come

- The line input with real hardware, fed by a mixer
- A shorter delay: shorter passes and less waiting for following sound
- The panels: connect them to the [ESP32-S3 board](panel/README.md) and test its Wi-Fi with them lit
- Stem colors that don't turn brown where they overlap
- Scores for guitar and piano

## Credits and license

Built on [Demucs](https://github.com/adefossez/demucs) by Alexandre Défossez and others. Its weights aren't stored here; the installer downloads them. Details are in [THIRD_PARTY.md](THIRD_PARTY.md).

This project's own code is under the [MIT license](LICENSE).

Designed and written with Claude.
