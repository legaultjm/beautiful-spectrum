// Logarithmic band filters, 20 Hz to 20 kHz, one band per 1 or 2 pixel columns.
//
// Each band is four one-pole complex resonators in a row (a gammatone shape). Its -3 dB width
// equals the band spacing (5.5% for 128 bands), but never less than `floor_hz`. The lowest
// filters are therefore wider than one column: neighbors overlap and draw a smooth curve.
// They lag by about 0.415 / floor_hz seconds (83 ms at 5 Hz). Truly separate 1 Hz columns
// would need most of a second.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

class Bands {
public:
    static constexpr double kLow = 20, kHigh = 20000, kRate = 44100;
    static constexpr int kStages = 4, kEvery = 8;

    Bands(int bands, int signals, double floor_hz) : n_(bands), pad_((bands + 3) / 4 * 4),
        pr_(pad_), pi_(pad_), g_(pad_), z_(std::size_t(pad_) * signals * kStages * 2), sum_(std::size_t(pad_) * signals), count_(signals) {
        const double step = std::log(kHigh / kLow) / n_;
        for (int i = 0; i < n_; ++i) {
            const double f = center(i), width = std::max(floor_hz, f * 2 * std::sinh(step / 2));
            const double r = std::exp(-2 * M_PI * width / (2 * std::sqrt(std::pow(2., 1. / kStages) - 1)) / kRate);
            pr_[i] = float(r * std::cos(2 * M_PI * f / kRate));
            pi_[i] = float(r * std::sin(2 * M_PI * f / kRate));
            g_[i] = float(1 - r);
        }
    }
    int size() const { return n_; }
    double center(int i) const { return kLow * std::pow(kHigh / kLow, (i + .5) / n_); }

    // Feed samples of one signal. Works through all samples for four bands at a time, so the
    // filter states stay in registers. Each stage reads the previous stage one sample late,
    // which lets the four stages run in parallel and only delays the result by 3 samples.
    void feed(int signal, const float* x, int count, int stride = 1) {
        for (int i = 0; i < pad_; i += 4) {
            float* z = z_.data() + (std::size_t(signal) * pad_ + i) * kStages * 2;
            float* total = sum_.data() + std::size_t(signal) * pad_ + i;
            V r[kStages], q[kStages], sum = load(total);
            for (int s = 0; s < kStages; ++s) { r[s] = load(z + 8 * s); q[s] = load(z + 8 * s + 4); }
            const V pr = load(&pr_[i]), pi = load(&pi_[i]), g = load(&g_[i]);
            long at = count_[signal];
            for (int k = 0; k < count; ++k) {
                V u = same(x[k * stride] + 1e-18f), v = same(0);  // the tiny offset avoids slow denormals
                for (int s = 0; s < kStages; ++s) {
                    const V a = add(sub(mul(pr, r[s]), pi, q[s]), g, u), b = add(add(mul(pr, q[s]), pi, r[s]), g, v);
                    u = r[s]; v = q[s];
                    r[s] = a; q[s] = b;
                }
                if (++at % kEvery == 0) sum = add(add(sum, r[kStages - 1], r[kStages - 1]), q[kStages - 1], q[kStages - 1]);
            }
            for (int s = 0; s < kStages; ++s) { store(z + 8 * s, r[s]); store(z + 8 * s + 4, q[s]); }
            store(total, sum);
        }
        count_[signal] += count;
    }
    // Mean power per band since the last take. A full-scale sine reads 1.0. False if there was too little input.
    bool take(int signal, float* out) {
        const long reads = count_[signal] / kEvery;
        if (!reads) return false;
        float* s = sum_.data() + std::size_t(signal) * pad_;
        for (int i = 0; i < n_; ++i) { out[i] = s[i] * 4 / float(reads); s[i] = 0; }
        count_[signal] %= kEvery;
        return true;
    }

private:
#ifdef __ARM_NEON
    using V = float32x4_t;
    static V load(const float* p) { return vld1q_f32(p); }
    static void store(float* p, V v) { vst1q_f32(p, v); }
    static V same(float x) { return vdupq_n_f32(x); }
    static V mul(V a, V b) { return vmulq_f32(a, b); }
    static V add(V s, V a, V b) { return vfmaq_f32(s, a, b); }
    static V sub(V s, V a, V b) { return vfmsq_f32(s, a, b); }
#else
    typedef float V __attribute__((vector_size(16)));
    static V load(const float* p) { return V{p[0], p[1], p[2], p[3]}; }
    static void store(float* p, V v) { for (int i = 0; i < 4; ++i) p[i] = v[i]; }
    static V same(float x) { return V{x, x, x, x}; }
    static V mul(V a, V b) { return a * b; }
    static V add(V s, V a, V b) { return s + a * b; }
    static V sub(V s, V a, V b) { return s - a * b; }
#endif
    int n_, pad_;
    std::vector<float> pr_, pi_, g_, z_, sum_;
    std::vector<long> count_;
};
