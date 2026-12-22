// What the interface knows about the library: a snapshot made by the worker, plus files opened from outside it.
#pragma once
#include <QString>
#include <memory>
#include <unordered_map>
#include <vector>

#include "core/types.h"
#include "recommend/recommend.h"

namespace offbeat {

struct Group {  // an album or artist
    QString key, name, line;
    std::vector<TrackId> tracks;
};

struct Snapshot {
    std::vector<Track> tracks;       // in library order
    std::vector<QString> search;     // per track: title, artist, album, folded for searching
    std::unordered_map<TrackId, std::size_t> index;
    std::unordered_map<TrackId, Features> features;
    std::vector<Group> albums, artists;  // by name, made with the snapshot so that the window does not wait
    bool has_history = false;
    std::shared_ptr<const Recommender> recommender;
    std::vector<Mix> mixes;
    std::vector<Pick> on_repeat, discover, rediscover;
};

// Case and accents do not matter in a search.
QString fold(const QString& text);

class Catalog {
public:
    const Snapshot& now() const { return *now_; }
    void set(std::shared_ptr<const Snapshot> s) { now_ = std::move(s); }

    // A file that is not in the library gets a negative id; its plays are not recorded.
    TrackId add_guest(Track t) {
        t.id = -static_cast<TrackId>(guests_.size()) - 1;
        guests_.emplace(t.id, t);
        return t.id;
    }
    void keep(const Track& t) { guests_.insert_or_assign(t.id, t); }  // still playing, but gone from the library

    const Track* find(TrackId id) const {
        if (const auto it = now_->index.find(id); it != now_->index.end()) return &now_->tracks[it->second];
        const auto it = guests_.find(id);
        return it == guests_.end() ? nullptr : &it->second;
    }
    const Features* features(TrackId id) const {
        const auto it = now_->features.find(id);
        return it == now_->features.end() ? nullptr : &it->second;
    }

private:
    std::shared_ptr<const Snapshot> now_ = std::make_shared<Snapshot>();
    std::unordered_map<TrackId, Track> guests_;
};

}  // namespace offbeat
