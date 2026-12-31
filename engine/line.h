// Line inputs: any USB sound input except the UMIK-1 and the JetKVM. With more than one, uses the one
// that has sound, and stays with it until it has been silent for two seconds.
#pragma once
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

class Lines {
public:
    // `commands` replace the devices in tests; each must write 32-bit float stereo at 44.1 kHz.
    explicit Lines(std::vector<std::string> commands) : commands_(std::move(commands)) { scan_ = std::thread([this] { scan(); }); }
    ~Lines() { stop_ = true; scan_.join(); for (auto& d : inputs()) d->close(); }
    Lines(const Lines&) = delete;
    Lines& operator=(const Lines&) = delete;
    // Music on any input within the last 5 seconds.
    bool active() const { for (const auto& d : inputs()) if (clock() - d->loud < 5000000000) return true; return false; }
    bool present() const { return !inputs().empty(); }
    // The next 128 stereo frames of the chosen input. False after 200 ms without any.
    bool read(float* out) {
        const auto all = inputs();
        auto good = [&](const std::shared_ptr<Device>& d) { return clock() - d->loud < 2000000000; };
        bool here = false;
        for (const auto& d : all) here |= d == now_;
        if (!here || !good(now_)) {
            auto best = here ? now_ : nullptr;
            for (const auto& d : all) if (good(d)) { best = d; break; }
            if (!best && !all.empty()) best = all.front();
            if (best != now_) { now_ = best; if (now_) now_->clear(); }
        }
        if (!now_) return false;
        return now_->next(out);
    }
    void clear() { if (now_) now_->clear(); }
private:
    static std::int64_t clock() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
    struct Device {
        std::string name;
        std::atomic<std::int64_t> loud{-1000000000000};
        std::atomic<bool> stop{false}, ended{false};
        std::thread thread;
        std::mutex m;
        std::condition_variable cv;
        std::deque<std::array<float, 256>> ready;
        void run(const std::string& command) {
            std::FILE* pipe = popen(command.c_str(), "r");
            std::array<float, 256> x;
            std::size_t have = 0;
            while (pipe && !stop) {
                pollfd p{fileno(pipe), POLLIN, 0};
                if (poll(&p, 1, 500) <= 0) break;
                const ssize_t n = ::read(p.fd, reinterpret_cast<char*>(x.data()) + have, sizeof x - have);
                if (n <= 0) break;
                if ((have += std::size_t(n)) < sizeof x) continue;
                have = 0;
                for (float& v : x) if (!std::isfinite(v)) v = 0;
                // Differences between nearby samples: music has them, 60 Hz mains hum hardly does.
                double sum = 0;
                for (int i = 4; i < 256; ++i) sum += (x[i] - x[i - 4]) * (x[i] - x[i - 4]);
                if (sum / 252 > 1e-7) loud = clock();
                std::lock_guard lock(m);
                ready.push_back(x);
                while (ready.size() > 64) ready.pop_front();
                cv.notify_one();
            }
            if (pipe) pclose(pipe);
            ended = true;
        }
        bool next(float* out) {
            std::unique_lock lock(m);
            if (!cv.wait_for(lock, std::chrono::milliseconds(200), [&] { return !ready.empty(); })) return false;
            std::copy(ready.front().begin(), ready.front().end(), out);
            ready.pop_front();
            return true;
        }
        void clear() { std::lock_guard lock(m); ready.clear(); }
        void close() { stop = true; if (thread.joinable()) thread.join(); }
    };
    std::vector<std::shared_ptr<Device>> inputs() const { std::lock_guard lock(m_); return inputs_; }
    // Name and command of every line input plugged in now.
    std::vector<std::pair<std::string, std::string>> find() const {
        std::vector<std::pair<std::string, std::string>> out;
        for (std::size_t i = 0; i < commands_.size(); ++i) out.push_back({"test" + std::to_string(i), commands_[i]});
        if (!commands_.empty()) return out;
        std::ifstream f("/proc/asound/cards");
        std::string cards((std::istreambuf_iterator<char>(f)), {});
        for (int i = 0; i < 32; ++i) {
            const std::string n = std::to_string(i), dir = "/proc/asound/card" + n;
            std::ifstream u(dir + "/usbid"), d(dir + "/id");
            std::string usb, id;
            if (!(u >> usb) || usb == "2752:0007" || !std::filesystem::exists(dir + "/pcm0c")) continue;
            d >> id;
            const auto at = cards.find("[" + id);
            const auto text = at == std::string::npos ? id : cards.substr(at, cards.find("\n ", cards.find('\n', at) + 1) - at);
            if (text.find("KVM") != std::string::npos) continue;
            // `plughw` converts whatever the device offers.
            out.push_back({n + " " + usb, "exec arecord -q -D plughw:" + n + ",0 -t raw -f FLOAT_LE -r 44100 -c 2 --period-size=128 --buffer-size=4096 2>/dev/null"});
        }
        return out;
    }
    void scan() {
        for (int turn = 0; !stop_; ++turn) {
            if (turn % 10 == 0) {  // once a second
                auto list = inputs();
                std::vector<std::shared_ptr<Device>> keep;
                for (auto& d : list) { if (d->ended) d->close(); else keep.push_back(d); }
                for (const auto& [name, command] : find()) {
                    bool known = false;
                    for (const auto& d : keep) known |= d->name == name;
                    if (known) continue;
                    auto d = std::make_shared<Device>();
                    d->name = name;
                    d->thread = std::thread([p = d.get(), c = command] { p->run(c); });
                    keep.push_back(d);
                }
                std::lock_guard lock(m_);
                inputs_ = std::move(keep);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    std::vector<std::string> commands_;
    std::atomic<bool> stop_{false};
    std::thread scan_;
    mutable std::mutex m_;
    std::vector<std::shared_ptr<Device>> inputs_;
    std::shared_ptr<Device> now_;
};
