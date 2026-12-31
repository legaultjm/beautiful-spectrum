# Build guide

From a new Jetson Orin Nano to a running display. You need a Mac or PC for the downloads, and a monitor and keyboard for the first hour. No Orin yet? [Try it on a PC](../README.md#try-it-on-a-pc).

## Parts

| Part | Used here | Notes |
|---|---|---|
| Computer | Jetson Orin Nano Developer Kit, 8 GB | With its own fan and 19 V supply |
| Storage | microSD, 64 GB or larger, UHS-1 | The separation model and its software take about 6 GB |
| Installer | USB stick, 16 GB or larger | Erased by the install |
| Microphone | miniDSP UMIK-1 | The engine looks for this model. Each one has its own calibration file |
| Line input | USB stereo line input | Any that Linux supports. Planned here: Cubilux RCA-to-USB-A cable. Not yet tried with real hardware |
| Network | Ethernet or a USB Wi-Fi adapter | The built-in Wi-Fi is meant for the panels later |
| Panels *(not built yet)* | Two 64×32 HUB75, 1/16 scan | Same batch, so that colors match. Avoid S-PWM driver chips such as ICN2153 |
| Panel driver *(not built yet)* | Waveshare ESP32-S3 RGB Matrix board | [Why an ESP32](design.md#2-can-the-orin-nano-drive-hub75-directly) |
| Panel power *(not built yet)* | 5 V, 10 A supply, and a 1000–2000 µF capacitor per panel | See [power and wiring](design.md#10-power-and-wiring) |

## 1. Update the Orin's firmware

Never cut power during an update.

1. With no card or stick inserted, power on and press **Esc** at the NVIDIA logo. Read the firmware version.
2. **36.0 or higher:** go to part 2. The next steps are for older firmware only.
3. Write `JP513-orin-nano-sd-card-image_b29.zip` from [NVIDIA's JetPack 5.1.3 page](https://developer.nvidia.com/embedded/jetpack-sdk-513) to the microSD card with [balenaEtcher](https://etcher.balena.io/), start from it, and finish Ubuntu's setup.
4. Run `sudo reboot`, let the update finish, and check that `sudo nvbootctrl dump-slots-info` shows 35.5.0.
5. Install the second update:
   ```bash
   sudo apt update
   sudo apt install nvidia-l4t-jetson-orin-nano-qspi-updater
   sudo reboot
   ```
6. The screen may now stay black, because this card no longer matches. Power off, then check in the Esc menu that the version is 36.0 or higher.

## 2. Install JetPack 7.2.1

1. Download the [7.2.1 installer](https://developer.nvidia.com/embedded/jetpack/downloads/archive-7.2.1), not 7.2.2, and write it to the **USB stick** with Etcher.
2. Insert the microSD card and the stick. Power on, press **Esc**, open **Boot Manager** and choose the stick.
3. When asked about a firmware update, **press Y within 30 seconds**. If you miss it, restart and try again.
4. Choose **Install Jetson ISO r39.2.1**, then the microSD card.
5. Remove the stick, finish Ubuntu's setup, connect to the internet, and **skip any software update it offers**.

## 3. Prepare the Orin

```bash
sudo apt update && sudo apt install -y git
git clone https://github.com/legaultjm/beautiful-spectrum
cd beautiful-spectrum
sudo bash setup/orin_setup.sh check      # shows the versions, changes nothing
sudo bash setup/orin_setup.sh lock       # stay on JetPack 7.2.1
sudo bash setup/orin_setup.sh install    # NVIDIA's software and build tools
sudo reboot
```

Then, back in the same folder:

```bash
sudo bash setup/orin_setup.sh preview    # lists what the next step turns off
sudo bash setup/orin_setup.sh slim       # turns off the desktop and extras
sudo bash setup/orin_setup.sh perf       # full speed; say YES if it asks to restart
sudo reboot
```

After this there is no desktop: use the keyboard and monitor in text mode, or `ssh`. `undo` brings it back. Automatic updates are off, so run `sudo apt update && sudo apt upgrade` yourself now and then. The lock keeps JetPack at 7.2.1.

## 4. Install the display

```bash
bash install.sh
```

It builds the programs, downloads the separation model (about 6 GB with its software), puts everything in `~/spectrum`, installs the admin page, starts the services and shows the page's address. The last step prepares the model for the Orin's graphics chip and takes a few minutes. You can run the installer again after an update.

After a start, the bars are gray for about 20 seconds while the model loads.

Open that address, `http://YOUR-ORIN:8080`, on a computer or phone in the same network. **The page has no password**, so keep it inside your home network.

## 5. Connect the sound

**Microphone**
1. Plug the UMIK-1 into the Orin and point it at the ceiling, away from the fan.
2. Get its calibration file from [miniDSP](https://www.minidsp.com/products/acoustic-measurement/umik-1) with the serial number printed on it. Take the **90-degree** file.
3. Save it as `~/spectrum/calibration/mic.txt`. The engine picks it up within a second.

**Line input**
1. Connect a stereo source or a mixer's stereo output to the USB line input, and plug it into the Orin.
2. Play something loud and run `cat /dev/shm/spectrum-status.json`. `source` should be `line`. Turn the level up or down until `peak_db` stays below -6.
3. If it hums with nothing playing, two of your devices share a ground loop. A ground loop isolator between them helps.

With `"source": "auto"` ("Best available" on the admin page) the line input wins while it has music, and the microphone takes over after 5 seconds of silence.

**No sound source yet?** Choose the source "Demo" on the admin page for made-up music, or save your own music as `~/spectrum/music.f32` and use `"file"`:

```bash
ffmpeg -i song.flac -ac 2 -ar 44100 -f f32le ~/spectrum/music.f32
sudo systemctl restart spectrum-engine
```

## 6. Settings

Change them on the admin page, or edit `~/spectrum/config.json` with `sudo`. The engine re-reads it within a second. Every key is in [Frames, settings and status](frame_and_control.md).

| Try | Setting |
|---|---|
| Guitar and piano as own stems | `"model": "accurate_6"`. The bars are gray for 10 to 20 seconds while it switches |
| Low notes that show about 50 ms sooner, but blur together more | `"bass_width": 10` |
| Another look | `"layout": "outline"`, `"flames"`, `"waterfall"`, … |
| Cleaner colors, fewer mixed ones | `"stem_focus"` from 0 to 100 |

## If something is wrong

| What you see | Try |
|---|---|
| No status file | `journalctl -u spectrum-engine -n 30` |
| `source` is `none` | `arecord -l` should list the microphone or line input. Try another USB port and cable |
| `late_blocks` grows | `sudo nvpmodel -q` should say MAXN SUPER, and nothing else should use the graphics chip |
| The line input is ignored | The source must be "Best available" or "Line in only", not "Microphone only" |
| The picture feels late | About 0.2 s is normal. **Measure delay** on the admin page times it: hold a phone near the microphone, with no music playing |
| Bars stay gray, `model` is `loading` or `failed` | `journalctl -u spectrum-big -n 30` |

To remove it: `sudo systemctl disable --now spectrum-engine spectrum-demo spectrum-big spectrum-web`, then delete those four files in `/etc/systemd/system/`, `/etc/sudoers.d/spectrum-web`, `/opt/spectrum-web`, `/var/lib/spectrum-web` and `~/spectrum`.
