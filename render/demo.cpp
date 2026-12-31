// Feeds looks.hpp with made-up music and sends the frames described in design/frame_and_control.md
// to 127.0.0.1:5005, only while "source" is "demo" in the settings file.
//   g++ -O2 -std=c++17 -Wall -Wextra -o spectrum-demo demo.cpp
//   ./spectrum-demo <config.json>
//   ./spectrum-demo --dump <look> <band_width> <seconds> <count> <file> [line mode or -] [7]   (raw frames, for checking)
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>
#include <sstream>
#include <thread>

#include "looks.hpp"

constexpr int W = 128, H = 32, FPS = 60;

static const std::vector<std::string> kSeven = {"drums", "bass", "vocals", "other", "strings", "synth", "winds"};

static bool load(const char* path, looks::Settings& s) {
  std::ifstream f(path);
  std::stringstream text;
  text << f.rdbuf();
  // "demo_stems": 7 adds strings, synth and winds, to preview how more stems would look.
  if (looks::json_value(text.str(), "demo_stems") == "7") s = looks::settings_from_json(text.str(), kSeven);
  else s = looks::settings_from_json(text.str());
  return looks::json_value(text.str(), "source") == "demo";
}

class Music {
 public:
  void levels(double t, int n, int stems, float* out) {
    std::fill(out, out + stems * n, 0.0f);
    n_ = n;
    const double beat = t * 118 / 60, bar = beat / 4;
    const int step = static_cast<int>(std::fmod(beat, 4) * 4), chord = static_cast<int>(bar) % 4;
    const double in_step = std::fmod(beat * 4, 1) / 4 * 60 / 118;  // seconds since this 16th began
    static const double roots[4] = {41.2, 32.7, 49.0, 36.7};       // E C G D
    const bool fill = static_cast<int>(bar) % 8 == 7;

    float* d = out;  // drums
    static const char* kick = "x.....x.x..x....";
    static const char* snare = "....x.......x..x";
    if (kick[step] == 'x') {
      const float a = std::exp(-in_step / 0.07);
      hump(d, 52, 0.30, 0.98f * a);
      hump(d, 110, 0.35, 0.55f * a);
      hump(d, 3200, 0.5, 0.35f * a);
    }
    if (snare[step] == 'x' || (fill && step >= 8)) {
      const float a = std::exp(-in_step / 0.06) * (step == 15 ? 0.6 : 1);
      hump(d, 210, 0.35, 0.72f * a);
      hump(d, 4500, 1.5, 0.80f * a);
    }
    hump(d, 11000, 0.7, (step % 4 == 2 ? 0.62f : 0.36f) * std::exp(-in_step / 0.035));

    float* b = out + n;  // bass
    static const int walk[16] = {0, 0, -1, 0, 0, 7, -1, 0, 12, -1, 0, 0, 7, -1, 10, 12};
    if (walk[step] >= 0) {
      const double f = roots[chord] * std::pow(2, walk[step] / 12.0);
      const float a = 0.93f * (0.75 + 0.25 * std::exp(-in_step / 0.05));
      for (int k = 1; k <= 6; k++) hump(b, f * k, 0.22, a * std::pow(k, -0.5f));
    }
    const double drop = std::fmod(bar, 8);  // a slow sweep down to 20 Hz every eight bars
    if (drop < 1) hump(b, 20 * std::pow(3.5, 1 - drop), 0.12, 0.9f * (1 - drop * 0.35));

    float* v = out + 2 * n;  // vocals sing for three bars of every four
    if (std::fmod(bar, 4) < 3) {
      static const int tune[8] = {12, 15, 14, 10, 12, 7, 10, 14};
      const double note = std::fmod(beat, 8);
      const int i = static_cast<int>(note);
      const double age = note - i, glide = tune[i] + (tune[(i + 7) % 8] - tune[i]) * std::exp(-age * 12);
      const double f = 164.8 * std::pow(2, (glide + 0.35 * std::sin(t * 34) * age) / 12);
      const float a = 0.92f * std::min(1.0, age * 9) * (1 - 0.55 * age * age);
      const double f1 = 550 + 250 * std::sin(t * 2.1), f2 = 1700 + 600 * std::sin(t * 1.3 + 1);
      for (int k = 1; k <= 22; k++) {
        const double p = f * k;
        const double env = 0.35 * std::exp(-k / 7.0) + bell(p, f1, 0.6) * 0.65 + bell(p, f2, 0.45) * 0.55 +
                           bell(p, 3000, 0.35) * 0.4;
        hump(v, p, 0.10, a * std::min(1.0, env + (k == 1 ? 0.45 : 0)));
      }
      hump(v, 7500, 0.45, 0.6f * std::exp(-age * 14));  // consonants
    }

    // Everything else: a wide pad and a bright arpeggio. With seven stems these are strings and synth.
    float* o = out + (stems == 7 ? 4 : 3) * n;
    static const int notes[4] = {0, 7, 12, 16};
    for (int k = 0; k < 4; k++) {
      const double f = roots[chord] * 4 * std::pow(2, notes[k] / 12.0);
      for (int m = 1; m <= 8; m++)
        hump(o, f * m, 0.16, (0.62 + 0.12 * std::sin(t * 0.9 + k + m)) * std::pow(m, -0.35));
    }
    if (stems == 7) {
      float* w = out + 6 * n;  // winds: a slow tune with few overtones
      static const int air[4] = {24, 31, 28, 26};
      const double long_note = std::fmod(beat / 3, 4), held = std::fmod(long_note, 1);
      const double f = 164.8 * std::pow(2, (air[static_cast<int>(long_note)] + 0.2 * std::sin(t * 31)) / 12);
      const double a = 0.85 * std::min(1.0, held * 6) * std::min(1.0, (1 - held) * 6);
      for (int m = 1; m <= 5; m++) hump(w, f * m, 0.13, a * std::pow(m, -0.8));
      const double strum = std::exp(-std::fmod(beat, 2) * 2.2);  // other: a strummed chord
      for (int m = 1; m <= 10; m++) hump(out + 3 * n, roots[chord] * 3 * m, 0.10, 0.8 * strum * std::pow(m, -0.3));
      o = out + 5 * n;
    }
    const double pluck = roots[chord] * 16 * std::pow(2, notes[step % 4] / 12.0);
    for (int m = 1; m <= 5; m++)
      hump(o, pluck * m, 0.12, 0.75 * std::exp(-in_step / 0.09) * std::pow(m, -0.4));

    for (int i = 0; i < stems * n; i++) out[i] *= 1 + 0.05f * jitter_(rng_);
  }

 private:
  static double bell(double f, double centre, double octaves) {
    const double d = std::log2(f / centre) / octaves;
    return std::exp(-d * d);
  }
  void hump(float* out, double f, double octaves, double a) {
    const double per = std::log2(1000.0) / n_, mid = std::log2(f / 20) / per - 0.5;
    const int reach = static_cast<int>(3 * octaves / per) + 1, c = static_cast<int>(std::lround(mid));
    for (int i = std::max(0, c - reach); i <= std::min(n_ - 1, c + reach); i++) {
      const double d = (i - mid) * per / std::max(octaves, per * 0.6);
      out[i] = std::max(out[i], static_cast<float>(a * std::exp(-d * d)));
    }
  }
  int n_ = 0;
  std::minstd_rand rng_{7};
  std::uniform_real_distribution<float> jitter_{-1, 1};
};

static void put(uint8_t* p, uint32_t v, int bytes) {
  for (int i = 0; i < bytes; i++) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

int main(int argc, char** argv) {
  looks::Renderer renderer(W, H);
  looks::Settings settings;
  Music music;
  std::vector<float> levels(looks::kMaxStems * W);
  std::vector<uint8_t> rgb(W * H * 3);

  if ((argc >= 7 && argc <= 9) && !std::strcmp(argv[1], "--dump")) {
    settings.layout = argv[2];
    settings.band_width = std::atoi(argv[3]);
    if (argc == 9) settings.stems = kSeven;
    if (argc >= 8 && argv[7][0] != '-') settings.total_line = true, settings.total_line_mode = argv[7];
    const double start = std::atof(argv[4]);
    const int keep = std::atoi(argv[5]), warm = 2 * FPS;
    std::ofstream f(argv[6], std::ios::binary);
    for (int i = 0; i < warm + keep; i++) {
      music.levels(start + static_cast<double>(i) / FPS, renderer.bands(settings), static_cast<int>(settings.stems.size()), levels.data());
      renderer.render({levels.data()}, 1.0f / FPS, settings, rgb.data());
      if (i >= warm) f.write(reinterpret_cast<char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
    }
    return f ? 0 : 1;
  }
  if (argc != 2) {
    std::fprintf(stderr, "usage: %s <config.json>\n", argv[0]);
    return 2;
  }

  const int sock = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(5005);
  to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (sock < 0) return 1;

  using Clock = std::chrono::steady_clock;
  const auto begin = Clock::now();
  auto next = begin;
  bool on = false;
  uint32_t number = 0;
  for (uint64_t tick = 0;; tick++) {
    if (tick % (FPS / 2) == 0) on = load(argv[1], settings);
    if (!on) {
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      tick = static_cast<uint64_t>(-1);
      next = Clock::now();
      continue;
    }
    const double t = std::chrono::duration<double>(Clock::now() - begin).count();
    music.levels(t, renderer.bands(settings), static_cast<int>(settings.stems.size()), levels.data());
    renderer.render({levels.data()}, 1.0f / FPS, settings, rgb.data());
    uint8_t packet[16 + 3 * W * 3];
    for (int row = 0; row < H; row += 3) {
      const int rows = std::min(3, H - row), body = rows * W * 3;
      packet[0] = 'B', packet[1] = 'S', packet[2] = 1, packet[3] = 0;
      put(packet + 4, number, 4);
      put(packet + 8, row, 2);
      put(packet + 10, W, 2);
      put(packet + 12, H, 2);
      put(packet + 14, 0, 2);
      std::memcpy(packet + 16, rgb.data() + row * W * 3, body);
      sendto(sock, packet, 16 + body, 0, reinterpret_cast<sockaddr*>(&to), sizeof to);
    }
    number++;
    if (tick % FPS == 0) {
      const std::string path = "/dev/shm/spectrum-demo-status.json", tmp = path + ".demo";
      std::ofstream(tmp) << "{\"time\": " << std::time(nullptr) << ", \"source\": \"demo\", \"fps\": " << FPS << ", \"stems\": [";
      std::ofstream more(tmp, std::ios::app);
      for (size_t i = 0; i < settings.stems.size(); i++) more << (i ? ", " : "") << '"' << settings.stems[i] << '"';
      more << "]}\n";
      more.close();
      std::rename(tmp.c_str(), path.c_str());
    }
    next += std::chrono::microseconds(1000000 / FPS);
    if (next < Clock::now()) next = Clock::now();
    std::this_thread::sleep_until(next);
  }
}
