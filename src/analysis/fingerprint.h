// Compares recordings by their sound, whatever the file format, loudness or tags.
#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace offbeat {

// 32 bits for each 46 ms: whether neighbouring pitch bands got louder or quieter against each other
// (Haitsma and Kalker, 2002). 0 for silence. Empty if the file cannot be read or `cancel` became true.
std::vector<std::uint32_t> fingerprint(const std::string& path, const std::atomic<bool>* cancel = nullptr);

struct Likeness {
    double differing = 0.5;  // share of bits that differ where both play; 0.5 is chance
    double seconds = 0;      // how long both play
};
// At the best shift of one against the other, so that a trimmed start does not matter.
Likeness compare(const std::vector<std::uint32_t>& a, const std::vector<std::uint32_t>& b);

double fingerprint_seconds(const std::vector<std::uint32_t>& f);  // how long the recording really plays

// The pairs that are the same recording, as indexes (smaller first), in order. Empty if `cancel` became true.
std::vector<std::pair<std::size_t, std::size_t>> same_recordings(const std::vector<std::vector<std::uint32_t>>& all,
                                                                 const std::atomic<bool>* cancel = nullptr);

}  // namespace offbeat
