#include "library/tags.h"

#include <mp4properties.h>

#include <strings.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

#include <audioproperties.h>
#include <fileref.h>
#include <tag.h>
#include <tfilestream.h>
#include <tpropertymap.h>
#include <tvariant.h>

#include "library/library.h"

namespace fs = std::filesystem;

namespace offbeat {
namespace {

std::string clean(const TagLib::String& s) { return clean_text(s.to8Bit(true)); }

bool has_extension(const std::string& path, std::initializer_list<const char*> wanted) {
    const std::string ext = fs::path(path).extension().native();
    return std::any_of(wanted.begin(), wanted.end(), [&](const char* w) { return strcasecmp(ext.c_str(), w) == 0; });
}

// Length of the valid UTF-8 sequence at s, 0 if it is not one.
int sequence(std::string_view s) {
    const auto c = static_cast<unsigned char>(s[0]);
    const int n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
    if (n == 0 || s.size() < static_cast<std::size_t>(n)) return 0;
    for (int i = 1; i < n; ++i)
        if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) return 0;
    const auto second = n > 1 ? static_cast<unsigned char>(s[1]) : 0;
    const bool overlong = (c == 0xE0 && second < 0xA0) || (c == 0xF0 && second < 0x90);
    const bool surrogate = c == 0xED && second > 0x9F;
    return overlong || surrogate || (c == 0xF4 && second > 0x8F) ? 0 : n;
}

}  // namespace

std::string clean_text(std::string_view raw) {
    constexpr std::size_t kMax = 1000;  // a broken tag can hold megabytes
    std::string out;
    while (!raw.empty() && out.size() < kMax) {
        const auto c = static_cast<unsigned char>(raw[0]);
        const int n = sequence(raw);
        if (n == 0) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x20 || c == 0x7F) {
            out += ' ';
        } else {
            out += raw.substr(0, static_cast<std::size_t>(n));
        }
        raw.remove_prefix(static_cast<std::size_t>(std::max(n, 1)));
    }
    const auto first = out.find_first_not_of(' ');
    return first == std::string::npos ? "" : out.substr(first, out.find_last_not_of(' ') - first + 1);
}

AudioFacts audio_facts(const std::string& path) {
    try {
        TagLib::FileStream stream(path.c_str(), true);
        if (!stream.isOpen()) return {};
        const TagLib::FileRef file(&stream);
        const auto* audio = file.isNull() ? nullptr : file.audioProperties();
        if (!audio) return {};
        std::string kind = fs::path(path).extension();
        std::transform(kind.begin(), kind.end(), kind.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        bool lossless = false;
        for (const char* k : {".flac", ".wav", ".aiff", ".aif", ".ape", ".wv", ".tta", ".dsf"}) lossless |= kind == k;
        if (const auto* mp4 = dynamic_cast<const TagLib::MP4::Properties*>(audio)) lossless = mp4->codec() == TagLib::MP4::Properties::ALAC;
        return {audio->bitrate(), audio->sampleRate(), lossless};
    } catch (const std::exception&) {
        return {};
    }
}

std::string read_tags(const std::string& path, Track& out) {
    out.path = path;
    out.title = clean_text(fs::path(path).stem().native());
    if (out.title.empty()) out.title = "Untitled";
    try {
        // FileRef(name) would open the file for writing too.
        TagLib::FileStream stream(path.c_str(), true);
        if (!stream.isOpen()) return "cannot be opened";
        const TagLib::FileRef file(&stream);
        if (file.isNull() || !file.file()->isValid()) return "not a readable music file";
        const auto* audio = file.audioProperties();
        if (!audio || audio->lengthInMilliseconds() <= 0) return "no audio found";
        out.duration = audio->lengthInMilliseconds() / 1000.0;
        if (const auto* tag = file.tag()) {
            if (auto title = clean(tag->title()); !title.empty()) out.title = std::move(title);
            out.artist = clean(tag->artist());
            out.album = clean(tag->album());
            out.genre = clean(tag->genre());
            out.year = static_cast<int>(std::min(tag->year(), 9999u));
            out.track_no = static_cast<int>(std::min(tag->track(), 9999u));
        }
        const auto more = file.properties();
        const auto get = [&](const char* key) {
            const auto it = more.find(key);
            return it == more.end() || it->second.isEmpty() ? std::string() : clean(it->second.front());
        };
        out.album_artist = get("ALBUMARTIST");
        out.disc_no = std::clamp(std::atoi(get("DISCNUMBER").c_str()), 0, 9999);  // "1/2" gives 1
        return {};
    } catch (const std::exception& e) {
        return e.what();
    }
}

// Not mp4 or mkv, which are usually video.
bool is_music_file(const std::string& path) {
    return has_extension(path, {".mp3", ".flac", ".wav", ".ogg", ".oga", ".opus", ".m4a", ".m4b", ".wma", ".ape", ".wv", ".aiff", ".aif",
                                ".mpc", ".tta", ".dsf"});
}

std::vector<unsigned char> cover_art(const std::string& track_path) {
    try {
        TagLib::FileStream stream(track_path.c_str(), true);
        if (stream.isOpen()) {
            const TagLib::FileRef file(&stream, false);
            if (!file.isNull()) {
                TagLib::ByteVector best;
                for (const auto& picture : file.complexProperties("PICTURE")) {
                    const auto data = picture.value("data").toByteVector();
                    const bool front = picture.value("pictureType").toString() == "Front Cover";
                    if (!data.isEmpty() && (best.isEmpty() || front)) best = data;
                    if (front && !data.isEmpty()) break;
                }
                if (!best.isEmpty()) return {best.begin(), best.end()};
            }
        }
    } catch (const std::exception&) {  // a broken tag: try the folder
    }
    // cover before folder before front, whatever the case of the name
    std::string found;
    int rank = 3;
    std::error_code ec;
    for (fs::directory_iterator it(fs::path(track_path).parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().stem().native();
        const char* names[] = {"cover", "folder", "front"};
        for (int i = 0; i < rank; ++i)
            if (strcasecmp(name.c_str(), names[i]) == 0 && has_extension(it->path().native(), {".jpg", ".jpeg", ".png"})) {
                found = it->path().native();
                rank = i;
            }
    }
    if (found.empty() || fs::file_size(found, ec) > 32u << 20 || ec) return {};
    std::ifstream in(found, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace offbeat
