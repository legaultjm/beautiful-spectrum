// bands_tool BANDS SIGNALS FLOOR_HZ < interleaved.f32 > powers.f32   (one frame per 735 samples: signals x bands)
#include "bands.h"
#include <cstdio>
#include <cstdlib>
int main(int c, char** v) {
    if (c != 4) return 2;
    const int n = std::atoi(v[1]), m = std::atoi(v[2]);
    Bands b(n, m, std::atof(v[3]));
    std::vector<float> in(std::size_t(735) * m), out(n);
    while (std::fread(in.data(), 4, in.size(), stdin) == in.size())
        for (int s = 0; s < m; ++s) { b.feed(s, in.data() + s, 735, m); b.take(s, out.data()); std::fwrite(out.data(), 4, n, stdout); }
}
