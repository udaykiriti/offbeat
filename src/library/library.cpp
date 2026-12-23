#include "library/library.h"

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <concepts>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <unordered_map>
#include <stdexcept>
#include <string_view>

#include <sqlite3.h>

#include "library/tags.h"

namespace fs = std::filesystem;

namespace offbeat {
namespace {

// Step n brings a database from version n to n + 1. Never change a released step, only add one.
constexpr const char* kMigrations[] = {
    R"(
    CREATE TABLE tracks(id INTEGER PRIMARY KEY AUTOINCREMENT, path BLOB NOT NULL UNIQUE,
        size INTEGER NOT NULL, mtime INTEGER NOT NULL, hidden INTEGER NOT NULL DEFAULT 0,
        title TEXT NOT NULL, artist TEXT NOT NULL, album TEXT NOT NULL, album_artist TEXT NOT NULL, genre TEXT NOT NULL,
        track_no INTEGER NOT NULL, disc_no INTEGER NOT NULL, year INTEGER NOT NULL,
        duration REAL NOT NULL, added_at INTEGER NOT NULL);
    CREATE TABLE plays(id INTEGER PRIMARY KEY, track INTEGER NOT NULL REFERENCES tracks(id), started_at INTEGER NOT NULL,
        seconds REAL NOT NULL, end INTEGER NOT NULL, chosen INTEGER NOT NULL);
    CREATE TABLE liked(track INTEGER PRIMARY KEY REFERENCES tracks(id));
    CREATE TABLE playlists(id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL);
    CREATE TABLE playlist_tracks(playlist INTEGER NOT NULL REFERENCES playlists(id) ON DELETE CASCADE,
        pos INTEGER NOT NULL, track INTEGER NOT NULL REFERENCES tracks(id), PRIMARY KEY(playlist, pos)) WITHOUT ROWID;
    CREATE TABLE settings(key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;
    )",
    R"(
    CREATE TABLE analysis(track INTEGER PRIMARY KEY REFERENCES tracks(id), version INTEGER NOT NULL, error TEXT,
        loudness REAL, peak REAL, bpm REAL, bpm_confidence REAL, key INTEGER, key_confidence REAL, energy REAL,
        brightness REAL, onset_rate REAL, audible_from REAL, audible_to REAL, timbre BLOB);
    CREATE INDEX tracks_by_size ON tracks(size);
    CREATE INDEX plays_by_time ON plays(started_at);
    )",
    "CREATE TABLE playlist_images(playlist INTEGER PRIMARY KEY REFERENCES playlists(id) ON DELETE CASCADE, image BLOB NOT NULL);",
    "CREATE TABLE fingerprints(track INTEGER PRIMARY KEY REFERENCES tracks(id), bits BLOB NOT NULL);",
    R"(
    CREATE TABLE devices(token_hash BLOB PRIMARY KEY, name TEXT NOT NULL, paired_at INTEGER NOT NULL);
    CREATE TABLE phone_events(id TEXT PRIMARY KEY) WITHOUT ROWID;
    )",
    "CREATE TABLE strips(track INTEGER PRIMARY KEY REFERENCES tracks(id), rgb BLOB NOT NULL);",
};
constexpr int kSchema = std::size(kMigrations);

[[noreturn]] void fail(sqlite3* db, const char* what) {
    throw std::runtime_error(std::string("Music library: ") + what + ": " + sqlite3_errmsg(db));
}

void exec(sqlite3* db, const char* sql) {
    if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK) fail(db, "database error");
}

struct Bytes {  // a path: any bytes, not necessarily UTF-8
    std::string_view s;
};

class Stmt {
public:
    template <class... Args>
    Stmt(sqlite3* db, const char* sql, const Args&... args) : db_(db) {
        if (sqlite3_prepare_v2(db, sql, -1, &s_, nullptr) != SQLITE_OK) fail(db, "bad statement");
        bind(args...);
    }
    ~Stmt() { sqlite3_finalize(s_); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    // The bound strings must live until the last step().
    template <class... Args>
    Stmt& bind(const Args&... args) {
        sqlite3_reset(s_);
        [[maybe_unused]] int i = 0;
        (put(++i, args), ...);
        return *this;
    }
    bool step() {
        const int rc = sqlite3_step(s_);
        if (rc != SQLITE_ROW && rc != SQLITE_DONE) fail(db_, "database error");
        return rc == SQLITE_ROW;
    }
    template <class... Args>
    void run(const Args&... args) {
        bind(args...).step();
        sqlite3_reset(s_);
    }
    std::int64_t integer(int c) { return sqlite3_column_int64(s_, c); }
    int small(int c) { return sqlite3_column_int(s_, c); }
    double real(int c) { return sqlite3_column_double(s_, c); }
    float real32(int c) { return static_cast<float>(real(c)); }
    std::string text(int c) {
        const void* p = sqlite3_column_blob(s_, c);
        return p ? std::string(static_cast<const char*>(p), static_cast<std::size_t>(sqlite3_column_bytes(s_, c))) : std::string();
    }

private:
    void put(int i, const std::string& v) { sqlite3_bind_text64(s_, i, v.data(), v.size(), SQLITE_STATIC, SQLITE_UTF8); }
    void put(int i, Bytes v) { sqlite3_bind_blob64(s_, i, v.s.data(), v.s.size(), SQLITE_STATIC); }
    void put(int i, double v) { sqlite3_bind_double(s_, i, v); }
    template <std::integral T>
    void put(int i, T v) { sqlite3_bind_int64(s_, i, static_cast<std::int64_t>(v)); }

    sqlite3* db_;
    sqlite3_stmt* s_ = nullptr;
};

class Transaction {
public:
    explicit Transaction(sqlite3* db) : db_(db) { exec(db, "BEGIN IMMEDIATE"); }
    ~Transaction() {
        if (!sqlite3_get_autocommit(db_)) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    void commit() { exec(db_, "COMMIT"); }

private:
    sqlite3* db_;
};

void migrate(sqlite3* db) {
    const auto version = [&] {
        Stmt s(db, "PRAGMA user_version");
        s.step();
        return s.small(0);
    };
    if (version() == kSchema) return;
    Transaction t(db);
    const int from = version();  // again: another thread may have been quicker
    if (from > kSchema)
        throw std::runtime_error("This music library was made by a newer version of offbeat. Please update offbeat.");
    for (int v = std::max(from, 0); v < kSchema; ++v) exec(db, kMigrations[v]);
    exec(db, ("PRAGMA user_version=" + std::to_string(kSchema)).c_str());
    t.commit();
}

#define TRACK_COLUMNS \
    "t.id, t.path, t.title, t.artist, t.album, t.album_artist, t.genre, t.track_no, t.disc_no, t.year, t.duration, t.added_at"

Track read_track(Stmt& s) {
    return {s.integer(0), s.text(1),  s.text(2),  s.text(3),  s.text(4),  s.text(5),
            s.text(6),    s.small(7), s.small(8), s.small(9), s.real(10), s.integer(11)};
}

std::vector<Track> read_tracks(Stmt&& s) {
    std::vector<Track> all;
    while (s.step()) all.push_back(read_track(s));
    return all;
}

struct File {
    std::string path;
    std::int64_t size = 0, mtime = 0;
};

// Finds the music files. Symbolic links are followed after everything else, so that a file reachable in two ways
// keeps its real path, and each folder is entered once, so that loops end.
class Walk {
public:
    Walk(const std::vector<std::string>& folders, const std::atomic<bool>* cancel) : cancel_(cancel) {
        for (const auto& f : folders) {
            std::string root = fs::absolute(f).lexically_normal().native();
            while (root.size() > 1 && root.back() == '/') root.pop_back();
            folder(root);
        }
        for (std::size_t i = 0; i < links_.size() && !cancelled(); ++i) {
            const std::string path = links_[i];
            struct stat st {};
            if (::stat(path.c_str(), &st) != 0) unknown.push_back(path);  // its disk may be unplugged
            else if (S_ISDIR(st.st_mode)) folder(path);
            else if (S_ISREG(st.st_mode) && is_music_file(path) && !seen_.contains({st.st_dev, st.st_ino})) add(path, st);
        }
    }

    bool cancelled() const { return cancel_ && cancel_->load(); }
    // Below a folder that could not be read: not found there says nothing.
    bool unknown_place(const std::string& path) const {
        return std::any_of(unknown.begin(), unknown.end(), [&](const std::string& u) {
            return path.starts_with(u) && (u.back() == '/' || (path.size() > u.size() && path[u.size()] == '/'));
        });
    }

    std::vector<File> files;
    std::vector<std::string> unknown;

private:
    void folder(const std::string& start) {
        std::vector<std::string> todo{start};
        while (!todo.empty() && !cancelled()) {
            const std::string dir = std::move(todo.back());
            todo.pop_back();
            struct stat st {};
            std::error_code ec;
            fs::directory_iterator it(dir, ec);
            if (ec || ::stat(dir.c_str(), &st) != 0) {
                unknown.push_back(dir);
                continue;
            }
            if (!seen_.insert({st.st_dev, st.st_ino}).second) continue;
            for (const fs::directory_iterator end; it != end;) {
                const std::string path = it->path().native();
                if (it->path().filename().native()[0] != '.' && ::lstat(path.c_str(), &st) == 0) {  // no hidden files
                    if (S_ISLNK(st.st_mode)) links_.push_back(path);
                    else if (S_ISDIR(st.st_mode)) todo.push_back(path);
                    else if (S_ISREG(st.st_mode) && is_music_file(path)) add(path, st);
                }
                it.increment(ec);
                if (ec) {
                    unknown.push_back(dir);
                    break;
                }
            }
        }
    }
    void add(const std::string& path, const struct stat& st) {
        seen_.insert({st.st_dev, st.st_ino});
        files.push_back({path, st.st_size, st.st_mtim.tv_sec * 1'000'000'000LL + st.st_mtim.tv_nsec});
    }

    const std::atomic<bool>* cancel_;
    std::set<std::pair<dev_t, ino_t>> seen_;
    std::vector<std::string> links_;
};

}  // namespace

Library::Library(const std::string& db_path) {
    const int rc = sqlite3_open_v2(db_path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, nullptr);
    try {
        if (rc != SQLITE_OK) fail(db_, ("cannot open " + db_path).c_str());
        sqlite3_busy_timeout(db_, 10000);
        exec(db_, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON");
        migrate(db_);
    } catch (...) {
        sqlite3_close(db_);
        throw;
    }
}

Library::~Library() { sqlite3_close(db_); }

ScanResult Library::scan(const std::vector<std::string>& folders, const std::function<void(int, int)>& progress,
                         const std::atomic<bool>* cancel) {
    struct Row {
        TrackId id;
        std::int64_t size, mtime;
        bool hidden, seen = false;
    };
    ScanResult result;
    const Walk walk(folders, cancel);
    if (walk.cancelled()) return result;

    std::unordered_map<std::string, Row> known;
    for (Stmt s(db_, "SELECT path, id, size, mtime, hidden FROM tracks"); s.step();)
        known.emplace(s.text(0), Row{s.integer(1), s.integer(2), s.integer(3), s.small(4) != 0});

    struct Job {
        File file;
        Row* row;
        Track track{};
    };
    std::vector<Job> jobs;
    std::unordered_set<TrackId> gone;
    {
        Transaction t(db_);
        Stmt hide(db_, "UPDATE tracks SET hidden=?2 WHERE id=?1");
        for (const File& f : walk.files) {
            const auto it = known.find(f.path);
            Row* row = it == known.end() ? nullptr : &it->second;
            if (row) row->seen = true;
            if (!row || row->size != f.size || row->mtime != f.mtime) {
                jobs.push_back({f, row});
            } else if (row->hidden) {
                hide.run(row->id, 0);
                ++result.added;
            } else {
                ++result.unchanged;
            }
        }
        for (auto& [path, row] : known) {
            if (row.seen || row.hidden || walk.unknown_place(path)) continue;
            hide.run(row.id, 1);
            gone.insert(row.id);
            ++result.missing;
        }
        t.commit();
    }

    const int total = static_cast<int>(walk.files.size());
    int done = total - static_cast<int>(jobs.size());
    if (progress) progress(done, total);

    Stmt insert(db_, "INSERT INTO tracks(path,size,mtime,title,artist,album,album_artist,genre,track_no,disc_no,year,duration,added_at)"
                     " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)");
    Stmt update(db_, "UPDATE tracks SET hidden=0,path=?2,size=?3,mtime=?4,title=?5,artist=?6,album=?7,album_artist=?8,genre=?9,"
                     "track_no=?10,disc_no=?11,year=?12,duration=?13 WHERE id=?1");
    Stmt moved(db_, "SELECT id FROM tracks WHERE hidden=1 AND size=? AND title=? AND artist=? AND album=? AND track_no=? LIMIT 2");
    Stmt forget(db_, "DELETE FROM analysis WHERE track=?");
    Stmt forget_print(db_, "DELETE FROM fingerprints WHERE track=?");
    Stmt forget_strip(db_, "DELETE FROM strips WHERE track=?");
    Stmt hide(db_, "UPDATE tracks SET hidden=1 WHERE id=?");

    // Tags are read outside the transaction, so that other threads can write meanwhile.
    std::vector<Job*> batch;
    std::vector<Row*> broken;
    const auto store = [&] {
        Transaction t(db_);
        for (Job* job : batch) {
            const auto& [f, row, k] = *job;
            if (row) {
                update.run(row->id, Bytes{f.path}, f.size, f.mtime, k.title, k.artist, k.album, k.album_artist, k.genre, k.track_no,
                           k.disc_no, k.year, k.duration);
                forget.run(row->id);
                forget_print.run(row->id);
                forget_strip.run(row->id);
                ++(row->hidden ? result.added : result.updated);
                continue;
            }
            TrackId old = 0;
            if (moved.bind(f.size, k.title, k.artist, k.album, k.track_no).step()) {
                old = moved.integer(0);
                if (moved.step()) old = 0;  // several look the same: a wrong guess would mix up their histories
            }
            moved.bind();
            if (old) {
                update.run(old, Bytes{f.path}, f.size, f.mtime, k.title, k.artist, k.album, k.album_artist, k.genre, k.track_no,
                           k.disc_no, k.year, k.duration);
                ++result.updated;
                // Gone in this same scan: it was counted as missing, but it has only moved.
                result.missing -= static_cast<int>(gone.erase(old));
            } else {
                insert.run(Bytes{f.path}, f.size, f.mtime, k.title, k.artist, k.album, k.album_artist, k.genre, k.track_no, k.disc_no,
                           k.year, k.duration, static_cast<std::int64_t>(std::time(nullptr)));
                ++result.added;
            }
        }
        for (const Row* row : broken) {  // keeps the old size and time, so it is tried again at each scan
            hide.run(row->id);
            gone.insert(row->id);
            ++result.missing;
        }
        t.commit();
        batch.clear();
        broken.clear();
    };
    auto stored = std::chrono::steady_clock::now();
    for (Job& job : jobs) {
        if (walk.cancelled()) break;
        if (const std::string why = read_tags(job.file.path, job.track); why.empty()) {
            batch.push_back(&job);
        } else {
            result.problems.push_back(job.file.path + ": " + why);
            if (job.row && !job.row->hidden) broken.push_back(job.row);
        }
        if (progress) progress(++done, total);
        if (const auto now = std::chrono::steady_clock::now(); batch.size() >= 500 || now - stored > std::chrono::seconds(2)) {
            store();
            stored = now;
        }
    }
    store();
    return result;
}

std::vector<Track> Library::tracks() const {
    return read_tracks(Stmt(db_, "SELECT " TRACK_COLUMNS " FROM tracks t WHERE hidden=0 ORDER BY artist COLLATE NOCASE, "
                                 "album COLLATE NOCASE, disc_no, track_no, title COLLATE NOCASE, id"));
}

std::optional<Track> Library::track(TrackId id) const {
    Stmt s(db_, "SELECT " TRACK_COLUMNS " FROM tracks t WHERE id=?", id);
    if (!s.step()) return std::nullopt;
    return read_track(s);
}

void Library::set_features(TrackId id, const Features& f) {
    static_assert(sizeof f.timbre == Features::kTimbre * sizeof(float));
    const Bytes timbre{{reinterpret_cast<const char*>(f.timbre.data()), sizeof f.timbre}};
    Stmt(db_, "INSERT OR REPLACE INTO analysis(track,version,loudness,peak,bpm,bpm_confidence,key,key_confidence,energy,brightness,"
              "onset_rate,audible_from,audible_to,timbre) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
         id, Features::kVersion, f.loudness, f.peak, f.bpm, f.bpm_confidence, f.key, f.key_confidence, f.energy, f.brightness,
         f.onset_rate, f.audible_from, f.audible_to, timbre)
        .step();
}

void Library::set_analysis_failed(TrackId id, const std::string& why) {
    Stmt(db_, "INSERT OR REPLACE INTO analysis(track,version,error) VALUES(?,?,?)", id, Features::kVersion, why).step();
}

std::unordered_map<TrackId, Features> Library::features() const {
    std::unordered_map<TrackId, Features> all;
    Stmt s(db_, "SELECT track,loudness,peak,bpm,bpm_confidence,key,key_confidence,energy,brightness,onset_rate,audible_from,"
                "audible_to,timbre FROM analysis WHERE version=? AND error IS NULL",
           Features::kVersion);
    while (s.step()) {
        Features f{s.real32(1), s.real32(2), s.real32(3), s.real32(4), s.small(5),  s.real32(6),
                   s.real32(7), s.real32(8), s.real32(9), {},          s.real(10), s.real(11)};
        const std::string timbre = s.text(12);
        if (timbre.size() != sizeof f.timbre) continue;
        std::memcpy(f.timbre.data(), timbre.data(), timbre.size());
        all.emplace(s.integer(0), f);
    }
    return all;
}

std::vector<Track> Library::unanalysed() const {
    return read_tracks(Stmt(db_, "SELECT " TRACK_COLUMNS " FROM tracks t LEFT JOIN analysis a ON a.track=t.id "
                                 "WHERE hidden=0 AND (a.track IS NULL OR (a.error IS NULL AND a.version<>?)) ORDER BY t.id",
                            Features::kVersion));
}

void Library::set_fingerprint(TrackId id, const std::vector<std::uint32_t>& f) {
    const Bytes bits{{reinterpret_cast<const char*>(f.data()), f.size() * sizeof f[0]}};
    Stmt(db_, "INSERT OR REPLACE INTO fingerprints(track,bits) VALUES(?,?)", id, bits).step();
}

std::unordered_map<TrackId, std::vector<std::uint32_t>> Library::fingerprints() const {
    std::unordered_map<TrackId, std::vector<std::uint32_t>> all;
    for (Stmt s(db_, "SELECT track,bits FROM fingerprints"); s.step();) {
        const std::string bits = s.text(1);
        auto& f = all[s.integer(0)];
        f.resize(bits.size() / sizeof f[0]);
        std::memcpy(f.data(), bits.data(), f.size() * sizeof f[0]);
    }
    return all;
}

void Library::set_strip(TrackId id, const std::string& rgb) {
    Stmt(db_, "INSERT OR REPLACE INTO strips(track,rgb) VALUES(?,?)", id, Bytes{rgb}).step();
}

std::string Library::strip(TrackId id) const {
    Stmt s(db_, "SELECT rgb FROM strips WHERE track=?", id);
    return s.step() ? s.text(0) : std::string();
}

std::vector<Track> Library::unstriped() const {
    return read_tracks(Stmt(db_, "SELECT " TRACK_COLUMNS " FROM tracks t JOIN analysis a ON a.track=t.id LEFT JOIN strips s ON s.track=t.id "
                                 "WHERE hidden=0 AND a.error IS NULL AND a.version=? AND s.track IS NULL ORDER BY t.id",
                            Features::kVersion));
}

void Library::add_play(const Play& p) {
    Stmt(db_, "INSERT INTO plays(track,started_at,seconds,end,chosen) VALUES(?,?,?,?,?)", p.track, p.started_at, p.seconds,
         static_cast<int>(p.end), p.chosen)
        .step();
}

std::vector<Play> Library::plays() const {
    std::vector<Play> all;
    for (Stmt s(db_, "SELECT track,started_at,seconds,end,chosen FROM plays ORDER BY started_at,id"); s.step();)
        all.push_back({s.integer(0), s.integer(1), s.real(2), static_cast<PlayEnd>(s.small(3)), s.small(4) != 0});
    return all;
}

void Library::set_liked(TrackId id, bool liked) {
    Stmt(db_, liked ? "INSERT OR IGNORE INTO liked(track) VALUES(?)" : "DELETE FROM liked WHERE track=?", id).step();
}

std::unordered_set<TrackId> Library::liked() const {
    std::unordered_set<TrackId> all;
    for (Stmt s(db_, "SELECT track FROM liked"); s.step();) all.insert(s.integer(0));
    return all;
}

namespace {

std::int64_t new_year(int year) {  // local midnight on 1 January
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mday = 1;
    tm.tm_isdst = -1;
    return std::mktime(&tm);
}

std::tm local(std::int64_t t) {
    const auto at = static_cast<time_t>(t);
    std::tm tm{};
    localtime_r(&at, &tm);
    return tm;
}

// The top five by time, then by name.
std::vector<Ranked> top(std::vector<Ranked> all) {
    const auto n = std::min<std::size_t>(5, all.size());
    std::partial_sort(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(n), all.end(),
                      [](const Ranked& a, const Ranked& b) { return std::pair(-a.seconds, a.name) < std::pair(-b.seconds, b.name); });
    all.resize(n);
    return all;
}

}  // namespace

std::vector<int> Library::play_years() const {
    Stmt s(db_, "SELECT COUNT(*), MIN(started_at), MAX(started_at) FROM plays");
    s.step();
    std::vector<int> years;
    if (s.integer(0) == 0) return years;
    Stmt any(db_, "SELECT 1 FROM plays WHERE started_at>=? AND started_at<? LIMIT 1");
    for (int y = local(s.integer(2)).tm_year + 1900, first = local(s.integer(1)).tm_year + 1900; y >= first; --y)
        if (any.bind(new_year(y), new_year(y + 1)).step()) years.push_back(y);
    return years;
}

YearStats Library::year_stats(int year) const {
    YearStats y;
    y.year = year;
    const std::int64_t from = new_year(year), to = new_year(year + 1);

    // One pass over the year's plays, in order: days and hours in local time, so a day with a clock change is one day.
    struct Heard {
        double seconds = 0;
        int plays = 0, before = 0, after = 0;  // that count; in January to June, in July to December
    };
    std::unordered_map<TrackId, Heard> heard;
    std::unordered_map<std::int64_t, std::pair<int, std::int64_t>> per_day;  // by song and day: plays that count, the first
    std::int64_t last = 0, run_from = 0;
    int run = 0;
    for (Stmt p(db_, "SELECT track, started_at, seconds, end=0 OR seconds>=30 FROM plays WHERE started_at>=? AND started_at<? ORDER BY started_at", from, to);
         p.step();) {
        const TrackId id = p.integer(0);
        const std::int64_t at = p.integer(1);
        const double seconds = p.real(2);
        const std::tm tm = local(at);
        y.seconds += seconds;
        y.months[static_cast<std::size_t>(tm.tm_mon)] += seconds;
        y.hours[static_cast<std::size_t>(tm.tm_hour)] += seconds;
        using namespace std::chrono;
        const std::int64_t day = sys_days(year_month_day(std::chrono::year(tm.tm_year + 1900), month(static_cast<unsigned>(tm.tm_mon + 1)),
                                                         std::chrono::day(static_cast<unsigned>(tm.tm_mday))))
                                     .time_since_epoch()
                                     .count();
        if (run == 0 || day > last + 1) run = 1, run_from = at;
        else if (day == last + 1) ++run;
        last = day;
        if (run > y.streak) y.streak = run, y.streak_from = run_from;
        Heard& h = heard[id];
        h.seconds += seconds;
        if (!p.small(3)) continue;
        ++h.plays;
        ++(tm.tm_mon < 6 ? h.before : h.after);
        auto& [n, first] = per_day[id * 1'000'000 + day];
        if (n++ == 0) first = at;
        if (n > y.replayed.plays) y.replayed = {id, {}, {}, 0, n}, y.replayed_on = first;
    }
    y.songs = static_cast<int>(heard.size());
    if (y.replayed.plays < 2) y.replayed = {}, y.replayed_on = 0;
    int rise = 2;
    for (const auto& [id, h] : heard)
        if (const int r = h.after - h.before; r > rise || (r == rise && y.fell_for.track && h.after > y.fell_for.plays))
            rise = r, y.fell_for = {id, {}, {}, 0, h.after}, y.fell_before = h.before;
    // Names, groups and sound of the songs heard.
    std::map<std::string, std::pair<Ranked, double>> artists, albums;  // and the time of its most heard song, whose cover it gets
    double analysed = 0, energy = 0, timed = 0, bpm = 0;
    for (Stmt s(db_, "SELECT t.id, t.title, t.artist, t.album_artist, t.album, a.version=? AND a.error IS NULL, a.energy, a.bpm, a.bpm_confidence "
                     "FROM tracks t LEFT JOIN analysis a ON a.track=t.id",
                Features::kVersion);
         s.step();) {
        const auto it = heard.find(s.integer(0));
        if (it == heard.end()) continue;
        const TrackId id = it->first;
        const double seconds = it->second.seconds;
        const std::string title = s.text(1), artist = s.text(2).empty() ? s.text(3) : s.text(2), album = s.text(4);
        y.top_songs.push_back({id, title, artist, seconds, it->second.plays});
        for (Ranked* r : {&y.replayed, &y.fell_for})
            if (r->track == id) r->name = title, r->line = artist, r->seconds = seconds;
        const auto add = [&](auto& to, const std::string& key, const std::string& name, const std::string& line) {
            auto& [r, best] = to[key];
            if (seconds > best) r.track = id, best = seconds;
            r.name = name, r.line = line, r.seconds += seconds;
        };
        if (!artist.empty()) add(artists, artist, artist, {});
        if (!album.empty()) add(albums, album + '\n' + (s.text(3).empty() ? artist : s.text(3)), album, s.text(3).empty() ? artist : s.text(3));
        if (s.small(5)) {
            analysed += seconds;
            energy += seconds * s.real(6);
            if (s.real(7) > 0 && s.real(8) >= 0.5) timed += seconds, bpm += seconds * s.real(7);
        }
    }
    y.artists = static_cast<int>(artists.size());
    const auto ranked = [](auto& m) {
        std::vector<Ranked> all;
        for (auto& [key, r] : m) all.push_back(std::move(r.first));
        return top(std::move(all));
    };
    y.top_songs = top(std::move(y.top_songs));
    y.top_artists = ranked(artists);
    y.top_albums = ranked(albums);
    // Only said when most of the year's music has been analysed, and the tempo when most of it has a clear beat.
    if (y.seconds > 0 && analysed >= 0.5 * y.seconds) y.energy = energy / analysed;
    if (y.seconds > 0 && timed >= 0.3 * y.seconds) y.bpm = bpm / timed;

    Stmt fresh(db_, "SELECT COUNT(*) FROM (SELECT CASE WHEN t.artist<>'' THEN t.artist ELSE t.album_artist END AS who, MIN(p.first) AS first "
                    "FROM (SELECT track, MIN(started_at) AS first FROM plays GROUP BY track) p JOIN tracks t ON t.id=p.track GROUP BY who) "
                    "WHERE who<>'' AND first>=? AND first<?",
               from, to);
    fresh.step();
    y.new_artists = fresh.small(0);
    return y;
}

void Library::add_device(const Device& d) {
    Stmt(db_, "INSERT OR REPLACE INTO devices(token_hash,name,paired_at) VALUES(?,?,?)", Bytes{d.token_hash}, d.name, d.paired_at).step();
}

std::vector<Device> Library::devices() const {
    std::vector<Device> all;
    for (Stmt s(db_, "SELECT token_hash,name,paired_at FROM devices ORDER BY paired_at, rowid"); s.step();) all.push_back({s.text(0), s.text(1), s.integer(2)});
    return all;
}

void Library::remove_device(const std::string& token_hash) { Stmt(db_, "DELETE FROM devices WHERE token_hash=?", Bytes{token_hash}).step(); }

int Library::add_phone_events(const std::vector<PhoneEvent>& events) {
    Transaction t(db_);
    Stmt take(db_, "INSERT OR IGNORE INTO phone_events(id) VALUES(?)");
    int added = 0;
    for (const PhoneEvent& e : events) {
        take.run(e.id);
        if (sqlite3_changes(db_) == 0) continue;  // taken before, maybe by a batch whose answer was lost
        ++added;
        if (e.play.track <= 0) continue;          // no such song here
        if (e.play.seconds > 0) add_play(e.play);  // the same rule as for local plays
        if (e.liked >= 0) set_liked(e.play.track, e.liked == 1);
    }
    t.commit();
    return added;
}

std::vector<Playlist> Library::playlists() const {
    std::vector<Playlist> all;
    Stmt s(db_, "SELECT p.id, p.name, t.id FROM playlists p LEFT JOIN playlist_tracks pt ON pt.playlist=p.id "
                "LEFT JOIN tracks t ON t.id=pt.track AND t.hidden=0 ORDER BY p.name COLLATE NOCASE, p.id, pt.pos");
    while (s.step()) {
        if (all.empty() || all.back().id != s.integer(0)) all.push_back({s.integer(0), s.text(1), {}});
        if (const TrackId id = s.integer(2)) all.back().tracks.push_back(id);  // 0 for a hidden track
    }
    return all;
}

std::int64_t Library::create_playlist(const std::string& name) {
    Stmt(db_, "INSERT INTO playlists(name) VALUES(?)", name).step();
    return sqlite3_last_insert_rowid(db_);
}

void Library::rename_playlist(std::int64_t id, const std::string& name) {
    Stmt(db_, "UPDATE playlists SET name=?2 WHERE id=?1", id, name).step();
}

void Library::delete_playlist(std::int64_t id) { Stmt(db_, "DELETE FROM playlists WHERE id=?", id).step(); }

void Library::set_playlist_tracks(std::int64_t id, const std::vector<TrackId>& tracks) {
    Transaction t(db_);
    std::vector<TrackId> all = tracks;
    for (Stmt s(db_, "SELECT t.id FROM playlist_tracks pt JOIN tracks t ON t.id=pt.track WHERE playlist=? AND hidden=1 ORDER BY pos", id);
         s.step();)
        if (std::find(tracks.begin(), tracks.end(), s.integer(0)) == tracks.end()) all.push_back(s.integer(0));
    Stmt(db_, "DELETE FROM playlist_tracks WHERE playlist=?", id).step();
    Stmt insert(db_, "INSERT INTO playlist_tracks(playlist,pos,track) VALUES(?,?,?)");
    for (std::size_t i = 0; i < all.size(); ++i) insert.run(id, i, all[i]);
    t.commit();
}

void Library::set_playlist_image(std::int64_t id, const std::string& file_bytes) {
    if (file_bytes.empty()) Stmt(db_, "DELETE FROM playlist_images WHERE playlist=?", id).step();
    else Stmt(db_, "INSERT OR REPLACE INTO playlist_images(playlist,image) VALUES(?,?)", id, Bytes{file_bytes}).step();
}

std::string Library::playlist_image(std::int64_t id) const {
    Stmt s(db_, "SELECT image FROM playlist_images WHERE playlist=?", id);
    return s.step() ? s.text(0) : std::string();
}

int Library::import_m3u(const std::string& file, std::int64_t playlist) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open " + file);
    const fs::path folder = fs::absolute(file).parent_path();
    int not_found = 0;
    Transaction t(db_);
    Stmt last(db_, "SELECT COALESCE(MAX(pos),-1) FROM playlist_tracks WHERE playlist=?", playlist);
    last.step();
    std::int64_t pos = last.integer(0);
    last.bind();
    Stmt find(db_, "SELECT id FROM tracks WHERE path=?");
    Stmt insert(db_, "INSERT INTO playlist_tracks(playlist,pos,track) VALUES(?,?,?)");
    const auto lookup = [&](const std::string& entry) -> TrackId {
        std::error_code ec;
        const fs::path plain = (folder / entry).lexically_normal(), real = fs::weakly_canonical(plain, ec);
        for (const fs::path& p : {plain, real})
            if (find.bind(Bytes{p.native()}).step()) return find.integer(0);
        return 0;
    };
    bool first = true;
    for (std::string line; std::getline(in, line); first = false) {
        if (first && line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (line.starts_with("file://")) {
            std::string path;
            for (std::size_t i = line.find('/', 7); i < line.size(); ++i) {
                if (line[i] == '%' && i + 2 < line.size() && std::isxdigit(static_cast<unsigned char>(line[i + 1])) &&
                    std::isxdigit(static_cast<unsigned char>(line[i + 2]))) {
                    path += static_cast<char>(std::stoi(line.substr(i + 1, 2), nullptr, 16));
                    i += 2;
                } else {
                    path += line[i];
                }
            }
            line = path;
        }
        TrackId id = lookup(line);
        if (!id && clean_text(line) != line) id = lookup(clean_text(line));  // .m3u files are often Latin-1
        if (!id && line.find('\\') != std::string::npos) {                   // written on Windows
            std::replace(line.begin(), line.end(), '\\', '/');
            id = lookup(line);
        }
        if (id) insert.run(playlist, ++pos, id);
        else ++not_found;
    }
    if (in.bad()) throw std::runtime_error("Cannot read " + file);
    find.bind();
    t.commit();
    return not_found;
}

void Library::export_m3u(const std::string& file, std::int64_t playlist) const {
    if (is_music_file(file)) throw std::runtime_error("A playlist cannot replace a music file: " + file);
    std::string text = "#EXTM3U\n";
    for (Stmt s(db_, "SELECT " TRACK_COLUMNS " FROM playlist_tracks pt JOIN tracks t ON t.id=pt.track "
                     "WHERE playlist=? AND hidden=0 ORDER BY pos", playlist);
         s.step();) {
        const Track t = read_track(s);
        text += "#EXTINF:" + std::to_string(static_cast<int>(t.duration + 0.5)) + ',' + (t.artist.empty() ? "" : t.artist + " - ") +
                t.title + '\n';
        if (t.path.find_first_of("\r\n") == std::string::npos) {
            text += t.path + '\n';
        } else {  // a line break in a file name only fits into a URL
            text += "file://";
            for (const char c : t.path) text += c == '\n' ? "%0A" : c == '\r' ? "%0D" : c == '%' ? "%25" : std::string(1, c);
            text += '\n';
        }
    }
    // A half-written file must not replace an older export.
    const std::string part = file + ".part";
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    std::error_code ec;
    if (out) fs::rename(part, file, ec);
    if (!out || ec) {
        std::error_code ignored;
        fs::remove(part, ignored);
        throw std::runtime_error("Cannot write " + file);
    }
}

std::string Library::setting(const std::string& key, const std::string& fallback) const {
    Stmt s(db_, "SELECT value FROM settings WHERE key=?", key);
    return s.step() ? s.text(0) : fallback;
}

void Library::set_setting(const std::string& key, const std::string& value) {
    Stmt(db_, "INSERT OR REPLACE INTO settings(key,value) VALUES(?,?)", key, value).step();
}

}  // namespace offbeat
