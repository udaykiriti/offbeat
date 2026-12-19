// The music library: one SQLite file with tracks, features, play history, likes, playlists, settings.
// It only ever READS music files. One Library object belongs to one thread; open another on the same
// file for another thread (WAL mode, busy timeout). Errors throw std::runtime_error with a clear message.
#pragma once
#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/types.h"

struct sqlite3;

namespace offbeat {

struct ScanResult {
    int added = 0, updated = 0, missing = 0, unchanged = 0;
    std::vector<std::string> problems;  // "path: reason", files that could not be read
};

class Library {
public:
    explicit Library(const std::string& db_path);  // creates or migrates; ":memory:" for tests
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    // Walks the folders and stores new or changed files (by mtime and size). A vanished file is only
    // hidden, so its history, likes and playlist places come back with it. A folder that does not exist
    // (unplugged disk) hides nothing. A moved file keeps its id when size and tags match one hidden track.
    ScanResult scan(const std::vector<std::string>& folders,
                    const std::function<void(int done, int total)>& progress = {},
                    const std::atomic<bool>* cancel = nullptr);

    std::vector<Track> tracks() const;                 // present files, by artist, album, disc, track number, title
    std::optional<Track> track(TrackId id) const;

    void set_features(TrackId id, const Features& f);
    void set_analysis_failed(TrackId id, const std::string& why);  // not retried until the file changes
    std::unordered_map<TrackId, Features> features() const;        // only those of Features::kVersion
    std::vector<Track> unanalysed() const;

    void set_fingerprint(TrackId id, const std::vector<std::uint32_t>& f);  // forgotten when the file changes
    std::unordered_map<TrackId, std::vector<std::uint32_t>> fingerprints() const;

    void add_play(const Play& p);
    std::vector<Play> plays() const;                   // oldest first
    void set_liked(TrackId id, bool liked);
    std::unordered_set<TrackId> liked() const;

    std::vector<Playlist> playlists() const;           // by name; hidden tracks left out
    std::int64_t create_playlist(const std::string& name);
    void rename_playlist(std::int64_t id, const std::string& name);
    void delete_playlist(std::int64_t id);
    void set_playlist_tracks(std::int64_t id, const std::vector<TrackId>& tracks);  // keeps hidden tracks at the end
    void set_playlist_image(std::int64_t id, const std::string& file_bytes);        // an encoded picture; empty removes it
    std::string playlist_image(std::int64_t id) const;                              // empty if none
    int import_m3u(const std::string& file, std::int64_t playlist);  // returns entries not found in the library
    void export_m3u(const std::string& file, std::int64_t playlist) const;

    std::string setting(const std::string& key, const std::string& fallback = {}) const;
    void set_setting(const std::string& key, const std::string& value);

private:
    sqlite3* db_ = nullptr;
};

// Embedded front cover, or cover/folder/front.jpg|png next to the file. Empty if none. Any thread.
std::vector<unsigned char> cover_art(const std::string& track_path);

// True for the file types the player can decode: mp3, flac, wav, ogg (Vorbis).
bool is_music_file(const std::string& path);

}  // namespace offbeat
