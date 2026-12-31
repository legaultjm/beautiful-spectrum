#!/usr/bin/env bash
# Builds the panel board's firmware and puts it on the board.
#   bash panel/flash.sh           board on a USB port (its USB/download port, a cable that carries data)
#   bash panel/flash.sh --wifi    later updates over the display network
#   bash panel/flash.sh --build   build only
# If the board isn't found: hold BOOT, tap EN, let go of BOOT, and try again.
set -euo pipefail
cd "$(dirname "$0")"
export PLATFORMIO_SETTING_ENABLE_TELEMETRY=no
VENV=${PANEL_VENV:-$HOME/.local/share/spectrum-panel-tools}
[ -x "$VENV/bin/pio" ] || { python3 -m venv "$VENV"; "$VENV/bin/pip" -q install platformio==6.2.0; }
# The display network's password: made once, kept out of the repository
[ -s include/secret.h ] || { mkdir -p include; (umask 077; printf '#define WIFI_PASSWORD "%s"\n' "$(python3 -c 'import secrets; print(secrets.token_urlsafe(18))')" > include/secret.h); }
PANEL_PASSWORD=$(sed -n 's/.*WIFI_PASSWORD "\(.*\)"/\1/p' include/secret.h); export PANEL_PASSWORD
case "${1:-}" in
  --build) exec "$VENV/bin/pio" run -e seengreat ;;
  --wifi) exec "$VENV/bin/pio" run -e wireless -t upload ;;
esac
RULE=/etc/udev/rules.d/60-spectrum-panel.rules
if [ ! -e "$RULE" ]; then
  echo "SUBSYSTEM==\"tty\", ATTRS{idVendor}==\"303a\", MODE=\"0660\", GROUP=\"$(id -gn)\"" | sudo tee "$RULE" >/dev/null
  sudo udevadm control --reload && sudo udevadm trigger --subsystem-match=tty && sleep 1
fi
PORT=$(ls /dev/serial/by-id/*Espressif* 2>/dev/null | head -1 || true)
[ -n "$PORT" ] || { echo "No ESP32-S3 found on USB. Check the cable, or hold BOOT, tap EN, let go of BOOT." >&2; exit 1; }
exec "$VENV/bin/pio" run -e seengreat -t upload --upload-port "$(readlink -f "$PORT")"
