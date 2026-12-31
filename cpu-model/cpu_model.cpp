// StemgenRT on the processor, in place of engine/big_model.py on the graphics chip.
//
//   cpu_model network.dat head.dat [--big FILE] [--rt]
//
// Optional: faster to answer (the picture is about 15 ms late) but less accurate, and it keeps three
// cores busy. It talks to the engine through the same shared memory, so run one of the two, not both.
// It has four stems; with "accurate_6", guitar and piano stay empty. --rt uses cores 3-5 only.
#include "fused_chain.h"
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <pthread.h>
#include <sched.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>
using Chain = stemgenrt::fused::Chain;

// The layout of engine/big.h.
constexpr long kIn = 1024, kOut = 512, kStems = 6;
constexpr std::size_t kInStampAt = 128, kOutStampAt = kInStampAt + 8 * kIn, kInAt = kOutStampAt + 8 * kOut,
                      kOutAt = kInAt + 1024 * kIn, kSize = kOutAt + std::size_t(1024) * kStems * kOut;
static std::atomic<bool> quit{false};
static std::int64_t now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static void rest(int us) { std::this_thread::sleep_for(std::chrono::microseconds(us)); }
static void pin(int core) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    sched_param p{};
    p.sched_priority = 40;
    if (pthread_setaffinity_np(pthread_self(), sizeof set, &set) || pthread_setschedparam(pthread_self(), SCHED_FIFO, &p))
        std::fputs("WARNING: could not get pinned cores or real-time priority\n", stderr);
}

// Runs the three networks on three threads and joins them. Helpers sleep between blocks.
class Separator {
public:
    Separator(std::ifstream& w, std::ifstream& h, bool rt) : model_(std::make_unique<Chain>(w, h, 32)) {
        for (int j = 1; j < 3; ++j) helpers_.emplace_back([this, j, rt] {
            if (rt) pin(3 + j);
            for (long seen = 0;; ++seen) {
                job_.wait(seen);
                if (stop_) return;
                model_->branch(j, x_);
                done_.fetch_add(1);
            }
        });
        if (rt) pin(3);
    }
    ~Separator() { stop_ = true; job_.fetch_add(1); job_.notify_all(); for (auto& t : helpers_) t.join(); }
    void process(const float* x, float* y) {
        x_ = x;
        done_ = 0;
        job_.fetch_add(1);
        job_.notify_all();
        model_->branch(0, x_);
        while (done_.load() != 2) {}
        model_->join(x, y);
    }
private:
    std::unique_ptr<Chain> model_;
    std::vector<std::thread> helpers_;
    std::atomic<long> job_{0};
    std::atomic<int> done_{0};
    std::atomic<bool> stop_{false};
    const float* x_ = nullptr;
};

int main(int argc, char** argv) try {
    std::string path = "/dev/shm/spectrum-big";
    std::vector<std::string> files;
    bool rt = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--big" && i + 1 < argc) path = argv[++i];
        else if (a == "--rt") rt = true;
        else files.push_back(a);
    }
    if (files.size() != 2) { std::fputs("Usage: cpu_model network.dat head.dat [--big FILE] [--rt]\n", stderr); return 2; }
    std::ifstream w(files[0], std::ios::binary), h(files[1], std::ios::binary);
    if (!w || !h) { std::fputs("Cannot open the weight files\n", stderr); return 2; }
    std::signal(SIGINT, [](int) { quit = true; });
    std::signal(SIGTERM, [](int) { quit = true; });
    Separator model(w, h, rt);
    std::vector<float> y(1024);
    float x[256];
    while (!quit) {
        const int fd = open(path.c_str(), O_RDWR);
        struct stat s{};
        if (fd < 0 || fstat(fd, &s) || std::size_t(s.st_size) < kSize) { if (fd >= 0) close(fd); rest(500000); continue; }
        void* const map = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (map == MAP_FAILED) { rest(500000); continue; }
        char* const base = static_cast<char*>(map);
        auto cell = [base](std::size_t at, long i) -> std::atomic<std::int64_t>& { return reinterpret_cast<std::atomic<std::int64_t>*>(base + at)[i]; };
        const ino_t id = s.st_ino;
        std::int64_t checked = now();
        for (long k = 0; !quit;) {
            if (now() - checked > 1000000000) {  // the engine may have made a new file
                checked = now();
                if (stat(path.c_str(), &s) || s.st_ino != id) break;
            }
            const long want = cell(0, 1), have = cell(0, 2).load(std::memory_order_acquire);
            if (want != 4 && want != 6) { k = have; rest(20000); continue; }
            if (have < k || have - k > 64) k = have > 0 ? have - 1 : 0;  // restarted, or hopelessly behind
            if (cell(0, 7) && cell(0, 4) == want) { k = have; cell(0, 3) = now(); rest(3000); continue; }  // silence
            if (have == k) { rest(300); continue; }
            if (cell(kInStampAt, k % kIn).load(std::memory_order_acquire) != k + 1) { ++k; continue; }
            const std::int64_t a = now();
            std::memcpy(x, base + kInAt + std::size_t(k % kIn) * 1024, sizeof x);
            model.process(x, y.data());
            char* const out = base + kOutAt + std::size_t(k % kOut) * 1024 * kStems;
            std::memcpy(out, y.data(), 4096);  // drums, bass, vocals, other: left, then right
            std::memset(out + 4096, 0, 2048);  // no guitar or piano
            cell(kOutStampAt, k % kOut).store(k + 1, std::memory_order_release);
            ++k;
            cell(0, 5) = 4;                    // blocks the picture must wait, with room for short stalls
            cell(0, 6) = (now() - a) / 1000;
            cell(0, 4) = want;
            cell(0, 3) = now();
        }
        munmap(map, kSize);
    }
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); return 1; }
