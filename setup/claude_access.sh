#!/usr/bin/env bash
# Lets Claude run this Orin from the project. Run as your normal user, not with sudo:
#   bash claude_access.sh setup    install Claude Code, sign in, start it now and at every boot
#   bash claude_access.sh status   show whether Claude has access
#   bash claude_access.sh off      stop Claude and take away its administrator rights
#   bash claude_access.sh on       turn access back on
#
# What "setup" grants: Claude acts as your user and can run administrator commands without a
# password. Claude Code's own safety checks (auto mode) stay on with their default rules.
# It connects outward only; no port is opened to the internet.
set -euo pipefail

ME=$(id -un)
FOLDER="$HOME/spectrum"
SUDOERS="/etc/sudoers.d/claude-orin"
UNIT="/etc/systemd/system/claude-rc.service"
export PATH="$HOME/.local/bin:$PATH"

say() { printf '%s\n' "$*"; }
die() { printf 'STOP: %s\n' "$*" >&2; exit 1; }

grant_admin() {
  local tmp; tmp=$(mktemp)
  printf '# Written by claude_access.sh. "claude_access.sh off" removes it.\n%s ALL=(ALL) NOPASSWD: ALL\n' "$ME" > "$tmp"
  sudo visudo -cf "$tmp" >/dev/null || { rm -f "$tmp"; die "the administrator rule did not pass its check, so it was not added."; }
  sudo install -m 0440 -o root -g root "$tmp" "$SUDOERS"
  rm -f "$tmp"
}

write_unit() {
  local tmp; tmp=$(mktemp)
  cat > "$tmp" <<UNITFILE
[Unit]
Description=Claude Code Remote Control for the spectrum display
Wants=network-online.target
After=network-online.target
StartLimitIntervalSec=0

[Service]
Type=exec
User=$ME
WorkingDirectory=$FOLDER
Environment=HOME=$HOME
Environment=PATH=$HOME/.local/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
ExecStart=$HOME/.local/bin/claude remote-control --name orin --permission-mode auto --capacity 4
# It exits by itself after about 10 minutes without internet, so always start it again.
Restart=always
RestartSec=15
KillMode=mixed
TimeoutStopSec=45
OOMPolicy=continue
# Live audio comes first: low processor share, and first to go if memory runs out.
Nice=10
CPUWeight=20
OOMScoreAdjust=300

[Install]
WantedBy=multi-user.target
UNITFILE
  sudo install -m 0644 -o root -g root "$tmp" "$UNIT"
  rm -f "$tmp"
  sudo systemctl daemon-reload
}

cmd_setup() {
  [ -t 0 ] || die "this asks questions, so run it in a terminal (with ssh, use: ssh -t)."
  say "This gives Claude full control of this Orin, including administrator commands without a password."
  local yes inst
  read -r -p "Continue? [y/N] " yes
  case "$yes" in y|Y) ;; *) die "nothing was changed." ;; esac
  sudo -v
  command -v curl >/dev/null || { sudo apt-get update; sudo apt-get install -y curl; }
  if [ ! -x "$HOME/.local/bin/claude" ]; then
    say "Installing Claude Code. This shows no progress for a while."
    inst=$(mktemp)
    curl -fsSL https://claude.ai/install.sh -o "$inst"
    bash "$inst"
    rm -f "$inst"
  fi
  claude --version
  mkdir -p "$FOLDER"
  if ! claude auth status >/dev/null 2>&1; then
    say "Sign in with the same Claude account you use for this project."
    say "Open the link it shows in your Mac's browser, then paste the code back here."
    claude auth login
  fi
  say ""
  say "Claude Code starts now. Answer y to its questions."
  say "When it is waiting for a connection, press Ctrl+C once to continue."
  trap : INT
  (cd "$FOLDER" && claude remote-control --name orin) || true
  trap - INT
  say ""
  grant_admin
  write_unit
  sudo systemctl enable claude-rc.service
  sudo systemctl restart claude-rc.service
  sleep "${WAIT:-20}"
  cmd_status
}

cmd_status() {
  if systemctl is-active --quiet claude-rc.service; then say "Claude is running and can control this Orin."
  else say "Claude is NOT running. Details: journalctl -u claude-rc.service -n 30"; fi
  if sudo -n test -f "$SUDOERS" 2>/dev/null; then say "Administrator commands without a password: on"
  else say "Administrator commands without a password: off"; fi
}

cmd_off() {
  sudo -v
  sudo sh -c "systemctl disable --now claude-rc.service; rm -f '$SUDOERS'"
  say "Off. Claude is stopped, stays stopped after a restart, and has no administrator rights."
}

cmd_on() {
  [ -f "$UNIT" ] || die "run 'setup' first."
  sudo -v
  grant_admin
  sudo systemctl enable --now claude-rc.service
  say "On."
}

[ "$(id -u)" != 0 ] || die "run this as your normal user, without sudo."
case "${1:-}" in
  setup|status|off|on) "cmd_$1" ;;
  *) sed -n '2,10p' "$0"; exit 1 ;;
esac
