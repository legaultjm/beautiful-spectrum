#!/usr/bin/env bash
# Builds the engine, the demo and the band tool into build/. Needs g++ 13 or newer.
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
CPU=-march=native; [ "$(uname -m)" != aarch64 ] || CPU=-mcpu=native
g++ -std=c++20 -O3 "$CPU" -pthread -Wall -Wextra engine/engine.cpp -o build/engine
g++ -std=c++17 -O2 -Wall -Wextra render/demo.cpp -o build/spectrum-demo
g++ -std=c++20 -O3 "$CPU" engine/bands_tool.cpp -o build/bands_tool
echo "Built build/engine, build/spectrum-demo and build/bands_tool"
