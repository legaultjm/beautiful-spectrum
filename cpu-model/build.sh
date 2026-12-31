#!/usr/bin/env bash
# Optional: downloads StemgenRT and builds build/cpu_model, which separates on the processor.
# Needs g++ 13 or newer, git, curl, unzip and python3.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
SG=build/StemgenRT-5.8; M=cpu-model
COMMIT=c7e29205b853efeed9e66fbf61958b6f96b21017   # release v0.9.0
if [ ! -d "$SG/.git" ]; then
  GIT_LFS_SKIP_SMUDGE=1 git -c advice.detachedHead=false clone -q --depth 1 -b v0.9.0 https://github.com/sweetspotsoundsystem/StemgenRT-5.8 "$SG"
fi
[ "$(git -C "$SG" rev-parse HEAD)" = "$COMMIT" ] || { echo "STOP: StemgenRT is not the release this was written for"; exit 1; }
if [ ! -f $M/native/network.dat ]; then
  curl -fL -o build/native.zip https://github.com/sweetspotsoundsystem/StemgenRT-5.8/releases/download/v0.9.0/balanced-native.zip
  echo "3de93d2d79dc5d8f23effe27eb9d1043494bbdfa8f79c59d9559663e368b2690  build/native.zip" | sha256sum -c -
  unzip -qo build/native.zip -d $M/native
fi
if [ "$(uname -m)" = aarch64 ]; then
  python3 $M/make_orin_headers.py "$SG" $M/generated   # Arm version, about 25% faster
  cp $M/neon_kernels.h $M/generated/
  HEADERS=(-I $M/generated -I "$SG/stemgenrt"); CPU=-mcpu=native
else
  HEADERS=(-I "$SG/stemgenrt"); CPU=-march=native
fi
g++ -std=c++20 -O3 "$CPU" -fno-fast-math -ffp-contract=off -pthread -Wall -Wextra "${HEADERS[@]}" $M/cpu_model.cpp -o build/cpu_model
echo "Built build/cpu_model"
