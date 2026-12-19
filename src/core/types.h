// Plain data shared by every part. No Qt, no behaviour. All strings are UTF-8.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace offbeat {

using TrackId = std::int64_t;  // database id, stable while the file stays in the library; 0 = none

struct Track {
    TrackId id = 0;
    std::string path;          // absolute
    std::string title;         // never empty: falls back to the file name without extension
    std::string artist, album, album_artist, genre;  // empty when the tag is missing
    int track_no = 0, disc_no = 0, year = 0;         // 0 = unknown
    double duration = 0;       // seconds
    std::int64_t added_at = 0; // unix seconds
};

// What a song sounds like, measured from its samples. Raw units; the recommender does the scaling.
struct Features {
    static constexpr int kVersion = 1;       // raise when the analysis changes, so songs are analysed again
    static constexpr std::size_t kTimbre = 26;
    float loudness = -70;                    // integrated, LUFS (ITU-R BS.1770)
    float peak = 0;                          // highest absolute sample, 1.0 = full scale
    float bpm = 0;                           // 0 = no clear beat
    float bpm_confidence = 0;                // 0..1
    int key = -1;                            // 0..11 C..B major, 12..23 C..B minor, -1 = unclear
    float key_confidence = 0;                // 0..1
    float energy = 0;                        // 0..1, calm to intense
    float brightness = 0;                    // mean spectral centroid, Hz
    float onset_rate = 0;                    // note or drum onsets per second
    std::array<float, kTimbre> timbre{};     // 13 MFCC means, then 13 standard deviations
    double audible_from = 0, audible_to = 0; // seconds; silence lies outside, for crossfades
};

enum class PlayEnd : int { finished = 0, skipped = 1, stopped = 2 };  // stopped: quit or cleared, says nothing about taste

struct Play {
    TrackId track = 0;
    std::int64_t started_at = 0;   // unix seconds
    double seconds = 0;            // really heard, not counting pauses or seeks
    PlayEnd end = PlayEnd::stopped;
    bool chosen = false;           // picked by the user, not by autoplay or a mix
};

struct Playlist {
    std::int64_t id = 0;
    std::string name;
    std::vector<TrackId> tracks;
};

}  // namespace offbeat
