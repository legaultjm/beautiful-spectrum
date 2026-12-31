// Checks how the panel board puts frames together:
// g++ -std=c++17 -fsanitize=address,undefined tests/panel.cpp -o build/panel_test && build/panel_test
#include "../panel/src/frames.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
#define CHECK(x) do { if (!(x)) { std::printf("Failed, line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
constexpr int W = 128, H = 32, ROW = W * 3;
static std::vector<uint8_t> packet(uint32_t frame, int first, int rows, uint8_t value, int w = W) {
    std::vector<uint8_t> d(16 + size_t(rows) * ROW, value);
    const uint8_t head[16] = {'B', 'S', 1, 0, uint8_t(frame), uint8_t(frame >> 8), uint8_t(frame >> 16), uint8_t(frame >> 24),
                              uint8_t(first), 0, uint8_t(w), uint8_t(w >> 8), H, 0, 0, 0};
    std::copy(head, head + 16, d.begin());
    return d;
}
int main() {
    int shown = 0; uint32_t now = 100;
    auto show = [&] { ++shown; };
    Frames<W, H> f;
    auto send = [&](uint32_t frame, uint8_t value, int skip = -1) {
        for (int y = 0; y < H; y += 3) if (y != skip) { const auto d = packet(frame, y, std::min(3, H - y), value); f.add(d.data(), d.size(), now, show); }
    };
    CHECK(f.silent(now, 1000));
    send(7, 1); CHECK(shown == 1 && f.pixels[0] == 1 && f.pixels[W * H * 3 - 1] == 1);
    now += 16; send(8, 2, 6);                       // rows 6-8 lost: not shown until 12 ms
    CHECK(shown == 1); f.timeout(now + 11, show); CHECK(shown == 1); f.timeout(now + 12, show); CHECK(shown == 2);
    CHECK(f.pixels[5 * ROW] == 2 && f.pixels[6 * ROW] == 1 && f.pixels[9 * ROW] == 2);
    { const auto d = packet(8, 6, 3, 9); f.add(d.data(), d.size(), now + 13, show); }  // too late
    CHECK(shown == 2 && f.pixels[6 * ROW] == 1 && f.stats.late == 1);
    now += 16; send(9, 3, 0); now += 5; send(10, 4); // a new frame pushes the incomplete one out
    CHECK(shown == 4 && f.stats.frames == 2 && f.stats.partial == 2 && f.stats.rows_lost == 6);
    send(9, 5); CHECK(shown == 4 && f.pixels[0] == 4);  // older frame
    now += 16; send(12, 6); CHECK(f.stats.rows_lost == 6 + H);  // frame 11 never came
    now += 16; send(0xffffffff - 70, 7); CHECK(shown == 6);     // the engine restarted
    f.reset_stats(); send(0xffffffff, 1); send(0, 2); CHECK(shown == 8 && f.stats.rows_lost == 0);  // the number wraps
    const auto bad = f.stats.bad;
    auto d = packet(1, 0, 3, 1, 64); f.add(d.data(), d.size(), now, show);
    d = packet(1, 31, 3, 1); f.add(d.data(), d.size(), now, show);
    d = packet(1, 0, 3, 1); f.add(d.data(), d.size() - 1, now, show); f.add(d.data(), 16, now, show); f.add(d.data(), 3, now, show);
    CHECK(f.stats.bad == bad + 5 && shown == 8);
    CHECK(!f.silent(now + 999, 1000) && f.silent(now + 1000, 1000));
    std::puts("Panel frames: passed");
}
