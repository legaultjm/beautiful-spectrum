// Link to the bigger model on the graphics chip (big_model.py), through shared memory.
// The engine writes sound blocks in and reads separated blocks back, each stamped with its number.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

class Big {
public:
    static constexpr int kStems = 6, kIn = 1024, kOut = 512;  // rings, in blocks of 128 samples
    // Order: drums, bass, vocals, other, guitar, piano.
    explicit Big(const std::string& path) {
        const int fd = open(path.c_str(), O_RDWR | O_CREAT, 0600);  // may hold sound from a home
        if (fd < 0 || fchmod(fd, 0600) || ftruncate(fd, kSize)) { if (fd >= 0) close(fd); throw std::runtime_error("Cannot open " + path); }
        void* p = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (p == MAP_FAILED) throw std::runtime_error("Cannot map " + path);
        base_ = static_cast<char*>(p);
        std::memset(base_, 0, kSize);  // an earlier run used the same block numbers
        head(0).store(0x4249474d4f44454c);
    }
    ~Big() { wipe(); munmap(base_, kSize); }
    Big(const Big&) = delete;
    Big& operator=(const Big&) = delete;
    // 0 (rest), 4 or 6. A second after it is switched off, the sound is wiped from memory.
    void want(int stems) {
        if (stems) { head(1) = stems; rest_ = 0; return; }
        head(1) = 0;
        if (rest_ < 60 && ++rest_ == 60) std::memset(base_ + kInStampAt, 0, kSize - kInStampAt);
    }
    void wipe() { std::memset(base_, 0, kSize); }
    // One block, left then right. Called by the audio input thread.
    void push(long k, const float* x) {
        if (!head(1)) return;
        std::memcpy(base_ + kInAt + std::size_t(k % kIn) * 1024, x, 1024);
        stamp(kInStampAt, k % kIn).store(k + 1, std::memory_order_release);
        head(2).store(k + 1, std::memory_order_release);
    }
    // How far the picture must lag, in blocks, or 0 while the model is not answering.
    int delay(int stems, std::int64_t now) const {
        return head(4) == stems && now - head(3) < 1000000000 ? int(std::clamp<std::int64_t>(head(5), 1, 230)) : 0;
    }
    // While the room is silent the model waits, but stays loaded and keeps saying it is there.
    void rest(bool on) { head(7) = on; }
    double pass_ms() const { return double(head(6)) * 1e-3; }
    // Six stems of left then right, or nullptr if block k isn't there.
    const float* get(long k) const {
        if (stamp(kOutStampAt, k % kOut).load(std::memory_order_acquire) != k + 1) return nullptr;
        return reinterpret_cast<const float*>(base_ + kOutAt + std::size_t(k % kOut) * 1024 * kStems);
    }
private:
    // Header, 64-bit: 0 mark, 1 stems wanted, 2 blocks in, 3 last answer (ns), 4 stems answered, 5 delay in blocks, 6 pass in us, 7 rest.
    static constexpr std::size_t kInStampAt = 128, kOutStampAt = kInStampAt + 8 * kIn, kInAt = kOutStampAt + 8 * kOut,
                                 kOutAt = kInAt + 1024 * kIn, kSize = kOutAt + std::size_t(1024) * kStems * kOut;
    using Cell = std::atomic<std::int64_t>;
    Cell& stamp(std::size_t at, long i) const { return reinterpret_cast<Cell*>(base_ + at)[i]; }
    Cell& head(int i) const { return reinterpret_cast<Cell*>(base_)[i]; }
    char* base_ = nullptr;
    int rest_ = 0;  // frames since it was switched off
};
