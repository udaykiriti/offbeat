#include "app/sleep.h"

#include <algorithm>
#include <chrono>

namespace offbeat {

SleepTimer::SleepTimer(Controller& controller)
    : clock([] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }),
      controller_(controller) {
    connect(&controller_, &Controller::state_changed, this, [this] {
        if (song_ && !controller_.pause_at_end()) {  // the song has ended, or the queue
            song_ = false;
            emit changed();
        }
    });
}

double SleepTimer::left() const { return counting_ ? std::max(0.0, until_ - clock()) : 0; }

void SleepTimer::set_gain(float g) {
    if (g == gain_) return;
    gain_ = g;
    if (fade) fade(g);
}

void SleepTimer::off() {
    const bool was = counting_ || song_;
    counting_ = false;
    if (std::exchange(song_, false)) controller_.set_pause_at_end(false);
    set_gain(1);
    if (was) emit changed();
}

void SleepTimer::start(double seconds) {
    off();
    until_ = clock() + seconds;
    counting_ = true;
    emit changed();
    tick();
}

void SleepTimer::end_of_song() {
    off();
    song_ = true;  // before, so that the state_changed it sends does not end it again
    controller_.set_pause_at_end(true);
    emit changed();
}

void SleepTimer::tick() {
    if (!counting_) {
        // Back to full once the pause has had time to go quiet: the player smooths both, and they would overlap.
        if (gain_ < 1 && clock() >= until_ + 0.2) set_gain(1);
        return;
    }
    const double l = left();
    if (l > 0) return set_gain(static_cast<float>(std::min(1.0, l / kFade)));
    counting_ = false;
    set_gain(0);
    controller_.pause();  // after a pause by hand this does nothing: that did not cancel the timer
    emit changed();
}

}  // namespace offbeat
