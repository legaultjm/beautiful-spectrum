#!/usr/bin/env bash
# Sends the live spectrum to the panel board too, beside the web page. Run after join.sh and install.sh.
#   bash panel/live.sh        on
#   bash panel/live.sh off    web page only
set -euo pipefail
D=/etc/systemd/system/spectrum-engine.service.d
ROUTE="unreachable 192.168.4.0/24 metric 9000"
if [ "${1:-on}" = off ]; then
  sudo rm -f "$D/panel.conf"
else
  # The installed unit's own command, so that this home's settings stay as they are
  START=$(sed -n 's/^ExecStart=//p' /etc/systemd/system/spectrum-engine.service)
  [ -n "$START" ] || { echo "Run install.sh first." >&2; exit 1; }
  sudo mkdir -p "$D"
  sudo tee "$D/panel.conf" >/dev/null <<EOF
# Written by panel/live.sh. Also sends the frames to the panel board over the display network.
[Service]
# While that link is down, sending must fail here and not go out through the home router.
ExecStartPre=+-/usr/sbin/ip route replace $ROUTE
ExecStart=
ExecStart=$START --panel 192.168.4.1
EOF
fi
sudo systemctl daemon-reload
sudo systemctl restart spectrum-engine
[ "${1:-on}" != off ] || sudo ip route del $ROUTE 2>/dev/null || true
