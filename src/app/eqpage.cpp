#include "app/eqpage.h"

#include <QBoxLayout>
#include <QPushButton>
#include <QSignalBlocker>

#include "app/playerbar.h"

namespace offbeat {
namespace {

struct Preset {
    const char* name;
    Equaliser::Curve curve;
};
constexpr Preset kPresets[] = {
    {QT_TRANSLATE_NOOP("offbeat::EqPage", "Flat"), {}},
    {QT_TRANSLATE_NOOP("offbeat::EqPage", "Bass boost"), {6, 5.5, 4, 2, 0, 0, 0, 0, 0, 0}},
    {QT_TRANSLATE_NOOP("offbeat::EqPage", "Vocal"), {-4, -3, -1.5, 0, 2, 3.5, 3.5, 2, 0, -1}},
    {QT_TRANSLATE_NOOP("offbeat::EqPage", "Treble boost"), {0, 0, 0, 0, 0, 0.5, 2, 3.5, 5, 5}},
};

struct Mode {
    const char *name, *hint;
};
constexpr Mode kSoundModes[] = {  // in the order of SoundMode::Mode
    {QT_TRANSLATE_NOOP("offbeat::EqPage", "Off"), QT_TRANSLATE_NOOP("offbeat::EqPage", "The music as it was mixed.")},
    {QT_TRANSLATE_NOOP("offbeat::EqPage", "Vocal mode"),
     QT_TRANSLATE_NOOP("offbeat::EqPage", "Brings the singer forward: the sides a little down, less mud, more presence, gently evened out. Works best when the voice is in the middle, as in most songs.")},
    {QT_TRANSLATE_NOOP("offbeat::EqPage", "Night"), QT_TRANSLATE_NOOP("offbeat::EqPage", "Loud parts down, quiet parts up, for listening quietly.")},
    {QT_TRANSLATE_NOOP("offbeat::EqPage", "Wide"), QT_TRANSLATE_NOOP("offbeat::EqPage", "A wider stage; the bass stays in the middle. Songs in mono stay as they are.")},
};

QPushButton* choice(const QString& text, QButtonGroup& group, int id) {
    auto* b = new QPushButton(text);
    b->setObjectName("tab");
    b->setCheckable(true);
    b->setFocusPolicy(Qt::TabFocus);
    b->setCursor(Qt::PointingHandCursor);
    group.addButton(b, id);
    return b;
}

QLabel* label(const QString& text, const char* name) {
    auto* l = new QLabel(text);
    l->setObjectName(name);
    return l;
}

}  // namespace

QString to_text(const Equaliser::Curve& curve) {
    QStringList parts;
    for (const float v : curve) parts << QString::number(v);
    return parts.join(',');
}

Equaliser::Curve to_curve(const QString& text) {
    const QStringList parts = text.split(',');
    Equaliser::Curve curve{};
    if (parts.size() != static_cast<int>(curve.size())) return {};
    for (std::size_t i = 0; i < curve.size(); ++i) {
        bool ok = false;
        curve[i] = parts[static_cast<int>(i)].toFloat(&ok);
        if (!ok || !(std::abs(curve[i]) <= Equaliser::kMax)) return {};
    }
    return curve;
}

EqPage::EqPage(const QString& speakers, const QString& headphones, int mode, int strength) : curves_{to_curve(speakers), to_curve(headphones)} {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(32, 26, 32, 24);
    v->setSpacing(12);
    auto* top = new QHBoxLayout;
    top->addWidget(label(tr("Equaliser"), "title"));
    top->addSpacing(20);
    top->addWidget(choice(tr("Speakers"), outputs_, 0));
    top->addWidget(choice(tr("Headphones"), outputs_, 1));
    top->addStretch();
    v->addLayout(top);
    hint_ = label({}, "dim");
    hint_->setWordWrap(true);
    v->addWidget(hint_);
    v->addSpacing(8);
    auto* row = new QHBoxLayout;
    presets_.setExclusive(false);  // none is checked for a curve of one's own
    for (int i = 0; i < static_cast<int>(std::size(kPresets)); ++i) row->addWidget(choice(tr(kPresets[i].name), presets_, i));
    row->addStretch();
    v->addLayout(row);
    v->addSpacing(8);
    auto* bands = new QHBoxLayout;
    for (std::size_t i = 0; i < Equaliser::kBands; ++i) {
        const double hz = Equaliser::hz(i);
        const QString name = hz < 1000 ? tr("%1 Hz").arg(static_cast<int>(hz)) : tr("%1 kHz").arg(hz / 1000);
        auto* s = sliders_[i] = new QSlider(Qt::Vertical);
        s->setRange(static_cast<int>(-2 * Equaliser::kMax), static_cast<int>(2 * Equaliser::kMax));  // half decibels
        s->setPageStep(4);
        s->setMaximumHeight(340);
        s->setAccessibleName(name);
        values_[i] = label({}, "plain");
        auto* column = new QVBoxLayout;
        column->addWidget(values_[i], 0, Qt::AlignHCenter);
        column->addWidget(s, 1, Qt::AlignHCenter);
        column->addWidget(label(name, "time"), 0, Qt::AlignHCenter);
        bands->addLayout(column, 1);
        connect(s, &QSlider::valueChanged, this, [this, i](int half) {
            auto c = curve();
            c[i] = static_cast<float>(half) / 2;
            change(c);
        });
    }
    v->addLayout(bands, 1);
    v->addWidget(label(tr("Raising a band turns the rest down a little, so that loud songs do not distort."), "dim"));
    v->addSpacing(16);
    auto* modes = new QHBoxLayout;
    modes->addWidget(label(tr("Sound mode"), "section"));
    modes->addSpacing(20);
    for (int i = 0; i < static_cast<int>(std::size(kSoundModes)); ++i) {
        auto* b = choice(tr(kSoundModes[i].name), modes_, i);
        b->setAccessibleName(tr("Sound mode: %1").arg(tr(kSoundModes[i].name)));
        b->setAccessibleDescription(tr(kSoundModes[i].hint));
        modes->addWidget(b);
    }
    modes->addSpacing(20);
    strength_label_ = label({}, "plain");
    strength_label_->setMinimumWidth(110);
    strength_ = new JumpSlider(Qt::Horizontal);
    strength_->setRange(0, 100);
    strength_->setPageStep(10);
    strength_->setFixedWidth(200);
    strength_->setAccessibleName(tr("Sound mode strength in per cent"));
    modes->addWidget(strength_label_);
    modes->addWidget(strength_);
    modes->addStretch();
    v->addLayout(modes);
    mode_hint_ = label({}, "dim");
    mode_hint_->setWordWrap(true);
    v->addWidget(mode_hint_);
    v->addStretch();
    const auto show_mode = [this] {
        const int m = modes_.checkedId();
        mode_hint_->setText(tr(kSoundModes[m].hint));
        strength_label_->setText(tr("Strength: %1 %").arg(strength_->value()));
        strength_->setEnabled(m != 0);
        strength_label_->setEnabled(m != 0);
    };
    modes_.button(std::clamp(mode, 0, static_cast<int>(std::size(kSoundModes)) - 1))->setChecked(true);
    strength_->setValue(std::clamp(strength, 0, 100));
    show_mode();
    connect(&modes_, &QButtonGroup::idClicked, this, [this, show_mode] {
        show_mode();
        emit mode_changed(modes_.checkedId(), strength_->value());
    });
    connect(strength_, &QSlider::valueChanged, this, [this, show_mode] {
        show_mode();
        emit mode_changed(modes_.checkedId(), strength_->value());
    });
    connect(&outputs_, &QButtonGroup::idClicked, this, [this](int id) { show(static_cast<Output>(id)); });
    connect(&presets_, &QButtonGroup::idClicked, this, [this](int id) { change(kPresets[id].curve); });
    show_curve();
}

void EqPage::set_output(Output now) {
    playing_ = now;
    show(now);
}

void EqPage::show(Output o) {
    shown_ = o;
    show_curve();
    if (playing_.value_or(o) == o) emit heard(curve());
}

void EqPage::change(const Equaliser::Curve& c) {
    curves_[static_cast<int>(shown_)] = c;
    show_curve();
    if (playing_.value_or(shown_) == shown_) emit heard(c);
    emit edited(shown_, to_text(c));
}

void EqPage::show_curve() {
    outputs_.button(static_cast<int>(shown_))->setChecked(true);
    for (std::size_t i = 0; i < Equaliser::kBands; ++i) {
        const QSignalBlocker quiet(sliders_[i]);
        sliders_[i]->setValue(qRound(2 * curve()[i]));
        values_[i]->setText((curve()[i] > 0 ? "+" : "") + QString::number(curve()[i]));
    }
    for (auto* b : presets_.buttons()) b->setChecked(kPresets[presets_.id(b)].curve == curve());
    const QString now = playing_ == Output::headphones ? tr("headphones") : tr("speakers");
    hint_->setText(!playing_          ? tr("The curve on show is the one you hear. offbeat cannot tell here what you are listening on.")
                   : playing_ == shown_ ? tr("You are listening on %1 now. offbeat switches by itself when you plug headphones in or out.").arg(now)
                                        : tr("You are listening on %1 now, so you will hear this curve after switching.").arg(now));
}

}  // namespace offbeat
