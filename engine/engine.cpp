// Live engine: audio in, stems separated, 60 frames a second out over UDP.
//
//   engine network.dat head.dat [options]
//     --file F    raw 44.1 kHz stereo float file, looped when there is no microphone
//     --mic-command C  use this program instead of the UMIK-1 (tests)
//     --mic-cal F microphone calibration file (default mic-calibration.txt, optional)
//     --line-command C  use this program as a line input (tests; may be repeated)
//     --config F  settings file (default config.json)    --status F  status file
//     --panel IP  also send frames to the panels         --size WxH  default 128x32
//     --big F     memory shared with big_model.py (default /dev/shm/spectrum-big)
//     --port N    local preview port (default 5005; use another for tests)
//     --rt        pin separation to cores 3-5 at real-time priority
//     --seconds S stop after S seconds and print a summary
//
// Timing: a block is 128 samples, 2.9 ms. Each has one block of time to be separated, plus a
// buffer of kBuffer blocks that hides short stalls. The bars run at the same delay, so that
// colors and heights belong together. With the "accurate" setting, big_model.py separates on the
// graphics chip and the picture runs as late as that needs; missing blocks come from the live model.
#include "bands.h"
#include "big.h"
#include "input.h"
#include "levels.h"
#include "line.h"
#include "settings.h"
#include "tone.h"
#include "fused_chain.h"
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
using Chain = stemgenrt::fused::Chain;
using Clock = std::chrono::steady_clock;
using Ns = std::chrono::nanoseconds;

constexpr int kBlock = 128, kRing = 512, kLost = 64, kBuffer = 3;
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
    std::vector<float> mix = std::vector<float>(kRing * 256), stems = std::vector<float>(kRing * 1024);
    std::array<std::atomic<std::int64_t>, kRing> due{};
    std::array<std::atomic<long>, kRing> ready{};  // k + 1 once block k is separated
    std::atomic<long> captured{0};                 // blocks received so far
    std::atomic<bool> idle{false}, failed{false}, rt_failed{false};
    std::atomic<char> want{'-'}, playing{'-'};    // a(uto), l(ine), m(ic), f(ile) or - for none
    std::atomic<long> separated{0}, skipped{0}, over{0};
    std::atomic<float> peak{0};                    // loudest input sample since the last status
    std::atomic<std::int64_t> behind{0};           // worst since the last status, ns
    std::array<std::atomic<int>, 400> took{};      // histogram, 0.02 ms steps, since the last status
};

// Runs the three networks on three threads and joins them. Helpers sleep between blocks.
class Separator {
public:
    Separator(std::ifstream& w, std::ifstream& h, Shared& s, bool rt) : model_(std::make_unique<Chain>(w, h, 32)), s_(s) {
        for (int j = 1; j < 3; ++j) helpers_.emplace_back([this, j, rt] {
            if (rt && !realtime(3 + j, 3 + j, 40)) s_.rt_failed = true;
            for (long seen = 0;; ++seen) {
                job_.wait(seen);
                if (stop_) return;
                run(j);
                done_.fetch_add(1);
            }
        });
    }
    ~Separator() { stop_ = true; job_.fetch_add(1); job_.notify_all(); for (auto& t : helpers_) t.join(); }
    void process(const float* x, float* y) {
        x_ = x;
        done_ = 0;
        job_.fetch_add(1);
        job_.notify_all();
        run(0);
        while (done_.load() != 2) {}
        if (!s_.failed) model_->join(x, y);
    }
private:
    void run(int j) { try { model_->branch(j, x_); } catch (...) { s_.failed = true; } }
    std::unique_ptr<Chain> model_;
    Shared& s_;
    std::vector<std::thread> helpers_;
    std::atomic<long> job_{0};
    std::atomic<int> done_{0};
    std::atomic<bool> stop_{false};
    const float* x_ = nullptr;
};

static void capture(Shared& s, const std::string& file, const std::string& mic_command, const std::vector<std::string>& line_commands, bool rt) {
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
    auto deliver = [&](const float* x, std::int64_t due) {
        float* m = s.mix.data() + k % kRing * 256;
        for (int i = 0; i < kBlock; ++i) for (int c = 0; c < 2; ++c) {
            const float v = x[2 * i + c];
            m[c * kBlock + i] = std::isfinite(v) ? std::clamp(v, -4.f, 4.f) : 0.f;
            if (std::abs(v) > s.peak) s.peak = std::abs(v);
        }
        s.due[k % kRing] = due;
        s.captured.store(++k, std::memory_order_release);
        s.captured.notify_all();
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
    s.captured.fetch_add(1);  // wake the separator so it can see `quit`
    s.captured.notify_all();
}

static void separate(Shared& s, Separator& model, Big& big, bool rt) {
    if (rt && !realtime(3, 3, 40)) s.rt_failed = true;
    std::vector<float> y(1024);
    std::array<float, 256> x;
    Tone tone;
    for (long k = 0;;) {
        s.captured.wait(k, std::memory_order_acquire);
        if (quit || s.failed) return;
        const long have = s.captured.load(std::memory_order_acquire);
        if (have <= k) continue;
        if (s.idle) { k = have; continue; }
        if (have - k > kLost) { s.skipped += have - 1 - k; k = have - 1; }  // hopelessly behind: drop to live
        const std::int64_t a = now();
        std::copy_n(s.mix.data() + k % kRing * 256, 256, x.begin());
        if (s.playing == 'm') {  // the microphone sends one channel twice
            tone.process(x.data(), kBlock);
            std::copy_n(x.begin(), kBlock, x.begin() + kBlock);
        }
        big.push(k, x.data());
        model.process(x.data(), y.data());  // copes with quiet input: same result 50 dB down
        const std::int64_t b = now(), behind = b - s.due[k % kRing] - kPeriod;
        std::copy(y.begin(), y.end(), s.stems.begin() + k % kRing * 1024);
        s.ready[k % kRing].store(k + 1, std::memory_order_release);
        ++s.took[std::min<std::int64_t>(399, (b - a) / 20000)];
        if (behind > 0) ++s.over;
        if (behind > s.behind) s.behind = behind;
        ++s.separated;
        ++k;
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
    std::vector<std::string> weights, line_commands, hosts{"127.0.0.1"};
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
        else if (a[0] == '-') throw std::runtime_error("Unknown option " + a);
        else weights.push_back(a);
    }
    if (weights.size() != 2) { std::fputs("Usage: engine network.dat head.dat [options]\n", stderr); return 2; }
    std::ifstream w(weights[0], std::ios::binary), h(weights[1], std::ios::binary);
    if (!w || !h) { std::fputs("Cannot open the weight files\n", stderr); return 2; }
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
    auto model = std::make_unique<Separator>(w, h, *s, rt);
    std::thread worker([&] { separate(*s, *model, big, rt); });
    std::thread input([&] { capture(*s, file, command, line_commands, rt); });
    if (rt) realtime(0, 2, 0);

    looks::Renderer renderer(width, height);
    std::unique_ptr<Bands> live, parts;
    Levels levels;
    double bank_width = 0;
    int stems = 0, lag = 1 + kBuffer;  // stems drawn; blocks between sound and picture
    long filled = 0;                   // blocks the bigger model missed
    std::vector<float> correct;
    std::filesystem::file_time_type cal_seen{};
    std::int64_t heard = 0;
    std::vector<float> a, b, mix, stem;
    const std::vector<float> nothing(kBlock, 0.f);
    std::vector<std::uint8_t> rgb(std::size_t(width) * height * 3);
    long got = 0, mix_at = 0, stem_at = 0, late = 0, late_total = 0, over_total = 0, hist_total = 0, frames = 0, frames_total = 0;
    std::array<long, 400> hist{};
    double worst_behind = 0, draw_worst = 0, draw_sum = 0;
    const std::int64_t begin = now();
    std::int64_t next = begin, last = begin, next_status = begin + 1000000000;
    while (!quit && !s->failed) {
        next += 16666667;
        sleep_to(next);
        const std::int64_t t = now();
        if (t - next > 100000000) next = t;  // after a long pause, do not rush to catch up
        const bool silent = set.source == "off" || set.source == "demo";
        // Coming back from silence: skip the blocks that were never separated.
        if (s->idle.exchange(silent) && !silent) stem_at = s->captured + 2;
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
        big.want(set.model == "instant" || silent ? 0 : stems);
        const int slow = set.model == "instant" ? 0 : big.delay(stems, t);
        // The delay follows the bigger model only when it must, so that the picture runs evenly.
        if (!slow) lag = 1 + kBuffer;
        else if (slow > lag || slow < lag - 15) lag = slow + 4;
        // Stems, each at a fixed delay: its own block of time plus the buffer, or the bigger model's.
        if (have - stem_at > kRing / 2) stem_at = have - 1;
        for (; stem_at < have && s->due[stem_at % kRing] + lag * kPeriod <= t; ++stem_at) {
            if (const float* y = slow ? big.get(stem_at) : nullptr) {
                for (int c = 0; c < 2 * stems; ++c) parts->feed(c, y + c * kBlock, kBlock);
                continue;
            }
            if (slow) ++filled;
            if (s->ready[stem_at % kRing].load(std::memory_order_acquire) != stem_at + 1) {
                if (!silent) { ++late; if (have - stem_at < kLost) break; }  // not hidden by the buffer; try again next frame
                continue;
            }
            for (int c = 0; c < 8; ++c) parts->feed(c, s->stems.data() + stem_at % kRing * 1024 + c * kBlock, kBlock);
            for (int c = 8; c < 2 * stems; ++c) parts->feed(c, nothing.data(), kBlock);
        }
        // The bars use exactly the sound the stems came from, about 15 ms ago. Newer bars with older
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
            renderer.render({levels.stem.data(), levels.total.data(), levels.drum_hit}, dt, set.look, rgb.data());
            sender.send(rgb, width, height);
            ++frames;
            const double ms = double(now() - t) * 1e-6;
            draw_worst = std::max(draw_worst, ms); draw_sum += ms;
        }
        if (t >= next_status) {
            const double span = double(t - next_status + 1000000000) * 1e-9;
            long total = 0, count = 0;
            std::array<int, 400> took;
            for (int i = 0; i < 400; ++i) { took[i] = s->took[i].exchange(0); total += took[i]; hist[i] += took[i]; }
            hist_total += total;
            int p99 = 0;
            while (p99 < 399 && (count += took[p99]) < total * .99) ++p99;
            const double behind = std::max(0., double(s->behind.exchange(0)) * 1e-6);
            if (t - begin > 3000000000) { late_total += late; over_total += s->over.exchange(0); worst_behind = std::max(worst_behind, behind); }
            else s->over = 0;
            const std::string tmp = status + ".tmp";
            // The demo program writes its own status, and the page shows whichever is newer.
            if (std::FILE* f = set.source == "demo" ? nullptr : std::fopen(tmp.c_str(), "w")) {
                std::fprintf(f, "{\"time\": %lld, \"source\": \"%s\", \"fps\": %.1f, \"late_blocks\": %ld, \"behind_ms\": %.2f, \"block_ms_p99\": %.2f, \"level_db\": %.1f, \"scale_db\": %.1f, \"peak_db\": %.1f, \"model\": \"%s\", \"delay_ms\": %.0f, \"filled_blocks\": %ld, \"pass_ms\": %.0f, \"stems\": [\"drums\", \"bass\", \"vocals\", \"other\"%s]}\n",
                             (long long)std::time(nullptr), silent ? set.source.c_str() : s->playing == 'l' ? "line" : s->playing == 'm' ? "mic" : s->playing == 'f' ? "file" : "none", double(frames) / span, late_total, behind, total ? (p99 + 1) * .02 : 0., levels.level_db, levels.top_db, 20 * std::log10(s->peak.exchange(0) + 1e-6f),
                             slow ? set.model.c_str() : "instant", lag * kPeriod * 1e-6, filled, slow ? big.pass_ms() : 0., stems == 6 ? ", \"guitar\", \"piano\"" : "");
                std::fclose(f);
                std::rename(tmp.c_str(), status.c_str());
            }
            frames_total += frames; frames = 0; late = 0; next_status = t + 1000000000;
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
    worker.join();
    input.join();
    if (s->failed) { std::fputs("The model reported an error\n", stderr); return 1; }
    long count = 0;
    int p50 = 0, p99 = 0;
    for (; p50 < 399 && (count += hist[p50]) < hist_total * .5; ++p50) {}
    count = 0;
    for (; p99 < 399 && (count += hist[p99]) < hist_total * .99; ++p99) {}
    if (s->rt_failed) std::puts("WARNING: could not get pinned cores or real-time priority.");
    std::printf("blocks %ld, median %.2f ms, p99 %.2f ms\nfinished after their own block %ld, furthest behind %.3f ms, buffer %.1f ms\n"
                "not hidden by the buffer %ld, skipped %ld\nframes %ld, drawing average %.2f ms, worst %.2f ms\n%s\n",
                hist_total, (p50 + 1) * .02, (p99 + 1) * .02, over_total, worst_behind, kBuffer * kPeriod * 1e-6, late_total, s->skipped.load(),
                frames_total, frames_total ? draw_sum / double(frames_total) : 0., draw_worst, late_total || s->skipped ? "FAIL" : "PASS");
    return 0;
} catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); return 1; }
