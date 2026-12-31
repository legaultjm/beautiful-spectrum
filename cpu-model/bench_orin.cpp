// Time (or dump) StemgenRT's C++ engine on the Orin.
// bench network.dat head.dat [--seconds S] [--threads 1|3] [--bits 32|16] [--rt] [--dump FILE]
// --rt pins threads to cores 3-5 at real-time priority. --dump writes 20 s of output, untimed.
#include "fused_chain.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <pthread.h>
#include <random>
#include <sched.h>
#include <string>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <vector>
using namespace stemgenrt::fused;
using Clock = std::chrono::steady_clock;
using std::chrono::microseconds;

static bool reserve_core(int core) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    sched_param p{};
    p.sched_priority = 40;
    return !pthread_setaffinity_np(pthread_self(), sizeof set, &set) &&
           !pthread_setschedparam(pthread_self(), SCHED_FIFO, &p);
}

int main(int argc, char** argv) try {
    double seconds = 60;
    int threads = 3, bits = 32;
    bool rt = false;
    std::string dump;
    std::vector<std::string> files;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&] { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); return std::string(argv[++i]); };
        if (a == "--seconds") seconds = std::stod(value());
        else if (a == "--threads") threads = std::stoi(value());
        else if (a == "--bits") bits = std::stoi(value());
        else if (a == "--rt") rt = true;
        else if (a == "--dump") dump = value();
        else files.push_back(a);
    }
    if (files.size() != 2 || seconds <= 0 || (threads != 1 && threads != 3)) { std::puts("Bad arguments"); return 2; }
    if (nice(0) > 0) std::puts("WARNING: running at low priority. Timings will be too slow.");
    std::ifstream weights(files[0], std::ios::binary), head(files[1], std::ios::binary);
    if (!weights || !head) { std::puts("Cannot open the weight files"); return 2; }
    auto model = std::make_unique<Chain>(weights, head, bits);

    // 20 s of drum-like bursts, a bass note, a gliding tone and noise. Left and right differ.
    constexpr long kBlocks = 6890;
    std::vector<float> audio(kBlocks * Chain::input_values), out(Chain::output_values);
    std::mt19937 rng(0);
    for (long i = 0; i < kBlocks * 128; ++i) {
        const double t = i / 44100.0, beat = std::exp(-12 * std::fmod(t, 0.5));
        const double tone = 0.2 * std::sin(6.2831853 * 55 * t) + 0.1 * std::sin(6.2831853 * (300 + 20 * t) * t);
        for (int s = 0; s < 2; ++s) {
            const double noise = double(rng()) / 4294967296.0 - 0.5;
            audio[(i / 128) * 256 + s * 128 + i % 128] = float(tone * (s ? 0.7 : 1.0) + (0.4 * beat + 0.01) * noise);
        }
    }
    if (!dump.empty()) {
        std::ofstream f(dump, std::ios::binary);
        for (long k = 0; k < kBlocks; ++k) {
            model->process(audio.data() + k * Chain::input_values, out.data());
            f.write(reinterpret_cast<const char*>(out.data()), out.size() * sizeof(float));
        }
        f.close();
        if (!f) throw std::runtime_error("Could not write the dump");
        std::puts("Dump written");
        return 0;
    }

    std::atomic<long> job{0};
    std::atomic<int> done{0};
    std::atomic<Clock::rep> wake{0};
    std::atomic<bool> stop{false}, failed{false}, rt_failed{false};
    const float* input = nullptr;
    double part[4]{};  // time spent in drums, bass, vocals and the final join
    auto branch = [&](int j, const float* x) {
        const auto a = Clock::now();
        try { model->branch(j, x); } catch (...) { failed = true; }
        part[j] += std::chrono::duration<double, std::milli>(Clock::now() - a).count();
    };
    if (rt && mlockall(MCL_CURRENT | MCL_FUTURE)) rt_failed = true;
    std::vector<std::thread> helpers;
    if (threads == 3)
        for (int j = 1; j < 3; ++j)
            helpers.emplace_back([&, j] {
                if (rt && !reserve_core(3 + j)) rt_failed = true;
                for (long seen = 0;;) {
                    // Sleep until just before the next block, then spin. Spinning all the
                    // time at real-time priority would trip Linux's 95% limit.
                    std::this_thread::sleep_until(Clock::time_point(Clock::duration(wake.load())));
                    while (job.load(std::memory_order_acquire) == seen)
                        if (stop.load(std::memory_order_relaxed)) return;
                    ++seen;
                    branch(j, input);
                    done.fetch_add(1, std::memory_order_release);
                }
            });
    if (rt && !reserve_core(3)) rt_failed = true;

    auto step = [&](long k) {
        const float* x = audio.data() + (k % kBlocks) * Chain::input_values;
        input = x;
        done.store(0, std::memory_order_relaxed);
        job.fetch_add(1, std::memory_order_release);
        branch(0, x);
        if (threads == 1) { branch(1, x); branch(2, x); }
        else while (done.load(std::memory_order_acquire) != 2) {}
        const auto a = Clock::now();
        if (!failed) model->join(x, out.data());
        part[3] += std::chrono::duration<double, std::milli>(Clock::now() - a).count();
    };

    const auto period = std::chrono::duration<double>(128.0 / 44100.0);
    const long total = std::max(1L, long(seconds * 44100 / 128)), warm = 1000;
    std::vector<double> took;
    took.reserve(total);
    long missed = 0;
    double behind = 0;
    // Rest 1.5 s after warming up, so Linux's real-time limit starts fresh.
    auto start = Clock::now();
    for (long k = 0; k < warm && !failed; ++k) {
        if (k == warm - 1) {
            start = Clock::now() + microseconds(1500000);
            wake.store((start - microseconds(300)).time_since_epoch().count());
        }
        step(k);
    }
    std::fill(part, part + 4, 0.0);
    auto due = [&](long k) { return start + std::chrono::duration_cast<Clock::duration>(period * k); };
    for (long k = 0; k < total && !failed; ++k) {
        wake.store((due(k + 1) - microseconds(300)).time_since_epoch().count());
        std::this_thread::sleep_until(due(k) - microseconds(300));
        while (Clock::now() < due(k)) {}
        const auto a = Clock::now();
        step(k);
        const auto b = Clock::now();
        took.push_back(std::chrono::duration<double, std::milli>(b - a).count());
        const double late = std::chrono::duration<double, std::milli>(b - due(k + 1)).count();
        if (late > 0) { ++missed; behind = std::max(behind, late); }
    }
    stop = true;
    wake = 0;
    for (auto& t : helpers) t.join();
    if (failed) { std::puts("The model reported an error"); return 1; }
    if (rt_failed) std::puts("WARNING: could not get pinned cores or real-time priority.");
    bool finite = true;
    for (float v : out) finite = finite && std::isfinite(v);
    std::sort(took.begin(), took.end());
    const double p99 = took[std::min(took.size() - 1, std::size_t(took.size() * 0.99))];
    std::printf("threads %d, bits %d, rt %d, blocks %zu\n"
                "median %.3f ms, p99 %.3f ms, worst %.3f ms\n"
                "missed %ld, furthest behind %.3f ms\n"
                "average per block: drums %.3f, bass %.3f, vocals %.3f, join %.3f ms\n%s\n",
                threads, bits, rt && !rt_failed, took.size(), took[took.size() / 2], p99, took.back(), missed, behind,
                part[0] / total, part[1] / total, part[2] / total, part[3] / total,
                p99 < 2.0 && missed == 0 && finite ? "PASS" : "FAIL");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
