#!/usr/bin/env bash
# Installs the live display on a Jetson Orin Nano. Run as your normal user, after setup/orin_setup.sh:
#   bash install.sh       engine, separation model (about 6 GB, long download), demo and admin page
# Safe to repeat: it keeps your settings, calibration and music.
set -euo pipefail
cd "$(dirname "$0")"
[ "$(id -u)" != 0 ] || { echo "STOP: run this as your normal user, without sudo"; exit 1; }
[ "$(uname -m)" = aarch64 ] && [ -f /etc/nv_tegra_release ] || { echo "STOP: this is not a Jetson. On a PC, use build.sh and tests/run.py"; exit 1; }
DIR=$HOME/spectrum; ME=$(id -un)
case "$DIR" in *[\ \&\|]*) echo "STOP: the folder name can't have spaces, & or |"; exit 1 ;; esac

sudo apt-get install -y g++ git python3-venv alsa-utils
bash build.sh
mkdir -p "$DIR"/{engine,render,calibration}
sudo systemctl stop spectrum-engine spectrum-big spectrum-demo 2>/dev/null || true
install -m 755 build/engine engine/big_model.py "$DIR/engine/"
install -m 755 build/spectrum-demo "$DIR/render/"
# The admin page keeps the settings in its own folder and links ~/spectrum/config.json to them.
bash web/install.sh
[ -e /var/lib/spectrum-web/config.json ] || sudo install -m 644 -o spectrumweb -g spectrumweb config.example.json /var/lib/spectrum-web/config.json

unit() { sed "s|@USER@|$ME|g; s|@DIR@|$DIR|g" "$1" | sudo tee "/etc/systemd/system/$(basename "$1")" >/dev/null; }
unit engine/spectrum-engine.service
unit render/spectrum-demo.service
unit engine/spectrum-big.service
UNITS=(spectrum-engine spectrum-big spectrum-demo)

ENV="$DIR/gpu-env"
[ -x "$ENV/bin/python" ] || python3 -m venv "$ENV"
# The versions this was measured with. The Orin needs PyTorch's own CUDA 13.2 builds.
"$ENV/bin/pip" install -q -r engine/requirements.txt --extra-index-url https://download.pytorch.org/whl/cu132
"$ENV/bin/python" - <<'PY'
import torch
from demucs.pretrained import get_model
assert torch.cuda.is_available(), "PyTorch can't use the graphics chip"
for name in ("htdemucs", "htdemucs_6s"): get_model(name)  # downloads the weights
print("The separation models are ready on", torch.cuda.get_device_name(0))
PY
# Prepares the faster version of both models once; without it, the bars stay gray for minutes at the first start.
TORCHINDUCTOR_CACHE_DIR="$DIR/gpu-cache" "$ENV/bin/python" engine/big_model.py --prepare
sudo systemctl daemon-reload
sudo systemctl enable "${UNITS[@]}"
sudo systemctl restart "${UNITS[@]}"
sleep 5
echo; echo "Admin page: http://$(hostname -I | cut -d" " -f1):8080"; echo "Status:"; cat /dev/shm/spectrum-status.json || echo "No status yet. Look at: journalctl -u spectrum-engine -n 30"
