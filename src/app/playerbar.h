// The bar at the bottom: song, buttons, seek bar, volume, spectrum.
#pragma once
#include <QAbstractButton>
#include <QFrame>
#include <QLabel>
#include <QSlider>
#include <QTimer>
#include <QToolButton>

#include "app/controller.h"
#include "app/lists.h"
#include "app/sleep.h"

namespace offbeat {

class Spectrum : public QWidget {
public:
    explicit Spectrum(const Player& player, QWidget* parent = nullptr);
    void set_running(bool on);

protected:
    void paintEvent(QPaintEvent*) override;
    void timerEvent(QTimerEvent*) override;

private:
    static constexpr int kBands = 20;
    const Player& player_;
    float shown_[kBands] = {};
    bool running_ = false;
    int timer_ = 0;
};

class JumpSlider : public QSlider {  // a click goes straight there
public:
    using QSlider::QSlider;

protected:
    void mousePressEvent(QMouseEvent* e) override;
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

signals:
    void like_requested(offbeat::TrackId track);
    void volume_changed(int percent);
    void queue_requested();
    void lyrics_requested();
    void play_anything();  // play was pressed with an empty queue

private:
    void resizeEvent(QResizeEvent*) override { spectrum_->setVisible(width() > 1080); }  // the song's name needs the room more
    void show_sleep();

    Controller& controller_;
    Shared& shared_;
    SleepTimer sleep_;
    QLabel *cover_, *elapsed_, *total_, *sleep_left_;
    Elided *title_, *artist_;
    QToolButton *like_, *shuffle_, *play_, *repeat_, *mute_, *queue_, *lyrics_, *moon_;
    QActionGroup* sleep_choices_;
    JumpSlider *seek_, *volume_;
    Spectrum* spectrum_;
    int before_mute_ = 70;
};

}  // namespace offbeat
