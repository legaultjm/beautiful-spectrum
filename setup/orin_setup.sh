#!/usr/bin/env bash
# Sets up a fresh Jetson Orin Nano (JetPack 7.2.1) for the stem spectrum display.
# Run the steps in this order, on the Orin:
#   sudo bash orin_setup.sh check     show versions, power modes, running services (changes nothing)
#   sudo bash orin_setup.sh lock      stay on JetPack 7.2.1, stop automatic updates
#   sudo bash orin_setup.sh install   CUDA, TensorRT, build tools, SSH, ALSA
#   sudo bash orin_setup.sh preview   list what "slim" would turn off (changes nothing)
#   sudo bash orin_setup.sh slim      turn off the desktop and unneeded services
#   sudo bash orin_setup.sh perf      MAXN SUPER, pinned clocks, Wi-Fi power saving off
#   sudo bash orin_setup.sh undo      put the services, desktop, clocks and Wi-Fi setting back
# Nothing is uninstalled. "slim" only disables, so "undo" can restore it.
set -euo pipefail

ROOT="${ORIN_ROOT:-}"            # only for testing
STATE="$ROOT/var/lib/orin-setup"
PIN="$ROOT/etc/apt/preferences.d/orin-lock.pref"
CLOCKS="$ROOT/etc/systemd/system/orin-clocks.service"
WIFI="$ROOT/etc/NetworkManager/conf.d/90-orin-wifi-powersave.conf"
CDI="$ROOT/etc/systemd/system/nvidia-cdi-refresh.service.d/10-after-nvpmodel.conf"
NVCONF="$ROOT/etc/nvpmodel.conf"

# Automatic updates: CPU spikes, and they could move the board to JetPack 7.2.2.
UPDATES=(unattended-upgrades.service apt-daily.timer apt-daily-upgrade.timer)

# Not used by this project. Entries that are not installed are skipped.
EXTRAS=(
  bluetooth.service ModemManager.service nvargus-daemon.service
  cups.service cups.socket cups.path cups-browsed.service
  gnome-remote-desktop.service colord.service packagekit.service
  snapd.service snapd.socket snapd.seeded.service
  docker.service docker.socket containerd.service
  smbd.service nmbd.service rpcbind.service rpcbind.socket iperf3.service
  lttng-sessiond.service kerneloops.service whoopsie.service whoopsie.path apport.service
  motd-news.timer update-notifier-download.timer update-notifier-motd.timer
  fwupd-refresh.timer man-db.timer
)

# Ubuntu's OpenCV 4.6 headers. NVIDIA's OpenCV 4.8 replaces them, so "install" may remove these only.
SWAPPED=(
  libopencv-core-dev libopencv-dnn-dev libopencv-flann-dev libopencv-imgcodecs-dev libopencv-imgproc-dev
  libopencv-ml-dev libopencv-photo-dev libopencv-shape-dev libopencv-video-dev libopencv-viz-dev
)

# Desktop sound servers. They can hold the USB soundcard and mic; we use ALSA directly.
SOUND=(pipewire.socket pipewire.service pipewire-pulse.socket pipewire-pulse.service
       wireplumber.service pulseaudio.socket pulseaudio.service)

say()  { printf '%s\n' "$*"; }
die()  { printf 'STOP: %s\n' "$*" >&2; exit 1; }
state_of() { systemctl "${@:2}" is-enabled "$1" 2>/dev/null || true; }
on_721() { grep -q 'R39 .*REVISION: 2\.1' "$ROOT/etc/nv_tegra_release" 2>/dev/null; }

need_721() { on_721 || die "this is not Jetson Linux 39.2.1 (JetPack 7.2.1). Run 'check' and send me the output."; }

# Remember a unit's original state once, then turn it off.
turn_off() {
  local unit=$1 scope=${2:-system} now
  if [ "$scope" = user ]; then now=$(state_of "$unit" --global); else now=$(state_of "$unit"); fi
  case "$now" in enabled|enabled-runtime) ;; *) return 0 ;; esac
  grep -qxF "$scope $unit" "$STATE/disabled" 2>/dev/null || echo "$scope $unit" >> "$STATE/disabled"
  if [ "$scope" = user ]; then systemctl --global disable "$unit" >/dev/null 2>&1
  else systemctl disable --now "$unit" >/dev/null 2>&1; fi || { say "  could not turn off $unit"; return 0; }
  say "  off: $unit"
}

cmd_check() {
  say "== Version";      cat "$ROOT/etc/nv_tegra_release" 2>/dev/null || say "not found"
  on_721 && say "OK: JetPack 7.2.1" || say "NOT JetPack 7.2.1"
  say "== Board config (the TNSPEC line should end in -super)"
  grep TNSPEC "$ROOT/etc/nv_boot_control.conf" 2>/dev/null || say "not found"
  say "== Power modes";  grep -o 'POWER_MODEL ID=.*NAME=[A-Za-z0-9_]*' "$NVCONF" 2>/dev/null || say "not found"
  nvpmodel -q 2>/dev/null || true
  say "== GPU packages"; dpkg-query -W -f='${Package} ${Version}\n' 'nvidia-jetpack' 'tensorrt' 'libnvinfer-dev' 'libnvinfer1*' 2>/dev/null || true
  say "== Memory";       free -h || true
  say "== Startup";      systemctl get-default || true
  say "== Running services"; systemctl list-units --type=service --state=running --no-pager --no-legend || true
  say "== Sound inputs"; arecord -l 2>/dev/null || say "none, or alsa-utils not installed"
}

cmd_lock() {
  need_721
  mkdir -p "$STATE" "$(dirname "$PIN")"
  cat > "$PIN" <<'PINS'
# Written by orin_setup.sh: stay on JetPack 7.2.1. Delete this file to allow upgrades.
Package: nvidia-l4t-*
Pin: version 39.2.1*
Pin-Priority: 990

Package: nvidia-*
Pin: version 7.2.1-*
Pin-Priority: 990

Package: tensorrt* libnvinfer* libnvonnxparsers* python3-libnvinfer*
Pin: version 10.16.2*
Pin-Priority: 990

Package: libnvvpi4 vpi4-* python3*-vpi4
Pin: version 4.1.4*
Pin-Priority: 990
PINS
  say "Version lock written to $PIN"
  local u; for u in "${UPDATES[@]}"; do turn_off "$u"; done
  say "Automatic updates are off. Security updates are now up to you: sudo apt update && sudo apt upgrade"
}

cmd_install() {
  need_721
  [ -f "$PIN" ] || die "run 'lock' first, or this could install JetPack 7.2.2."
  local jp plan extra
  local tools=(openssh-server alsa-utils libasound2-dev python3-venv python3-pip g++ cmake git)
  apt-get update
  jp=$(apt-cache madison nvidia-jetpack | awk '$3 ~ /^7\.2\.1-/ {print $3; exit}')
  [ -n "$jp" ] || die "nvidia-jetpack 7.2.1 is not in the NVIDIA repository any more."
  # Rehearse first, and refuse if anything newer than 7.2.1 would come in.
  plan=$(LC_ALL=C apt-get -s install "nvidia-jetpack=$jp" "${tools[@]}") || die "apt cannot install nvidia-jetpack $jp cleanly. Nothing was changed."
  if grep -Eq '^Inst (nvidia-l4t-[^ ]+ .*\(39\.2\.([2-9]|1[0-9])|nvidia-[^ ]+ .*\(7\.2\.[2-9]|(tensorrt|libnvinfer|libnvonnxparsers|python3-libnvinfer)[^ ]* .*\(1[1-9]\.)' <<<"$plan"; then
    die "apt would pull in versions newer than JetPack 7.2.1. Nothing was changed."
  fi
  extra=$(awk '$1 == "Remv" {print $2}' <<<"$plan" | grep -vxF "$(printf '%s\n' "${SWAPPED[@]}")" || true)
  [ -z "$extra" ] || { say "$extra"; die "apt would remove the packages above. Nothing was changed."; }
  apt-get install -y "nvidia-jetpack=$jp" "${tools[@]}"
  systemctl enable --now ssh.service
  say "Installed. Reboot before the next step: sudo reboot"
}

cmd_preview() {
  local u
  say "Would start without a desktop (now: $(systemctl get-default))."
  say "Would turn off:"
  for u in "${EXTRAS[@]}"; do case "$(state_of "$u")" in enabled|enabled-runtime) say "  $u";; esac; done
  for u in "${SOUND[@]}";  do case "$(state_of "$u" --global)" in enabled|enabled-runtime) say "  $u (desktop sound)";; esac; done
}

cmd_slim() {
  need_721
  systemctl is-active --quiet ssh.service || systemctl is-active --quiet ssh.socket \
    || die "SSH is not running. Run 'install' first, or you may lose access without a desktop."
  mkdir -p "$STATE"
  [ -f "$STATE/target" ] || systemctl get-default > "$STATE/target"
  local u
  for u in "${EXTRAS[@]}"; do turn_off "$u"; done
  for u in "${SOUND[@]}";  do turn_off "$u" user; done
  systemctl set-default multi-user.target >/dev/null
  say "Done. The desktop goes away after: sudo reboot"
}

cmd_perf() {
  need_721
  local id
  id=$(sed -n 's/.*POWER_MODEL ID=\([0-9]*\) NAME=MAXN_SUPER.*/\1/p' "$NVCONF" 2>/dev/null | head -n1)
  [ -n "$id" ] || die "MAXN SUPER is not offered on this install. Run 'check' and send me the output."
  cat > "$CLOCKS" <<'UNIT'
[Unit]
Description=Pin Jetson clocks (nvfancontrol runs the fan)
After=nvpmodel.service

[Service]
Type=oneshot
ExecStart=/usr/bin/jetson_clocks
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
UNIT
  # NVIDIA's container helper can open the GPU before the power mode is set, which makes nvpmodel fail.
  mkdir -p "$(dirname "$CDI")"
  printf '[Unit]\nAfter=nvpmodel.service\n' > "$CDI"
  mkdir -p "$(dirname "$WIFI")"
  printf '[connection]\nwifi.powersave = 2\n' > "$WIFI"
  systemctl daemon-reload
  systemctl enable orin-clocks.service >/dev/null 2>&1
  say "Clock and Wi-Fi settings apply after a reboot."
  say "Selecting MAXN SUPER (mode $id). If it asks to reboot, type YES."
  nvpmodel -m "$id"
  say "Now run: sudo reboot"
}

cmd_undo() {
  local scope unit
  if [ -f "$STATE/disabled" ]; then
    while read -r scope unit; do
      if [ "$scope" = user ]; then systemctl --global enable "$unit" >/dev/null 2>&1
      else systemctl enable "$unit" >/dev/null 2>&1; fi && say "  back on: $unit" || say "  could not restore $unit"
    done < "$STATE/disabled"
    rm -f "$STATE/disabled"
  fi
  if [ -f "$STATE/target" ]; then systemctl set-default "$(cat "$STATE/target")" >/dev/null; rm -f "$STATE/target"; fi
  if [ -f "$CLOCKS" ]; then systemctl disable orin-clocks.service >/dev/null 2>&1 || true; rm -f "$CLOCKS"; fi
  rm -f "$WIFI" "$CDI"
  systemctl daemon-reload
  say "Restored. The version lock and the MAXN SUPER power mode stay. Now run: sudo reboot"
}

case "${1:-}" in
  check|lock|install|preview|slim|perf|undo)
    [ "$(id -u)" = 0 ] || die "run with sudo"
    "cmd_$1" ;;
  *) sed -n '2,12p' "$0"; exit 1 ;;
esac
