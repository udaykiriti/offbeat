#include "app/worker.h"

#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <QElapsedTimer>
#include <QHash>
#include <algorithm>
#include <ctime>
#include <filesystem>
#include <map>

#include "analysis/analysis.h"
#include "analysis/strip.h"
#include "app/lists.h"
#include "app/mpris.h"

namespace offbeat {
namespace {

constexpr unsigned kAnalysts = 2;

void be_nice(int level) {  // this thread only
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), level);
}

}  // namespace

QString fold(const QString& text) {
    QString out;
    for (const QChar c : text.normalized(QString::NormalizationForm_KD))
        if (c.category() != QChar::Mark_NonSpacing || c.script() != QChar::Script_Inherited) out += c;  // keeps Indic vowel signs
    return out.toCaseFolded();
}

void group_library(Snapshot& s) {
    QHash<QString, QString> folded;  // many songs share an album or artist name
    const auto key_of = [&](const QString& name) {
        auto it = folded.find(name);
        if (it == folded.end()) it = folded.insert(name, fold(name));
        return *it;
    };
    std::map<QString, Group> albums, artists;  // sorted by name
    for (const Track& t : s.tracks) {
        const QString artist = artist_of(t);
        if (!t.album.empty()) {
            // shortcut: without an album artist tag, an album in several folders (CD 1, CD 2) shows once per folder; merge by name if people mind
            const QString owner = t.album_artist.empty() ? to_uri(std::filesystem::path(t.path).parent_path().native()) : qs(t.album_artist);
            const QString key = key_of(qs(t.album)) + '\n' + key_of(owner);
            auto& g = albums.try_emplace(key, Group{key, qs(t.album), t.album_artist.empty() ? artist : qs(t.album_artist), {}}).first->second;
            if (t.album_artist.empty() && g.line != artist) g.line = QObject::tr("Various artists");
            g.tracks.push_back(t.id);
        }
        const QString key = key_of(artist);
        artists.try_emplace(key, Group{key, artist, {}, {}}).first->second.tracks.push_back(t.id);
    }
    s.albums.clear();
    s.artists.clear();
    for (auto& [key, g] : albums) {
        std::stable_sort(g.tracks.begin(), g.tracks.end(), [&](TrackId a, TrackId b) {
            const Track &x = s.tracks[s.index.at(a)], &y = s.tracks[s.index.at(b)];
            return std::pair(x.disc_no, x.track_no) < std::pair(y.disc_no, y.track_no);
        });
        s.albums.push_back(std::move(g));
    }
    for (auto& [key, g] : artists) {
        g.line = g.tracks.size() == 1 ? QObject::tr("1 song") : QObject::tr("%1 songs").arg(g.tracks.size());
        s.artists.push_back(std::move(g));
    }
}

std::shared_ptr<const Snapshot> make_snapshot(const Library& lib, std::int64_t now) {
    auto s = std::make_shared<Snapshot>();
    s->tracks = lib.tracks();
    s->features = lib.features();
    for (std::size_t i = 0; i < s->tracks.size(); ++i) {
        const Track& t = s->tracks[i];
        s->index.emplace(t.id, i);
        s->search.push_back(fold(QString::fromStdString(t.title + '\n' + t.artist + '\n' + t.album + '\n' + t.album_artist)));
    }
    group_library(*s);
    auto plays = lib.plays();
    s->has_history = !plays.empty();
    auto r = std::make_shared<Recommender>(s->tracks, s->features, std::move(plays), lib.liked(), now);
    const auto local = static_cast<time_t>(now);
    std::tm tm{};
    localtime_r(&local, &tm);
    const auto day = static_cast<std::uint64_t>((now + tm.tm_gmtoff) / 86400);
    s->mixes = r->daily_mixes(6, 30, day);
    s->on_repeat = r->on_repeat(20);
    s->discover = r->discover(20, day / 7);
    s->rediscover = r->rediscover(20);
    s->recommender = std::move(r);
    return s;
}

Worker::Worker(std::string db) : db_(std::move(db)), thread_([this] { run(); }) {}

Worker::~Worker() {
    {
        const std::lock_guard lock(mutex_);
        quit_ = cancel_scan_ = cancel_analysis_ = true;
    }
    wake_.notify_one();
    thread_.join();
}

void Worker::scan(std::vector<std::string> folders) {
    {
        const std::lock_guard lock(mutex_);
        folders_ = std::move(folders);
        scan_ = cancel_scan_ = true;  // an older scan may have the wrong folders
    }
    wake_.notify_one();
}

void Worker::refresh() {
    {
        const std::lock_guard lock(mutex_);
        refresh_ = true;
    }
    wake_.notify_one();
}

void Worker::stop_analysis() {
    cancel_analysis_ = true;
    for (auto& t : analysts_) t.join();
    analysts_.clear();
    cancel_analysis_ = quit_.load();
}

void Worker::run() {
    be_nice(5);
    try {
        const Library lib(db_);
        Library scanner(db_);
        while (true) {
            bool scan = false, analyse = false;
            std::vector<std::string> folders;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return quit_ || scan_ || refresh_; });
                if (quit_) break;
                scan = std::exchange(scan_, false);
                refresh_ = false;
                analyse = std::exchange(analyse_, false) || scan;
                folders = folders_;
                cancel_scan_ = false;
            }
            if (scan) {
                stop_analysis();  // it must not store results for a file that the scan finds changed
                post([this] { emit scanning(0, 0); });
                QElapsedTimer since;
                since.start();
                auto result = scanner.scan(folders, [&](int done, int total) {
                    if (done < total && since.elapsed() < 100) return;
                    since.restart();
                    post([this, done, total] { emit scanning(done, total); });
                }, &cancel_scan_);
                if (quit_) break;
                post([this, result = std::move(result)] { emit scanned(result); });
            }
            post([this, s = make_snapshot(lib, std::time(nullptr))] { emit ready(s); });
            if (analyse) {
                stop_analysis();
                analyse_all(scanner);
            }
        }
    } catch (const std::exception& e) {
        post([this, text = QString::fromUtf8(e.what())] { emit failed(text); });
    }
    stop_analysis();
}

void Worker::analyse_all(Library& lib) {
    todo_ = lib.unanalysed();
    strips_ = lib.unstriped();  // songs analysed before there were strips: only the strip, quietly, after the rest
    taken_ = done_ = strips_taken_ = 0;
    if (todo_.empty() && strips_.empty()) return;
    const int total = static_cast<int>(todo_.size());
    if (total) post([this, total] { emit analysing(0, total); });
    for (unsigned i = 0; i < kAnalysts; ++i)
        analysts_.emplace_back([this, total] {
            be_nice(19);
            try {
                Library own(db_);
                for (std::size_t n; !cancel_analysis_ && (n = taken_++) < todo_.size();) {
                    const Track& t = todo_[n];
                    std::string error, strip;
                    const auto f = analyse(t.path, &error, &cancel_analysis_, &strip);
                    if (cancel_analysis_) return;
                    if (f) {
                        own.set_features(t.id, *f);
                        own.set_strip(t.id, strip);
                    } else if (::access(t.path.c_str(), R_OK) == 0 && error.find("not installed") == std::string::npos) {
                        own.set_analysis_failed(t.id, error);  // a missing disk or ffmpeg can come back without the file changing
                    }
                    const int done = static_cast<int>(++done_);
                    post([this, done, total] { emit analysing(done, total); });
                    if (done == total || done % 100 == 0) refresh();
                }
                for (std::size_t n; !cancel_analysis_ && (n = strips_taken_++) < strips_.size();) {
                    const Track& t = strips_[n];
                    const std::string strip = colour_strip(t.path, &cancel_analysis_);
                    if (cancel_analysis_) return;
                    // An unreadable file gets an empty strip and is not tried again until it changes, unless only its disk is gone.
                    if (!strip.empty() || ::access(t.path.c_str(), R_OK) == 0) own.set_strip(t.id, strip);
                }
            } catch (const std::exception& e) {
                post([this, text = QString::fromUtf8(e.what())] { emit failed(text); });
            }
        });
}

}  // namespace offbeat
