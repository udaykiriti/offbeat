#include "lyrics/lyrics.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>

#include <fileref.h>
#include <tpropertymap.h>

namespace offbeat {
namespace {

constexpr std::size_t kMaxBytes = 1 << 20;  // far above any song; keeps a misnamed file from filling memory

bool digit(char c) { return c >= '0' && c <= '9'; }

// "mm:ss", "mm:ss.xx", "mm:ss:xx" or "hh:mm:ss.xx"
std::optional<double> parse_time(std::string_view s) {
    double parts[3] = {};
    int n = 0;
    std::size_t i = 0;
    double fraction = 0;
    while (true) {
        const std::size_t from = i;
        while (i < s.size() && digit(s[i]) && i - from < 4) parts[n] = parts[n] * 10 + (s[i++] - '0');
        if (i == from) return {};
        ++n;
        if (i == s.size()) break;
        const bool dot = s[i] == '.' || s[i] == ',';
        const bool old_fraction = s[i] == ':' && n == 2 && s.size() - i <= 4 && s.find_first_of(".,", i) == s.npos;
        if (dot || old_fraction) {
            double scale = 0.1;
            if (++i == s.size()) return {};
            for (; i < s.size(); ++i, scale /= 10) {
                if (!digit(s[i])) return {};
                fraction += (s[i] - '0') * scale;
            }
            break;
        }
        if (s[i] != ':' || n == 3) return {};
        ++i;
    }
    if (n < 2) return {};
    return (n == 3 ? parts[0] * 3600 + parts[1] * 60 + parts[2] : parts[0] * 60 + parts[1]) + fraction;
}

std::string_view trim(std::string_view s) {
    const std::size_t a = s.find_first_not_of(" \t\r");
    return a == s.npos ? std::string_view{} : s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}

// Word times of "enhanced" LRC: <00:12.34>. Only whole lines are followed, so they are removed.
std::string without_word_times(std::string_view s) {
    std::string out;
    while (!s.empty()) {
        if (s[0] == '<')
            if (const std::size_t e = s.find('>'); e != s.npos && parse_time(s.substr(1, e - 1))) {
                s.remove_prefix(e + 1);
                continue;
            }
        out += s[0];
        s.remove_prefix(1);
    }
    return std::string(trim(out));
}

bool valid_utf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        if (n == 0 || i + n > s.size()) return false;
        for (std::size_t k = 1; k < n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        i += n;
    }
    return true;
}

std::string to_utf8(std::string s) {
    auto unit = [&](std::size_t i, bool big) {
        const auto a = static_cast<unsigned char>(s[i]), b = static_cast<unsigned char>(s[i + 1]);
        return static_cast<char32_t>(big ? a << 8 | b : b << 8 | a);
    };
    std::string out;
    auto put = [&](char32_t c) {
        if (c < 0x80) out += static_cast<char>(c);
        else if (c < 0x800) out += {static_cast<char>(0xC0 | c >> 6), static_cast<char>(0x80 | (c & 63))};
        else if (c < 0x10000) out += {static_cast<char>(0xE0 | c >> 12), static_cast<char>(0x80 | (c >> 6 & 63)), static_cast<char>(0x80 | (c & 63))};
        else out += {static_cast<char>(0xF0 | c >> 18), static_cast<char>(0x80 | (c >> 12 & 63)), static_cast<char>(0x80 | (c >> 6 & 63)), static_cast<char>(0x80 | (c & 63))};
    };
    if (s.size() >= 2 && (s.compare(0, 2, "\xFF\xFE") == 0 || s.compare(0, 2, "\xFE\xFF") == 0)) {  // UTF-16
        const bool big = s[0] == '\xFE';
        for (std::size_t i = 2; i + 1 < s.size(); i += 2) {
            char32_t c = unit(i, big);
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < s.size() && unit(i + 2, big) >= 0xDC00 && unit(i + 2, big) < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (unit(i + 2, big) - 0xDC00);
                i += 2;
            } else if (c >= 0xD800 && c < 0xE000) {
                c = 0xFFFD;
            }
            put(c);
        }
        return out;
    }
    if (valid_utf8(s)) return s;
    for (const char c : s) put(static_cast<unsigned char>(c));  // old files: Latin-1
    return out;
}

std::string read_file(const std::filesystem::path& p) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(p, ec) || std::filesystem::file_size(p, ec) > kMaxBytes || ec) return {};
    std::ifstream f(p, std::ios::binary);
    return to_utf8({std::istreambuf_iterator<char>(f), {}});
}

std::vector<std::string> tag_lyrics(const std::string& path) {
    std::vector<std::string> found;
    const TagLib::FileRef file(path.c_str(), false);
    if (file.isNull()) return found;
    // ID3v2 may add a description: "LYRICS:eng". The same names cover MP4, Vorbis comments and APE tags.
    // shortcut: ID3v2's own binary timed lyrics (SYLT) are not read; add them if files with them turn up.
    for (const auto& [key, values] : file.properties())
        if (const std::string k = key.upper().to8Bit(true); k.rfind("LYRICS", 0) == 0 || k == "UNSYNCEDLYRICS" || k == "SYNCEDLYRICS")
            for (const auto& v : values) found.push_back(v.to8Bit(true));
    return found;
}

}  // namespace

Lyrics parse_lyrics(std::string_view text) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    Lyrics timed{true, {}}, plain;
    double offset = 0;
    while (!text.empty()) {
        const std::size_t e = std::min(text.find('\n'), text.size());
        // Old Mac files and some tags end lines with a lone \r.
        const std::size_t r = std::min(text.find('\r'), text.size());
        const std::size_t end = std::min(e, r);
        std::string_view line = trim(text.substr(0, end));
        const bool crlf = end == r && r + 1 == e && e < text.size();
        text.remove_prefix(std::min(text.size(), end + (crlf ? 2 : 1)));

        std::vector<double> times;  // a repeated line lists all its times
        bool info = false;          // [ar:...], [by:...] and so on
        std::string_view rest = line;
        while (!rest.empty() && rest[0] == '[') {
            const std::size_t close = rest.find(']');
            if (close == rest.npos) break;
            const std::string_view in = rest.substr(1, close - 1);
            if (const auto t = parse_time(in)) {
                times.push_back(*t);
            } else {
                const std::size_t colon = in.find(':');
                if (colon == in.npos || colon == 0 || !times.empty() || !std::all_of(in.begin(), in.begin() + static_cast<long>(colon), [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '#'; })) break;
                if (in.substr(0, colon) == "offset") offset = std::atof(std::string(in.substr(colon + 1)).c_str()) / 1000;
                info = true;
            }
            rest = trim(rest.substr(close + 1));
        }
        for (const double t : times) timed.lines.push_back({t, without_word_times(rest)});
        if (times.empty() && !(info && rest.empty())) plain.lines.push_back({0, std::string(line)});
    }
    if (!timed.lines.empty()) {
        for (LyricLine& l : timed.lines) l.at = std::max(0.0, l.at - offset);  // a positive offset shows them sooner
        std::stable_sort(timed.lines.begin(), timed.lines.end(), [](const LyricLine& a, const LyricLine& b) { return a.at < b.at; });
        return timed;
    }
    while (!plain.lines.empty() && plain.lines.back().text.empty()) plain.lines.pop_back();
    plain.lines.erase(plain.lines.begin(), std::find_if(plain.lines.begin(), plain.lines.end(), [](const LyricLine& l) { return !l.text.empty(); }));
    return plain;
}

Lyrics find_lyrics(const std::string& track_path) {
    const std::filesystem::path song(track_path);
    for (const char* ext : {".lrc", ".LRC"})
        if (Lyrics l = parse_lyrics(read_file(std::filesystem::path(song).replace_extension(ext))); !l.lines.empty()) return l;
    Lyrics plain;
    for (const std::string& text : tag_lyrics(track_path)) {
        Lyrics l = parse_lyrics(text);
        if (l.synced) return l;
        if (plain.lines.empty()) plain = std::move(l);
    }
    if (!plain.lines.empty()) return plain;
    return parse_lyrics(read_file(std::filesystem::path(song).replace_extension(".txt")));
}

int line_at(const Lyrics& lyrics, double seconds) {
    if (!lyrics.synced) return -1;
    const auto it = std::upper_bound(lyrics.lines.begin(), lyrics.lines.end(), seconds, [](double s, const LyricLine& l) { return s < l.at; });
    return static_cast<int>(it - lyrics.lines.begin()) - 1;
}

}  // namespace offbeat
