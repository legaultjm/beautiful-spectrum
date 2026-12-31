#!/usr/bin/env bash
# Downloads the live separation model and builds the engine and the demo into build/.
#   bash build.sh
# Needs g++ 13 or newer, git, curl, unzip and python3. Works on the Orin and on an x86 Linux PC.
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
SG=build/StemgenRT-5.8
COMMIT=c7e29205b853efeed9e66fbf61958b6f96b21017   # release v0.9.0
if [ ! -d "$SG/.git" ]; then
  GIT_LFS_SKIP_SMUDGE=1 git -c advice.detachedHead=false clone -q --depth 1 -b v0.9.0 https://github.com/sweetspotsoundsystem/StemgenRT-5.8 "$SG"
fi
[ "$(git -C "$SG" rev-parse HEAD)" = "$COMMIT" ] || { echo "STOP: StemgenRT is not the release this was written for"; exit 1; }
if [ ! -f models/native/network.dat ]; then
  curl -fL -o build/native.zip https://github.com/sweetspotsoundsystem/StemgenRT-5.8/releases/download/v0.9.0/balanced-native.zip
  echo "3de93d2d79dc5d8f23effe27eb9d1043494bbdfa8f79c59d9559663e368b2690  build/native.zip" | sha256sum -c -
  unzip -qo build/native.zip -d models/native
fi
if [ "$(uname -m)" = aarch64 ]; then
  python3 models/make_orin_headers.py "$SG" models/generated   # Arm version, about 25% faster
  cp models/neon_kernels.h models/generated/
  HEADERS=(-I models/generated -I "$SG/stemgenrt"); CPU=-mcpu=native
else
  HEADERS=(-I "$SG/stemgenrt"); CPU=-march=native
fi
g++ -std=c++20 -O3 "$CPU" -fno-fast-math -ffp-contract=off -pthread -Wall -Wextra "${HEADERS[@]}" engine/engine.cpp -o build/engine
g++ -std=c++17 -O2 -Wall -Wextra render/demo.cpp -o build/spectrum-demo
g++ -std=c++20 -O3 "$CPU" engine/bands_tool.cpp -o build/bands_tool
echo "Built build/engine, build/spectrum-demo and build/bands_tool"
