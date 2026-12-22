// The sleep timer: pauses after a while, fading out over the last 10 s, or at the end of the song. No widgets,
// and its clock can be swapped, so that it can be tested without waiting. Not kept across restarts.
#pragma once
#include <QObject>
#include <functional>

#include "app/controller.h"

namespace offbeat {

class SleepTimer : public QObject {
    Q_OBJECT
public:
    explicit SleepTimer(Controller& controller);

    std::function<double()> clock;    // seconds, steady
    std::function<void(float)> fade;  // the volume times this, 0..1; 1 again soon after the pause, or when off

    void start(double seconds);  // counts down from now
    void end_of_song();          // pauses when the current song ends
    void off();
    void tick();                 // call every 100 ms or so

    bool counting() const { return counting_; }
    bool at_end_of_song() const { return song_; }
    double left() const;         // seconds, while counting
    float gain() const { return gain_; }

    static constexpr double kFade = 10;

signals:
    void changed();  // started, off or run out

private:
    void set_gain(float g);
    Controller& controller_;
    double until_ = 0;
    bool counting_ = false, song_ = false;
    float gain_ = 1;
};

}  // namespace offbeat
