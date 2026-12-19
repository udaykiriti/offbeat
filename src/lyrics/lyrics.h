// Lyrics from the user's own files: an .lrc or .txt file next to the song, or the song's tags. Never the network.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace offbeat {

struct LyricLine {
    double at = 0;      // seconds; 0 when the lyrics are not synced
    std::string text;   // UTF-8; empty for a pause
};

struct Lyrics {
    bool synced = false;             // the lines carry times, in order
    std::vector<LyricLine> lines;    // empty: none found
};

// Song.lrc, then timed lyrics in the tags, then plain ones in the tags, then Song.txt. Any thread; reads files.
Lyrics find_lyrics(const std::string& track_path);

Lyrics parse_lyrics(std::string_view text);  // LRC with times, otherwise plain lines

// The line being sung at this position, -1 before the first or when not synced.
int line_at(const Lyrics& lyrics, double seconds);

}  // namespace offbeat
