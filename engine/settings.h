// Settings from config.json. See design/frame_and_control.md.
#pragma once
#include "../render/looks.hpp"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>

struct Settings {
    std::string source = "auto";
    float bass_width = 5.f;  // Hz, narrowest filter; smaller is finer but slower
    bool auto_scale = true;    // fit the height to the music's average level
    float scale_seconds = 10;  // how slowly
    float stem_focus = 50;     // 0 to 100: how strongly weak stems give way
    std::string model = "accurate";  // or accurate_6, with guitar and piano
    int stems() const { return model == "accurate_6" ? 6 : 4; }
    looks::Settings look;
};

// Small JSON reader. Keeps every scalar under its path, such as "colors.bass". Throws on bad JSON.
class Json {
public:
    explicit Json(const std::string& text) : p_(text.data()), end_(p_ + text.size()) { value("", 0); space(); if (p_ != end_) bad(); }
    std::map<std::string, std::string> text, number;
    std::map<std::string, bool> flag;
private:
    const char *p_, *end_;
    [[noreturn]] static void bad() { throw std::runtime_error("bad JSON"); }
    void space() { while (p_ != end_ && std::isspace(static_cast<unsigned char>(*p_))) ++p_; }
    char next() { space(); if (p_ == end_) bad(); return *p_; }
    void eat(char c) { if (next() != c) bad(); ++p_; }
    std::string string() {
        eat('"');
        std::string s;
        while (p_ != end_ && *p_ != '"') { if (*p_ == '\\' && ++p_ == end_) bad(); s += *p_++; }
        if (p_ == end_) bad();
        ++p_;
        return s;
    }
    void value(const std::string& path, int depth) {
        if (depth > 8) bad();
        const char c = next();
        if (c == '{' || c == '[') {
            const char close = c == '{' ? '}' : ']';
            ++p_;
            if (next() == close) { ++p_; return; }
            for (;;) {
                std::string key;
                if (c == '{') { key = string(); eat(':'); }
                value(path.empty() ? key : path + "." + key, depth + 1);
                if (next() == ',') { ++p_; continue; }
                eat(close);
                return;
            }
        }
        if (c == '"') { text[path] = string(); return; }
        std::string w;
        while (p_ != end_ && (std::isalnum(static_cast<unsigned char>(*p_)) || *p_ == '-' || *p_ == '+' || *p_ == '.')) w += *p_++;
        if (w == "true" || w == "false") { flag[path] = w == "true"; return; }
        if (w == "null") return;
        char* stop = nullptr;
        std::strtod(w.c_str(), &stop);
        if (w.empty() || *stop) bad();
        number[path] = w;
    }
};

// Missing or out-of-range keys fall back to the default or the nearest limit.
inline bool load_settings(const std::string& path, Settings& out) {
    std::ifstream f(path);
    if (!f) return false;
    try {
        const std::string text(std::istreambuf_iterator<char>(f), {});
        const Json j(text);
        Settings s;
        if (auto i = j.text.find("source"); i != j.text.end()) s.source = i->second;
        if (auto i = j.text.find("model"); i != j.text.end() && i->second == "accurate_6") s.model = i->second;
        if (auto i = j.number.find("bass_width"); i != j.number.end()) {
            const float v = std::strtof(i->second.c_str(), nullptr);
            if (std::isfinite(v)) s.bass_width = std::clamp(v, 2.f, 10.f);
        }
        if (auto i = j.flag.find("auto_scale"); i != j.flag.end()) s.auto_scale = i->second;
        if (auto i = j.number.find("scale_seconds"); i != j.number.end()) {
            const float v = std::strtof(i->second.c_str(), nullptr);
            if (std::isfinite(v)) s.scale_seconds = std::clamp(v, 2.f, 60.f);
        }
        if (auto i = j.number.find("stem_focus"); i != j.number.end()) {
            const float v = std::strtof(i->second.c_str(), nullptr);
            if (std::isfinite(v)) s.stem_focus = std::clamp(v, 0.f, 100.f);
        }
        std::vector<std::string> names = {"drums", "bass", "vocals", "other"};
        if (s.stems() == 6) { names.push_back("guitar"); names.push_back("piano"); }
        s.look = looks::settings_from_json(text, names);  // every drawing setting, including later ones
        out = s;
        return true;
    } catch (const std::exception&) { return false; }
}
