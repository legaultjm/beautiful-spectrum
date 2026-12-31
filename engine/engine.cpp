// Live engine: audio in, 60 frames a second out over UDP. big_model.py separates the stems on the
// graphics chip; this program only carries the sound, measures the bands and draws.
//
//   engine [options]
//     --file F    raw 44.1 kHz stereo float file, looped when there is no microphone
//     --mic-command C  use this program instead of the UMIK-1 (tests)
//     --mic-cal F microphone calibration file (default mic-calibration.txt, optional)
//     --line-command C  use this program as a line input (tests; may be repeated)
//     --config F  settings file (default config.json)    --status F  status file
//     --panel IP  also send frames to the panels         --size WxH  default 128x32
//     --big F     memory shared with big_model.py (default /dev/shm/spectrum-big)
//     --port N    local preview port (default 5005; use another for tests)
//     --rt        audio input at real-time priority, everything on cores 0-2
//     --seconds S stop after S seconds and print a summary
//
// Timing: a block is 128 samples, 2.9 ms. The picture runs as late as the separation needs, about
// 0.3 s, so that colors and heights belong together. While the graphics chip isn't answering
// (loading, or stopped), the bars are gray and about 15 ms late.
#include "bands.h"
#include "big.h"
#include "input.h"
#include "levels.h"
#include "line.h"
#include "settings.h"
#include "tone.h"
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
using Clock = std::chrono::steady_clock;
using Ns = std::chrono::nanoseconds;

constexpr int kBlock = 128, kRing = 512, kPlain = 4;  // kPlain: delay of the gray bars, in blocks
constexpr std::int64_t kPeriod = 2902494;  // ns
static std::atomic<bool> quit{false};
static std::int64_t now() { return std::chrono::duration_cast<Ns>(Clock::now().time_since_epoch()).count(); }
static void sleep_to(std::int64_t t) { std::this_thread::sleep_until(Clock::time_point(std::chrono::duration_cast<Clock::duration>(Ns(t)))); }

static bool realtime(int first, int last, int priority) {
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int c = first; c <= last; ++c) CPU_SET(c, &set);
    sched_param p{};
    p.sched_priority = priority;
    return !pthread_setaffinity_np(pthread_self(), sizeof set, &set) &&
           (!priority || !pthread_setschedparam(pthread_self(), SCHED_FIFO, &p));
}

struct Shared {
    // Block k lives in slot k % kRing. A reader must check afterwards that it was not overwritten.
    std::vector<float> mix = std::vector<float>(kRing * 256);
    std::array<std::atomic<std::int64_t>, kRing> due{};
    std::atomic<long> captured{0};                 // blocks received so far
    std::atomic<bool> rt_failed{false};
    std::atomic<char> want{'-'}, playing{'-'};    // a(uto), l(ine), m(ic), f(ile) or - for none
    std::atomic<float> loud{0};                    // power above about 100 Hz over the last 30 ms
    std::atomic<float> peak{0};                    // loudest input sample since the last status
};

static void capture(Shared& s, Big& big, const std::string& file, const std::string& mic_command, const std::vector<std::string>& line_commands, bool rt) {
    if (rt && !realtime(0, 2, 45)) s.rt_failed = true;
    std::vector<float> clip;
    if (!file.empty()) {
        std::ifstream f(file, std::ios::binary);
        const std::vector<char> raw(std::istreambuf_iterator<char>(f), {});
        clip.resize(raw.size() / 4 / 256 * 256);
        std::memcpy(clip.data(), raw.data(), clip.size() * 4);
        if (clip.empty()) std::fputs("Cannot read the audio file\n", stderr);
    }
    Lines lines(line_commands);
    long k = 0;
    Tone tone;
    float low = 0;
    std::array<float, 256> heard;  // what the separator gets
    auto deliver = [&](const float* x, std::int64_t due) {
        float* m = s.mix.data() + k % kRing * 256;
        for (int i = 0; i < kBlock; ++i) for (int c = 0; c < 2; ++c) {
            const float v = x[2 * i + c];
            m[c * kBlock + i] = std::isfinite(v) ? std::clamp(v, -4.f, 4.f) : 0.f;
            if (std::abs(v) > s.peak) s.peak = std::abs(v);
        }
        float power = 0;
        for (int i = 0; i < kBlock; ++i) {
            const float v = m[i] + m[kBlock + i];
            low += .014f * (v - low);
            power += (v - low) * (v - low) / kBlock;
        }
        s.loud = s.loud + .1f * (power - s.loud);
        std::copy_n(m, 256, heard.begin());
        if (s.playing == 'm') {  // the microphone sends one channel twice
            tone.process(heard.data(), kBlock);
            std::copy_n(heard.begin(), kBlock, heard.begin() + kBlock);
        }
        big.push(k, heard.data());
        s.due[k % kRing] = due;
        s.captured.store(++k, std::memory_order_release);
    };
    std::size_t at = 0;
    while (!quit) {
        const char want = s.want;
        // Auto prefers a line input while it has sound, then the microphone, then the file.
        if (want == 'l' || (want == 'a' && lines.active())) {
            float x[256];
            lines.clear();
            while (!quit && s.want == want && (want == 'l' ? lines.present() : lines.active()))
                if (lines.read(x)) { s.playing = 'l'; deliver(x, now()); }
            s.playing = '-';
            if (want == 'l' && !quit) sleep_to(now() + 100000000);
            continue;
        }
        const std::string device = want == 'a' || want == 'm' ? mic_command.empty() ? find_umik() : "test" : "";
        if (!device.empty()) {
            Mic mic(device, mic_command);
            float x[256];
            while (!quit && s.want == want && !(want == 'a' && lines.active()) && mic.read(x)) { s.playing = 'm'; deliver(x, now()); }
            s.playing = '-';
            if (!quit && s.want == want && !(want == 'a' && lines.active())) sleep_to(now() + 1000000000);  // unplugged or busy: try again soon
        } else if (!clip.empty() && (want == 'a' || want == 'f')) {
            // Plays two seconds at a time, then looks for a microphone again.
            const std::int64_t start = now();
            for (long i = 0; i < 689 && !quit && s.want == want && !(want == 'a' && lines.active()); ++i) {
                sleep_to(start + i * kPeriod);
                s.playing = 'f';
                deliver(clip.data() + at, start + i * kPeriod);
                at = (at + 256) % clip.size();
            }
        } else { s.playing = '-'; sleep_to(now() + 100000000); }
    }
}

class Sender {
public:
    Sender(const std::vector<std::string>& hosts, int preview_port) : fd_(socket(AF_INET, SOCK_DGRAM, 0)) {
        for (const auto& h : hosts) {
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons(std::uint16_t(to_.empty() ? preview_port : 5005));  // the preview comes first
            if (inet_pton(AF_INET, h.c_str(), &a.sin_addr) != 1) throw std::runtime_error("Bad address " + h);
            to_.push_back(a);
        }
    }
    ~Sender() { close(fd_); }
    void send(const std::vector<std::uint8_t>& rgb, int w, int h) {
        const std::size_t row = std::size_t(w) * 3, rows = std::max<std::size_t>(1, 1400 / row);
        for (std::size_t y = 0; y < std::size_t(h); y += rows) {
            const std::size_t n = std::min(rows, h - y) * row;
            packet_.assign(16, 0);
            packet_[0] = 'B'; packet_[1] = 'S'; packet_[2] = 1;
            for (int i = 0; i < 4; ++i) packet_[4 + i] = std::uint8_t(frame_ >> (8 * i));
            const std::size_t v[] = {y, std::size_t(w), std::size_t(h)};
            for (int i = 0; i < 3; ++i) { packet_[8 + 2 * i] = std::uint8_t(v[i]); packet_[9 + 2 * i] = std::uint8_t(v[i] >> 8); }
            packet_.insert(packet_.end(), rgb.begin() + y * row, rgb.begin() + y * row + n);
            for (const auto& a : to_) (void)!sendto(fd_, packet_.data(), packet_.size(), MSG_DONTWAIT, reinterpret_cast<const sockaddr*>(&a), sizeof a);
        }
        ++frame_;
    }
private:
    int fd_;
    std::uint32_t frame_ = 0;
    std::vector<sockaddr_in> to_;
    std::vector<std::uint8_t> packet_;
};

int main(int argc, char** argv) try {
    std::string file, command, cal = "mic-calibration.txt", config = "config.json", status = "/dev/shm/spectrum-status.json", big_path = "/dev/shm/spectrum-big";
    std::vector<std::string> line_commands, hosts{"127.0.0.1"};
    int width = 128, height = 32, port = 5005;
    double seconds = 0;
    bool rt = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&] { if (i + 1 >= argc) throw std::runtime_error("Missing value for " + a); return std::string(argv[++i]); };
        if (a == "--file") file = value();
        else if (a == "--mic-command") command = value();
        else if (a == "--mic-cal") cal = value();
        else if (a == "--config") config = value();
        else if (a == "--status") status = value();
        else if (a == "--panel") hosts.push_back(value());
        else if (a == "--size") { if (std::sscanf(value().c_str(), "%dx%d", &width, &height) != 2 || width < 16 || width > 466 || height < 8 || height > 1024) throw std::runtime_error("Bad size"); }
        else if (a == "--big") big_path = value();
        else if (a == "--port") port = std::stoi(value());
        else if (a == "--line-command") line_commands.push_back(value());
        else if (a == "--seconds") seconds = std::stod(value());
        else if (a == "--rt") rt = true;
        else throw std::runtime_error("Unknown option " + a);
    }
    std::signal(SIGINT, [](int) { quit = true; });
    std::signal(SIGTERM, [](int) { quit = true; });

    auto s = std::make_unique<Shared>();
    Sender sender(hosts, port);
    Big big(big_path);
    Settings set;
    std::filesystem::file_time_type seen{};
    auto reload = [&] {
        std::error_code e;
        const auto t = std::filesystem::last_write_time(config, e);
        if (!e && t != seen) { seen = t; load_settings(config, set); }
        const auto& v = set.source;
        s->want = v == "auto" ? 'a' : v == "line" ? 'l' : v == "mic" ? 'm' : v == "file" ? 'f' : '-';
    };
    reload();
    if (rt && mlockall(MCL_CURRENT | MCL_FUTURE)) s->rt_failed = true;
    std::thread input([&] { capture(*s, big, file, command, line_commands, rt); });
    if (rt) realtime(0, 2, 0);

    looks::Renderer renderer(width, height);
    std::unique_ptr<Bands> live, parts;
    Levels levels;
    double bank_width = 0;
    int stems = 0, lag = kPlain;       // stems drawn; blocks between sound and picture
    std::array<float, 6> share{};      // of each stem in the newest answer, to bridge a missing block
    bool resting = false;              // silent room: the graphics chip waits
    std::int64_t lit = 0;              // when the display last showed something
    float hush = 0;                    // the room's own noise while resting
    long awake = 0;                    // first block the model must have answered
    std::int64_t asked = 0;            // when sound began to arrive without an answer
    std::vector<float> correct;
    std::filesystem::file_time_type cal_seen{};
    std::int64_t heard = 0;
    std::vector<float> a, b, mix, stem, bridge(kBlock);
    std::vector<std::uint8_t> rgb(std::size_t(width) * height * 3);
    long got = 0, mix_at = 0, stem_at = 0, late = 0, frames = 0, frames_total = 0;
    double draw_worst = 0, draw_sum = 0;
    const std::int64_t begin = now();
    std::int64_t next = begin, last = begin, next_status = begin + 1000000000;
    while (!quit) {
        next += 16666667;
        sleep_to(next);
        const std::int64_t t = now();
        if (t - next > 100000000) next = t;  // after a long pause, do not rush to catch up
        const bool silent = set.source == "off" || set.source == "demo";
        const int n = renderer.bands(set.look);
        if (!live || live->size() != n || bank_width != set.bass_width || stems != set.stems()) {
            bank_width = set.bass_width;
            stems = set.stems();
            live = std::make_unique<Bands>(n, 2, bank_width);
            parts = std::make_unique<Bands>(n, 2 * stems, bank_width);
            const float top = levels.top_db;
            levels = Levels{};
            levels.top_db = top;
            cal_seen = {};
            correct.assign(n, 1);
            a.assign(n, 0); b = mix = a; stem.assign(stems * n, 0);
        }
        const long have = s->captured.load(std::memory_order_acquire);
        if (have != got) { got = have; heard = t; }
        if (const char p = s->playing; p != '-') { levels.mic = p == 'm'; levels.line = p == 'l'; }
        big.want(silent ? 0 : stems);
        // Rests after 5 dark seconds. Sound wakes it 0.3 s before the picture gets there, so no color is lost.
        if (!levels.dark() || silent) lit = t;
        const float loud = s->loud;
        if (!resting && t - lit > 5000000000) { resting = true; hush = loud; }
        else if (resting) {
            if (t - lit < 1000000000 || loud > 10 * hush + 1e-11f) { resting = false; awake = have; lit = t; }
            hush = std::min(loud, hush * 1.001f + 1e-13f);  // follows a rising noise by a quarter dB a second
        }
        big.rest(resting);
        const int slow = big.delay(stems, t);  // 0 while the graphics chip isn't answering
        if (slow || silent || t - heard > 200000000) asked = t;
        // The delay follows the model only when it must, so that the picture runs evenly.
        if (!slow) lag = kPlain;
        else if (slow > lag || slow < lag - 15) lag = slow + 4;
        if (have - stem_at > kRing / 2) stem_at = have - 1;
        for (; stem_at < have && s->due[stem_at % kRing] + lag * kPeriod <= t; ++stem_at) {
            const float* x = s->mix.data() + stem_at % kRing * 256;
            const float* y = slow ? big.get(stem_at) : nullptr;
            if (y) {
                float all = 1e-12f;
                for (int j = 0; j < stems; ++j) {
                    share[j] = 0;
                    for (int i = 0; i < 256; ++i) share[j] += std::abs(y[j * 256 + i]);
                    all += share[j];
                }
                for (float& v : share) v /= all;
                for (int c = 0; c < 2 * stems; ++c) parts->feed(c, y + c * kBlock, kBlock);
                continue;
            }
            if (slow && !silent && !resting && stem_at >= awake) ++late;
            if (!slow) { share = {}; share[3] = 1; }  // all gray, drawn as one stem
            for (int c = 0; c < 2 * stems; ++c) {
                for (int i = 0; i < kBlock; ++i) bridge[i] = x[c % 2 * kBlock + i] * share[c / 2];
                parts->feed(c, bridge.data(), kBlock);
            }
        }
        // The bars use exactly the sound the stems came from. Newer bars with older
        // colors got 2 to 4% more of them wrong.
        if (stem_at - mix_at > kRing / 2) mix_at = stem_at - 1;
        for (; mix_at < stem_at; ++mix_at)
            for (int c = 0; c < 2; ++c) live->feed(c, s->mix.data() + mix_at % kRing * 256 + c * kBlock, kBlock);
        const float dt = float(t - last) * 1e-9f;
        last = t;
        if (!silent) {
            if (live->take(0, a.data()) && live->take(1, b.data())) for (int i = 0; i < n; ++i) mix[i] = (a[i] + b[i]) / 2 * (levels.mic ? correct[i] : 1);
            if (t - heard > 200000000) std::fill(mix.begin(), mix.end(), 0.f);  // no input: let the bars fall
            for (int j = 0; j < stems; ++j)
                if (parts->take(2 * j, a.data()) && parts->take(2 * j + 1, b.data())) for (int i = 0; i < n; ++i) stem[j * n + i] = (a[i] + b[i]) / 2;
            levels.auto_scale = set.auto_scale;
            levels.scale_seconds = set.scale_seconds;
            levels.stem_focus = set.stem_focus;
            levels.update(mix, stem, dt);
            looks::Settings look = set.look;
            if (!slow) look.colors.assign(stems, looks::parse_color("#B0B0B0", {}));
            renderer.render({levels.stem.data(), levels.total.data(), levels.drum_hit}, dt, look, rgb.data());
            sender.send(rgb, width, height);
            ++frames;
            const double ms = double(now() - t) * 1e-6;
            draw_worst = std::max(draw_worst, ms); draw_sum += ms;
        }
        if (t >= next_status) {
            const double span = double(t - next_status + 1000000000) * 1e-9;
            const std::string tmp = status + ".tmp";
            // The demo program writes its own status, and the page shows whichever is newer.
            if (std::FILE* f = set.source == "demo" ? nullptr : std::fopen(tmp.c_str(), "w")) {
                std::fprintf(f, "{\"time\": %lld, \"source\": \"%s\", \"fps\": %.1f, \"late_blocks\": %ld, \"level_db\": %.1f, \"scale_db\": %.1f, \"peak_db\": %.1f, \"model\": \"%s\", \"delay_ms\": %.0f, \"pass_ms\": %.0f, \"resting\": %s, \"stems\": [\"drums\", \"bass\", \"vocals\", \"other\"%s]}\n",
                             (long long)std::time(nullptr), silent ? set.source.c_str() : s->playing == 'l' ? "line" : s->playing == 'm' ? "mic" : s->playing == 'f' ? "file" : "none", double(frames) / span, late, levels.level_db, levels.top_db, 20 * std::log10(s->peak.exchange(0) + 1e-6f),
                             slow ? set.model.c_str() : t - asked > 30000000000 ? "failed" : "loading", lag * kPeriod * 1e-6, slow ? big.pass_ms() : 0., resting ? "true" : "false", stems == 6 ? ", \"guitar\", \"piano\"" : "");
                std::fclose(f);
                std::rename(tmp.c_str(), status.c_str());
            }
            frames_total += frames; frames = 0; next_status = t + 1000000000;
            reload();
            std::error_code e;
            const auto c = std::filesystem::last_write_time(cal, e);
            if (!e && c != cal_seen) {
                cal_seen = c;
                std::vector<double> centers(n);
                for (int i = 0; i < n; ++i) centers[i] = live->center(i);
                correct = load_calibration(cal, centers);
            }
            if (seconds > 0 && double(t - begin) * 1e-9 >= seconds) quit = true;
        }
    }
    quit = true;
    input.join();
    if (s->rt_failed) std::puts("WARNING: could not get real-time priority.");
    std::printf("missed blocks %ld\nframes %ld, drawing average %.2f ms, worst %.2f ms\n", late, frames_total, frames_total ? draw_sum / double(frames_total) : 0., draw_worst);
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); return 1; }
