// Draws the stem spectrum. C++17, no dependencies. Used by demo.cpp and the display engine.
//
//   looks::Renderer r(128, 32);
//   r.render({stems, total, drum_hit}, dt, settings, rgb);
//
// Bands are logarithmic from 20 Hz (band 0) to 20 kHz; r.bands(settings) says how many.
// stems:    bands heights, 0..1, for each of settings.stems in turn (1 to 8 of them)
// total:    bands heights, 0..1, used by "blended" and the white line; nullptr = worked out from the stems
// drum_hit: 0..1, 1 at the moment of a hit; the flash then fades here. Negative = worked out here.
// rgb:      width * height * 3 bytes, top row first, linear light, brightness already applied
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace looks {

// ---- the look, all in one place ----
constexpr float kBody = 0.20f;       // light in the body of a bar, just under its crest
constexpr float kBodyFoot = 0.30f;   // share of that left at the bottom
constexpr float kCrest = 0.80f;      // light in the bright top edge
constexpr float kPeak = 0.12f;       // light in the falling peak line
constexpr float kPeakHold = 0.25f;   // seconds the peak line waits before it falls
constexpr float kPeakGravity = 1.4f; // how fast it then speeds up, heights per second squared
constexpr float kRise = 0.010f;      // seconds for a bar to rise
constexpr float kSmooth = 0.22f;     // how much each band borrows from each neighbor
constexpr float kFlash = 1.4f;       // extra light on the drums when they hit
constexpr float kBloom = 0.30f;      // light spilling onto neighboring pixels
constexpr float kVivid = 1.45f;      // above 1 keeps overlaps colorful instead of gray
constexpr float kBehind = 0.85f;     // how much light the stems behind add where stems overlap
constexpr float kPure = 0.35f;       // how far a mix is pulled back toward a full color; 1 is harsh, 0 is pale
constexpr float kNeutral = 1.00f;    // how much of the brown in a mix is turned into soft lilac, pale blue or mint
constexpr float kEmber = 0.28f;      // dim orange looks brown, so it keeps only this much of its green and glows red
constexpr float kLift = 0.35f;       // and gets this much extra light
constexpr float kExposure = 1.5f;    // overall drive into the soft limit
constexpr float kSlow = 1.0f;        // seconds the slow white line averages over
constexpr float kScroll = 0.04f;     // seconds per row of the waterfall

using Rgb = std::array<float, 3>;
constexpr int kMaxStems = 8;

// What each stem looks like unless config.json says otherwise. Listed from the bottom of a stack to the top.
struct StemStyle {
  const char* name;
  const char* color;
  float fall;  // seconds for a bar to fall
};
inline const std::array<StemStyle, 10> kStyles = {{{"bass", "#2060FF", 0.20f},
                                                   {"other", "#20E070", 0.28f},
                                                   {"strings", "#A040FF", 0.32f},
                                                   {"synth", "#00E0FF", 0.26f},
                                                   {"keys", "#00E0FF", 0.26f},
                                                   {"piano", "#A040FF", 0.24f},
                                                   {"guitar", "#00E0FF", 0.24f},
                                                   {"winds", "#FF5020", 0.26f},
                                                   {"vocals", "#FF2D95", 0.20f},
                                                   {"drums", "#FFB000", 0.13f}}};
inline int style_of(const std::string& name) {
  for (size_t i = 0; i < kStyles.size(); i++)
    if (name == kStyles[i].name) return static_cast<int>(i);
  return 1;  // unknown stems look like "other"
}
inline const std::array<const char*, 13> kLooks = {"layers", "outline", "mirror", "split", "ridges", "flames", "sparks",
                                                  "blended", "stacked", "retro", "waterfall", "lanes", "sections"};

inline Rgb parse_color(const std::string& s, Rgb fallback) {
  if (s.size() != 7 || s[0] != '#' || s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
    return fallback;
  Rgb c{};
  for (int i = 0; i < 3; i++) {
    float v = std::strtol(s.substr(1 + 2 * i, 2).c_str(), nullptr, 16) / 255.0f;
    c[i] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
  }
  return c;
}

struct Settings {
  std::string layout = "layers";  // one of kLooks; anything else draws "layers"
  float brightness = 0.4f;
  int band_width = 1;
  float fill = 0.25f;              // how strong the see-through area of "outline" looks, 0..1
  bool total_line = false;         // white line along the full spectrum, all stems together
  std::string total_line_mode = "live";  // live, max (highest so far) or slow (averaged)
  int total_line_reset = 0;        // any change starts "max" again
  std::vector<std::string> stems = {"drums", "bass", "vocals", "other"};
  std::vector<Rgb> colors;         // one per stem; missing ones use kStyles
};

// Just enough JSON for our own flat settings: finds "key": and returns the value's text.
inline std::string json_value(const std::string& json, const std::string& key) {
  const std::string name = '"' + key + '"';
  for (size_t at = json.find(name); at != std::string::npos; at = json.find(name, at + 1)) {
    size_t i = json.find_first_not_of(" \t\r\n", at + name.size());
    if (i == std::string::npos || json[i] != ':') continue;  // the same word used as a value
    i = json.find_first_not_of(" \t\r\n", i + 1);
    if (i == std::string::npos) return "";
    if (json[i] == '"') return json.substr(i + 1, json.find('"', i + 1) - i - 1);
    return json.substr(i, json.find_first_of(",}\r\n \t", i) - i);
  }
  return "";
}

// Reads every drawing setting from the text of config.json. Missing ones keep their default.
// stems: the names of the stems the caller will pass, in order. Their colors are looked up by name.
inline Settings settings_from_json(const std::string& json, const std::vector<std::string>& stems = Settings().stems) {
  Settings s;
  s.stems = stems;
  auto number = [&](const char* key, float fallback) {
    const std::string v = json_value(json, key);
    char* end = nullptr;
    const float f = std::strtof(v.c_str(), &end);
    return v.empty() || end == v.c_str() || !std::isfinite(f) ? fallback : f;
  };
  const std::string layout = json_value(json, "layout"), mode = json_value(json, "total_line_mode");
  if (!layout.empty()) s.layout = layout;
  if (!mode.empty()) s.total_line_mode = mode;
  s.brightness = std::clamp(number("brightness", s.brightness), 0.0f, 1.0f);
  s.fill = std::clamp(number("fill", s.fill), 0.0f, 1.0f);
  s.band_width = number("band_width", 1) >= 2 ? 2 : 1;
  s.total_line = json_value(json, "total_line") == "true";
  s.total_line_reset = static_cast<int>(std::clamp(number("total_line_reset", 0), 0.0f, 1e6f));
  for (const std::string& name : s.stems)
    s.colors.push_back(parse_color(json_value(json, name), parse_color(kStyles[style_of(name)].color, {})));
  return s;
}

struct Input {
  const float* stems;
  const float* total = nullptr;
  float drum_hit = -1;
};

class Renderer {
 public:
  Renderer(int width, int height)
      : w_(width), h_(height), size_(static_cast<size_t>(width) * height), shown_(size_) {}

  int bands(const Settings& s) const { return w_ / std::clamp(s.band_width, 1, 2); }

  void render(const Input& in, float dt, const Settings& s, uint8_t* rgb) {
    const int n = bands(s);
    if (n != n_ || s.stems != asked_) {
      n_ = n;
      asked_ = stems_ = s.stems;
      k_ = std::clamp(static_cast<int>(stems_.size()), 1, kMaxStems);
      stems_.resize(k_);
      total_ = k_ * n;
      drums_at_ = -1;
      order_.clear();
      fall_.clear();
      for (int j = 0; j < k_; j++) {
        if (stems_[j] == "drums") drums_at_ = j;
        order_.push_back(j);
        fall_.push_back(kStyles[style_of(stems_[j])].fall);
      }
      std::stable_sort(order_.begin(), order_.end(), [&](int a, int b) { return style_of(stems_[a]) < style_of(stems_[b]); });
      bar_.assign((k_ + 1) * static_cast<size_t>(n), 0);
      peak_ = speed_ = hold_ = goal_ = bar_;
      drums_ = flash_ = 0;
      rise_.assign(k_ * static_cast<size_t>(n), 0);
      line_.assign(n, 0);
      held_.assign((k_ + 1) * static_cast<size_t>(n), 0);
      line_key_.clear();
      sparks_.clear();
      light_.assign(k_ * size_, 0);
      old_ = lit_ = past_ = light_;
    }
    if (s.layout != last_layout_) {
      last_layout_ = s.layout;
      sparks_.clear();
      std::fill(past_.begin(), past_.end(), 0.0f);
    }
    dt = std::isfinite(dt) ? std::clamp(dt, 0.0f, 0.1f) : 0.0f;
    colors_.clear();
    for (int j = 0; j < k_; j++)
      colors_.push_back(j < static_cast<int>(s.colors.size()) ? s.colors[j] : parse_color(kStyles[style_of(stems_[j])].color, {}));
    move(in, dt);
    std::swap(light_, old_);
    std::fill(light_.begin(), light_.end(), 0.0f);
    const bool mirror = s.layout == "mirror", zones = s.layout == "sections";
    float exposure = kExposure, vivid = 1, edge = 1.4f;  // edge: how quickly clashing stems give way, 1 or more
    if (zones) {
      sections();
    } else if (s.layout == "outline") {
      // Undo the soft limit for a single layer, so the fill is exactly as strong as asked.
      exposure = 1;
      fills(-std::log(1 - std::min(0.98f, std::pow(clean(s.fill), 1.7f))));
    } else if (s.layout == "blended") {
      blended();
    } else if (s.layout == "stacked") {
      stacked();
    } else if (s.layout == "retro") {
      retro();
    } else if (s.layout == "waterfall") {
      waterfall(dt);
    } else if (s.layout == "lanes") {
      lanes();
    } else if (s.layout == "sparks") {
      vivid = kVivid;
      sparks(dt);
      layers(false, 0.7f, 0.45f, 0);
    } else if (mirror) {
      vivid = kVivid;
      layers(true, 1, 1, 1);
    } else if (s.layout == "split") {
      vivid = kVivid;
      split();
    } else if (s.layout == "ridges") {
      vivid = kVivid;
      echo(0.84f, false, dt);
      layers(false, 0, 0.42f, 0);
    } else if (s.layout == "flames") {
      vivid = 1.15f;  // glowing gas, so colors melt into each other
      echo(0.80f, true, dt);
      layers(false, 0.12f, 0.34f, 0);
    } else {
      vivid = kVivid;
      layers(false, 1, 1, 1);
    }
    mix(s.layout != "waterfall" && s.layout != "blended" && s.layout != "retro", edge);
    finish(s.brightness, exposure, vivid, rgb);
    // Clean lines go on last, one pixel wide, untouched by glow or mixing.
    const float out = 255 * clean(s.brightness);
    if (s.layout == "outline")
      for (const int j : order_) line(j, &bar_[j * n], colors_[j], out, false, false, rgb);
    if (s.total_line) {
      follow_total(s, dt);
      line(k_, line_.data(), {1, 1, 1}, out, mirror, zones, rgb);
    } else {
      line_key_.clear();
    }
  }

 private:
  static float clean(float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; }

  void move(const Input& in, float dt) {
    for (int b = 0; b < n_; b++) {
      float p4 = 0;
      for (int j = 0; j < k_; j++) {
        const float* v = in.stems + j * n_;
        const float a = clean(v[std::max(0, b - 1)]), c = clean(v[std::min(n_ - 1, b + 1)]), m = clean(v[b]);
        const float g = goal_[j * n_ + b] = m * (1 - 2 * kSmooth) + (a + c) * kSmooth;
        p4 += g * g * g * g;
      }
      goal_[total_ + b] = in.total ? clean(in.total[b]) : std::min(1.0f, std::sqrt(std::sqrt(p4)));
    }
    float drums = 0;
    for (int j = 0; j <= k_; j++) {
      const float up = 1 - std::exp(-dt / kRise), down = 1 - std::exp(-dt / (j < k_ ? fall_[j] : 0.2f));
      for (int b = 0; b < n_; b++) {
        const int i = j * n_ + b;
        const float goal = goal_[i], before = bar_[i];
        bar_[i] += (goal - bar_[i]) * (goal > bar_[i] ? up : down);
        if (j < k_) rise_[i] = bar_[i] - before;
        if (bar_[i] >= peak_[i]) {
          peak_[i] = bar_[i];
          speed_[i] = 0;
          hold_[i] = kPeakHold;
        } else if ((hold_[i] -= dt) <= 0) {
          speed_[i] += kPeakGravity * dt;
          peak_[i] = std::max(bar_[i], peak_[i] - speed_[i] * dt);
        }
        if (j == drums_at_) drums += goal / n_;
      }
    }
    // Without a hit from the caller, a hit is a sudden jump above the recent drum level.
    const float hit = in.drum_hit >= 0 ? clean(in.drum_hit) : std::clamp((drums - drums_ - 0.05f) * 7, 0.0f, 1.0f);
    flash_ = std::max(flash_ * std::exp(-dt / 0.09f), hit);
    drums_ += (drums - drums_) * (1 - std::exp(-dt / 0.12f));
  }

  // Height at column x in pixels. Two-pixel bands stay flat across both.
  float height(const std::vector<float>& v, int j, int x, float rows) const {
    x = std::clamp(x, 0, w_ - 1);
    return v[j * n_ + std::min(n_ - 1, x * n_ / w_)] * rows;
  }

  void add(int x, int up, int stem, float light, bool mirror) {
    const int rows[2] = {mirror ? h_ / 2 - 1 - up : h_ - 1 - up, h_ / 2 + up};
    for (int k = 0; k < (mirror ? 2 : 1); k++)
      if (rows[k] >= 0 && rows[k] < h_)
        light_[stem * size_ + static_cast<size_t>(rows[k]) * w_ + x] += light;
  }

  // How much of pixel row r the span lo..hi covers.
  static float cover(float lo, float hi, int r) {
    return std::clamp(std::min(hi, r + 1.0f) - std::max(lo, static_cast<float>(r)), 0.0f, 1.0f);
  }

  // See-through spectra on top of each other. Each has a bright outline that stays joined up
  // between neighboring columns, so it reads as one curve.
  void layers(bool mirror, float body, float crest, float peak) {
    const int rows = mirror ? h_ / 2 : h_;
    for (int j = 0; j < k_; j++) {
      const float hit = j == drums_at_ ? 1 + kFlash * flash_ : 1;
      for (int x = 0; x < w_; x++) {
        const float top = height(bar_, j, x, rows), dot = height(peak_, j, x, rows);
        const float low = std::min(height(bar_, j, x - 1, rows), height(bar_, j, x + 1, rows));
        const float from = std::min(top - 1, (top + low) / 2), fade = std::clamp(top - 0.6f, 0.0f, 1.0f);
        const float length = std::max(1.0f, top - from);
        for (int r = 0; r < rows; r++) {
          float light = 0;
          if (r < top) {
            const float t = std::min(1.0f, (r + 0.5f) / std::max(top, 1.0f));
            light += body * kBody * cover(0, top, r) * (kBodyFoot + (1 - kBodyFoot) * t * t);
            light += crest * kCrest * cover(from, top, r) * fade / std::sqrt(length);
          }
          light *= hit;
          if (dot > top + 1) light += peak * kPeak * cover(dot - 1, dot, r);
          if (light > 0) add(x, r, j, light, mirror);
        }
      }
    }
    bloom();
  }

  void solid(int x, const std::array<float, kMaxStems>& part, float top, float dot) {
    for (int r = 0; r < h_; r++) {
      const float t = static_cast<float>(r) / h_;
      const float light = cover(0, top, r) * (0.18f + 0.55f * t) + cover(top - 1, top, r) * 0.45f * std::min(1.0f, top) +
                          (dot > top + 1 ? 0.4f * cover(dot - 1, dot, r) : 0);
      if (light > 0)
        for (int j = 0; j < k_; j++)
          if (part[j] > 0) add(x, r, j, light * part[j], false);
    }
  }

  void blended() {
    for (int x = 0; x < w_; x++) solid(x, even(shares(x)), height(bar_, k_, x, h_), height(peak_, k_, x, h_));
    bloom();
  }

  void sections() {
    const int zone = w_ / k_;
    for (int x = 0; x < k_ * zone; x++) {
      const int j = x / zone, a = (x % zone) * n_ / zone, b = std::max(a + 1, (x % zone + 1) * n_ / zone);
      float top = 0, dot = 0;
      for (int i = a; i < b; i++) {
        top = std::max(top, bar_[j * n_ + i]);
        dot = std::max(dot, peak_[j * n_ + i]);
      }
      std::array<float, kMaxStems> only{};
      only[j] = 1;
      solid(x, only, top * h_, dot * h_);
    }
    bloom();
  }

  // A fading copy of the last picture, drifting upward for flames.
  void echo(float keep, bool rise, float dt) {
    const float k = std::pow(keep, dt * 60);
    for (int j = 0; j < k_; j++)
      for (int y = 0; y < h_ - (rise ? 1 : 0); y++) {
        const float* from = &old_[j * size_ + static_cast<size_t>(y + (rise ? 1 : 0)) * w_];
        float* to = &light_[j * size_ + static_cast<size_t>(y) * w_];
        for (int x = 0; x < w_; x++)
          to[x] = k * (rise ? 0.7f * from[x] + 0.15f * (from[std::max(0, x - 1)] + from[std::min(w_ - 1, x + 1)]) : from[x]);
      }
  }

  // The see-through areas under the clean lines of "outline".
  void fills(float light) {
    for (int j = 0; j < k_; j++)
      for (int x = 0; x < w_; x++) {
        const int top = static_cast<int>(std::lround(height(bar_, j, x, h_)));
        for (int r = 0; r < top; r++) add(x, r, j, light, false);
      }
  }

  // Vocals and other rise from below, drums and bass hang from the top, and they mix where they meet.
  void split() {
    for (int j = 0; j < k_; j++)
      for (int x = 0; x < w_; x++) {
        const bool hang = stems_[j] == "drums" || stems_[j] == "bass";
        const float top = 0.8f * height(bar_, j, x, h_), hit = j == drums_at_ ? 1 + kFlash * flash_ : 1;
        for (int r = 0; r < h_ && r < top; r++) {
          const float t = (r + 0.5f) / std::max(top, 1.0f);
          add(x, hang ? h_ - 1 - r : r, j,
              hit * (cover(0, top, r) * (0.08f + 0.20f * t * t) + 0.65f * cover(top - 1, top, r) * std::min(1.0f, top)), false);
        }
      }
    bloom();
  }

  // How the stems share column x, by loudness.
  std::array<float, kMaxStems> shares(int x) const {
    std::array<float, kMaxStems> e{};
    float sum = 1e-6f;
    for (int j = 0; j < k_; j++) {
      const float v = height(bar_, j, x, 1);
      sum += e[j] = v * v * v;
    }
    for (float& v : e) v /= sum;
    return e;
  }

  // Shares scaled so that a mix of stems ends up as bright as one stem alone.
  std::array<float, kMaxStems> even(std::array<float, kMaxStems> part) const {
    float most = 0, sum = 1e-6f;
    for (const float v : part) most = std::max(most, v), sum += v;
    for (float& v : part) v /= most + kBehind * (sum - most);
    return part;
  }

  // One spectrum, cut into colored layers by how much each stem adds.
  void stacked() {
    for (int x = 0; x < w_; x++) {
      const auto part = shares(x);
      const float top = height(bar_, k_, x, h_);
      float from = 0;
      for (const int j : order_) {
        const float to = from + part[j] * top, flash = j == drums_at_ ? 1 + 0.6f * flash_ : 1;
        for (int r = static_cast<int>(from); r < h_ && r < to; r++)
          add(x, r, j, flash * (0.28f * cover(from, to, r) + 0.45f * cover(std::max(from, to - 1), to, r)), false);
        from = to;
      }
    }
  }

  // Chunky hi-fi bars: three pixels wide, cut into segments, with a floating cap.
  void retro() {
    for (int x0 = 0; x0 + 4 <= w_; x0 += 4) {
      float top = 0, cap = 0;
      std::array<float, kMaxStems> c{};
      for (int x = x0; x < x0 + 4; x++) {
        top = std::max(top, height(bar_, k_, x, h_));
        cap = std::max(cap, height(peak_, k_, x, h_));
        const auto part = shares(x);
        for (int j = 0; j < k_; j++) c[j] += part[j] / 4;
      }
      c = even(c);
      for (int seg = 0; 3 * seg + 1 < h_; seg++) {
        const bool lit = top > 3 * seg + 1, capped = cap > 3 * seg + 1 && cap <= 3 * seg + 4;
        const float light = lit ? 0.35f + 0.9f * seg * 3 / h_ : capped ? 0.9f : 0;
        if (light > 0)
          for (int x = x0; x < x0 + 3; x++)
            for (int r = 3 * seg; r < 3 * seg + 2; r++)
              for (int j = 0; j < k_; j++) add(x, r, j, light * c[j], false);
      }
    }
  }

  // The last second or so of sound, scrolling up. Newest row at the bottom.
  void waterfall(float dt) {
    int steps = 0;
    for (scroll_ += dt; scroll_ >= kScroll; scroll_ -= kScroll) steps++;
    for (int j = 0; j < k_; j++) {
      float* rows = &past_[j * size_];
      for (int i = 0; i < steps; i++) {
        std::copy(rows + w_, rows + size_, rows);
        std::fill(rows + size_ - w_, rows + size_, 0.0f);
      }
      for (int x = 0; x < w_; x++) {
        const float v = height(bar_, j, x, 1);
        float& newest = rows[size_ - w_ + x];
        newest = std::max(newest, 4 * v * v * v);
      }
      for (int y = 0; y < h_; y++) {
        const float age = 0.25f + 0.75f * static_cast<float>(y + 1) / h_;
        for (int x = 0; x < w_; x++) light_[j * size_ + static_cast<size_t>(y) * w_ + x] = rows[static_cast<size_t>(y) * w_ + x] * age;
      }
    }
  }

  // Each stem alone in its own full-width strip, bass at the bottom.
  void lanes() {
    const int tall = h_ / k_;
    for (int lane = 0; lane < k_; lane++) {
      const int j = order_[lane];
      for (int x = 0; x < w_; x++) {
        const float top = height(bar_, j, x, static_cast<float>(tall)), v = top / tall;
        for (int r = 0; r < tall && r < top; r++)
          add(x, lane * tall + r, j, cover(0, top, r) * (0.25f + 1.6f * v * v) * (j == drums_at_ ? 1 + flash_ : 1), false);
      }
    }
  }

  // Notes and hits throw sparks that arc up, fall and fade.
  void sparks(float dt) {
    for (int j = 0; j < k_; j++)
      for (int b = 0; b < n_; b++) {
        const float rise = rise_[j * n_ + b], at = bar_[j * n_ + b];
        if (rise > 0.05f && at > 0.2f && sparks_.size() < 400 && chance() < 1.6f * rise)
          sparks_.push_back({(b + 0.5f) * w_ / n_, at * h_, (chance() - 0.5f) * 14, 14 + 26 * chance(), 1, j});
      }
    for (Spark& p : sparks_) {
      p.x += p.vx * dt;
      p.y += p.vy * dt;
      p.vy -= 46 * dt;
      p.life -= dt / 0.9f;
      if (p.y < 0 || p.x < 0 || p.x >= w_) p.life = 0;
      if (p.life > 0) add(static_cast<int>(p.x), static_cast<int>(p.y), p.stem, 1.3f * p.life, false);
    }
    sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(), [](const Spark& p) { return p.life <= 0; }), sparks_.end());
  }

  float chance() {
    seed_ ^= seed_ << 13;
    seed_ ^= seed_ >> 17;
    seed_ ^= seed_ << 5;
    return static_cast<float>(seed_ >> 8) / 16777216.0f;
  }

  void follow_total(const Settings& s, float dt) {
    const std::string key = s.total_line_mode + std::to_string(s.total_line_reset);
    const bool fresh = key != line_key_;
    line_key_ = key;
    for (int b = 0; b < n_; b++) {
      float now = bar_[total_ + b];
      for (int j = 0; j < k_; j++) now = std::max(now, bar_[j * n_ + b]);  // never below a stem
      float& v = line_[b];
      if (fresh || (s.total_line_mode != "max" && s.total_line_mode != "slow")) v = now;
      else if (s.total_line_mode == "max") v = std::max(v, now);
      else v += (now - v) * (1 - std::exp(-dt / kSlow));
    }
  }

  // A crisp line, one pixel wide. The higher of two neighbors reaches down, so there are no gaps.
  void line(int which, const float* v, const Rgb& c, float out, bool mirror, bool zones, uint8_t* rgb) {
    const int rows = mirror ? h_ / 2 : h_, span = zones ? w_ / k_ : w_;
    // A point moves only once it is well past its row, so the line does not flicker between two.
    int* held = &held_[static_cast<size_t>(which) * n_];
    for (int b = 0; b < n_; b++) {
      const float at = v[b] * rows;
      if (std::abs(at - held[b]) > 0.65f) held[b] = static_cast<int>(std::lround(at));
    }
    auto row = [&](int x) {
      const int a = x * n_ / span, b = std::max(a + 1, (x + 1) * n_ / span);
      return std::min(rows, *std::max_element(held + a, held + std::min(b, n_))) - 1;
    };
    for (int x = 0; x < w_ / span * span && x < (zones ? k_ : 1) * span; x++) {
      const int i = x % span, y = row(i);
      if (y < 0) continue;
      const int low = std::min(i > 0 ? row(i - 1) : y, i + 1 < span ? row(i + 1) : y);
      for (int r = std::max(0, std::min(y, low + 1)); r <= y; r++) {
        const int at[2] = {mirror ? h_ / 2 - 1 - r : h_ - 1 - r, h_ / 2 + r};
        for (int k = 0; k < (mirror ? 2 : 1); k++)
          for (int p = 0; p < 3; p++) rgb[3 * (static_cast<size_t>(at[k]) * w_ + x) + p] = static_cast<uint8_t>(c[p] * out + 0.5f);
      }
    }
  }

  void bloom() {
    bloomed_ = true;
    for (int j = 0; j < k_; j++) {
      const float* light = &light_[j * size_];
      for (int y = 0; y < h_; y++)
        for (int x = 0; x < w_; x++) {
          float sum = 0;
          for (int b = -1; b <= 1; b++)
            for (int a = -1; a <= 1; a++)
              if ((a || b) && x + a >= 0 && x + a < w_ && y + b >= 0 && y + b < h_)
                sum += light[static_cast<size_t>(y + b) * w_ + x + a] * (a && b ? 0.08f : 0.17f);
          lit_[j * size_ + static_cast<size_t>(y) * w_ + x] = light[static_cast<size_t>(y) * w_ + x] + sum * kBloom;
        }
    }
  }

  // 1 for the orange to yellow-green colors that look brown or olive when dim, 0 for all others.
  static float brownish(const Rgb& c) {
    const float lo = std::min({c[0], c[1], c[2]}), warm = std::min(c[0], c[1]) - c[2];
    if (warm <= 0) return 0;
    const float hue = c[0] >= c[1] ? (c[1] - lo) / (c[0] - lo) : 2 - (c[0] - lo) / (c[1] - lo);  // 0 red, 1 yellow, 2 green
    return std::clamp((hue - 0.20f) / 0.15f, 0.0f, 1.0f) * std::clamp((1.85f - hue) / 0.15f, 0.0f, 1.0f);
  }

  // Degrees around the color wheel.
  static float hue(const Rgb& c) {
    return std::atan2(1.7320508f * (c[1] - c[2]), 2 * c[0] - c[1] - c[2]) * 57.29578f;
  }

  // How badly two stems clash. Blue and green make a fine teal: 0. Green and pink make brown, and opposites
  // like orange and blue make a color that looks like another stem: 1.
  void pairs() {
    for (int a = 0; a < k_; a++)
      for (int b = 0; b < k_; b++) {
        Rgb c{};
        for (int i = 0; i < 3; i++) c[i] = colors_[a][i] + colors_[b][i];
        const float apart = std::abs(std::remainder(hue(colors_[a]) - hue(colors_[b]), 360.0f));
        pair_[a * kMaxStems + b] = std::max(brownish(c), std::clamp((apart - 115) / 25, 0.0f, 1.0f));
      }
  }

  // Turns the light of each stem into one color per pixel. Plain adding gives brown and gray, because
  // some stem colors sit opposite each other. So the strongest stem leads. Stems that go well with it mix in
  // freely, and those that clash fade out quickly, but smoothly, so there are no hard edges.
  // With near, shorter bars stand in front of taller ones.
  void mix(bool near, float edge) {
    const std::vector<float>& in = bloomed_ ? lit_ : light_;
    bloomed_ = false;
    pairs();
    std::array<float, kMaxStems> strong{}, brown{};
    for (int j = 0; j < k_; j++) {
      strong[j] = std::max({colors_[j][0], colors_[j][1], colors_[j][2]});
      brown[j] = brownish(colors_[j]);
    }
    for (int x = 0; x < w_; x++) {
      std::array<float, kMaxStems> closer{}, score{};
      for (int j = 0; j < k_; j++) closer[j] = near ? 1 / (1.0f + height(bar_, j, x, 1)) : 1;
      for (int y = 0; y < h_; y++) {
        const size_t p = static_cast<size_t>(y) * w_ + x;
        int front = -1;
        float best = 0, sum = 0, most = 0;
        for (int j = 0; j < k_; j++) {
          const float light = in[j * size_ + p];
          score[j] = light * closer[j];
          sum += light;
          most = std::max(most, light);
          if (score[j] > best) best = score[j], front = j;
        }
        shown_[p] = Rgb{};
        if (front < 0) continue;
        Rgb c{};
        float all = 0, high = 0, meant = 0;  // meant: brown that belongs to the stems themselves
        for (int j = 0; j < k_; j++) {
          const float q = score[j] / best, clash = pair_[front * kMaxStems + j];
          const float part = j == front ? 1 : q + ((clash > 0 ? std::pow(q, edge) : q) - q) * clash;
          for (int i = 0; i < 3; i++) c[i] += colors_[j][i] * part;
          all += part;
          high += strong[j] * part;
          meant += brown[j] * part;
        }
        for (float& v : c) v /= all;
        high /= all;
        const float muddy = kNeutral * std::max(0.0f, brownish(c) - meant / all);
        // From pink to green the mix runs through lilac, pale blue and mint, never through tan.
        const float top = std::max(c[0], c[1]), red = std::clamp(0.5f + 2 * (c[0] - c[1]) / std::max(top, 1e-9f), 0.0f, 1.0f);
        c[0] *= 1 - 0.55f * muddy * (1 - red);
        c[1] *= 1 - 0.45f * muddy * red;
        c[2] += (1.05f * top - c[2]) * muddy;
        const float lo = std::min({c[0], c[1], c[2]}), hi = std::max({c[0], c[1], c[2]}), pure = (hi - lo) / std::max(hi, 1e-9f);
        const float light = (most + kBehind * (sum - most)) * std::sqrt(high / std::max(hi, 1e-9f)), cut = kPure * pure * lo;
        for (int i = 0; i < 3; i++) shown_[p][i] = light * (hi - lo > 1e-4f ? (c[i] - cut) * hi / (hi - cut) : c[i]);
      }
    }
  }

  void finish(float brightness, float exposure, float vivid, uint8_t* rgb) {
    const float out = 255 * clean(brightness);
    frame_++;
    for (int y = 0; y < h_; y++)
      for (int x = 0; x < w_; x++) {
        const size_t p = static_cast<size_t>(y) * w_ + x;
        const Rgb& c = shown_[p];
        // The soft limit works on the brightest channel, so bright overlaps keep their hue.
        const float m = std::max({c[0], c[1], c[2], 1e-6f}), level = 1 - std::exp(-exposure * m);
        Rgb v{};
        for (int i = 0; i < 3; i++) v[i] = std::pow(c[i] / m, vivid);
        // Dim orange is what we call brown. Let it cool like an ember instead.
        const float dim = std::clamp((0.7f - level) / 0.5f, 0.0f, 1.0f) * std::clamp((v[0] - v[1]) * 3, 0.0f, 1.0f) * brownish(v);
        v[1] *= 1 - (1 - kEmber) * dim;
        const float k = level * (1 + kLift * dim) * out;
        // Rounding is spread over four frames, or dim colors would show steps.
        static constexpr float kDither[4] = {0.125f, 0.625f, 0.375f, 0.875f};
        const float d = kDither[(frame_ + x + 2 * y) % 4];
        for (int i = 0; i < 3; i++) {
          const float one = v[i] * k;
          rgb[3 * p + i] = one < 0.15f ? 0 : static_cast<uint8_t>(std::min(255.0f, one + d));
        }
      }
  }

  struct Spark {
    float x, y, vx, vy, life;
    int stem;
  };

  int w_, h_, n_ = 0, k_ = 0, total_ = 0, drums_at_ = -1;
  std::vector<std::string> asked_, stems_;
  std::vector<int> order_;   // stems from the bottom of a stack to the top
  std::vector<float> fall_;
  uint32_t seed_ = 2463534242u;
  float scroll_ = 0;
  std::string last_layout_, line_key_;
  std::vector<Spark> sparks_;
  unsigned frame_ = 0;
  float drums_ = 0, flash_ = 0;
  std::vector<Rgb> colors_;
  std::vector<float> light_, old_, lit_, past_;    // one picture per stem, light only; lit_ has the glow added
  bool bloomed_ = false;
  std::array<float, kMaxStems * kMaxStems> pair_{};  // see pairs()
  size_t size_;                                    // pixels in a picture
  std::vector<Rgb> shown_;
  std::vector<float> bar_, peak_, speed_, hold_, goal_;  // the stems, then the total
  std::vector<float> rise_, line_;
  std::vector<int> held_;
};

}  // namespace looks
