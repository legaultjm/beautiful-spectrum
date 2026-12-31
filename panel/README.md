# Panel board

Firmware for the ESP32-S3 board that drives two 64×32 HUB75 panels side by side (128×32). It hosts its own Wi-Fi network, only the Orin joins it, and it shows the finished frames the engine sends. **It builds, but it has not run on the board yet.**

Board: Seengreat RGB Matrix HUB75 S3 (ESP32-S3-WROOM-1-N16R8). Another board needs its own pins in `src/main.cpp`.

1. Leave the panels unplugged. Connect the board's **USB/download port** (not "Power Type-C") to a rectangular USB port on the Orin, with a cable that carries data.
2. `bash panel/flash.sh`. It installs PlatformIO in its own folder, makes a random Wi-Fi password in `include/secret.h` (never committed), builds and flashes. If the board isn't found: hold BOOT, tap EN, let go of BOOT.
3. `bash panel/join.sh`. It joins the Orin's built-in Wi-Fi to the board. The Orin must be on Ethernet.
4. `python3 panel/panel.py test 1800` runs the link at 60 frames a second for 30 minutes. A pass is under 1% lost and no gap over 100 ms.
5. With everything off, connect the panels: ribbon from the board to panel 1's IN, ribbon from panel 1's OUT to panel 2's IN. Feed both panels straight from a 5 V, 10 A supply, join its ground to the board's, and leave the board's own panel power output empty. Check the polarity twice.
6. `python3 panel/panel.py pattern 5`: left panel red, right panel blue, white dot at the top left, green line at the bottom. Then repeat step 4 with the panels lit.
7. Start the engine with `--panel 192.168.4.1`.

Later updates go over the display network: `bash panel/flash.sh --wifi`.

- **Current limit:** frames that would draw more than an estimated 3 A for both panels are dimmed (`MAX_MA`). The estimate is a guess until measured.
- **Panel chips:** ordinary shift-register chips work. S-PWM chips such as ICN2053 and ICN2153 don't.
- **Wi-Fi:** channel 6 by default. For another one, add `-DWIFI_CHANNEL=1` or `11` to `build_flags`.
