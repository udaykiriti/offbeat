// Reading tags with TagLib. Files are always opened read-only.
#pragma once
#include <string>
#include <string_view>

#include "core/types.h"

namespace offbeat {

// Fills everything but id and added_at. Empty on success, else the reason why this is no playable file.
std::string read_tags(const std::string& path, Track& out);

// Valid UTF-8 on one line: bytes that are not UTF-8 are taken as Latin-1, control characters become spaces.
std::string clean_text(std::string_view raw);

}  // namespace offbeat
