// Sound in: the UMIK-1 microphone, or a looped file. Always delivers 128-sample stereo blocks at 44.1 kHz.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <poll.h>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

// ALSA name of the UMIK-1, found by its USB ID, or empty. Its card name changes with its gain setting.
inline std::string find_umik() {
    for (int i = 0; i < 32; ++i) {
        std::ifstream f("/proc/asound/card" + std::to_string(i) + "/usbid");
        std::string id;
        if (f >> id && id == "2752:0007") return "hw:" + std::to_string(i) + ",0";
    }
    return "";
}

// 48 kHz mono to 44.1 kHz (147 out for every 160 in). Flat to about 19 kHz; adds 0.7 ms.
class To44k {
public:
    To44k() {
        for (int p = 0; p < kUp; ++p) {
            double sum = 0;
            for (int i = 0; i < kTaps; ++i) {
                const double t = i - (kTaps / 2 - 1) - double(p) / kUp, w = t / (kTaps / 2);
                const double x = 2 * 21000. / 48000 * t, sinc = std::abs(x) < 1e-9 ? 1 : std::sin(M_PI * x) / (M_PI * x);
                const double v = std::abs(w) >= 1 ? 0 : sinc * bessel(8 * std::sqrt(1 - w * w));
                h_[p][i] = float(v); sum += v;
            }
            for (float& v : h_[p]) v = float(v / sum);
        }
    }
    template <class Out> void push(float x, Out&& out) {
        std::copy(z_.begin() + 1, z_.end(), z_.begin());
        z_.back() = x;
        for (at_ -= kUp; at_ < 0; at_ += kDown) {
            // The next output lies between two inputs; at_ + kUp says how far along, in 1/147ths.
            const auto& h = h_[at_ + kUp];
            float y = 0;
            for (int i = 0; i < kTaps; ++i) y += h[i] * z_[i];
            out(y);
        }
    }
private:
    static constexpr int kUp = 147, kDown = 160, kTaps = 64;
    static double bessel(double x) { double s = 1, t = 1; for (int k = 1; k < 30; ++k) { t *= x * x / (4. * k * k); s += t; } return s; }
    std::array<std::array<float, kTaps>, kUp> h_{};
    std::array<float, kTaps> z_{};
    int at_ = 0;
};

// Fourth-order high-pass at 14 Hz: takes out rumble below hearing, 0.2 dB down at 20 Hz.
class Rumble {
public:
    Rumble() {
        const double w = 2 * M_PI * 14 / 48000, q[2] = {.54119610, 1.3065630};
        for (int i = 0; i < 2; ++i) {
            const double a = std::sin(w) / (2 * q[i]), c = std::cos(w), n = 1 + a;
            b0_[i] = (1 + c) / 2 / n; b1_[i] = -(1 + c) / n; a1_[i] = -2 * c / n; a2_[i] = (1 - a) / n;
        }
    }
    float operator()(float in) {
        double x = in;
        for (int i = 0; i < 2; ++i) {
            const double y = b0_[i] * x + s1_[i];
            s1_[i] = b1_[i] * x - a1_[i] * y + s2_[i];
            s2_[i] = b0_[i] * x - a2_[i] * y;
            x = y;
        }
        return float(x);
    }
private:
    double b0_[2], b1_[2], a1_[2], a2_[2], s1_[2]{}, s2_[2]{};
};

// Reads the microphone through arecord. read() fails after half a second without sound, or on unplug.
class Mic {
public:
    // `command` replaces arecord in tests; it must write 24-bit little-endian stereo at 48 kHz.
    explicit Mic(const std::string& device, const std::string& command = "") {
        const std::string c = command.empty() ? "exec arecord -q -D " + device + " -t raw -f S24_3LE -r 48000 -c 2 --period-size=128 --buffer-size=4096 2>/dev/null" : command;
        pipe_ = popen(c.c_str(), "r");
    }
    ~Mic() { if (pipe_) pclose(pipe_); }
    Mic(const Mic&) = delete;
    Mic& operator=(const Mic&) = delete;
    // Fills 128 stereo frames, interleaved.
    bool read(float* out) {
        while (ready_.size() < 128) {
            pollfd p{pipe_ ? fileno(pipe_) : -1, POLLIN, 0};
            if (!pipe_ || poll(&p, 1, 500) <= 0) return false;
            unsigned char b[768];
            const ssize_t n = ::read(p.fd, b, sizeof b);
            if (n <= 0) return false;
            raw_.insert(raw_.end(), b, b + n);
            std::size_t i = 0;
            for (; i + 6 <= raw_.size(); i += 6) {  // both channels are the same, so use the left
                const std::int32_t v = std::int32_t(std::uint32_t(raw_[i]) << 8 | std::uint32_t(raw_[i + 1]) << 16 | std::uint32_t(raw_[i + 2]) << 24) >> 8;
                resample_.push(rumble_(float(v) / 8388608.f), [&](float y) { ready_.push_back(y); });
            }
            raw_.erase(raw_.begin(), raw_.begin() + long(i));
        }
        for (int i = 0; i < 128; ++i) out[2 * i] = out[2 * i + 1] = ready_[i];
        ready_.erase(ready_.begin(), ready_.begin() + 128);
        return true;
    }
private:
    std::FILE* pipe_ = nullptr;
    std::vector<unsigned char> raw_;
    std::vector<float> ready_;
    To44k resample_;
    Rumble rumble_;
};

// Reads a miniDSP calibration file (frequency and dB per line) and returns the power correction per band.
// The file gives the microphone's own error, so the correction is its opposite. No file means no change.
inline std::vector<float> load_calibration(const std::string& path, const std::vector<double>& centers) {
    std::vector<std::pair<double, double>> points;
    std::ifstream f(path);
    for (std::string line; std::getline(f, line);) {
        std::istringstream s(line);
        double hz, db;
        if (s >> hz >> db && hz > 0 && std::abs(db) < 40 && (points.empty() || hz > points.back().first)) points.push_back({hz, db});
    }
    std::vector<float> out(centers.size(), 1.f);
    if (points.size() < 2) return out;
    for (std::size_t i = 0; i < centers.size(); ++i) {
        const auto b = std::lower_bound(points.begin(), points.end(), std::make_pair(centers[i], -1e9));
        double db;
        if (b == points.begin()) db = b->second;
        else if (b == points.end()) db = points.back().second;
        else { const auto a = b - 1; db = a->second + (b->second - a->second) * std::log(centers[i] / a->first) / std::log(b->first / a->first); }
        out[i] = float(std::pow(10., -db / 10));
    }
    return out;
}
