// The queue and what happens at the end of each song. No widgets, so that it can be tested.
#pragma once
#include <QObject>
#include <cstdint>
#include <functional>
#include <vector>

#include "app/catalog.h"
#include "player/player.h"

namespace offbeat {

class Controller : public QObject {
    Q_OBJECT
public:
    enum class Repeat { off, all, one };
    struct Entry {
        std::uint64_t uid = 0;
        TrackId track = 0;
        bool chosen = false;    // by the user, see Play::chosen
        bool queued = false;    // "play next" or "add to queue": stays in front when shuffling
        bool autoplay = false;  // added when the queue ran out
        std::size_t order = 0;  // place before shuffling
        QString by = {};        // the party guest who added it
    };

    Controller(Player& player, const Catalog& catalog);

    std::function<void(const Play&)> record;  // called once for each play that ended
    std::function<std::int64_t()> clock;      // unix seconds

    // Replaces the queue. start < 0: from the beginning, or anywhere when shuffling. The song at `start` counts
    // as chosen; the others only if `all_chosen` (an album or playlist, not a mix).
    void play(const std::vector<TrackId>& tracks, int start, bool all_chosen);
    void radio(TrackId from);
    // Another device's queue, in its own order: `shuffled` only says whether it was shuffled there.
    void handoff(const std::vector<TrackId>& tracks, int start, bool shuffled);
    void play_next(const std::vector<TrackId>& tracks);
    void enqueue(const std::vector<TrackId>& tracks, const QString& by = {});  // after earlier queued songs, before the rest of the album
    void jump(int index);
    void remove(int index);                            // upcoming songs only, as for move()
    void move(int from, int to);
    void clear_upcoming();
    void drop_missing();                               // after the library has changed

    void toggle();
    void pause();
    void next();
    void previous();
    void seek(double seconds);
    void quit();                                       // records the current song as stopped

    void set_repeat(Repeat r);
    void set_shuffle(bool on);
    void set_autoplay(bool on);
    void set_even_loudness(bool on);                   // from the next song on
    void set_crossfade(double seconds);
    void set_pause_at_end(bool on);                    // once: the current song ends paused, the next one waits at its start

    void poll();                                       // call every 100 ms or so

    const std::vector<Entry>& queue() const { return queue_; }
    int index() const { return index_; }               // -1 = nothing yet
    TrackId current() const { return index_ < 0 ? 0 : queue_[static_cast<std::size_t>(index_)].track; }
    const Track* track() const { return catalog_.find(current()); }
    bool playing() const { return playing_.token != 0 && player_.playing(); }
    bool loaded() const { return playing_.token != 0; }  // playing or paused
    double position() const { return playing_.token ? player_.position() : 0; }
    double duration() const;
    Repeat repeat() const { return repeat_; }
    bool shuffle() const { return shuffle_; }
    bool autoplay() const { return autoplay_; }
    bool pause_at_end() const { return pause_at_end_; }

    // Brings a song to about -16 LUFS without clipping.
    static float gain(const Features* f);
    // The same for an album as a whole, from each song's loudness and length in seconds.
    static float album_gain(const std::vector<std::pair<const Features*, double>>& songs);

signals:
    void song_changed();
    void state_changed();  // playing, paused, repeat, shuffle, autoplay
    void queue_changed();
    void seeked(double seconds);
    void message(const QString& text);

private:
    struct Playing {
        std::uint64_t token = 0;
        TrackId track = 0;
        bool chosen = false;
        std::int64_t started_at = 0;
        double heard = 0, last = 0, length = 0;
        double seek_to = -1;  // the player may report the old place for a moment
        int seek_polls = 0;
    };
    Entry entry(TrackId t, bool chosen) { return {++uid_, t, chosen}; }
    void insert(std::size_t at, const std::vector<TrackId>& tracks, const QString& by = {});
    std::size_t after_queued() const;
    void shuffle_rest();
    bool extend();
    int following(bool by_user);
    void start(int index, PlayEnd old);
    void begin(std::uint64_t token);
    void listen();
    void close(PlayEnd end);
    void end_of_queue();
    void prepare_next();
    void changed();
    PlayItem item(std::size_t at);  // for queue_[at]
    std::uint64_t seed() { return static_cast<std::uint64_t>(clock()) * 1000 + ++seeds_; }

    Player& player_;
    const Catalog& catalog_;
    std::vector<Entry> queue_;
    int index_ = -1;
    Playing playing_;
    struct { std::uint64_t token = 0, uid = 0; } next_;
    std::uint64_t uid_ = 0, token_ = 0, seeds_ = 0;
    Repeat repeat_ = Repeat::off;
    bool shuffle_ = false, autoplay_ = true, even_ = true, pause_at_end_ = false;
    double crossfade_ = 0;
    int failures_ = 0;  // in a row
};

}  // namespace offbeat
