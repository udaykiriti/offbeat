#include "library/library.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <ctime>
#include <random>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <stdexcept>

#include <sqlite3.h>

#include "wav.h"

namespace fs = std::filesystem;
using namespace offbeat;

namespace {

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

TrackId by_title(const Library& lib, const std::string& title) {
    for (const auto& t : lib.tracks())
        if (t.title == title) return t.id;
    return 0;
}

template <class F>
bool throws(F f) {
    try {
        f();
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

void expect(const ScanResult& r, int added, int updated, int missing, int unchanged, std::size_t problems = 0) {
    if (r.added != added || r.updated != updated || r.missing != missing || r.unchanged != unchanged || r.problems.size() != problems) {
        std::printf("added %d updated %d missing %d unchanged %d\n", r.added, r.updated, r.missing, r.unchanged);
        for (const auto& p : r.problems) std::printf("  %s\n", p.c_str());
        assert(!"unexpected scan result");
    }
}

void test_scan(const fs::path& dir) {
    const fs::path music = dir / "music", disk = dir / "disk";
    fs::create_directories(music / "a");
    fs::create_directories(disk);
    write_wav(music / "a/1.wav", "One", "Alpha", "First");
    write_wav(music / "a/2.wav", "Two", "Alpha", "First");
    write_wav(music / "plain.wav", "", "", "");
    write_wav(disk / "d.wav", "Disk", "Delta", "Drive");
    write_wav(music / "caf\xE9.wav", "", "Latin", "");        // a Latin-1 file name
    write_wav(music / "tag.wav", "B\xFF\x01s", "Alpha", "Z");  // a tag that is not UTF-8
    std::ofstream(music / "broken.mp3") << "this is no music";
    std::ofstream(music / "empty.flac");
    std::ofstream(music / "notes.txt") << "not looked at";
    std::ofstream(music / "a/cover.JPG") << "jpeg";
    fs::create_directory_symlink(music, music / "a/loop");
    fs::create_symlink(music / "a/1.wav", music / "0 link.wav");  // the same file again
    const std::string before = slurp(music / "a/1.wav");
    const std::vector<std::string> folders{music.string() + "/", disk.string()};

    Library lib((dir / "scan.db").string());
    int last = -1, total = -1;
    expect(lib.scan(folders, [&](int d, int t) { assert(d >= last); last = d; total = t; }), 6, 0, 0, 0, 2);
    assert(last == 8 && total == 8);
    expect(lib.scan(folders), 0, 0, 0, 6, 2);
    const auto all = lib.tracks();
    assert(all.size() == 6 && all[0].title == "plain" && all[1].title == "One" && all[2].title == "Two");
    assert(all[1].artist == "Alpha" && all[1].album == "First" && all[1].path == music / "a/1.wav" && std::abs(all[1].duration - 1) < .01);
    const TrackId latin = by_title(lib, "caf\xC3\xA9");
    assert(latin && fs::exists(lib.track(latin)->path));
    assert(slurp(music / "a/1.wav") == before);
    const auto art = cover_art(music / "a/1.wav");
    assert(std::string(art.begin(), art.end()) == "jpeg" && cover_art(music / "plain.wav").empty());

    // a replaced file keeps its id, gets its new duration and is analysed again
    const TrackId one = by_title(lib, "One"), two = by_title(lib, "Two");
    Features f;
    f.bpm = 120;
    f.timbre[25] = 2.5f;
    f.audible_to = 0.9;
    lib.set_features(one, f);
    lib.set_features(two, f);
    assert(lib.features().size() == 2 && lib.unanalysed().size() == 4);
    const Features back = lib.features().at(one);
    assert(back.bpm == 120 && back.key == -1 && back.timbre[25] == 2.5f && back.audible_to == 0.9);
    write_wav(music / "a/1.wav", "One again", "Alpha", "First", 2);
    expect(lib.scan(folders), 0, 1, 0, 5, 2);
    assert(by_title(lib, "One again") == one && std::abs(lib.track(one)->duration - 2) < .01);
    assert(lib.features().size() == 1 && lib.unanalysed().size() == 5);

    // a failed analysis is not retried until the file changes
    lib.set_analysis_failed(latin, "noise");
    assert(lib.unanalysed().size() == 4 && !lib.features().contains(latin));
    write_wav(music / "caf\xE9.wav", "", "Latin", "", 1.5);
    expect(lib.scan(folders), 0, 1, 0, 5, 2);
    assert(lib.unanalysed().size() == 5);

    // vanish and return
    lib.set_liked(two, true);
    fs::rename(music / "a/2.wav", dir / "away.wav");
    expect(lib.scan(folders), 0, 0, 1, 5, 2);
    assert(!by_title(lib, "Two") && lib.track(two));
    fs::rename(dir / "away.wav", music / "a/2.wav");
    expect(lib.scan(folders), 1, 0, 0, 5, 2);
    assert(by_title(lib, "Two") == two && lib.liked().contains(two) && lib.features().contains(two));

    // a move keeps the id and the analysis
    fs::create_directory(music / "b");
    fs::rename(music / "a/2.wav", music / "b/new name.wav");
    expect(lib.scan(folders), 0, 1, 0, 5, 2);
    assert(lib.track(two)->path == music / "b/new name.wav" && lib.features().contains(two) && lib.tracks().size() == 6);

    // two hidden songs look the same: no guess
    write_wav(music / "t1.wav", "Twin", "", "");
    write_wav(music / "t2.wav", "Twin", "", "");
    expect(lib.scan(folders), 2, 0, 0, 6, 2);
    fs::remove(music / "t1.wav");
    fs::rename(music / "t2.wav", music / "t3.wav");
    expect(lib.scan(folders), 1, 0, 2, 6, 2);
    fs::remove(music / "t3.wav");
    expect(lib.scan(folders), 0, 0, 1, 6, 2);

    // an unplugged disk hides nothing, a folder taken out of the list does
    fs::rename(disk, dir / "unplugged");
    expect(lib.scan(folders), 0, 0, 0, 5, 2);
    assert(by_title(lib, "Disk"));
    fs::rename(dir / "unplugged", disk);
    expect(lib.scan({music}), 0, 0, 1, 5, 2);
    expect(lib.scan(folders), 1, 0, 0, 5, 2);
    if (geteuid() != 0) {  // nor does a folder that cannot be read
        chmod((music / "a").c_str(), 0);
        expect(lib.scan(folders), 0, 0, 0, 5, 2);
        chmod((music / "a").c_str(), 0755);
    }

    // a song that breaks is hidden, and back when repaired
    std::ofstream(music / "plain.wav", std::ios::trunc) << "oops";
    expect(lib.scan(folders), 0, 0, 1, 5, 3);
    expect(lib.scan(folders), 0, 0, 0, 5, 3);
    write_wav(music / "plain.wav", "", "", "");
    expect(lib.scan(folders), 1, 0, 0, 5, 2);

    // cancelled while looking for files: nothing is hidden; while reading: the rest follows next time
    fs::remove(music / "plain.wav");
    std::atomic<bool> cancel = true;
    expect(lib.scan(folders, {}, &cancel), 0, 0, 0, 0);
    assert(lib.tracks().size() == 6);
    write_wav(music / "c1.wav", "C1", "", "");
    write_wav(music / "c2.wav", "C2", "", "");
    cancel = false;
    expect(lib.scan(folders, [&](int, int) { cancel = true; }, &cancel), 0, 0, 1, 5);
    expect(lib.scan(folders), 2, 0, 0, 5, 2);
}

void test_playlists(const fs::path& dir) {
    const fs::path music = dir / "lists";
    fs::create_directory(music);
    for (const char* n : {"A", "B", "C", "D"}) write_wav(music / (std::string(n) + ".wav"), n, "", "");
    write_wav(music / "line\nbreak 100%.wav", "E\nE", "Some, One", "");
    Library lib(":memory:");
    expect(lib.scan({music}), 5, 0, 0, 0);
    const TrackId a = by_title(lib, "A"), b = by_title(lib, "B"), c = by_title(lib, "C"), d = by_title(lib, "D"), e = by_title(lib, "E E");
    assert(a && b && c && d && e);
    const auto p = lib.create_playlist("zed"), q = lib.create_playlist("Abc");
    lib.set_playlist_tracks(p, {c, a, b, a});
    const auto all = lib.playlists();
    assert(all.size() == 2 && all[0].name == "Abc" && all[0].tracks.empty() && (all[1].tracks == std::vector{c, a, b, a}));

    // a hidden song is left out, survives an edit, and returns
    fs::rename(music / "A.wav", dir / "A.away");
    lib.scan({music});
    assert((lib.playlists()[1].tracks == std::vector{c, b}));
    lib.set_playlist_tracks(p, {b, c, d});
    assert((lib.playlists()[1].tracks == std::vector{b, c, d}));
    fs::rename(dir / "A.away", music / "A.wav");
    lib.scan({music});
    assert((lib.playlists()[1].tracks == std::vector{b, c, d, a, a}));

    lib.set_playlist_tracks(p, {d, e, a, d});
    const std::string m3u = dir / "out.m3u8";
    lib.export_m3u(m3u, p);
    assert(lib.import_m3u(m3u, q) == 0);
    assert((lib.playlists()[0].tracks == std::vector{d, e, a, d}));
    std::ofstream(music / "in.m3u") << "\xEF\xBB\xBF" "A.wav\r\n#comment\r\n\r\n..\\lists\\B.wav\r\nnope.wav\r\nfile://" << music.string() << "/%43.wav";
    assert(lib.import_m3u(music / "in.m3u", q) == 1);
    assert((lib.playlists()[0].tracks == std::vector{d, e, a, d, a, b, c}));
    assert(throws([&] { lib.export_m3u(music / "B.wav", p); }) && slurp(music / "B.wav").starts_with("RIFF"));
    assert(throws([&] { lib.export_m3u("/nonexistent/x.m3u", p); }) && throws([&] { lib.import_m3u("/nonexistent/x.m3u", p); }));

    lib.rename_playlist(q, "it's; DROP TABLE tracks");
    assert(lib.playlists()[0].name == "it's; DROP TABLE tracks");
    const std::string image("\xff\0picture", 9);
    lib.set_playlist_image(q, "older");
    lib.set_playlist_image(q, image);
    assert(lib.playlist_image(q) == image && lib.playlist_image(p).empty());
    lib.set_playlist_image(p, image);
    lib.set_playlist_image(p, "");
    assert(lib.playlist_image(p).empty());
    lib.delete_playlist(q);
    assert(lib.playlist_image(q).empty());
    assert(lib.playlists().size() == 1 && lib.tracks().size() == 5);
}

void test_history(const fs::path& dir) {
    const std::string db = dir / "history.db";
    TrackId a = 0;
    {
        Library lib(db), other(db);  // as two threads would
        lib.scan({dir / "lists"});
        a = by_title(other, "A");
        lib.add_play({a, 200, 12.5, PlayEnd::skipped, true});
        other.add_play({a, 100, 60, PlayEnd::finished, false});
        lib.set_liked(a, true);
        lib.set_liked(a, true);
        assert(other.liked().size() == 1);
        lib.set_setting("k", "1");
        lib.set_setting("k", "2");
        assert(throws([&] { lib.add_play({999, 0, 0, PlayEnd::stopped, false}); }));
    }
    Library lib(db);
    const auto plays = lib.plays();
    assert(plays.size() == 2 && plays[0].started_at == 100 && plays[0].end == PlayEnd::finished && !plays[0].chosen);
    assert(plays[1].track == a && plays[1].seconds == 12.5 && plays[1].end == PlayEnd::skipped && plays[1].chosen);
    lib.set_liked(a, false);
    assert(lib.liked().empty() && lib.setting("k") == "2" && lib.setting("none", "x") == "x");
}

// What ffmpeg can write, with tags, read back through TagLib.
void test_formats(const fs::path& dir) {
    if (std::system("ffmpeg -version >/dev/null 2>&1") != 0) {
        std::puts("SKIPPED: opus, m4a, wma, wv and aiff, because ffmpeg is not installed");
        return;
    }
    const fs::path music = dir / "formats";
    fs::create_directory(music);
    const std::string tone = "ffmpeg -v error -y -f lavfi -i sine=440:duration=3 ", to = " '" + music.string() + "/";
    const std::string tags = "-metadata title=Tone -metadata artist=Maker -metadata album=Formats -metadata track=4 ";
    const std::string cover = "-f lavfi -i color=red:size=64x64:duration=1 -map 0 -map 1 -frames:v 1 -c:v png -disposition:v attached_pic ";
    int made = 0;
    for (const char* f : {"-c:a libopus a.opus", "-c:a aac a.M4A", "-c:a wmav2 a.wma", "-c:a wavpack a.wv", "-write_id3v2 1 a.aiff", "-c:a flac a.flac"}) {
        const std::string spec = f, file = spec.substr(spec.rfind(' ') + 1);
        if (std::system((tone + tags + spec.substr(0, spec.rfind(' ')) + to + file + "'").c_str()) == 0) ++made;
        else std::printf("SKIPPED: this ffmpeg cannot write %s\n", file.c_str());
    }
    std::ofstream(music / "video.mp4") << "not music";
    Library lib(":memory:");
    expect(lib.scan({music}), made, 0, 0, 0);
    for (const Track& t : lib.tracks()) {
        const bool ok = t.title == "Tone" && t.artist == "Maker" && t.album == "Formats" && t.track_no == 4 && std::abs(t.duration - 3) < 0.15;
        if (!ok) std::printf("%s: %s, %s, %s, %d, %f\n", t.path.c_str(), t.title.c_str(), t.artist.c_str(), t.album.c_str(), t.track_no, t.duration);
        assert(ok);
    }
    for (const char* file : {"cover.mp3", "cover.m4a", "cover.flac"})  // ffmpeg writes no pictures into the other kinds
        if (std::system((tone + cover + to + file + "'").c_str()) == 0) {
            const auto art = cover_art(music / file);
            assert(art.size() > 8 && art[1] == 'P' && art[2] == 'N' && art[3] == 'G');
        }
}

void test_migration(const fs::path& dir) {
    const std::string db = dir / "v1.db";
    sqlite3* raw = nullptr;
    sqlite3_open(db.c_str(), &raw);
    // Version 1 written out, so that a change to a released step is noticed.
    const int rc = sqlite3_exec(raw, R"(
        CREATE TABLE tracks(id INTEGER PRIMARY KEY AUTOINCREMENT, path BLOB NOT NULL UNIQUE, size INTEGER NOT NULL, mtime INTEGER NOT NULL,
            hidden INTEGER NOT NULL DEFAULT 0, title TEXT NOT NULL, artist TEXT NOT NULL, album TEXT NOT NULL, album_artist TEXT NOT NULL,
            genre TEXT NOT NULL, track_no INTEGER NOT NULL, disc_no INTEGER NOT NULL, year INTEGER NOT NULL, duration REAL NOT NULL,
            added_at INTEGER NOT NULL);
        CREATE TABLE plays(id INTEGER PRIMARY KEY, track INTEGER NOT NULL REFERENCES tracks(id), started_at INTEGER NOT NULL,
            seconds REAL NOT NULL, end INTEGER NOT NULL, chosen INTEGER NOT NULL);
        CREATE TABLE liked(track INTEGER PRIMARY KEY REFERENCES tracks(id));
        CREATE TABLE playlists(id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL);
        CREATE TABLE playlist_tracks(playlist INTEGER NOT NULL REFERENCES playlists(id) ON DELETE CASCADE, pos INTEGER NOT NULL,
            track INTEGER NOT NULL REFERENCES tracks(id), PRIMARY KEY(playlist, pos)) WITHOUT ROWID;
        CREATE TABLE settings(key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;
        INSERT INTO tracks VALUES(7, CAST('/m/old.mp3' AS BLOB), 5, 6, 0, 'Old', 'Singer', '', '', '', 0, 0, 0, 9.5, 1);
        INSERT INTO plays VALUES(1, 7, 50, 9, 0, 1);
        INSERT INTO liked VALUES(7);
        PRAGMA user_version=1)", nullptr, nullptr, nullptr);
    assert(rc == SQLITE_OK);
    sqlite3_close(raw);
    {
        Library lib(db);
        assert(lib.tracks().size() == 1 && lib.tracks()[0].title == "Old" && lib.plays().size() == 1 && lib.liked().contains(7));
        lib.set_features(7, {});
    }
    assert(Library(db).features().size() == 1);
    sqlite3_open(db.c_str(), &raw);
    sqlite3_exec(raw, "PRAGMA user_version=99", nullptr, nullptr, nullptr);
    sqlite3_close(raw);
    assert(throws([&] { Library newer(db); }));
}

// Colour strips: stored and read back as they were, asked for only for analysed songs, forgotten when the file changes.
void test_strips(const fs::path& dir) {
    const fs::path music = dir / "strips";
    fs::create_directories(music);
    write_wav(music / "a.wav", "A", "", "");
    write_wav(music / "b.wav", "B", "", "");
    const std::string db = dir / "strips.db";
    Library lib(db);
    lib.scan({music});
    const TrackId a = by_title(lib, "A"), b = by_title(lib, "B");
    assert(lib.unstriped().empty() && lib.strip(a).empty());  // not analysed yet: the analysis makes the strip
    lib.set_features(a, {});
    lib.set_features(b, {});
    lib.set_analysis_failed(b, "broken");
    assert(lib.unstriped().size() == 1 && lib.unstriped()[0].id == a);
    std::string rgb;
    for (int i = 0; i < 512 * 3; ++i) rgb += static_cast<char>(i * 7);  // every byte value, zeros too
    lib.set_strip(a, rgb);
    assert(lib.strip(a) == rgb && Library(db).strip(a) == rgb && lib.unstriped().empty());
    lib.set_strip(a, {});  // could not be made: not asked for again
    assert(lib.strip(a).empty() && lib.unstriped().empty());
    lib.set_strip(a, rgb);
    write_wav(music / "a.wav", "A", "", "", 2);  // another size: changed
    lib.scan({music});
    assert(lib.strip(a).empty());
}

// A large folder: every song comes in with its own tags, progress only goes up, and a cancel keeps what was read.
void test_many(const fs::path& dir) {
    const fs::path music = dir / "many";
    fs::create_directories(music);
    constexpr int kSongs = 150;  // more than two rounds
    for (int i = 0; i < kSongs; ++i) write_wav(music / (std::to_string(i) + ".wav"), "T" + std::to_string(i), "A" + std::to_string(i % 7), "");
    Library lib(":memory:");
    int last = -1, total = 0;
    expect(lib.scan({music}, [&](int d, int t) { assert(d >= last); last = d; total = t; }), kSongs, 0, 0, 0);
    assert(last == kSongs && total == kSongs);
    const auto tracks = lib.tracks();
    assert(tracks.size() == static_cast<std::size_t>(kSongs));
    for (const Track& t : tracks) {
        const int i = std::stoi(fs::path(t.path).stem().string());
        assert(t.title == "T" + std::to_string(i) && t.artist == "A" + std::to_string(i % 7));
    }
    // cancelled in the middle: the songs read so far are kept, the rest follow next time
    for (int i = kSongs; i < 2 * kSongs; ++i) write_wav(music / (std::to_string(i) + ".wav"), "T" + std::to_string(i), "", "");
    std::atomic<bool> cancel = false;
    const ScanResult r = lib.scan({music}, [&](int d, int) { if (d >= kSongs + 70) cancel = true; }, &cancel);
    assert(r.added >= 70 && r.added < kSongs && r.unchanged == kSongs);
    expect(lib.scan({music}), kSongs - r.added, 0, 0, kSongs + r.added);
    assert(lib.tracks().size() == static_cast<std::size_t>(2 * kSongs));
}

std::int64_t at(int y, int m, int d, int h, int min) {  // local time
    std::tm tm{};
    tm.tm_year = y - 1900, tm.tm_mon = m - 1, tm.tm_mday = d, tm.tm_hour = h, tm.tm_min = min, tm.tm_isdst = -1;
    return std::mktime(&tm);
}

void test_year(const fs::path& dir) {
    setenv("TZ", "Europe/Berlin", 1);  // summer time from 2:00 on 30 March 2025: that day has 23 hours
    tzset();
    const fs::path music = dir / "year";
    fs::create_directories(music);
    for (const auto& [title, artist] : {std::pair{"Short", "Skipper"}, {"Long", "Longa"}, {"Rise", "Riser"}, {"Steady", "Old"}, {"Daily", "Riser"}})
        write_wav(music / (std::string(title) + ".wav"), title, artist, std::string(title) + " album");
    Library lib(":memory:");
    lib.scan({music});
    const TrackId shorty = by_title(lib, "Short"), longer = by_title(lib, "Long"), rise = by_title(lib, "Rise"), steady = by_title(lib, "Steady"),
                  daily = by_title(lib, "Daily");
    assert(lib.play_years().empty());
    const auto play = [&](TrackId t, std::int64_t when, double seconds, PlayEnd end = PlayEnd::finished) { lib.add_play({t, when, seconds, end, true}); };
    for (int i = 0; i < 10; ++i) play(shorty, at(2025, 3, 1, 9, i), 10, PlayEnd::skipped);  // many plays, little time
    play(longer, at(2025, 3, 29, 23, 30), 300);
    play(longer, at(2025, 3, 31, 0, 30), 300);
    play(rise, at(2025, 2, 10, 12, 0), 200);
    for (int h = 10; h < 14; ++h) play(rise, at(2025, 10, 10, h, 0), 200);
    for (int h = 10; h < 12; ++h) play(rise, at(2025, 10, 20, h, 0), 200);
    play(steady, at(2022, 6, 1, 12, 0), 60);  // an old friend
    for (int d = 1; d <= 9; d += 2) play(steady, at(2025, 4, d, 12, 0), 60);
    for (int d = 1; d <= 11; d += 2) play(steady, at(2025, 8, d, 12, 0), 60);
    for (const auto& [m, d] : {std::pair{1, 30}, {1, 31}, {2, 1}, {2, 2}}) play(daily, at(2025, m, d, 12, 0), 30);  // across a month
    play(daily, at(2025, 3, 30, 0, 30), 30);   // the short day, before and after the clock change
    play(daily, at(2025, 3, 30, 23, 30), 30);
    play(daily, at(2025, 12, 31, 23, 30), 30);  // the year ends at local midnight, 23:00 UTC
    play(daily, at(2026, 1, 1, 0, 30), 30);

    assert((lib.play_years() == std::vector<int>{2026, 2025, 2022}));
    const YearStats y = lib.year_stats(2025);
    assert(y.year == 2025 && y.seconds == 2970 && y.songs == 5 && y.artists == 4 && y.new_artists == 3);
    // by time heard, not by plays: Short has the most plays and comes last
    assert(y.top_songs.size() == 5 && y.top_songs[0].track == rise && y.top_songs[1].track == steady && y.top_songs[2].track == longer);
    assert(y.top_songs[4].track == shorty && y.top_songs[4].plays == 0 && y.top_songs[2].plays == 2 && y.top_songs[0].line == "Riser");
    assert(y.top_artists[0].name == "Riser" && y.top_artists[0].seconds == 1610 && y.top_artists[0].track == rise);
    assert(y.top_albums.size() == 5 && y.top_albums[0].name == "Rise album" && y.top_albums[0].line == "Riser");
    // 30 January to 2 February; 29 to 31 March, over the clock change, is three
    std::tm from{};
    const auto from_t = static_cast<time_t>(y.streak_from);
    localtime_r(&from_t, &from);
    assert(y.streak == 4 && from.tm_mon == 0 && from.tm_mday == 30);
    // local hours: 23:30 on the short day is 21:30 UTC, and still the 23rd hour
    assert(y.hours[23] == 360 && y.hours[0] == 330 && y.hours[12] == 4 * 30 + 11 * 60 + 200 + 200);
    assert(y.months[0] == 60 && y.months[11] == 30 && y.months[9] == 1200);
    assert(y.replayed.track == rise && y.replayed.plays == 4 && y.replayed_on == at(2025, 10, 10, 10, 0));
    assert(y.fell_for.track == rise && y.fell_for.plays == 6 && y.fell_before == 1);  // Steady rose by 1 only
    assert(y.energy == -1 && y.bpm == 0);  // nothing analysed: nothing said

    const YearStats next = lib.year_stats(2026), none = lib.year_stats(2023);
    assert(next.seconds == 30 && next.songs == 1 && next.new_artists == 0 && next.streak == 1 && next.replayed.track == 0);
    assert(none.seconds == 0 && none.top_songs.empty() && none.top_artists.empty() && none.streak == 0 && none.fell_for.track == 0);

    Features f;
    f.energy = 0.8F, f.bpm = 128, f.bpm_confidence = 0.9F;
    for (const TrackId t : {rise, steady, longer}) lib.set_features(t, f);
    const YearStats sound = lib.year_stats(2025);
    assert(std::abs(sound.energy - 0.8) < 1e-6 && std::abs(sound.bpm - 128) < 1e-3);
    unsetenv("TZ");
    tzset();
}

// 100 000 plays of 3000 songs in one year: the year's numbers in well under 300 ms.
void test_year_speed(const fs::path& dir) {
    const std::string db = dir / "big.db";
    Library lib(db);
    sqlite3* raw = nullptr;
    assert(sqlite3_open(db.c_str(), &raw) == SQLITE_OK);
    sqlite3_exec(raw, "BEGIN", nullptr, nullptr, nullptr);
    std::mt19937 random(3);
    sqlite3_stmt* s = nullptr;
    sqlite3_prepare_v2(raw, "INSERT INTO tracks(path,size,mtime,title,artist,album,album_artist,genre,track_no,disc_no,year,duration,added_at) "
                            "VALUES(?,1,1,?,?,?,'','',0,0,0,200,0)", -1, &s, nullptr);
    for (int i = 0; i < 3000; ++i) {
        const std::string path = "/m/" + std::to_string(i), title = "Song " + std::to_string(i), artist = "Artist " + std::to_string(i % 400),
                          album = "Album " + std::to_string(i % 500);
        sqlite3_bind_text(s, 1, path.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, title.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 3, artist.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 4, album.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(s);
        sqlite3_reset(s);
    }
    sqlite3_finalize(s);
    sqlite3_exec(raw, "INSERT INTO analysis(track,version,energy,bpm,bpm_confidence) SELECT id,1,(id%10)/10.0,90+id%60,0.8 FROM tracks WHERE id%3>0",
                 nullptr, nullptr, nullptr);
    sqlite3_prepare_v2(raw, "INSERT INTO plays(track,started_at,seconds,end,chosen) VALUES(?,?,?,?,1)", -1, &s, nullptr);
    const std::int64_t start = at(2025, 1, 1, 0, 0), span = at(2026, 1, 1, 0, 0) - start;
    for (int i = 0; i < 100000; ++i) {
        sqlite3_bind_int64(s, 1, 1 + static_cast<int>(random() % 3000));
        sqlite3_bind_int64(s, 2, start + static_cast<std::int64_t>(random() % static_cast<unsigned>(span)));
        sqlite3_bind_double(s, 3, 5 + random() % 300);
        sqlite3_bind_int(s, 4, static_cast<int>(random() % 3));
        sqlite3_step(s);
        sqlite3_reset(s);
    }
    sqlite3_finalize(s);
    assert(sqlite3_exec(raw, "COMMIT", nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(raw);
    const auto t0 = std::chrono::steady_clock::now();
    const auto years = lib.play_years();
    const YearStats y = lib.year_stats(2025);
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("year in music: 100000 plays in %.1f ms\n", ms);
    std::fflush(stdout);
    assert((years == std::vector<int>{2025}) && y.songs == 3000 && y.artists == 400 && y.top_songs.size() == 5 && y.energy > 0 && y.bpm > 0);
    assert(ms < 1000);  // about 125 ms here; room for slow CI machines
}

}  // namespace

int main() {
    char name[] = "/tmp/offbeat-library-XXXXXX";
    const fs::path dir = mkdtemp(name);
    test_scan(dir);
    test_many(dir);
    test_playlists(dir);
    test_history(dir);
    test_formats(dir);
    test_migration(dir);
    test_strips(dir);
    test_year(dir);
    test_year_speed(dir);
    fs::remove_all(dir);
    std::puts("library ok");
}
