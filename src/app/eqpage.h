// The equaliser: ten sliders and presets, with one curve for speakers and one for headphones. Below it the sound
// modes (player/modes.h) with their strength, the same for every output.
#pragma once
#include <QButtonGroup>
#include <QLabel>
#include <QSlider>
#include <QWidget>

#include "app/outputs.h"
#include "player/player.h"

namespace offbeat {

QString to_text(const Equaliser::Curve& curve);  // "6,5,3.5,0,…" for the settings
Equaliser::Curve to_curve(const QString& text);  // flat if it is not one

class EqPage : public QWidget {
    Q_OBJECT
public:
    EqPage(const QString& speakers, const QString& headphones, int mode = 0, int strength = 70);  // strength in per cent
    void set_output(Output now);  // what the music comes out of: its curve is shown and heard
    const Equaliser::Curve& curve() const { return curves_[static_cast<int>(shown_)]; }

signals:
    void heard(const offbeat::Equaliser::Curve& curve);             // for the player
    void edited(offbeat::Output output, const QString& curve);      // for the settings
    void mode_changed(int mode, int strength);                      // SoundMode::Mode and per cent, for both

private:
    void show(Output o);
    void change(const Equaliser::Curve& curve);
    void show_curve();

    Equaliser::Curve curves_[2];
    Output shown_ = Output::speakers;
    std::optional<Output> playing_;  // unknown without pactl; then the one on show is heard
    QButtonGroup outputs_, presets_, modes_;
    QSlider* sliders_[Equaliser::kBands];
    QLabel *values_[Equaliser::kBands], *hint_, *mode_hint_, *strength_label_;
    QSlider* strength_;
};

}  // namespace offbeat
