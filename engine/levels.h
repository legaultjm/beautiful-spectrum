// Band powers to heights from 0 to 1: automatic gain, stem shares and drum hits.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

class Levels {
public:
    std::vector<float> stem, total;  // heights: stems x bands (drums, bass, vocals, other, then any more), and bands
    float drum_hit = 0, level_db = -120;
    float top_db = -50;         // the level drawn at full height
    bool auto_scale = true;     // follow the music's average level; when off, top_db holds still
    float scale_seconds = 10;   // how slowly it follows
    float stem_focus = 50;      // 0 to 100: how strongly weak stems give way to the strongest in each band
    bool line = false;  // line input: remove hum and hiss, and stay dark when nothing plays
    bool mic = false;  // microphone in a room: learn and remove steady noise, and stay dark in a quiet room

    // mix: power per band. stems: up to 8 stems x bands from the separator, at the same delay.
    // Heights come from the mix; the separator only decides how it is shared out.
    void update(const std::vector<float>& mix, const std::vector<float>& stems, float dt) {
        const int n = int(mix.size()), m = std::min(8, int(stems.size()) / std::max(1, n));
        if (int(stem.size()) != m * n) { total.assign(n, 0); stem.assign(m * n, 0); share_.assign(m * n, 1.f / float(m)); std::fill_n(present_, 8, 1.f); std::fill_n(led_, 8, .1f); }
        if (int(noise_.size()) != n) noise_.assign(n, 1.f);
        live_ = mix;
        if (mic || line) for (int i = 0; i < n; ++i) {
            // Follows the quietest moments: drops within a second, rises 0.3 dB a second. The limit keeps
            // it from learning steady music as noise: -93 dB a band, more below 60 Hz, where rooms rumble.
            const float hz = 20 * std::pow(1000.f, (float(i) + .5f) / float(n));
            const float most = line ? 3e-7f : std::pow(10.f, -9.3f + 1.5f * std::max(0.f, std::log2(60 / hz)));
            noise_[i] = mix[i] < noise_[i] ? noise_[i] + (mix[i] - noise_[i]) * (1 - std::exp(-dt / .4f)) : noise_[i] * std::pow(10.f, .03f * dt);
            noise_[i] = std::min(noise_[i], most);
            live_[i] = std::max(0.f, mix[i] - 4 * noise_[i]);
        }
        if (mic != was_mic_ || line != was_line_) { was_mic_ = mic; was_line_ = line; heard_ = 0; low_ = 0; }  // another source: find its level afresh
        float top = 1e-12f, peak = 1e-12f, noise = 1e-12f;
        for (int i = 0; i < n; ++i) {
            const float hz = 20 * std::pow(1000.f, (float(i) + .5f) / float(n));
            if (hz < 25) continue;  // rumble must not set the level
            top = std::max(top, live_[i]);
            peak = std::max(peak, live_[i] * lift(hz));
            if (mic) noise = std::max(noise, noise_[i] * lift(hz));
        }
        level_db = 10 * std::log10(top);
        scale(10 * std::log10(peak), mic ? std::max(-62.f, 10 * std::log10(noise) + 18) : -60, dt);
        // Fade to dark when nothing but room noise is left.
        // Uses the level over about a second, so that a click in a silent room doesn't light the bars.
        loud_ += (top - loud_) * (1 - std::exp(-dt / (top > loud_ ? .15f : .8f)));
        const float open = mic || line ? std::clamp((10 * std::log10(loud_ + 1e-12f) + (mic ? 82 : 78)) / 7, 0.f, 1.f) : 1;
        gate_ += (open - gate_) * (1 - std::exp(-dt / (open > gate_ ? .03f : .5f)));
        const float follow = 1 - std::exp(-dt / .012f);  // more smoothing made stem colors less accurate
        float drums = 0, all = 1e-6f, lead[8]{}, weight[8];
        for (int i = 0; i < n; ++i) {
            const float hz = 20 * std::pow(1000.f, (float(i) + .5f) / float(n));
            const float power = live_[i] * lift(hz), voice = std::clamp((hz - 65) / 25, 0.f, 1.f);  // no singer goes below that
            float sum = 0, focused = 1e-12f;
            float part[8];
            for (int j = 0; j < m; ++j) sum += part[j] = stems[j * n + i] * (j == 2 ? voice : 1) + 1e-12f;
            total[i] = gate_ * height(power);
            all += total[i];
            for (int j = 0; j < m; ++j) {
                float& s = share_[j * n + i];
                s += follow * (part[j] / sum - s);
                if (s > .5f) lead[j] += total[i];
                weight[j] = std::pow(s, 1 + .03f * stem_focus) * (stem_focus > 0 ? present_[j] : 1);
                focused += weight[j];
            }
            // The bars are drawn on a dB scale, where a 3% leak would still reach two thirds of the height.
            // Raising the shares to a power pushes leaks down and leaves equal partners equal.
            for (int j = 0; j < m; ++j) stem[j * n + i] = gate_ * height(power * weight[j] / focused);
            drums += stem[i] / float(n);
        }
        // A stem that leads almost nowhere for a few seconds is a mistake of the separator, so it fades out.
        for (int j = 0; gate_ > .5f && j < m; ++j) {
            const float now = lead[j] / all;
            led_[j] += (now - led_[j]) * (1 - std::exp(-dt / (now > led_[j] ? 1.f : 4.f)));
            const float goal = std::clamp((led_[j] - .004f) / .012f, 0.f, 1.f);
            present_[j] += (goal - present_[j]) * (1 - std::exp(-dt / (goal > present_[j] ? .05f : .5f)));
        }
        fast_ += (drums - fast_) * (1 - std::exp(-dt / .010f));
        slow_ += (drums - slow_) * (1 - std::exp(-dt / .15f));
        drum_hit = std::max(drum_hit * std::exp(-dt / .09f), std::clamp((fast_ - slow_ - .04f) * 6, 0.f, 1.f));
    }

    bool dark() const { return gate_ < .01f; }  // only room noise, so nothing is drawn
private:
    static constexpr float kRange = 45;  // dB from bottom to top
    float gate_ = 0, loud_ = 0, mean_ = 0, var_ = 0, over_ = 0, low_ = 0, heard_ = 0, fast_ = 0, slow_ = 0;
    float led_[8]{}, present_[8]{};
    bool was_mic_ = false, was_line_ = false;
    std::vector<float> share_, noise_, live_;
    // Music falls off toward the treble; lift it 1.5 dB per octave above 1 kHz. In a room the bass
    // is stronger still, so for the microphone the lift starts at 100 Hz.
    float lift(float hz) const { return std::pow(10.f, .15f * std::max(0.f, std::log2(hz / (mic ? 100.f : 1000.f)))); }
    // Puts the music's usual loud peaks (average plus 1.3 deviations) at 90% of the height. Pauses don't
    // count. Louder moments are followed within a third of a second. `lowest` keeps noise small.
    void scale(float peak, float lowest, float dt) {
        if (!auto_scale || (mic ? level_db < -78 || gate_ < .5f : level_db < -70)) return;
        if (heard_ == 0) { mean_ = peak; var_ = 9; }
        low_ = peak < mean_ - 18 ? low_ + dt : std::max(0.f, low_ - 4 * dt);
        if (low_ > 0 && low_ < 8) return;  // much quieter than the music was: a pause, unless it lasts
        heard_ += dt;
        const float k = 1 - std::exp(-dt * (peak > mean_ + 10 ? 2.f : 1.f) / std::min(scale_seconds, std::max(.5f, heard_))), d = peak - mean_;
        mean_ += k * d;
        var_ += k * (std::min(d * d, 25.f) - var_);  // the limit keeps a volume change from counting as variety
        float goal = mean_ + 1.3f * std::sqrt(var_) + .1f * kRange;
        // A bang lifts the scale only for a moment. Louder music lasts, so the average catches up.
        over_ = std::max(over_ * std::exp(-dt / 1.5f), std::clamp(peak - goal, 0.f, 60.f));
        goal = std::max(goal + over_, lowest);
        top_db += (goal - top_db) * (1 - std::exp(-dt / .3f));
    }
    float height(float p) const { return std::clamp((10 * std::log10(p + 1e-12f) - top_db + kRange) / kRange, 0.f, 1.f); }
};
