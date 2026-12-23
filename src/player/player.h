// Plays files: gapless or crossfaded, with per-song gain. Control calls come from one thread (the GUI);
// none of them blocks on the audio callback, and the callback never locks, allocates or touches files.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "player/eq.h"
#include "player/modes.h"

namespace offbeat {

struct PlayItem {
    std::uint64_t token = 0;      // chosen by the caller, unique per queue entry, returned in events
    std::string path;
    float gain = 1;               // linear, for even loudness between songs
    double from = 0, to = 0;      // audible part in seconds for crossfades; to = 0: up to the end
};

struct PlayerEvent {
    enum Kind { started, finished, failed, device_lost } kind;  // finished: played to its end (or faded into the next)
    std::uint64_t token = 0;
    std::string message;          // failed, device_lost
};

class Player {
public:
    enum class Output { device, none };  // none: no sound card; the test pulls audio with render()
    // `pretend`, Output::none only: the rates a sound card would run at natively, its own first.
    explicit Player(Output output = Output::device, std::vector<int> pretend = {kRate});
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    void play(const PlayItem& item);      // now, replacing the current song and any next one
    void set_next(const PlayItem& item);  // follows the current song; replaces an earlier next
    void clear_next();
    void pause();
    void resume();
    void stop();
    void seek(double seconds);
    void set_volume(float v);             // 0..1, perceptual curve, smoothed
    void set_crossfade(double seconds);   // 0 = gapless
    void set_equaliser(const Equaliser::Curve& db);  // for every song from now on, smoothed
    void set_mode(SoundMode::Mode mode, float strength);  // vocal, night or wide; strength 0..1; smoothed

    bool playing() const;                 // a song is loaded and not paused
    double position() const;              // seconds in the current song, as heard
    double duration() const;
    std::uint64_t current() const;        // token, 0 = none
    std::vector<PlayerEvent> poll();      // events since the last call, in order
    void levels(float* bands, int count) const;  // current spectrum 0..1, low to high, for a visualiser

    static constexpr int kRate = 48000;   // before a song has been played, or the card cannot say
    int rate() const;                     // of what comes out: the card's own, or the song's if the card can run at it
    int latency() const;                  // frames from the mixer to the card: the limiter looks 2 ms ahead
    void render(float* stereo, std::size_t frames);  // Output::none only: produce the next frames at rate()

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

}  // namespace offbeat
