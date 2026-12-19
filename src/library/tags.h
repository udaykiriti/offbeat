// Reading tags with TagLib. Files are always opened read-only.
#pragma once
#include <string>
#include <string_view>

#include "core/types.h"

namespace offbeat {

// Fills everything but id and added_at. Empty on success, else the reason why this is no playable file.
std::string read_tags(const std::string& path, Track& out);

struct AudioFacts {
    int kbps = 0, hz = 0;  // 0 if unknown
    bool lossless = false;
};
AudioFacts audio_facts(const std::string& path);

// Valid UTF-8 on one line: bytes that are not UTF-8 are taken as Latin-1, control characters become spaces.
std::string clean_text(std::string_view raw);

}  // namespace offbeat
