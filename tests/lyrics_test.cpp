#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include <unistd.h>

#include "lyrics/lyrics.h"

using namespace offbeat;
namespace fs = std::filesystem;

bool near(double a, double b) { return std::abs(a - b) < 1e-6; }

int main() {
    const Lyrics l = parse_lyrics("\xEF\xBB\xBF[ar:Somebody]\r\n[offset:500]\r\n[00:10.50]one\r\n[00:20.00][01:00.25] chorus \r\n[00:15]<00:15.00>two <00:15.80>words\r\n[00:30.00]\r\n");
    assert(l.synced && l.lines.size() == 5);
    assert(l.lines[0].text == "one" && near(l.lines[0].at, 10));
    assert(l.lines[1].text == "two words" && near(l.lines[1].at, 14.5));
    assert(l.lines[2].text == "chorus" && l.lines[3].text.empty() && l.lines[4].text == "chorus" && near(l.lines[4].at, 59.75));
    assert(line_at(l, 0) == -1 && line_at(l, 10) == 0 && line_at(l, 14.4) == 0 && line_at(l, 999) == 4);

    const Lyrics odd = parse_lyrics("[01:02:50]a\n[1:00:01.5]b\n[offset:-1000]");
    assert(near(odd.lines[0].at, 63.5) && near(odd.lines[1].at, 3602.5));  // old "mm:ss:xx", hours, offset at the end

    const Lyrics p = parse_lyrics("\n\n[Chorus]\nla la\n\n[Verse 2: x] hey\rlast\n\n");
    assert(!p.synced && p.lines.size() == 5 && p.lines[0].text == "[Chorus]" && p.lines[2].text.empty() && p.lines[4].text == "last");
    assert(line_at(p, 5) == -1);
    for (const char* s : {"", "\n", "[", "[]", "[:]", "[00:]", "[99999:00]x", "[00:01.]x", "[ti:only a title]", "<", "[00:01]<"}) parse_lyrics(s);
    assert(parse_lyrics("").lines.empty() && parse_lyrics("[ti:only a title]").lines.empty());

    const fs::path dir = fs::temp_directory_path() / ("offbeat_lyrics_" + std::to_string(getpid()));
    fs::create_directories(dir);
    auto write = [&](const char* name, const std::string& s) { std::ofstream(dir / name, std::ios::binary) << s; };
    const std::string song = (dir / "Song 1.5.mp3").string();
    write("Song 1.5.txt", "caf\xE9");                                                     // Latin-1
    assert(find_lyrics(song).lines.at(0).text == "caf\xC3\xA9");
    write("Song 1.5.lrc", std::string("\xFF\xFE[\0" "0\0:\0" "1\0]\0\x05\x0C", 14));      // UTF-16, Telugu letter a
    assert(find_lyrics(song).synced && find_lyrics(song).lines.at(0).text == "\xE0\xB0\x85");
    assert(find_lyrics((dir / "none.mp3").string()).lines.empty());

    if (std::system("ffmpeg -version >/dev/null 2>&1") != 0) {
        std::puts("lyrics_test: ffmpeg is not installed, lyrics in tags not tested");
    } else {
        for (const char* name : {"tag.mp3", "tag.flac", "tag.m4a", "tag.opus"}) {
            const std::string file = (dir / name).string();
            const std::string make = "ffmpeg -nostdin -v error -y -f lavfi -i sine=d=1 -metadata lyrics='[00:00.50]hello\n[00:00.80]world' '" + file + "'";
            assert(std::system(make.c_str()) == 0);
            const Lyrics t = find_lyrics(file);
            if (!t.synced || t.lines.size() != 2 || t.lines[1].text != "world") std::printf("failed: %s\n", name), std::abort();
        }
    }
    fs::remove_all(dir);
    std::puts("lyrics_test: ok");
}
