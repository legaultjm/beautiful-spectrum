// Puts the datagrams of docs/frame_and_control.md back together. No ESP32 code, so tests/panel.cpp can run it on a PC.
#pragma once
#include <cstdint>
#include <cstring>

struct Stats {
    uint32_t frames = 0;         // shown with every row
    uint32_t partial = 0;        // shown with rows missing
    uint32_t rows_got = 0, rows_lost = 0;
    uint32_t bad = 0;            // wrong header, format or size
    uint32_t late = 0;           // from an older frame, or a row sent twice
    uint32_t longest_gap_ms = 0; // between two datagrams
};

template <int W, int H> class Frames {
    static_assert(H <= 64, "one bit per row");
public:
    uint8_t pixels[W * H * 3] = {};
    Stats stats;

    // Takes one datagram and calls `show` when `pixels` is ready. A frame that lost rows is reported by its
    // successor's first datagram, before the new rows are written, or by timeout().
    template <class Show> void add(const uint8_t* d, size_t size, uint32_t now_ms, Show show) {
        if (size < 16 || d[0] != 'B' || d[1] != 'S' || d[2] != 1 || d[3] != 0 || u16(d + 10) != W || u16(d + 12) != H) { ++stats.bad; return; }
        const uint32_t frame = u16(d + 4) | uint32_t(u16(d + 6)) << 16;
        const size_t first = u16(d + 8), bytes = size - 16, rows = bytes / (W * 3);
        if (!rows || bytes % (W * 3) || first + rows > H) { ++stats.bad; return; }
        if (seen_) {
            const uint32_t gap = now_ms - last_ms_;
            if (gap > stats.longest_gap_ms) stats.longest_gap_ms = gap;
            const int32_t step = int32_t(frame - frame_);
            if (step < 0 && step >= -60) { ++stats.late; return; }
            if (step) {
                if (open_) finish(show);
                if (step > 1 && step <= 600) stats.rows_lost += uint32_t(step - 1) * H; // whole frames that never came
                begin(frame, now_ms);
            } else if (!open_) { ++stats.late; return; }  // already shown after the timeout
        } else begin(frame, now_ms);
        seen_ = true; last_ms_ = now_ms;
        const uint64_t mask = (rows == 64 ? ~0ull : (1ull << rows) - 1) << first;
        if (have_ & mask) { ++stats.late; return; }
        memcpy(pixels + first * W * 3, d + 16, bytes);
        have_ |= mask;
        if (have_ == all) finish(show);
    }
    // Call every millisecond or two: shows a frame that is still incomplete after 12 ms.
    template <class Show> void timeout(uint32_t now_ms, Show show) { if (open_ && now_ms - start_ms_ >= 12) finish(show); }
    bool silent(uint32_t now_ms, uint32_t ms) const { return !seen_ || now_ms - last_ms_ >= ms; }
    void reset_stats() { stats = {}; seen_ = open_ = false; }

private:
    static constexpr uint64_t all = H == 64 ? ~0ull : (1ull << (H % 64)) - 1;
    static uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
    void begin(uint32_t frame, uint32_t now) { frame_ = frame; start_ms_ = now; have_ = 0; open_ = true; }
    template <class Show> void finish(Show show) {
        open_ = false;
        const uint32_t got = uint32_t(__builtin_popcountll(have_));
        stats.rows_got += got; stats.rows_lost += H - got;
        ++(got == H ? stats.frames : stats.partial);
        show();
    }
    uint32_t frame_ = 0, start_ms_ = 0, last_ms_ = 0;
    uint64_t have_ = 0;
    bool seen_ = false, open_ = false;
};
