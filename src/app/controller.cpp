#include "app/controller.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <random>

namespace offbeat {

Controller::Controller(Player& player, const Catalog& catalog)
    : clock([] { return static_cast<std::int64_t>(std::time(nullptr)); }), player_(player), catalog_(catalog) {}

float Controller::gain(const Features* f) {
    if (!f) return 1;
    constexpr float kTarget = -16, kMaxBoost = 12;  // boosting near-silence further only brings up noise
    const float wanted = std::pow(10.f, std::min(kTarget - f->loudness, kMaxBoost) / 20);
    // A boost stops 1 dB below full scale (EBU R128's -1 dBTP): the sample peak misses peaks between samples.
    return f->peak > 0 && wanted > 1 ? std::min(wanted, std::max(1.f, 1 / (f->peak * 1.122f))) : wanted;
}

float Controller::album_gain(const std::vector<std::pair<const Features*, double>>& songs) {
    Features album;
    double power = 0, seconds = 0;
    for (const auto& [f, length] : songs) {
        if (!f) continue;
        const double d = std::max(length, 1.0);
        power += d * std::pow(10.0, f->loudness / 10), seconds += d;
        album.peak = std::max(album.peak, f->peak);
    }
    if (seconds <= 0) return 1;
    album.loudness = static_cast<float>(10 * std::log10(power / seconds));  // the loudness of the album as one long song
    return gain(&album);
}

namespace {
std::string album_of(const Track* t) { return !t || t->album.empty() ? "" : t->album + '\n' + (t->album_artist.empty() ? t->artist : t->album_artist); }
}  // namespace

PlayItem Controller::item(std::size_t at) {
    const TrackId id = queue_[at].track;
    const Features* f = catalog_.features(id);
    const Track* t = catalog_.find(id);
    float g = even_ ? gain(f) : 1;
    // An album in its order keeps its own quiet and loud songs (ReplayGain's album gain).
    const std::string album = album_of(t);
    const auto same = [&](std::size_t i) { return i < queue_.size() && album_of(catalog_.find(queue_[i].track)) == album; };
    if (even_ && f && !shuffle_ && !album.empty() && (same(at - 1) || same(at + 1))) {
        std::vector<std::pair<const Features*, double>> songs;
        for (const Track& o : catalog_.now().tracks)
            if (album_of(&o) == album) songs.emplace_back(catalog_.features(o.id), o.duration);
        g = album_gain(songs);
    }
    return {++token_, t ? t->path : "", g, f ? f->audible_from : 0, f ? f->audible_to : 0};
}

double Controller::duration() const {
    if (const double d = playing_.token ? player_.duration() : 0; d > 0) return d;
    return track() ? track()->duration : 0;
}

// --- the queue ---------------------------------------------------------------------------------------------

void Controller::play(const std::vector<TrackId>& tracks, int start_at, bool all_chosen) {
    if (tracks.empty()) return;
    std::vector<Entry> queue;
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        queue.push_back(entry(tracks[i], all_chosen || static_cast<int>(i) == start_at));
        queue.back().order = i;
    }
    close(PlayEnd::skipped);
    queue_ = std::move(queue);
    if (shuffle_) {
        const auto first = start_at >= 0 ? static_cast<std::size_t>(start_at) : seed() * 2654435761u % queue_.size();
        std::rotate(queue_.begin(), queue_.begin() + static_cast<std::ptrdiff_t>(first), queue_.begin() + static_cast<std::ptrdiff_t>(first) + 1);
        index_ = 0;
        shuffle_rest();
    }
    failures_ = 0;
    start(shuffle_ ? 0 : std::max(start_at, 0), PlayEnd::skipped);
}

void Controller::handoff(const std::vector<TrackId>& tracks, int start_at, bool shuffled) {
    shuffle_ = false;
    play(tracks, start_at, false);
    shuffle_ = shuffled;  // turning it off later brings back the order it came in
    emit state_changed();
}

void Controller::radio(TrackId from) {
    std::vector<TrackId> tracks{from};
    if (const auto& r = catalog_.now().recommender)
        for (const Pick& p : r->radio({from}, 50, seed())) tracks.push_back(p.track);
    const bool shuffled = std::exchange(shuffle_, false);  // the radio's own order is the point
    play(tracks, 0, false);
    shuffle_ = shuffled;
    if (tracks.size() == 1) emit message(tr("No similar songs found yet. Radio gets better as offbeat listens to your songs."));
}

std::size_t Controller::after_queued() const {
    auto i = static_cast<std::size_t>(index_ + 1);
    while (i < queue_.size() && queue_[i].queued) ++i;
    return i;
}

void Controller::insert(std::size_t at, const std::vector<TrackId>& tracks, const QString& by) {
    if (tracks.empty()) return;
    if (index_ < 0) {
        play(tracks, 0, true);
        for (Entry& e : queue_) e.by = by;  // a party guest's song may be the first one
        return queue_changed();
    }
    std::vector<Entry> added;
    for (const TrackId t : tracks) {
        added.push_back(entry(t, true));
        added.back().queued = true;
        added.back().by = by;
        added.back().order = queue_[static_cast<std::size_t>(index_)].order;
    }
    const bool idle = !playing_.token;
    queue_.insert(queue_.begin() + static_cast<std::ptrdiff_t>(at), added.begin(), added.end());
    if (idle) return start(static_cast<int>(at), PlayEnd::stopped);  // the queue had ended
    changed();
}

void Controller::play_next(const std::vector<TrackId>& tracks) { insert(static_cast<std::size_t>(index_ + 1), tracks); }
void Controller::enqueue(const std::vector<TrackId>& tracks, const QString& by) { insert(after_queued(), tracks, by); }

void Controller::jump(int i) {
    if (i >= 0 && i < static_cast<int>(queue_.size())) start(i, PlayEnd::skipped);
}

void Controller::remove(int i) {
    if (i <= index_ || i >= static_cast<int>(queue_.size())) return;
    queue_.erase(queue_.begin() + i);
    changed();
}

void Controller::move(int from, int to) {
    const int n = static_cast<int>(queue_.size());
    if (from <= index_ || to <= index_ || from >= n || to >= n || from == to) return;
    const auto b = queue_.begin();
    queue_[static_cast<std::size_t>(from)].autoplay = false;  // the user wants it, also with autoplay off
    if (from < to) std::rotate(b + from, b + from + 1, b + to + 1);
    else std::rotate(b + to, b + from, b + from + 1);
    if (!shuffle_)  // the new places are the ones to return to after a shuffle
        for (std::size_t i = 0; i < queue_.size(); ++i) queue_[i].order = i;
    changed();
}

void Controller::clear_upcoming() {
    queue_.resize(static_cast<std::size_t>(index_ + 1));
    changed();
}

void Controller::drop_missing() {
    const auto begin = queue_.begin() + (index_ + 1);
    queue_.erase(std::remove_if(begin, queue_.end(), [&](const Entry& e) { return !catalog_.find(e.track); }), queue_.end());
    changed();
}

// Orders what follows the queued songs; autoplay's songs stay last.
void Controller::shuffle_rest() {
    const auto begin = queue_.begin() + static_cast<std::ptrdiff_t>(after_queued());
    const auto end = std::find_if(begin, queue_.end(), [](const Entry& e) { return e.autoplay; });
    if (const auto& r = catalog_.now().recommender) {
        std::vector<TrackId> ids;
        std::unordered_multimap<TrackId, Entry> by_track;
        for (auto it = begin; it != end; ++it) {
            ids.push_back(it->track);
            by_track.emplace(it->track, *it);
        }
        const std::vector<TrackId> order = r->smart_shuffle(ids, seed());
        std::vector<Entry> result;
        for (const TrackId id : order)
            if (const auto it = by_track.find(id); it != by_track.end()) {
                result.push_back(it->second);
                by_track.erase(it);
            }
        for (const auto& [id, e] : by_track) result.push_back(e);  // never lose a song
        std::copy(result.begin(), result.end(), begin);
    } else {
        std::shuffle(begin, end, std::mt19937_64(seed()));
    }
}

void Controller::set_shuffle(bool on) {
    if (on == shuffle_) return;
    shuffle_ = on;
    if (index_ >= 0) {
        if (on) {
            shuffle_rest();
        } else {
            const auto uid = queue_[static_cast<std::size_t>(index_)].uid;
            const auto end = std::find_if(queue_.begin() + index_ + 1, queue_.end(), [](const Entry& e) { return e.autoplay; });
            std::stable_sort(queue_.begin(), end, [](const Entry& a, const Entry& b) { return a.order < b.order; });
            index_ = static_cast<int>(std::find_if(queue_.begin(), queue_.end(), [&](const Entry& e) { return e.uid == uid; }) - queue_.begin());
        }
        changed();
    }
    emit state_changed();
}

void Controller::set_repeat(Repeat r) {
    repeat_ = r;
    changed();
    emit state_changed();
}

void Controller::set_autoplay(bool on) {
    autoplay_ = on;
    if (!on && index_ >= 0)
        queue_.erase(std::remove_if(queue_.begin() + index_ + 1, queue_.end(), [](const Entry& e) { return e.autoplay; }), queue_.end());
    changed();
    emit state_changed();
}

void Controller::set_even_loudness(bool on) {
    even_ = on;
    next_ = {};
    prepare_next();
}

void Controller::set_crossfade(double seconds) {
    crossfade_ = seconds;
    player_.set_crossfade(seconds);
}

void Controller::set_pause_at_end(bool on) {
    pause_at_end_ = on;
    next_ = {};
    prepare_next();
    emit state_changed();
}

// Adds songs that go with the last ones. False when there is nothing to add.
bool Controller::extend() {
    const auto& r = catalog_.now().recommender;
    if (!autoplay_ || !r || index_ < 0) return false;
    // In a small library songs have to come round again at some time.
    const std::size_t keep = std::clamp<std::size_t>(catalog_.now().tracks.size() / 2, 1, 100);
    std::vector<TrackId> recent;
    for (std::size_t i = queue_.size() - std::min(queue_.size(), keep); i < queue_.size(); ++i) recent.push_back(queue_[i].track);
    const auto picks = r->radio(recent, 10, seed());
    for (const Pick& p : picks) {
        queue_.push_back(entry(p.track, false));
        queue_.back().autoplay = true;
        queue_.back().order = queue_[queue_.size() - 2].order + 1;
    }
    return !picks.empty();
}

// --- playing -----------------------------------------------------------------------------------------------

// The index that comes after the current song, -1 for none.
int Controller::following(bool by_user) {
    if (index_ < 0) return -1;
    if (repeat_ == Repeat::one && !by_user) return index_;
    if (index_ + 1 < static_cast<int>(queue_.size())) return index_ + 1;
    if (repeat_ == Repeat::all) return 0;
    return extend() ? index_ + 1 : -1;
}

void Controller::prepare_next() {
    if (!playing_.token) return;
    const int i = pause_at_end_ ? -1 : following(false);  // no next song: it would start (or fade in) by itself
    if (i < 0) {
        player_.clear_next();
        next_ = {};
        return;
    }
    const Entry& e = queue_[static_cast<std::size_t>(i)];
    if (next_.token && next_.uid == e.uid) return;
    const PlayItem it = item(static_cast<std::size_t>(i));
    next_.token = it.token;
    next_.uid = e.uid;
    player_.set_next(it);
}

void Controller::changed() {
    prepare_next();
    emit queue_changed();
}

void Controller::begin(std::uint64_t token) {
    const Entry& e = queue_[static_cast<std::size_t>(index_)];
    playing_ = {};
    playing_.token = token;
    playing_.track = e.track;
    playing_.chosen = e.chosen;
    playing_.started_at = clock();
    next_ = {};
}

void Controller::start(int i, PlayEnd old) {
    close(old);
    index_ = i;
    const PlayItem it = item(static_cast<std::size_t>(i));
    player_.play(it);
    begin(it.token);
    changed();
    emit song_changed();
    emit state_changed();
}

// Adds what was heard since the last call.
void Controller::listen() {
    if (!playing_.token || player_.current() != playing_.token) return;
    const double p = player_.position();
    playing_.length = player_.duration();
    if (playing_.seek_to >= 0) {
        if (std::abs(p - playing_.seek_to) > 1.5 && ++playing_.seek_polls < 20) return;
        playing_.last = playing_.seek_to;
        playing_.seek_to = -1;
    }
    playing_.heard += std::max(0.0, p - playing_.last);
    playing_.last = p;
}

void Controller::close(PlayEnd end) {
    if (!playing_.token) return;
    listen();
    // The last moments, since the last poll or faded out under the next song. Bounded, because a file can end
    // long before the length its header claims.
    if (end == PlayEnd::finished) playing_.heard += std::clamp(playing_.length - playing_.last, 0.0, 1 + crossfade_);
    const Playing p = std::exchange(playing_, {});
    if (record && p.track > 0 && p.heard > 0) record({p.track, p.started_at, p.heard, end, p.chosen});
}

void Controller::end_of_queue() {
    pause_at_end_ = false;  // nothing left to wait at
    player_.stop();
    next_ = {};
    emit state_changed();
}

void Controller::toggle() {
    if (index_ < 0) return;
    if (!playing_.token) return start(index_, PlayEnd::stopped);
    if (player_.playing()) player_.pause();
    else player_.resume();
    emit state_changed();
}

void Controller::pause() {
    if (playing()) toggle();
}

void Controller::next() {
    if (const int i = following(true); i >= 0) return start(i, PlayEnd::skipped);
    close(PlayEnd::skipped);
    end_of_queue();
}

void Controller::previous() {
    if (index_ < 0) return;
    if (index_ == 0 || position() > 3) return playing_.token ? seek(0) : start(index_, PlayEnd::stopped);
    start(index_ - 1, PlayEnd::skipped);
}

void Controller::seek(double seconds) {
    if (!playing_.token) return;
    listen();
    seconds = std::clamp(seconds, 0.0, std::max(0.0, duration()));
    playing_.seek_to = seconds;
    playing_.seek_polls = 0;
    player_.seek(seconds);
    emit seeked(seconds);
}

void Controller::quit() {
    close(PlayEnd::stopped);
    player_.stop();
}

void Controller::poll() {
    listen();
    bool ended = false;
    for (const PlayerEvent& e : player_.poll()) {
        const bool is_next = next_.token && e.token == next_.token, is_current = playing_.token && e.token == playing_.token;
        switch (e.kind) {
        case PlayerEvent::started:
            failures_ = 0;
            if (!is_next) break;
            close(PlayEnd::finished);
            for (std::size_t i = 0; i < queue_.size(); ++i)
                if (queue_[i].uid == next_.uid) index_ = static_cast<int>(i);
            begin(e.token);
            if (const Features* f = catalog_.features(current()); f && crossfade_ > 0) playing_.last = f->audible_from;  // faded in there
            changed();
            emit song_changed();
            emit state_changed();
            ended = false;
            break;
        case PlayerEvent::finished:
            if (!is_current) break;
            close(PlayEnd::finished);
            ended = true;
            break;
        case PlayerEvent::failed: {
            if (!is_next && !is_current) break;
            const std::uint64_t uid = is_next ? next_.uid : queue_[static_cast<std::size_t>(index_)].uid;
            const auto it = std::find_if(queue_.begin(), queue_.end(), [&](const Entry& q) { return q.uid == uid; });
            const Track* t = it == queue_.end() ? nullptr : catalog_.find(it->track);
            emit message(tr("Skipped “%1”: %2").arg(t ? QString::fromStdString(t->title) : tr("a song"), QString::fromStdString(e.message)));
            if (is_current) {
                playing_ = {};
                ended = true;
                if (repeat_ == Repeat::one || ++failures_ >= 20) {  // do not run through a whole unplugged disk
                    end_of_queue();
                    return;
                }
            } else {
                next_ = {};
                if (it - queue_.begin() > index_) {
                    queue_.erase(it);
                    changed();
                } else {  // repeating: it stays where it is, and is tried when its turn comes
                    player_.clear_next();
                }
            }
            break;
        }
        case PlayerEvent::device_lost:
            player_.pause();
            emit message(tr("The sound device is gone. Playback is paused."));
            emit state_changed();
            break;
        }
    }
    // Over, and the player has not gone on by itself.
    if (ended && !playing_.token && !(next_.token && player_.current() == next_.token)) {
        if (const int i = following(false); i < 0) {
            end_of_queue();
        } else {
            const bool hold = std::exchange(pause_at_end_, false);
            start(i, PlayEnd::finished);
            if (hold) {
                player_.pause();
                emit state_changed();
            }
        }
    }
}

}  // namespace offbeat
