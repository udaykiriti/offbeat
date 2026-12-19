// Picks music from the user's own library: sound similarity plus a taste learned from plays and skips.
// Pure functions of its inputs: no clock, no files, no global random state, so results can be tested.
// Works for an empty history (sound only) and for songs not analysed yet (tags only).
#pragma once
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/types.h"

namespace offbeat {

struct Pick {
    TrackId track = 0;
    float score = 0;     // 0..1
    std::string reason;  // short and true, e.g. "similar sound to Song X", "you finish this one often"
};

struct Mix {
    std::string name;    // from what is in it, e.g. "Calm: Artist A, Artist B and more"
    std::vector<Pick> picks;
};

class Recommender {
public:
    Recommender(std::vector<Track> tracks, std::unordered_map<TrackId, Features> features,
                std::vector<Play> plays, std::unordered_set<TrackId> liked, std::int64_t now);
    ~Recommender();
    Recommender(Recommender&&) noexcept;
    Recommender& operator=(Recommender&&) noexcept;

    std::vector<Pick> similar(TrackId to, std::size_t n) const;  // most similar first, without `to`
    // Endless autoplay: the next n songs after `recent` (oldest first, last = playing now). Flows in sound,
    // tempo and key, follows taste, mixes in the less known, never repeats `recent`, spreads artists out.
    std::vector<Pick> radio(const std::vector<TrackId>& recent, std::size_t n, std::uint64_t seed) const;
    std::vector<Mix> daily_mixes(std::size_t count, std::size_t songs, std::uint64_t day) const;  // same day, same mixes
    std::vector<Pick> on_repeat(std::size_t n) const;   // played most in the last 30 days
    std::vector<Pick> rediscover(std::size_t n) const;  // loved once, not heard for 60 days or more
    std::vector<Pick> discover(std::size_t n, std::uint64_t week) const;  // hardly ever played, close to the user's taste
    // Every song exactly once, but without clumps of one artist or album, and with smooth steps in sound.
    std::vector<TrackId> smart_shuffle(const std::vector<TrackId>& tracks, std::uint64_t seed) const;
    float taste(TrackId id) const;                      // 0 disliked .. 0.5 unknown .. 1 loved

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

}  // namespace offbeat
