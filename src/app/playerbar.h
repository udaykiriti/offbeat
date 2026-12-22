// The bar at the bottom: song, buttons, seek bar, volume, spectrum.
#pragma once
#include <QAbstractButton>
#include <QFrame>
#include <QLabel>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QVariantAnimation>
#include <functional>
#include <string>

#include "app/controller.h"
#include "app/lists.h"
#include "app/sleep.h"

namespace offbeat {

// What is playing now, as bars from low to high. It runs only while it can be seen and something plays: paused,
// stopped, hidden or minimised, no timer is left.
class Spectrum : public QWidget {
public:
    static constexpr int kBands = 28;
    explicit Spectrum(const Player& player, QWidget* parent = nullptr);
    void set_running(bool on);
    void step();  // one frame: new levels, falls and peaks; the timer's work

protected:
    void paintEvent(QPaintEvent*) override;
    void timerEvent(QTimerEvent*) override { step(); }
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override { wake(); }
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void wake();  // starts or stops the timer as things are now
    const Player& player_;
    float shown_[kBands] = {}, peak_[kBands] = {};
    int hold_[kBands] = {};
    bool running_ = false;
    QObject* watched_ = nullptr;
    int timer_ = 0;
};

class JumpSlider : public QSlider {  // a click goes straight there
public:
    using QSlider::QSlider;

protected:
    void mousePressEvent(QMouseEvent* e) override;
};

QString hover_label(double at, double now);  // "3:50 · +3:46": the time under the mouse and how far that is from now

// The position in the song. With a colour strip (analysis/strip.h) it paints the song's colours, the played part
// bright; without one it looks like any slider. Hovering shows the time under the mouse in a bubble.
class SeekBar : public JumpSlider {
public:
    explicit SeekBar(QWidget* parent = nullptr);
    void set_strip(std::string rgb);
    bool has_strip() const { return !rgb_.empty(); }
    void set_animated(bool on) { animated_ = on; }
    void hover(int x);  // as the mouse does
    void leave();
    QWidget* bubble() const { return bubble_; }

protected:
    void paintEvent(QPaintEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override { leave(); }
    void hideEvent(QHideEvent*) override { leave(); }

private:
    int handle() const;
    double seconds_at(int x) const;
    std::string rgb_;
    QImage strip_;
    QColor made_for_;  // the outline colour strip_ was made with
    QWidget* bubble_ = nullptr;
    QVariantAnimation glide_;
    bool animated_ = true;
};

class Elided : public QLabel {
public:
    using QLabel::QLabel;
    QSize minimumSizeHint() const override { return {20, QLabel::minimumSizeHint().height()}; }

protected:
    void paintEvent(QPaintEvent*) override;
};

QToolButton* tool_button(Icon icon, const QString& name, int size = 20);

class PlayerBar : public QFrame {
    Q_OBJECT
public:
    PlayerBar(Controller& controller, const Player& player, Shared& shared, QWidget* parent = nullptr);
    void show_song();
    void show_state();
    void tick();          // position
    void show_liked();
    void show_page(bool queue, bool lyrics);  // marks the button of the open page
    void set_volume(int percent);
    int volume() const { return volume_->value(); }
    SleepTimer& sleep() { return sleep_; }
    void set_animations(bool on);  // the setting; the desktop's "reduce motion" turns them off too
    std::function<std::string(TrackId)> strip_of;  // the song's colour strip, empty if none

signals:
    void like_requested(offbeat::TrackId track);
    void volume_changed(int percent);
    void queue_requested();
    void lyrics_requested();
    void play_anything();  // play was pressed with an empty queue

private:
    void resizeEvent(QResizeEvent*) override { show_spectrum(); }
    void show_spectrum();
    void show_sleep();

    Controller& controller_;
    Shared& shared_;
    SleepTimer sleep_;
    QLabel *cover_, *elapsed_, *total_, *sleep_left_;
    Elided *title_, *artist_;
    QToolButton *like_, *shuffle_, *play_, *repeat_, *mute_, *queue_, *lyrics_, *moon_;
    QActionGroup* sleep_choices_;
    SeekBar* seek_;
    JumpSlider* volume_;
    Spectrum* spectrum_;
    int before_mute_ = 70;
    bool animations_ = true;
    TrackId strip_for_ = 0;
};

}  // namespace offbeat
