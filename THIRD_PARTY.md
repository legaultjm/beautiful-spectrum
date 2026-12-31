# Third-party software, models and data

Nothing below is stored in this repository, except the two short spoken clips. `install.sh` and `cpu-model/build.sh` download what is needed from its authors.

| What | Used for | License |
|---|---|---|
| [StemgenRT-5.8](https://github.com/sweetspotsoundsystem/StemgenRT-5.8) code, v0.9.0 | The optional model for the processor (`cpu-model/`) | MIT, Phil Wang and Axel Delafosse |
| StemgenRT "Balanced" weights | Same. Downloaded by `cpu-model/build.sh` only | **CC BY-NC-SA 4.0: noncommercial use only**, credit Axel Delafosse / StemgenRT |
| [Demucs](https://github.com/adefossez/demucs), HTDemucs and its 6-stem version | Stem separation | MIT |
| [PyTorch](https://pytorch.org) | Runs HTDemucs | BSD-3-Clause |
| [ESP32-HUB75-MatrixPanel-DMA](https://github.com/mrcodetastic/ESP32-HUB75-MatrixPanel-DMA) | Drives the panels (`panel/`), downloaded by the build | MIT |
| [Arduino core for ESP32](https://github.com/espressif/arduino-esp32), via [pioarduino](https://github.com/pioarduino/platform-espressif32) | Same | LGPL 2.1; the platform is Apache 2.0 |
| [Piper](https://github.com/rhasspy/piper) voice "LibriTTS high" | Spoke the two clips in `panel/voice/` | Voice data [LibriTTS](http://www.openslr.org/60/), CC BY 4.0 |
| [ES8311 driver](https://github.com/espressif/esp-bsp/tree/master/components/es8311) | Settings for the panel board's sound chip in `panel/src/voice.hpp` | Apache 2.0, Espressif |
| [SCNet](https://github.com/starrytong/SCNet) | Comparison only (`research/scores/delayed.py`) | MIT |
| [MUSDB18](https://sigsep.github.io/datasets/musdb.html) | Accuracy scores only | Noncommercial research use; not included |

`cpu-model/make_orin_headers.py` holds short excerpts of StemgenRT's MIT-licensed code, which it replaces with Arm versions:

> Copyright (c) 2025 Phil Wang. Copyright (c) 2026 Axel Delafosse. Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions: The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
