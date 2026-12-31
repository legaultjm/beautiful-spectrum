# Panel board

Firmware for the ESP32-S3 board that drives two 64×32 HUB75 panels side by side (128×32). It hosts its own Wi-Fi network, only the Orin joins it, and it shows the finished frames the engine sends. **Tested on the board without panels on December 31, 2026: 7,200 of 7,200 frames arrived and were drawn in two minutes. Not tested with panels yet.**

Board: Seengreat RGB Matrix HUB75 S3 (ESP32-S3-WROOM-1-N16R8). Another board needs its own pins in `src/main.cpp`.

1. Leave the panels unplugged. Connect the board's **USB/download port** (not "Power Type-C") to a rectangular USB port on the Orin, with a cable that carries data.
2. `bash panel/flash.sh`. It installs PlatformIO in its own folder, makes a random Wi-Fi password in `include/secret.h` (never committed), builds and flashes. If the board isn't found: hold BOOT, tap EN, let go of BOOT.
3. `bash panel/join.sh`. It joins the Orin's built-in Wi-Fi to the board and starts a small service that joins again after the board restarted. The Orin must be on Ethernet.
4. `python3 panel/panel.py test 1800` runs the link at 60 frames a second for 30 minutes. A pass is under 1% lost, no gap over 100 ms and at least 98% of the frames drawn.
5. With everything off, connect the panels: ribbon from the board to panel 1's IN, ribbon from panel 1's OUT to panel 2's IN. Feed both panels straight from a 5 V, 10 A supply, join its ground to the board's, and leave the board's own panel power output empty. Check the polarity twice.
6. `python3 panel/panel.py pattern 5`: left panel red, right panel blue, white dot at the top left, green line at the bottom. Then repeat step 4 with the panels lit.
7. `bash panel/live.sh` sends the live spectrum to the board, beside the web page. `bash panel/live.sh off` stops that.

Later updates go over the display network: `bash panel/flash.sh --wifi`.

- **Current limit:** frames that would draw more than an estimated 3 A for both panels are dimmed (`MAX_MA`). The estimate is a guess until measured.
- **Panel chips:** ordinary shift-register chips work. S-PWM chips such as ICN2053 and ICN2153 don't.
- **Wi-Fi:** channel 6 by default. For another one, add `-DWIFI_CHANNEL=1` or `11` to `build_flags`.
- **Spoken messages:** with a small speaker on the board's 2-pin speaker connector (neither pin is ground), it says "Connected to the Orin" when the Orin joins, and "No connection to the Orin" when it's missing, repeated every 30 seconds. `VOICE_VOLUME` sets the loudness (0 to 100, 0 is silent). A microphone in the same room hears it too, so the bars may jump.
