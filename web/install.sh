#!/usr/bin/env bash
# Installs or updates the admin page. Run: bash install.sh
# Undo: sudo systemctl disable --now spectrum-web; sudo rm /etc/sudoers.d/spectrum-web /etc/systemd/system/spectrum-web.service
set -euo pipefail
cd "$(dirname "$0")"
id spectrumweb >/dev/null 2>&1 || sudo useradd --system --user-group --no-create-home --home-dir /nonexistent --shell /usr/sbin/nologin spectrumweb
sudo visudo -cf sudoers >/dev/null
sudo install -m 440 -o root -g root sudoers /etc/sudoers.d/spectrum-web
sudo install -d -m 755 /opt/spectrum-web
sudo install -m 644 server.py index.html /opt/spectrum-web/
sudo install -m 644 spectrum-web.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable spectrum-web.service
sudo systemctl restart spectrum-web.service
link=$HOME/spectrum/config.json
if [ ! -e "$link" ] || [ -L "$link" ]; then ln -sfn /var/lib/spectrum-web/config.json "$link"; else echo "STOP: $link is a real file; not replaced."; exit 1; fi
