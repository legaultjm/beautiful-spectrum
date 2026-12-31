#!/usr/bin/env bash
# Runs as the service spectrum-panel-watch, installed by join.sh. After a quick restart of the panel board the Orin
# can still believe it is connected while nothing gets through. This notices within about 5 s and joins again.
missed=0 told=0
while sleep 1; do
  if ping -c 1 -W 1 192.168.4.1 >/dev/null 2>&1; then missed=0 told=0; continue; fi
  missed=$((missed + 1))
  [ "$missed" -ge 3 ] || continue
  [ "$told" = 1 ] || echo "No answer from the panel board, joining again"  # once, however long it stays off
  told=1
  nmcli --wait 20 connection up spectrum-panels >/dev/null 2>&1 && echo "Joined"
  missed=0; sleep 5
done
