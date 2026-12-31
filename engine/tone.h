// Evens out the sound of the room before separation. The model learned from finished recordings;
// a room makes some octaves much louder than others. This slowly turns each octave toward its
// usual level in music. Only the separator hears it; the bars show the sound as it is.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>

class Tone {
public:
    Tone() {
        // How much each filter changes every octave, inverted, so that overlapping filters add up right.
        std::array<std::array<double, 2 * kN>, kN> m{};
        for (int j = 0; j < kN; ++j) {
            band_[j] = pass(hz(j));
            shape(j, 6);
            for (int i = 0; i < kN; ++i) m[i][j] = bell_[j].db(hz(i)) / 6;
            m[j][kN + j] = 1;
            shape(j, 0);
        }
        for (int j = 0; j < kN; ++j) {
            const double d = m[j][j];
            for (double& v : m[j]) v /= d;
            for (int i = 0; i < kN; ++i) if (i != j) { const double f = m[i][j]; for (int c = 0; c < 2 * kN; ++c) m[i][c] -= f * m[j][c]; }
        }
        for (int i = 0; i < kN; ++i) for (int j = 0; j < kN; ++j) solve_[i][j] = m[i][kN + j];
        // Start from what the den was measured to need, and let new sound outweigh it over a minute.
        for (int i = 0; i < kN; ++i) {
            gain_[i] = kStart[i];
            power_[i] = std::pow(10, (kUsual[i] - kStart[i] - 60) / 10);
        }
        set();
    }
    // One channel at 44.1 kHz, in place.
    void process(float* x, int n) {
        std::array<double, kN> sum{};
        for (int k = 0; k < n; ++k) {
            double v = x[k];
            for (int i = 0; i < kN; ++i) { const double y = band_[i](double(x[k])); sum[i] += y * y; }
            for (int i = 0; i < kN; ++i) v = bell_[i](v);
            x[k] = float(v);
        }
        double all = 0;
        for (double s : sum) all += s / n;
        if (all < 1e-8) return;  // below -80 dB is room noise: keep the last setting
        heard_ += double(n) / 44100;
        const double k = 1 - std::exp(-double(n) / 44100 / std::clamp(heard_, .2, kSeconds));
        double middle = 0;
        std::array<double, kN> want;
        for (int i = 0; i < kN; ++i) {
            power_[i] += k * (sum[i] / n - power_[i]);
            want[i] = kUsual[i] - 10 * std::log10(power_[i] + 1e-14);
            if (i > 1 && i < 8) middle += want[i] / 6;
        }
        if (++count_ % 32) return;  // new filter settings about ten times a second
        for (int i = 0; i < kN; ++i) gain_[i] += .1 * (std::clamp(want[i] - middle, -20., 12.) - gain_[i]);
        set();
    }
    void set() {
        for (int i = 0; i < kN; ++i) {
            double g = 0;
            for (int j = 0; j < kN; ++j) g += solve_[i][j] * gain_[j];
            shape(i, std::clamp(g, -24., 18.));
        }
    }
    double gain(int i) const { return gain_[i]; }
    static constexpr int kN = 10;
    static constexpr double kSeconds = 60;  // long enough to learn the room, not the song
private:
    // Average level of each octave in 50 finished songs, through the filters below, dB.
    static constexpr double kUsual[kN] = {-1.7, 3.4, 3.3, 2.4, 1.6, .1, -2.3, -5.0, -9.1, -18.0};
    static constexpr double kStart[kN] = {-9, -6, -3, 0, 1, 3, 1, -2, -4, -3};
    struct Biquad {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, s1 = 0, s2 = 0;
        double operator()(double x) { const double y = b0 * x + s1 + 1e-20; s1 = b1 * x - a1 * y + s2; s2 = b2 * x - a2 * y; return y; }
        double db(double f) const {
            const std::complex<double> z = std::polar(1., -2 * M_PI * f / 44100);
            return 20 * std::log10(std::abs((b0 + z * (b1 + z * b2)) / (1. + z * (a1 + z * a2))));
        }
    };
    static double hz(int i) { return 31.25 * std::pow(2, i); }
    static Biquad pass(double f) {
        const double w = 2 * M_PI * f / 44100, a = std::sin(w) / (2 * 1.414), n = 1 + a;
        Biquad q; q.b0 = a / n; q.b2 = -a / n; q.a1 = -2 * std::cos(w) / n; q.a2 = (1 - a) / n;
        return q;
    }
    // A bell for each octave, and shelves at both ends.
    void shape(int i, double db) {
        const bool low = i == 0, high = i == kN - 1;
        const double w = 2 * M_PI * (low ? 44. : high ? 11300. : hz(i)) / 44100, g = std::pow(10, db / 40), c = std::cos(w);
        Biquad& q = bell_[i];
        double a0;
        if (low || high) {
            const double a = std::sin(w) / 2 * std::sqrt(2.), r = 2 * std::sqrt(g) * a, t = low ? c : -c, sign = low ? 1 : -1;
            a0 = (g + 1) + (g - 1) * t + r;
            q.b0 = g * ((g + 1) - (g - 1) * t + r); q.b1 = sign * 2 * g * ((g - 1) - (g + 1) * t); q.b2 = g * ((g + 1) - (g - 1) * t - r);
            q.a1 = sign * -2 * ((g - 1) + (g + 1) * t); q.a2 = (g + 1) + (g - 1) * t - r;
        } else {
            const double a = std::sin(w) / (2 * 1.1);
            a0 = 1 + a / g;
            q.b0 = 1 + a * g; q.b1 = q.a1 = -2 * c; q.b2 = 1 - a * g; q.a2 = 1 - a / g;
        }
        q.b0 /= a0; q.b1 /= a0; q.b2 /= a0; q.a1 /= a0; q.a2 /= a0;
    }
    std::array<Biquad, kN> band_, bell_;
    std::array<std::array<double, kN>, kN> solve_{};
    std::array<double, kN> power_{}, gain_{};
    double heard_ = 40;
    long count_ = 0;
};
