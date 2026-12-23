// The music library: one SQLite file with tracks, features, play history, likes, playlists, settings.
// It only ever READS music files. One Library object belongs to one thread; open another on the same
// file for another thread (WAL mode, busy timeout). Errors throw std::runtime_error with a clear message.
#pragma once
#include <array>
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

struct Device {  // a paired phone
    std::string token_hash;  // SHA-256 of its token, raw bytes; the token itself is never kept
    std::string name;
    std::int64_t paired_at = 0;  // unix seconds
};

// A play or like change from the phone's own player.
struct PhoneEvent {
    std::string id;  // made once on the phone
    Play play;       // track 0: no song here; seconds 0: a like change only
    int liked = -1;  // -1 unchanged, 0 unlike, 1 like
};

// A year of listening, in local time from local midnight on 1 January. Time is seconds heard; a play that counts
// (for replays and the rise) was finished or heard for 30 seconds.
struct Ranked {
    TrackId track = 0;  // one song of it, for the cover; 0: none
    std::string name, line;
    double seconds = 0;
    int plays = 0;
};
struct YearStats {
    int year = 0;
    double seconds = 0;
    int songs = 0, artists = 0, new_artists = 0;           // new: played for the first time ever this year
    std::vector<Ranked> top_songs, top_artists, top_albums;  // by time heard, at most 5 each
    Ranked replayed;                                       // plays: the most of one song on one day, 2 or more
    std::int64_t replayed_on = 0;                          // the first of those plays
    Ranked fell_for;                                       // plays: in July to December, at least 3 more than
    int fell_before = 0;                                   // in January to June
    std::array<double, 12> months{};                       // seconds, by the local time a play started
    std::array<double, 24> hours{};
    int streak = 0;                                        // the most days in a row with music
    std::int64_t streak_from = 0;                          // its first play
    double bpm = 0, energy = -1;  // averages weighted by time heard; 0 and -1: too little of it analysed to say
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

    // The colour strip of analysis/strip.h; forgotten when the file changes. Empty bytes: it could not be made.
    void set_strip(TrackId id, const std::string& rgb);
    std::string strip(TrackId id) const;               // empty if none
    std::vector<Track> unstriped() const;              // analysed without a strip, as songs from before strips

    void add_play(const Play& p);
    std::vector<Play> plays() const;                   // oldest first
    void set_liked(TrackId id, bool liked);
    std::unordered_set<TrackId> liked() const;
    std::vector<int> play_years() const;     // local years with plays, newest first
    YearStats year_stats(int year) const;

    void add_device(const Device& d);
    std::vector<Device> devices() const;               // oldest first
    void remove_device(const std::string& token_hash);
    // In one go, in the given order. An id taken before is skipped, also after a restart. Returns the new ones.
    int add_phone_events(const std::vector<PhoneEvent>& events);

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
