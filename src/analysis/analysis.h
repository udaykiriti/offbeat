// Measures what a song sounds like. Offline, deterministic, no model files. Any thread.
#pragma once
#include <atomic>
#include <optional>
#include <string>

#include "core/types.h"

namespace offbeat {

// Decodes the whole file. nullopt on failure (then *error says why) or when cancelled (*error empty).
// *strip gets the song's colour strip (analysis/strip.h) on the way.
std::optional<Features> analyse(const std::string& path, std::string* error = nullptr,
                                const std::atomic<bool>* cancel = nullptr, std::string* strip = nullptr);

// The same on samples in memory, interleaved; for tests.
Features analyse_samples(const float* samples, std::size_t frames, int channels, int rate, std::string* strip = nullptr);

}  // namespace offbeat
