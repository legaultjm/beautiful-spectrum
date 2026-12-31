// Separate raw audio: separate network.dat head.dat < stereo.f32 > stems.f32
// Input: interleaved stereo float32 at 44.1 kHz. Output per sample: drums L R, bass L R, vocals L R, other L R.
#include "fused_chain.h"
#include <cstdio>
#include <fstream>
#include <memory>
using namespace stemgenrt::fused;
int main(int argc, char** argv) try {
    if (argc != 3) { std::fputs("separate network.dat head.dat < in.f32 > out.f32\n", stderr); return 2; }
    std::ifstream w(argv[1], std::ios::binary), h(argv[2], std::ios::binary);
    if (!w || !h) { std::fputs("Cannot open the weight files\n", stderr); return 2; }
    auto model = std::make_unique<Chain>(w, h, 32);
    float in[256], x[256], y[1024], out[1024];
    while (std::fread(in, 4, 256, stdin) == 256) {
        for (int i = 0; i < 128; ++i) for (int c = 0; c < 2; ++c) x[c * 128 + i] = in[2 * i + c];
        model->process(x, y);
        for (int i = 0; i < 128; ++i) for (int s = 0; s < 8; ++s) out[8 * i + s] = y[s * 128 + i];
        if (std::fwrite(out, 4, 1024, stdout) != 1024) return 1;
    }
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); return 1; }
