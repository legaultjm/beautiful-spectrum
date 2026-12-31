// Arm NEON kernels for StemgenRT's C++ engine, tuned for the Orin's Cortex-A78AE.
// Used by the headers that make_orin_headers.py generates.
#pragma once
#include <arm_neon.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace orin {
using F = float32x4_t;

// exp(x), relative error about 2e-7 for x in [-87, 88]; inputs outside are clamped.
inline F exp4(F x) noexcept {
    x = vminq_f32(vmaxq_f32(x, vdupq_n_f32(-87.f)), vdupq_n_f32(88.f));
    const F n = vrndnq_f32(vmulq_n_f32(x, 1.44269504f));
    F r = vfmsq_f32(x, n, vdupq_n_f32(0.693359375f));
    r = vfmsq_f32(r, n, vdupq_n_f32(-2.12194440e-4f));
    F p = vdupq_n_f32(1.9875691500e-4f);
    p = vfmaq_f32(vdupq_n_f32(1.3981999507e-3f), p, r);
    p = vfmaq_f32(vdupq_n_f32(8.3334519073e-3f), p, r);
    p = vfmaq_f32(vdupq_n_f32(4.1665795894e-2f), p, r);
    p = vfmaq_f32(vdupq_n_f32(1.6666665459e-1f), p, r);
    p = vfmaq_f32(vdupq_n_f32(5.0000001201e-1f), p, r);
    const F one = vdupq_n_f32(1.f);
    p = vfmaq_f32(one, r, vfmaq_f32(one, p, r));
    const int32x4_t shift = vshlq_n_s32(vaddq_s32(vcvtq_s32_f32(n), vdupq_n_s32(127)), 23);
    return vmulq_f32(p, vreinterpretq_f32_s32(shift));
}
inline F sigmoid4(F x) noexcept {
    const F one = vdupq_n_f32(1.f);
    return vdivq_f32(one, vaddq_f32(one, exp4(vnegq_f32(x))));
}
// tanh(x), absolute error about 1e-7.
inline F tanh4(F x) noexcept {
    const F one = vdupq_n_f32(1.f);
    const F e = exp4(vmulq_n_f32(vminq_f32(vabsq_f32(x), vdupq_n_f32(9.f)), -2.f));
    const F y = vdivq_f32(vsubq_f32(one, e), vaddq_f32(one, e));
    return vbslq_f32(vdupq_n_u32(0x80000000u), x, y);
}
// log(1+x) for x >= 0, absolute error about 1e-7 near zero.
inline F log1p4(F x) noexcept {
    const F one = vdupq_n_f32(1.f);
    const F u = vaddq_f32(one, x);
    // Restore what rounding 1+x lost: log(1+x) = log(u) + (x-(u-1))/u.
    const F fix = vdivq_f32(vsubq_f32(x, vsubq_f32(u, one)), u);
    const int32x4_t bits = vreinterpretq_s32_f32(u);
    int32x4_t e = vsubq_s32(vshrq_n_s32(bits, 23), vdupq_n_s32(127));
    F m = vreinterpretq_f32_s32(vorrq_s32(vandq_s32(bits, vdupq_n_s32(0x007fffff)), vdupq_n_s32(0x3f800000)));
    const uint32x4_t big = vcgtq_f32(m, vdupq_n_f32(1.41421356f));
    m = vbslq_f32(big, vmulq_n_f32(m, 0.5f), m);
    e = vsubq_s32(e, vreinterpretq_s32_u32(big));
    const F k = vcvtq_f32_s32(e), t = vsubq_f32(m, one), z = vmulq_f32(t, t);
    F p = vdupq_n_f32(7.0376836292e-2f);
    for (float c : {-1.1514610310e-1f, 1.1676998740e-1f, -1.2420140846e-1f, 1.4249322787e-1f,
                    -1.6668057665e-1f, 2.0000714765e-1f, -2.4999993993e-1f, 3.3333331174e-1f})
        p = vfmaq_f32(vdupq_n_f32(c), p, t);
    F y = vmulq_f32(vmulq_f32(p, t), z);
    y = vfmaq_f32(y, k, vdupq_n_f32(-2.12194440e-4f));
    y = vfmsq_f32(y, z, vdupq_n_f32(0.5f));
    y = vfmaq_f32(vaddq_f32(t, y), k, vdupq_n_f32(0.693359375f));
    return vaddq_f32(y, fix);
}

// out = W*x + bias for one row. Weights are stored in tiles of up to 32 outputs,
// so each input updates accumulators that stay in registers the whole time.
struct Matrix {
    int k = 0, n = 0, columns = 0;
    std::vector<float> bias, full;
    std::vector<__fp16> half;

    void set(const std::vector<float>& row, const std::vector<float>& b, int inputs, int outputs, bool fp16) {
        k = inputs; n = outputs; columns = (n + 7) / 8 * 8;
        bias = b; bias.resize(columns);
        if (fp16) half.resize(std::size_t(k) * columns); else full.resize(std::size_t(k) * columns);
        for (int c = 0; c < columns; c += 32) {
            const int tile = std::min(32, columns - c);
            for (int i = 0; i < k; ++i) for (int p = 0; p < tile; ++p) {
                const float v = c + p < n ? row[(c + p) * k + i] : 0.f;
                const std::size_t at = std::size_t(c) * k + i * tile + p;
                if (fp16) half[at] = __fp16(v); else full[at] = v;
            }
        }
    }
    std::size_t bytes() const { return full.size() * 4 + half.size() * 2; }

    static inline F get(const float* p) noexcept { return vld1q_f32(p); }
    static inline F get(const __fp16* p) noexcept { return vcvt_f32_f16(vld1_f16(p)); }

    template <int V, class T>
    inline void block(const float* x, float* out, const T* w, int c) const noexcept {
        F a[V];
        for (int j = 0; j < V; ++j) a[j] = vdupq_n_f32(0.f);
        for (int i = 0; i < k; ++i, w += 4 * V) {
            const F s = vld1q_dup_f32(x + i);
            for (int j = 0; j < V; ++j) a[j] = vfmaq_f32(a[j], s, get(w + 4 * j));
        }
        for (int j = 0; j < V; ++j) {
            const int z = c + 4 * j;
            const F y = vaddq_f32(a[j], vld1q_f32(bias.data() + z));
            if (z + 4 <= n) vst1q_f32(out + z, y);
            else if (z < n) { float t[4]; vst1q_f32(t, y); std::copy_n(t, n - z, out + z); }
        }
    }
    template <class T>
    inline void one(const float* x, float* out, const T* w) const noexcept {
        for (int c = 0; c < columns; c += 32) {
            const T* p = w + std::size_t(c) * k;
            switch (std::min(32, columns - c)) {
                case 32: block<8>(x, out, p, c); break;
                case 24: block<6>(x, out, p, c); break;
                case 16: block<4>(x, out, p, c); break;
                default: block<2>(x, out, p, c); break;
            }
        }
    }
    void run(const float* x, float* out, int rows) const noexcept {
        for (int r = 0; r < rows; ++r) {
            if (half.empty()) one(x + r * k, out + r * n, full.data());
            else one(x + r * k, out + r * n, half.data());
        }
    }
};

// Every length below is a multiple of 4 in this model (checked by the caller).
inline void silu(float* d, int n) noexcept {
    for (int i = 0; i < n; i += 4) { const F x = vld1q_f32(d + i); vst1q_f32(d + i, vmulq_f32(x, sigmoid4(x))); }
}
inline void gru(const float* a, const float* b, const float* old, float* out, int w) noexcept {
    for (int i = 0; i < w; i += 4) {
        const F r = sigmoid4(vaddq_f32(vld1q_f32(a + i), vld1q_f32(b + i)));
        const F z = sigmoid4(vaddq_f32(vld1q_f32(a + w + i), vld1q_f32(b + w + i)));
        const F v = tanh4(vfmaq_f32(vld1q_f32(a + 2 * w + i), r, vld1q_f32(b + 2 * w + i)));
        vst1q_f32(out + i, vfmaq_f32(v, z, vsubq_f32(vld1q_f32(old + i), v)));
    }
}
inline void gated_tanh(float* basis, const float* gate, int n) noexcept {
    for (int i = 0; i < n; i += 4)
        vst1q_f32(basis + i, vmulq_f32(tanh4(vld1q_f32(basis + i)), sigmoid4(vld1q_f32(gate + i))));
}
// out[i*stride] = log1p(sqrt(re^2+im^2+1e-12)/scale); returns how many were done.
inline int amplitudes(const float* pairs, float scale, float* out, int n, int stride) noexcept {
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        const float32x4x2_t c = vld2q_f32(pairs + 2 * i);
        const F p = vfmaq_f32(vfmaq_f32(vdupq_n_f32(1.e-12f), c.val[0], c.val[0]), c.val[1], c.val[1]);
        const F y = log1p4(vdivq_f32(vsqrtq_f32(p), vdupq_n_f32(scale)));
        if (stride == 1) vst1q_f32(out + i, y);
        else { float t[4]; vst1q_f32(t, y); for (int j = 0; j < 4; ++j) out[(i + j) * stride] = t[j]; }
    }
    return i;
}
}  // namespace orin
