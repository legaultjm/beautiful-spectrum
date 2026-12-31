#!/usr/bin/env bash
# Joins the Orin's built-in Wi-Fi to the panel board's network. The internet and remote access stay on Ethernet:
# this link never becomes the default route. Run after flash.sh.   bash panel/join.sh [wifi-device]
set -euo pipefail
cd "$(dirname "$0")"
DEV=${1:-$(nmcli -t -f DEVICE,TYPE device | awk -F: '$2 == "wifi" { print $1; exit }')}
[ -n "$DEV" ] || { echo "No Wi-Fi device" >&2; exit 1; }
[ "$(ip route show default | awk '{ print $5; exit }')" != "$DEV" ] || { echo "$DEV carries the internet connection. Connect Ethernet first." >&2; exit 1; }
PASSWORD=$(sed -n 's/.*WIFI_PASSWORD "\(.*\)"/\1/p' include/secret.h)
sudo nmcli -t connection delete spectrum-panels >/dev/null 2>&1 || true
sudo nmcli connection add type wifi con-name spectrum-panels ifname "$DEV" ssid beautiful-spectrum \
  wifi-sec.key-mgmt wpa-psk wifi-sec.psk "$PASSWORD" wifi.band bg wifi.powersave 2 \
  ipv4.method manual ipv4.addresses 192.168.4.2/24 ipv4.never-default yes ipv6.method disabled \
  connection.autoconnect yes connection.autoconnect-retries 0 >/dev/null
sudo nmcli device wifi rescan ifname "$DEV" 2>/dev/null || true; sleep 3
sudo nmcli connection up spectrum-panels
python3 panel.py info
