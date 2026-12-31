# Design notes

Why the parts and methods were chosen, with measurements. To build one, start with the [build guide](build.md).

**Revision:** 2.10 (design history, newest last). 2.1 committed the software to the Orin Nano. 2.2 sends frames to the display over dedicated Wi-Fi instead of USB. 2.3 compares sound inputs and adds mic and line mixing on the Orin. 2.4 settles on the UMIK-1 already owned. 2.5 adds measured separation speed from the Orin and moves stage 1 separation to the CPU. 2.6 has one band per pixel down to 20 Hz, see-through stem layers, and measured stem quality. 2.7 adds the working microphone input. 2.8 replaces the sound input plan: one stereo feed from a mixer into a USB line input, with the microphone as fallback. 2.9 runs all separation on the GPU with HTDemucs, about 0.2 s behind the sound; the CPU model (StemgenRT) and its timing below are history. 2.10 replaces the estimated latency budget with measurements.
**Date:** 2026-12-31
**Status:** Draft for review. Separation speed has been measured on the Orin (section 6.4). The live engine and the UMIK-1 input run on the Orin; line input is built and tested with simulated devices, not yet with a real one. The panels and their Wi-Fi link are not built yet.

### What changed from 1.0

| Area | 1.0 | 2.0 |
|---|---|---|
| Display | 2–4 WS2812B 22×22 panels, 12 V | Two 64×32 HUB75 panels side by side, 128 wide × 32 tall, 5 V |
| LED controller | QuinLED Dig-Uno / Dig-Quad | ESP32-S3 HUB75 driver board, over its own Wi-Fi link |
| Audio in | USB interface, unspecified | Stereo feed from a mixer into a USB line input, with the USB microphone as automatic fallback |
| Separation model | HTDemucs-class | Small streaming model first, then a custom model sized to the Orin. HTDemucs is too slow to run live here |
| Frame rate | 25–30 FPS | 60 FPS |
| Future panels | Not covered | Panel size is configuration, and the output driver is swappable |

---

## 1. System overview

The system listens to music, separates it into vocals, drums, bass and other in real time, and shows the spectrum with each stem in its own color.

```
TV and Mac ──► mixer ──────────────────► USB line input ─────┐
                                                              ├─USB─► Jetson Orin Nano
Room sound ──────────────────────────► USB microphone ────────┘         • capture, input select
                                                                        • stem separation (CPU)
                                                                        • spectrum, color, 128×32 frame
                                                                               ~
                                                                               ~  dedicated 2.4 GHz Wi-Fi
                                                                               ~  (hosted by the ESP32)
                                                                               ▼
5 V supply ──► panels and driver board                          ESP32-S3 HUB75 board
                                                                               │ HUB75 ribbon
                                                                               ▼
                                                              [ 64×32 ]──►[ 64×32 ]
```

The Orin and the display are in the same room with no cable between them. The display needs only power.

## 2. Can the Orin Nano drive HUB75 directly?

**Decision: no. Use an ESP32-S3 HUB75 board, fed over Wi-Fi.**

- HUB75 panels have no frame memory. Something must continuously clock out every row, many times per frame, to produce brightness levels. Any hiccup shows as flicker.
- Jetson Linux is not a real-time system, and its CPU will be busy with audio and inference.
- I found no Jetson support for the common HUB75 libraries. Those target Raspberry Pi hardware or microcontrollers. That is an absence of results, not proof that it is impossible.
- When asked about using Orin NX pins as a parallel video output, an [NVIDIA forum reply](https://forums.developer.nvidia.com/t/orin-nx-gpio-maximum-switch-speed/247668) said it isn't supported.

The ESP32-S3 refreshes the panels from its own hardware (DMA), so the Orin only sends finished frames. This is the job the Dig-Uno was going to do. The Dig-Uno itself is designed for addressable strips, so it is not used here.

## 3. Parts list

I could not open Amazon product pages, so **Amazon price, stock and seller are unchecked**. The links came from search results. Specs are the manufacturer's unless noted; prices shown are the manufacturer's own.

### 3.1 Wireless audio: not needed

The Orin sits next to the ADI-2, so the music arrives by cable.

### 3.2 Sound input: a mixer into one USB line input

```
Apple TV -> TV -> ADI-2 -> LS60 speakers (digital)
                     \-> headphone output that mirrors them --\
                                                               mixer -> USB line input -> Orin
Mac -> iVANKY output (a tap on everything the Mac plays) -----/
```

- **USB line input:** Cubilux RCA-to-USB-A cable. Its [manual](https://manuals.plus/ja/asin/B0F294FXZX) lists 44.1 and 48 kHz, 16/24-bit and Linux. Backup: Behringer UCA202, which clips above 2 dBV. The Cubilux manual gives no maximum input level.
- **Keep it stereo all the way.** Clean stereo gets more stems right than mono (72% against 68%), so use a stereo mixer output, not a mono one.
- **Level:** the feed's level follows the ADI-2 headphone volume and the mixer's knobs. The display adapts to quiet feeds by itself, but it can't repair clipping. Set the mixer so that `peak_db` in the status stays below -6 dB on loud music.
- **Hum:** three mains-powered devices joined by analog cables can make a ground loop. The engine learns and removes weak steady hum (tested with 60 and 180 Hz at -63 dB) and doesn't take it for music. Loud hum needs a ground loop isolator between mixer and cable.
- **Echo:** if the same music ever reaches both mixer inputs, turn one down. The normal routing keeps TV and Mac sound apart.
- More than one line input also works: the engine uses the one that has music.

### 3.3 Microphone (already owned)

**miniDSP UMIK-1. Nothing to buy.** 20 Hz–20 kHz ±1 dB with its calibration file, 24-bit / 48 kHz, driverless USB with Linux listed ([specs](https://www.minidsp.com/products/acoustic-measurement/umik-1)).

- Use the calibration file that matches this mic's serial number. The Orin applies it as a correction to the mic's spectrum.
- Keep the mic away from the Orin's fan. Point it at the ceiling: the 90-degree calibration file is the one in use.
- **Working on the Orin since 2026-12-30:** 60 s with the real mic at 60 fps with no late blocks. The engine reconnects after an unplug, removes sound below 14 Hz, learns the room's steady noise per band, and fades to dark when only noise is left. Measured music in the den: -51 dBFS RMS, against roughly -90 dBFS per octave for the quiet room.

### 3.4 Display and control

| Item | Pick | Notes |
|---|---|---|
| Panels | 2 × 64×32 HUB75, 1/16 scan, e.g. [P2.5](https://www.amazon.com/clp/B0BRBGHFKQ) | Buy both from the same batch so color matches. Size is set by pitch, below |
| Driver board | Waveshare ESP32-S3 RGB Matrix board ([Amazon](https://www.amazon.com/Waveshare-ESP32-S3-Microphones-Bluetooth-Interaction/dp/B0GY4NFTHV), [specs](https://www.waveshare.com/esp32-s3-rgb-matrix.htm)) | 32 MB flash, 16 MB PSRAM, onboard level shifting, rated for up to six 64×64 panels. $24.99 from Waveshare |
| Driver board, backup | Seengreat RGB Matrix HUB75 S3 ([likely Amazon listing](https://www.amazon.com/Matrix-HUB75-Controller-Board-Audio/dp/B0H69DTZVH), [specs](https://seengreat.com/product/359/rgb-matrix-hub75-s3-esp32-s3-based-led-matrix-controller-board-with-a)) | 16 MB flash, 8 MB PSRAM (N16R8). Matrix power output limited to 4 A, so feed the panels from the 5 V supply. $26.90 from Seengreat |
| Power | 5 V, 10 A regulated supply | Two panels at [2.5 A each](https://docs.waveshare.com/RGB-Matrix-Px-64x32) is 5 A; 10 A leaves headroom |
| Capacitors | 1000–2000 µF, 10 V or higher, one per panel | Recommended by the HUB75 library |
| Cables | USB-C **data** cable (flashing and bench tests), HUB75 ribbons, 18 AWG power leads | Ribbons and leads often ship with panels |

Do not pick panels with S-PWM driver chips such as ICN2153. The [HUB75 library](https://github.com/mrcodetastic/ESP32-HUB75-MatrixPanel-DMA) does not support them.

| Pitch | Overall size of two 64×32 panels |
|---|---|
| P2.5 | 320 × 80 mm (12.6 × 3.1 in) |
| P3 | 384 × 96 mm (15.1 × 3.8 in) |
| P4 | 512 × 128 mm (20.2 × 5.0 in) |
| P5 | 640 × 160 mm (25.2 × 6.3 in) |

### 3.5 Compute

Jetson Orin Nano Developer Kit, 8 GB, booting from microSD as before. Enable the [Super power mode](https://developer.nvidia.com/blog/nvidia-jetson-orin-nano-developer-kit-gets-a-super-boost/?ncid=em-anno-790551), which raises the GPU from 635 to 1,020 MHz on the same hardware. Keep the stock fan fitted.

**Second network connection (required).** The display link takes over the Orin's built-in Wi-Fi. Without another connection, the Orin loses internet and remote access whenever the display is linked. Use one of:
- **Ethernet to the router.** Preferred: nothing extra to buy, and no radio interference.
- **A USB Wi-Fi adapter**, joined to the home network on 5 GHz to stay clear of the display's 2.4 GHz link. Choose one with a driver already in the Orin's Linux kernel. No model has been checked yet.

## 4. Audio pipeline

1. **Capture.** Auto (default) uses the line input while it has music, lets go after 5 s of silence, then uses the mic, then test songs. "Line" and "mic" use only that input. The two are never mixed: the mic would hear the same music late and with echo.
2. **Format.** Process at 44.1 kHz, which the separation model expects. The line input captures at 44.1 kHz; the mic is resampled from 48 kHz. Mono is copied to both model channels.
3. **Separation.** See section 5.
4. **Spectrum.** 128 logarithmic bands from 20 Hz to 20 kHz, from a filter bank on the incoming audio (bar height) and on each stem (color). Details are in section 7. Nothing in our software filters out the lowest bass.
5. **Levels.** Convert to dB, fit the height to the recent loudness of the music so quiet songs also fill the display, then fast rise and slower fall per band. Weak stems give way to the strongest in each band (`stem_focus`).
6. **Mic only:** a slow tone correction of what the separation model hears, which raises right colors in a simulated den from 58% to 63-65%.

The line input will give clearly better stems than the mic. The mic hears the room, talking and the speaker's own coloration, none of which the model was trained on.

## 5. Stem separation model

**Stage 1 is fast enough on the Orin's CPU with a short buffer (section 6.4).** On 50 songs, the strongest stem in a band was right about 73% of the time (section 5.1).

| Option | Delay | Quality (SDR, higher is better) | Verdict |
|---|---|---|---|
| **[StemgenRT-5.8](https://github.com/sweetspotsoundsystem/StemgenRT-5.8)** | 5.8 ms | 6.3 dB, the author's own test set | **Stage 1.** Downloadable ONNX weights, four stems |
| **Our own Orin-sized model** | 23–93 ms, our choice | Goal: beat stage 1 on the same songs | **Stage 2.** Trained to fill the Orin's GPU, see below |
| [RT-STT](https://arxiv.org/pdf/2511.13146) | 23 ms | 5.17 dB | 383K parameters. No released weights found, but a useful starting design for stage 2 |
| [Streamed HTDemucs](https://arxiv.org/pdf/2609.35397) | 23–93 ms on a desktop GPU | 7.0–8.5 dB | Too slow to run live here. Use it as the teacher for stage 2 |

The SDR figures use different test sets, so compare them loosely.

**License:** this is a noncommercial home project, so the StemgenRT [noncommercial weights license](https://raw.githubusercontent.com/sweetspotsoundsystem/StemgenRT-5.8/main/WEIGHTS-LICENSE.md) fits.

**Why tuning does not rescue HTDemucs.** A [TensorRT FP16 build](https://huggingface.co/MansfieldPlumbing/Demucs_v4_TRT) takes about 116 ms per 7.8 s window on an RTX 3090. The Orin Nano's GPU is the same generation with roughly 9 times less memory bandwidth and 17 times less raw compute, which suggests 1–2 s per window. Scaling from the streaming paper's RTX 5080 figure (20.6 ms per pass) suggests about 0.5 s. Both are estimates. A live display needs a fresh result at least every 25 ms or so, a gap of at least 20 times. Shortening the window would help, but not by that much.

**Stage 1 speed.** StemgenRT must process each 128-sample block in under 2.9 ms. Our version, tuned for the Orin's processor, takes 1.75 ms on three cores.

**Stage 2, the Orin-specific model.** StemgenRT was not designed around this board. A model that is would:
- work in 1,024-sample steps (23 ms), so GPU start-up cost is spread over eight times more audio;
- use only operations that TensorRT runs well in FP16, with fixed input shapes;
- be sized by measurement: grow it until the 99th-percentile step takes 12 ms on the Orin, about half the available time;
- optionally look ahead up to 93 ms for quality, if the added delay is acceptable;
- learn from HTDemucs outputs as well as a public stem dataset.

Training needs a desktop or rented GPU, not the Orin. Start stage 2 only once stage 1 is running, so there is something to compare against.

### 5.1 Stem quality on real music

Tested on the 50 MUSDB18 test songs, about 6 seconds each, on a PC with the same weights. "Right" means the stem that truly dominates a band (over 60% of its energy) is also the one the model picks.

| | All bands | Below 240 Hz |
|---|---|---|
| Right stem, 128 bands | 73% | 68% |

- With 64 bands, the result was 74%. Guessing from frequency alone got 55%.
- **By stem** (64 bands): drums 76%, bass 77%, other 77%, vocals 66%. Missed vocals mostly show as "other".
- **Weakest song:** 58%.
- **Median SDR:** drums 5.0 dB, bass 4.0 dB, vocals 5.3 dB, other 2.7 dB.
- Extra smoothing of the stem colors made them less accurate, so there is very little.

These clips are short, so the model has had only a few seconds to settle. Scripts are in `research/scores/`.

**GPU model tested (2026-12-30, 17 clean clips of 6.8 s, scored by share of color that goes to the right stem):**

| Setup | Right color | Extra delay |
|---|---|---|
| Live engine alone (CPU) | 70% | none |
| HTDemucs on the GPU, if the bars waited for it | about 84% | 0.17-0.27 s |
| HTDemucs on the GPU, bars live | 60% | none, but colors are stale |
| Live engine corrected by HTDemucs | 74% (vocals 53% to 63%) | none |

One HTDemucs pass over 2 s of sound takes 106 ms. Running it beside the live engine for 60 s raised separation from 1.78 to 2.02 ms a block, and the buffer hid every late block. None of this was measured through the microphone. HTDemucs has no strings, synthesizer or wind stems.

## 6. Orin tuning

The software targets this board only. No portability layer beyond the display output driver.

### 6.1 What the board offers

| Resource | [Orin Nano 8GB](https://robu.in/wp-content/uploads/2023/10/jetson-orin-datasheet-nano-modules-012025-nv.pdf) | Used for |
|---|---|---|
| GPU | 1,024 CUDA cores, 32 tensor cores, up to 1,020 MHz | Free in stage 1; the stage 2 model later |
| CPU | 6 × Cortex-A78AE, up to 1.7 GHz | Separation on cores 3–5; audio, spectrum, drawing and Wi-Fi on cores 0–2 |
| Memory | 8 GB shared by CPU and GPU, 102 GB/s | No copying between CPU and GPU |

Its datasheet lists no NVDLA or PVA accelerator, so the GPU is the only dedicated AI engine. Drawing 4,096 pixels is trivial, so it stays on the CPU and leaves the GPU to the model.

### 6.2 System setup

The Orin is new and the microSD card is blank, so this is a clean install with nothing to preserve.

- **JetPack 7.2.1** (Ubuntu 24.04, Python 3.12, TensorRT 10.16.2). StemgenRT needs Python 3.12, and there is an [ONNX Runtime build verified on the Orin Nano Super](https://github.com/straga/jetson-jp7-onnxruntime) for 7.2. JetPack 7.2 has [no microSD image](https://forums.developer.nvidia.com/t/jetpack-7-2-jetson-software-goes-agentic-with-jetson-linux-39-2/372060); it installs from a USB stick.
- **Hold off on 7.2.2.** It [reportedly ships TensorRT 11.4.1](https://physicalfleet.io/jetson-tools/jetpack-versions), while NVIDIA's [11.4.0 migration page](https://docs.nvidia.com/deeplearning/tensorrt/latest/api/migration/tensorrt-10x-to-11x-jetson.html) said Jetson was not yet supported. Let that settle.
- **Fallback:** JetPack 6.2.x, with Python 3.12 installed separately.
- **Firmware:** the 7.2.1 USB installer needs board firmware 36.0 or newer. Older boards must go through a JetPack 5.1.3 microSD card first.
- **Version pinning:** 7.2.1 and 7.2.2 reportedly share one package source, so an ordinary upgrade could bring in TensorRT 11. The setup script (`setup/orin_setup.sh`) pins 7.2.1 and TensorRT 10.16.2.
- **Audio services:** the script disables PipeWire and PulseAudio, so our software opens ALSA devices directly. Choose the soundcard and mic by name: a JetKVM is plugged into the Orin and also shows up as a USB audio device.
- **MAXN SUPER power mode:** `sudo nvpmodel -m 2`, then `sudo jetson_clocks` to pin the clocks. Check with `sudo nvpmodel -q`. Some JetPack 7.2 users [did not see this mode](https://forums.developer.nvidia.com/t/25w-and-maxn-super-not-seen-in-jetpack-7-2/372627?page=2) and had to point the system at the Super config file; back up the original first.
- **Cooling:** the board slows itself when over its power or heat budget. Run the fan at full speed and test for 30 minutes inside the finished enclosure.
- **Headless:** no desktop, which frees memory and GPU time.

### 6.3 Pipeline

- **C++ with no memory allocation in the live loop.** Python is for setup and experiments.
- **Core assignment:** separation uses cores 3–5, one for each of the model's three networks, at real-time priority. Audio capture (also real-time), spectrum, drawing, network output and Linux share cores 0–2.
- **Separation engine:** StemgenRT's C++ engine with our Arm code (`cpu-model/`), 32-bit weights. 16-bit saved only about 0.02 ms and was less exact.
- **Three-block buffer (8.7 ms)** after separation, to hide rare short stalls. It delays only the colors.
- **Lock-free ring buffers** between jobs. If one falls behind, drop old data and never block audio.
- **Stage 2 only: shared memory buffers.** Audio blocks are small, and [NVIDIA recommends pinned memory](https://docs.nvidia.com/cuda/cuda-for-tegra-appnote/index.html) for small buffers used by both CPU and GPU. Buffers only the GPU touches stay in device memory.
- **Stage 2 only: TensorRT FP16 engine**, built on the Orin, with fixed shapes, warmed up before audio starts. Use explicitly typed FP16 models (NVIDIA ModelOpt AutoCast), because TensorRT 11 removes the older precision flags.
- **INT8** only if FP16 is too slow, and only after listening tests.
- **Real-time kernel** only if audio dropouts remain after the steps above. NVIDIA labels its Orin version [developer-preview quality](https://docs.nvidia.com/jetson/archives/r39.2.2/DeveloperGuide/SD/Kernel/RealTimeKernel.html).

**Bars and colors belong to the same moment (since 2.9).** Bar height comes from the incoming audio, held back until the model has separated it. The model only decides color, meaning each stem's share of each band. If a block is missing, the bars still move and the last colors hold.

### 6.4 Benchmark results

Measured on the Orin with the real model in MAXN SUPER, 2026-12-30. Each block is 2.90 ms of audio.

| StemgenRT on | Run | Median | 99th percentile | Worst | Late blocks |
|---|---|---|---|---|---|
| ONNX Runtime, 3 threads | 60 s | 7.701 ms | 7.952 ms | 11.106 ms | all |
| Author's C++ engine, 3 threads | 60 s | 2.293 ms | 2.378 ms | 7.816 ms | 12 |
| **Our Arm version, 3 threads** | **10 min** | **1.749 ms** | **1.765 ms** | **6.354 ms** | **5 of 206,718** |
| Our Arm version, light simulated load on cores 0–2 | 60 s | 1.770 ms | 1.817 ms | 1.911 ms | 0 |

- **The original pass mark was not met.** It asked for a 99th percentile under 2.0 ms, which passed, and no late blocks, which failed. We now accept late blocks that a short buffer hides, because this is a display and a few milliseconds are not visible.
- **Buffer, tested with the full live engine:** 10 minutes of a synthetic clip, drawing at 60 frames a second, with the quiet fan profile. Seven blocks finished late, the furthest by 4.120 ms, and a two-block buffer (5.8 ms) hid them all. A 30-second run reached 4.768 ms, so the engine now uses three blocks (8.7 ms) for more margin. With three blocks, 60 seconds of real songs passed, with the furthest at 4.981 ms.
- **Drawing** takes 3.5 ms of each 16.7 ms frame, on one of cores 0–2.
- **Cause of the stalls: unknown.** Memory shared between the cores is a guess. No device interrupts reached the separation cores in the runs checked.
- **Accuracy:** our version matches the author's engine to 132 dB on a synthetic test signal.
- **Heat:** the CPU levelled off below 42 °C with the fan at full speed, and at about 54 °C with the quiet fan profile (about 1,880 rpm). Both on the open bench. Repeat inside the enclosure.
- **One thread is too slow** (about 4.1 ms per block).
- **GPU not tested.** The CPU is fast enough, and leaving the GPU free suits stage 2.

## 7. Display

Default stem colors, editable in config:

| Vocals | Drums | Bass | Other |
|---|---|---|---|
| Magenta `#FF2D95` | Amber `#FFB000` | Blue `#2060FF` | Green `#20E070` |

**Bands:** 128, one per pixel column, evenly spaced on a log scale from 20 Hz to 20 kHz. Two pixels per band is optional. The count follows the panel width.

**Analysis:** a bank of filters replaces the windowed transforms. Each filter is as wide as its band, but never narrower than 5 Hz (`bass_width`, adjustable from 2 to 10).

- Test tones at 20, 25, 31.5 and 40 Hz each peak in the correct column at the correct level.
- Low E and A on a bass (41 and 55 Hz) show as two peaks with a 12 dB dip between them.
- A kick drum gets within 6 dB of its peak in about 66 ms.
- Below about 90 Hz, neighboring columns overlap and form a smooth curve. Fully separate 1 Hz columns would lag by most of a second.

**Looks,** switchable while running. The drawing code is `render/looks.hpp`.

- **Layers (default).** All four stems across the full width, see-through, with bright edges. Overlaps add as light.
- **Mirror.** Layers, growing up and down from the middle.
- **Ridges.** Glowing outlines with fading trails.
- **Flames.** Outlines that drift upward.
- **Blended.** One bar per band, in the mixed color of its stems.
- **Sections.** Four zones, one per stem.

Bar height comes from the live sound, and the separator only decides how it is shared among stems.

Mix colors in linear light and apply gamma once, on the Orin. Cap brightness in the ESP32 firmware so a bad frame cannot exceed the power budget.

## 8. Orin to display link

**Dedicated Wi-Fi.** The ESP32 hosts its own WPA2 network and only the Orin joins it. Frames never touch the home router. USB stays for flashing, bench tests and fault-finding.

- **Orin side:** uses the Orin's Wi-Fi card, which must support 2.4 GHz. **The Orin must also have Ethernet or a USB Wi-Fi adapter** (section 3.5). Connect it and confirm remote access works over it before joining the built-in Wi-Fi to the display. Turn off Wi-Fi power saving.
- **Channel:** fixed at 1, 6 or 11, whichever a scan shows is quietest. Turn off Bluetooth on both ends.
- **Transport:** UDP to one address. No retries at application level, because a late frame is worthless.
- **Packets:** three complete rows each (1,152 bytes at 24-bit), so a frame is 11 packets. The header has version, pixel format, frame number and first row. Wi-Fi and UDP already check for corruption.
- **Lost packet:** those rows keep their previous image for one frame. A frame that arrives out of date is dropped.
- **Buffers:** double buffered. Show the frame when complete, or after 12 ms if packets are missing. Fade to black after 1 s of silence.
- **Handshake:** on joining, the ESP32 reports its width, height and pixel formats. The Orin refuses to send on a mismatch.

Data needed, including about 8% overhead:

| Display | 24-bit, 30 FPS | 24-bit, 60 FPS |
|---|---|---|
| **128×32 (this build)** | 3.2 Mbps | **6.4 Mbps** |
| 128×64 | 6.4 Mbps | 12.7 Mbps |
| 256×64 | 12.7 Mbps | 25.5 Mbps |

Espressif measured [about 30 Mbps](https://docs.espressif.com/projects/esp-idf/en/v6.0/esp32s3/api-guides/wifi-driver/wifi-performance-and-power-save.html) of UDP into an ESP32-S3 over the air in its lab. A den with neighbors' Wi-Fi, and a chip also driving panels, will do worse. Plan on 10–12 Mbps until measured. This build runs at 60 FPS and drops to 30 automatically if losses stay above 2%.

### 8.1 Main risk: panel driving can disturb the ESP32's own Wi-Fi

The [HUB75 library](https://github.com/mrcodetastic/ESP32-HUB75-MatrixPanel-DMA) warns that its fast panel signals can interfere with Wi-Fi on some boards. [Users report](https://github.com/mrcodetastic/ESP32-HUB75-MatrixPanel-DMA/discussions/258) lag spikes and dropped connections on some boards, including the Adafruit MatrixPortal S3, while others are stable. I found no report either way for the Waveshare board.

**Test this as soon as the board arrives:** 60 FPS for 30 minutes at the real distance, panels lit. Pass is under 1% lost packets and no gap over 100 ms. If it fails, in this order:
1. Try other panel clock speeds, and move the ribbon cable away from the antenna.
2. Try Adafruit's Protomatter library, which one user found kept Wi-Fi reliable.
3. Receive Wi-Fi on a second small ESP32-S3 a few inches away, wired to the driver board.

## 9. Moving to denser panels later

Width, height, chain order, rotation, color order and frame rate live in one config file. The renderer draws to a canvas of any size, and only a small output driver knows about hardware.

| Target | What changes |
|---|---|
| Same 128×32 pixels, finer pitch | Nothing but the panels |
| 128×64 (two 64×64 panels) | Config, the panels' extra "E" address line, a larger supply. 30 FPS is comfortable on paper; 60 FPS depends on measured Wi-Fi |
| 256×64 | 30 FPS is borderline over Wi-Fi. Also needs the ESP32-S3's PSRAM for panel data, which the library limits to about a 13 MHz panel clock, so expect fewer brightness steps or a lower refresh rate |
| Larger | Change the output driver to an Ethernet LED receiver card such as the Colorlight 5A-75B. It needs a wired gigabit link, so a small computer would have to sit at the display and receive the Wi-Fi |

Up to 128×64, panel data should fit in the ESP32's internal memory. Wi-Fi uses the same memory, so check free memory during the test in 8.1. The [open-source Colorlight sender](https://github.com/haraldkubota/colorlight) ships an x86 network library that would need rebuilding.

## 10. Power and wiring

- Feed each panel directly from the 5 V supply with its own leads. Do not run panel current through a USB port.
- The Orin keeps its own power supply.
- Tie the 5 V supply ground, panel grounds and driver board ground together.
- Mount the driver board with its antenna clear of the panels, ribbon, power supply and any metal enclosure.
- Before plugging in USB for bench tests while the 5 V supply is also on, check the driver board's schematic for back-feed protection between USB and the 5 V input. I could not confirm this.
- Fuse the 5 V output, and check polarity before first power-up. Reversed power destroys panels.

## 11. Latency

Measured on the Orin on 2026-12-31: six stems, microphone, MAXN SUPER.

| Stage | Delay | How it was found |
|---|---|---|
| Capture buffer | median 1 ms, 95th percentile 3 ms | ALSA status, 206 readings. Leaves out the microphone and USB |
| Engine, sound to picture | 183–189 ms | `delay_ms` in the status file |
| of that, sound after the drawn moment | 49 ms | 17 blocks, fixed in `big_model.py` |
| of that, two passes | about 110 ms | One pass: median 53 ms |
| of that, margin | about 24 ms | 12 ms in `big_model.py`, 4 blocks in `engine.cpp` |
| Engine to a viewer on the Orin | median 0.33 ms, 95th percentile 0.44 ms | 1,201 frames, before the page moved to a WebSocket |
| Wired home network | 0.2 ms | 50 pings |
| **Sound in the engine to a frame at a viewer on the Orin** | **214–218 ms** | Sound level against picture brightness, two runs |
| Browser and screen | 10–40 ms | Estimate |
| Network to the panels and their refresh | 5–20 ms | Estimate; replaces the browser and screen |

The 214–218 ms also hold the wait for the next frame (up to 17 ms), drawing, and the bars' own rise. The room was mostly quiet, so the match was weak (correlation 0.28 to 0.41, against about 0.02 at other delays), but both runs agree with the stages above. It should be repeated with music.

**Rise time of a band** after a steady tone starts, to within 6 dB of its final level:

| Band | `bass_width` 5 Hz | `bass_width` 10 Hz |
|---|---|---|
| 39–98 Hz | about 100 ms | about 50 ms |
| 198 Hz | 48 ms | 48 ms |
| 1 kHz | 10 ms | 10 ms |
| 4 kHz | 4 ms | 4 ms |

**The graphics chip is the limit:** 98% busy at its top clock, with 35% of the memory speed used and about half of the 8 GB free. Even an infinitely fast chip would leave about 105 ms. Still to test, once the line input works: windows shorter than 2 s, and less sound after the drawn moment.

**Why the bars wait for the colors:** in a test on 17 clips, live bars with colors 167 ms or more late got about 60% of the colors right, against 84% when both belonged to the same moment.

## 12. Software

- **Orin:** JetPack 7.2.1, ALSA and C++, set up as in section 6. TensorRT and CUDA only for stage 2.
- **ESP32-S3:** Arduino or ESP-IDF with ESP32-HUB75-MatrixPanel-DMA.
- **Simulator:** an on-screen 128×32 output driver, so visuals can be built before hardware arrives.

## 13. Build order

1. Done: set up the Orin and run the speed benchmark (section 6.4). The live engine is in `engine/`; it passed a 10-minute test on the Orin. It now runs as the service `spectrum-engine`, looping real song clips. It takes live sound from the UMIK-1 when the source is `auto` or `mic`.
2. Build the visuals against the simulator.
3. Done: UMIK-1. Next: connect the mixer and the USB line input; check level, hum and a 20 Hz–20 kHz sweep.
4. Bring up the panels and driver board with test patterns.
5. Join the two halves over Wi-Fi and run the test in section 8.1. Bench-test over USB first if it helps.
6. Done from the engine to a viewer on the Orin (section 11). Next: measure to the panels with a phone's slow-motion camera.
7. Start the custom Orin model (section 5, stage 2).

## 14. Open items

- Panel pitch, which sets the physical size.
- Whether the buffer holds with live sound capture running.
- Where stage 2 training would run.
- Which mixer, and that its output fits the USB line input.
- Whether the Waveshare board keeps a clean Wi-Fi link while driving panels (section 8.1).
- Enclosure, diffuser and mounting.
