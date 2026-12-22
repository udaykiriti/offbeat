#include "app/playerbar.h"

#include <QActionGroup>
#include <QApplication>
#include <QGuiApplication>
#include <QPainterPath>
#include <QStyleHints>
#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionSlider>
#include <algorithm>
#include <cmath>
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
#include <QAccessibilityHints>
#endif

namespace offbeat {

namespace {

bool reduce_motion() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    return QGuiApplication::styleHints()->accessibility()->motionPreference() == Qt::MotionPreference::ReducedMotion;
#else
    return false;
#endif
}

}  // namespace

Spectrum::Spectrum(const Player& player, QWidget* parent) : QWidget(parent), player_(player) {
    setFixedSize(kBands * 5 - 2, 30);
    setAttribute(Qt::WA_TransparentForMouseEvents);
}

void Spectrum::set_running(bool on) {
    running_ = on;
    wake();
}

void Spectrum::showEvent(QShowEvent*) {
    if (watched_ != window()) {  // minimising is a state change of the window, not always a hide of this widget
        if (watched_) watched_->removeEventFilter(this);
        (watched_ = window())->installEventFilter(this);
    }
    wake();
}

bool Spectrum::eventFilter(QObject* o, QEvent* e) {
    if (e->type() == QEvent::WindowStateChange || e->type() == QEvent::Hide || e->type() == QEvent::Show) wake();
    return QWidget::eventFilter(o, e);
}

void Spectrum::wake() {
    const bool seen = isVisible() && !window()->isMinimized();
    if (seen && running_ && !timer_) timer_ = startTimer(33);  // 30 a second
    if (!seen && timer_) {
        killTimer(timer_);
        timer_ = 0;
    }
}

void Spectrum::step() {
    float now[kBands] = {}, highest = 0;
    if (running_) player_.levels(now, kBands);
    for (int i = 0; i < kBands; ++i) {
        shown_[i] = std::max(std::clamp(now[i], 0.f, 1.f), shown_[i] * 0.86f);  // falls softly
        if (shown_[i] >= peak_[i]) {
            peak_[i] = shown_[i];
            hold_[i] = 15;  // half a second
        } else if (hold_[i] > 0) {
            --hold_[i];
        } else {
            peak_[i] = std::max(shown_[i], peak_[i] - 0.03f);
        }
        highest = std::max(highest, peak_[i]);
    }
    update();
    if (!running_ && highest < 0.02f && timer_) {  // at rest: no more wake-ups
        killTimer(timer_);
        timer_ = 0;
    }
}

void Spectrum::paintEvent(QPaintEvent*) {
    // Plain rectangles: without antialiasing a frame costs a fifth; at 3 pixels wide nobody sees round corners.
    QPainter p(this);
    const double room = height() - 4;  // the peaks sit above the bars
    QColor c = colour::accent;
    for (int i = 0; i < kBands; ++i) {
        c.setAlphaF(0.35f + 0.65f * shown_[i]);
        const int h = static_cast<int>(3 + shown_[i] * (room - 3));
        p.fillRect(i * 5, height() - h, 3, h, c);
        if (peak_[i] > shown_[i] + 0.04f) p.fillRect(i * 5, height() - 5 - static_cast<int>(peak_[i] * (room - 3)), 3, 2, colour::accent);
    }
}

void JumpSlider::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && maximum() > minimum()) {
        QStyleOptionSlider o;
        initStyleOption(&o);
        const int handle = style()->subControlRect(QStyle::CC_Slider, &o, QStyle::SC_SliderHandle, this).width();
        setSliderPosition(QStyle::sliderValueFromPosition(minimum(), maximum(), static_cast<int>(e->position().x()) - handle / 2, width() - handle));
    }
    QSlider::mousePressEvent(e);  // now the handle is under the mouse and can be dragged
}

QString hover_label(double at, double now) {
    const long d = std::lround(std::max(0.0, at)) - std::lround(std::max(0.0, now));  // as the two times read
    return minutes(at) + QString::fromUtf8(" · ") + (d < 0 ? QString::fromUtf8("−") : QString("+")) + minutes(static_cast<double>(std::abs(d)));
}

namespace {

class Bubble : public QWidget {  // floats above the seek bar, on the window, so that nothing clips it
public:
    using QWidget::QWidget;
    void set_text(const QString& t) {
        text_ = t;
        font_ = QApplication::font();  // its own, not the style sheet's: it is measured here
        font_.setPointSizeF(9);  // a little under the 10.5 pt of style.qss
        font_.setWeight(QFont::DemiBold);
        const QFontMetrics m(font_);
        resize(m.horizontalAdvance(t) + 18, m.height() + 8);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(colour::accent);
        p.drawRoundedRect(QRectF(rect()), height() / 2.0, height() / 2.0);
        p.setPen(colour::on_accent);
        p.setFont(font_);
        p.drawText(rect(), Qt::AlignCenter, text_);
    }

private:
    QString text_;
    QFont font_;
};

}  // namespace

SeekBar::SeekBar(QWidget* parent) : JumpSlider(Qt::Horizontal, parent) {
    setMouseTracking(true);
    glide_.setDuration(90);
    glide_.setEasingCurve(QEasingCurve::OutCubic);
    connect(&glide_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        if (bubble_) bubble_->move(v.toPoint());
    });
}

void SeekBar::set_strip(std::string rgb) {
    if (rgb.size() % 3) rgb.clear();
    if (rgb == rgb_) return;
    rgb_ = std::move(rgb);
    made_for_ = QColor();
    update();
}

int SeekBar::handle() const {
    QStyleOptionSlider o;
    initStyleOption(&o);
    return style()->subControlRect(QStyle::CC_Slider, &o, QStyle::SC_SliderHandle, this).width();
}

double SeekBar::seconds_at(int x) const {
    const int h = handle();
    return QStyle::sliderValueFromPosition(minimum(), maximum(), x - h / 2, width() - h) / 1000.0;
}

void SeekBar::mouseMoveEvent(QMouseEvent* e) {
    hover(static_cast<int>(e->position().x()));
    JumpSlider::mouseMoveEvent(e);
}

void SeekBar::hover(int x) {
    if (maximum() <= minimum() || !isEnabled()) return leave();
    if (!bubble_) {
        bubble_ = new Bubble(window());
        bubble_->setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    const double at = seconds_at(x);
    static_cast<Bubble*>(bubble_)->set_text(hover_label(at, value() / 1000.0));
    const int h = handle(), cx = QStyle::sliderPositionFromValue(minimum(), maximum(), static_cast<int>(at * 1000), width() - h) + h / 2;
    QPoint to = mapTo(window(), QPoint(cx - bubble_->width() / 2, -bubble_->height() - 4));
    to.setX(std::clamp(to.x(), 4, std::max(4, window()->width() - bubble_->width() - 4)));
    const bool was = bubble_->isVisible();
    bubble_->raise();
    bubble_->show();
    if (animated_ && was) {
        glide_.stop();
        glide_.setStartValue(bubble_->pos());
        glide_.setEndValue(to);
        glide_.start();
    } else {
        bubble_->move(to);
    }
}

void SeekBar::leave() {
    glide_.stop();
    if (bubble_) bubble_->hide();
}

void SeekBar::paintEvent(QPaintEvent* e) {
    if (rgb_.empty() || !isEnabled() || maximum() <= minimum()) return JumpSlider::paintEvent(e);  // the look from style.qss
    const bool light = colour::window.lightness() > 128;
    if (made_for_ != colour::outline) {  // new strip or new theme
        made_for_ = colour::outline;
        const int n = static_cast<int>(rgb_.size() / 3);
        strip_ = QImage(n, 1, QImage::Format_RGB32);
        const auto u = [&](std::size_t i) { return static_cast<unsigned char>(rgb_[i]); };
        for (int i = 0; i < n; ++i) {
            const int r = u(3 * i), g = u(3 * i + 1), b = u(3 * i + 2), top = std::max({r, g, b});
            // Its hue at full strength, darker on a light page so that it stands out there; silence is the groove.
            const double k = top ? (light ? 0.7 : 1.0) * 255 / top : 0, m = std::pow(top / 255.0, 0.8);
            const QColor& o = colour::outline;
            const auto mix = [&](int base, int hue) { return std::clamp(static_cast<int>(base + (hue * k - base) * m), 0, 255); };
            strip_.setPixel(i, 0, qRgb(mix(o.red(), r), mix(o.green(), g), mix(o.blue(), b)));
        }
    }
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const int h = handle();
    const QRectF bar(h / 2.0, height() / 2.0 - 3, width() - h, 6);
    const double head = QStyle::sliderPositionFromValue(minimum(), maximum(), sliderPosition(), width() - h) + h / 2.0;
    QPainterPath round;
    round.addRoundedRect(bar, 3, 3);
    p.setClipPath(round);
    p.setOpacity(0.38);  // still to come
    p.drawImage(bar, strip_);
    p.setOpacity(1);
    p.setClipRect(QRectF(bar.left(), bar.top(), head - bar.left(), bar.height()), Qt::IntersectClip);
    p.drawImage(bar, strip_);
    p.setClipping(false);
    const bool on = hasFocus() || underMouse() || isSliderDown();
    if (hasFocus()) {  // the keyboard is here: arrows and Page keys seek
        p.setPen(QPen(colour::accent, 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(bar.adjusted(-3, -3, 3, 3), 6, 6);
    }
    // The playhead, ringed in the page colour so that it stays clear over any colour of the strip.
    p.setPen(QPen(colour::window, 2));
    p.setBrush(on ? colour::accent : colour::text);
    p.drawEllipse(QPointF(head, height() / 2.0), 6, 6);
}

void Elided::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setPen(palette().color(foregroundRole()));
    p.drawText(contentsRect(), static_cast<int>(alignment()) | Qt::TextSingleLine, fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width()));
}

QToolButton* tool_button(Icon i, const QString& name, int size) {
    auto* b = new QToolButton;
    b->setIcon(icon(i));
    b->setIconSize({size, size});
    b->setToolTip(name);
    b->setAccessibleName(name);
    b->setFocusPolicy(Qt::TabFocus);  // so that a click does not take the space bar away from play and pause
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

PlayerBar::PlayerBar(Controller& controller, const Player& player, Shared& shared, QWidget* parent)
    : QFrame(parent), controller_(controller), shared_(shared), sleep_(controller) {
    setObjectName("playerbar");
    cover_ = new QLabel;
    cover_->setFixedSize(60, 60);
    title_ = new Elided;
    title_->setObjectName("songtitle");
    title_->setTextFormat(Qt::PlainText);
    artist_ = new Elided;
    artist_->setObjectName("dim");
    artist_->setTextFormat(Qt::PlainText);
    like_ = tool_button(Icon::heart, tr("Like"));
    shuffle_ = tool_button(Icon::shuffle, tr("Smart shuffle"));
    auto* previous = tool_button(Icon::previous, tr("Previous (Ctrl+Left)"), 22);
    play_ = tool_button(Icon::play, tr("Play (Space)"), 24);
    play_->setObjectName("play");
    auto* next = tool_button(Icon::next, tr("Next (Ctrl+Right)"), 22);
    repeat_ = tool_button(Icon::repeat, tr("Repeat"));
    queue_ = tool_button(Icon::queue, tr("Queue"));
    lyrics_ = tool_button(Icon::lyrics, tr("Lyrics (L)"));
    mute_ = tool_button(Icon::volume, tr("Mute"));
    moon_ = tool_button(Icon::moon, tr("Sleep timer"));
    moon_->setCheckable(true);
    moon_->setPopupMode(QToolButton::InstantPopup);
    auto* sleep_menu = new QMenu(moon_);
    sleep_choices_ = new QActionGroup(sleep_menu);
    // Seconds; -1: the end of this song.
    for (const auto& [name, seconds] : {std::pair{tr("Off"), 0}, {tr("15 minutes"), 15 * 60}, {tr("30 minutes"), 30 * 60}, {tr("45 minutes"), 45 * 60},
                                        {tr("60 minutes"), 60 * 60}, {tr("2 hours"), 2 * 60 * 60}, {tr("End of this song"), -1}}) {
        QAction* a = sleep_menu->addAction(name);
        a->setCheckable(true);
        a->setData(seconds);
        sleep_choices_->addAction(a);
        if (seconds == 0) {
            a->setChecked(true);
            sleep_menu->addSeparator();
        }
    }
    moon_->setMenu(sleep_menu);
    sleep_left_ = new QLabel;
    sleep_left_->setObjectName("time");
    for (auto* b : {shuffle_, repeat_, like_, queue_, lyrics_}) b->setCheckable(true);
    elapsed_ = new QLabel("0:00");
    total_ = new QLabel("0:00");
    for (auto* l : {elapsed_, total_}) {
        l->setObjectName("time");
        l->setFixedWidth(52);
    }
    elapsed_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    seek_ = new SeekBar;
    seek_->setAccessibleName(tr("Position in the song"));
    seek_->setSingleStep(5000);
    seek_->setPageStep(15000);
    volume_ = new JumpSlider(Qt::Horizontal);
    volume_->setAccessibleName(tr("Volume"));
    volume_->setRange(0, 100);
    volume_->setFixedWidth(104);
    spectrum_ = new Spectrum(player);

    auto* words = new QVBoxLayout;
    words->setSpacing(2);
    words->addStretch();
    words->addWidget(title_);
    words->addWidget(artist_);
    words->addStretch();
    auto* left = new QHBoxLayout;
    left->setSpacing(12);
    left->addWidget(cover_);
    left->addLayout(words, 1);
    left->addWidget(like_);
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(10);
    buttons->addStretch();
    for (auto* b : {shuffle_, previous, play_, next, repeat_}) buttons->addWidget(b);
    buttons->addStretch();
    auto* seeking = new QHBoxLayout;
    seeking->setSpacing(8);
    seeking->addWidget(elapsed_);
    seeking->addWidget(seek_, 1);
    seeking->addWidget(total_);
    auto* middle = new QVBoxLayout;
    middle->setSpacing(4);
    middle->addLayout(buttons);
    middle->addLayout(seeking);
    auto* right = new QHBoxLayout;
    right->setSpacing(8);
    right->addStretch();
    right->addWidget(spectrum_);
    right->addSpacing(8);
    right->addWidget(sleep_left_);
    right->addWidget(moon_);
    right->addWidget(lyrics_);
    right->addWidget(queue_);
    right->addWidget(mute_);
    right->addWidget(volume_);
    auto* all = new QHBoxLayout(this);
    all->setContentsMargins(16, 10, 18, 10);
    all->setSpacing(24);
    all->addLayout(left, 3);
    all->addLayout(middle, 5);
    all->addLayout(right, 3);

    connect(like_, &QToolButton::clicked, this, [this] {
        if (controller_.current() > 0) emit like_requested(controller_.current());
        show_liked();
    });
    connect(shuffle_, &QToolButton::clicked, this, [this](bool on) { controller_.set_shuffle(on); });
    connect(previous, &QToolButton::clicked, &controller_, &Controller::previous);
    connect(next, &QToolButton::clicked, &controller_, &Controller::next);
    connect(play_, &QToolButton::clicked, this, [this] {
        if (controller_.index() < 0) emit play_anything();
        else controller_.toggle();
    });
    connect(repeat_, &QToolButton::clicked, this, [this] {
        using R = Controller::Repeat;
        controller_.set_repeat(controller_.repeat() == R::off ? R::all : controller_.repeat() == R::all ? R::one : R::off);
        show_state();
    });
    connect(queue_, &QToolButton::clicked, this, &PlayerBar::queue_requested);
    connect(lyrics_, &QToolButton::clicked, this, &PlayerBar::lyrics_requested);
    connect(seek_, &QSlider::sliderReleased, this, [this] { controller_.seek(seek_->sliderPosition() / 1000.0); });
    connect(seek_, &QSlider::sliderMoved, this, [this](int v) { elapsed_->setText(minutes(v / 1000.0)); });
    connect(seek_, &QSlider::actionTriggered, this, [this](int action) {  // keys and wheel
        if (action != QAbstractSlider::SliderMove) controller_.seek(seek_->sliderPosition() / 1000.0);
    });
    connect(volume_, &QSlider::valueChanged, this, [this](int v) {
        mute_->setIcon(icon(v ? Icon::volume : Icon::mute));
        emit volume_changed(v);
    });
    connect(mute_, &QToolButton::clicked, this, [this] {
        if (volume_->value()) before_mute_ = volume_->value();
        volume_->setValue(volume_->value() ? 0 : before_mute_);
    });
    connect(sleep_choices_, &QActionGroup::triggered, this, [this](QAction* a) {
        const int seconds = a->data().toInt();
        if (seconds > 0) sleep_.start(seconds);
        else if (seconds < 0) sleep_.end_of_song();
        else sleep_.off();
    });
    connect(&sleep_, &SleepTimer::changed, this, &PlayerBar::show_sleep);
    connect(&shared_.covers, &Covers::loaded, this, &PlayerBar::show_song);
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    connect(QGuiApplication::styleHints()->accessibility(), &QAccessibilityHints::motionPreferenceChanged, this, [this] { set_animations(animations_); });
#endif
    show_song();
    show_state();
    show_sleep();
}

void PlayerBar::show_sleep() {
    const bool on = sleep_.counting() || sleep_.at_end_of_song();
    if (!on)  // ran out, or the song ended
        for (QAction* a : sleep_choices_->actions())
            if (a->data().toInt() == 0) a->setChecked(true);
    moon_->setChecked(on);
    const QString left = minutes(sleep_.left());
    const QString name = sleep_.counting() ? tr("Sleep timer: on") : on ? tr("Sleep timer: at the end of this song") : tr("Sleep timer");
    moon_->setToolTip(sleep_.counting() ? tr("Sleep timer: pauses in %1").arg(left) : name);
    if (moon_->accessibleName() != name) moon_->setAccessibleName(name);  // not each second: the time left is the label's
    sleep_left_->setVisible(sleep_.counting());
    if (sleep_left_->text() != left) {
        sleep_left_->setText(left);
        sleep_left_->setAccessibleName(tr("Sleep timer pauses in %1").arg(left));
    }
}

void PlayerBar::set_animations(bool on) {
    animations_ = on;
    seek_->set_animated(on && !reduce_motion());
    show_spectrum();
}

void PlayerBar::show_spectrum() {
    spectrum_->setVisible(animations_ && !reduce_motion() && width() > 1080);  // the song's name needs the room more
}

void PlayerBar::show_page(bool queue, bool lyrics) {
    queue_->setChecked(queue);
    lyrics_->setChecked(lyrics);
}

void PlayerBar::set_volume(int percent) { volume_->setValue(percent); }

void PlayerBar::show_song() {
    const Track* t = controller_.track();
    title_->setText(t ? qs(t->title) : tr("Nothing playing"));
    title_->setToolTip(t ? qs(t->title).toHtmlEscaped() : QString());
    artist_->setText(t ? artist_of(*t) : tr("Pick something you like"));
    const qreal dpr = devicePixelRatioF();
    QPixmap pixmap(cover_->size() * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    if (t) {
        Covers::draw(&p, cover_->rect(), shared_.covers.get(*t, qRound(60 * dpr)), 7);
    } else {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(colour::hover);
        p.drawRoundedRect(cover_->rect(), 7, 7);
    }
    p.end();
    cover_->setPixmap(pixmap);
    if (!t || t->id != strip_for_ || !seek_->has_strip()) {  // a strip made meanwhile comes with the next snapshot
        strip_for_ = t ? t->id : 0;
        seek_->set_strip(t && strip_of ? strip_of(t->id) : std::string());
    }
    show_liked();
    tick();
}

void PlayerBar::show_liked() {
    const bool liked = shared_.liked.contains(controller_.current());
    like_->setEnabled(controller_.current() > 0);
    like_->setChecked(liked);
    like_->setIcon(icon(liked ? Icon::heart_full : Icon::heart));
}

void PlayerBar::show_state() {
    const bool on = controller_.playing();
    play_->setIcon(icon(on ? Icon::pause : Icon::play, &colour::on_accent, &colour::on_accent));
    play_->setToolTip(on ? tr("Pause (Space)") : tr("Play (Space)"));
    play_->setAccessibleName(on ? tr("Pause") : tr("Play"));
    shuffle_->setChecked(controller_.shuffle());
    const auto r = controller_.repeat();
    repeat_->setIcon(icon(r == Controller::Repeat::one ? Icon::repeat_one : Icon::repeat));
    repeat_->setChecked(r != Controller::Repeat::off);
    const QString name = r == Controller::Repeat::one ? tr("Repeat: this song") : r == Controller::Repeat::all ? tr("Repeat: all") : tr("Repeat: off");
    repeat_->setToolTip(name);
    repeat_->setAccessibleName(name);
    spectrum_->set_running(on);
    tick();
}

void PlayerBar::tick() {
    sleep_.tick();
    if (sleep_.counting()) show_sleep();
    const double length = controller_.duration();
    seek_->setEnabled(controller_.index() >= 0);
    if (seek_->isSliderDown()) return;
    seek_->setMaximum(static_cast<int>(length * 1000));
    seek_->setValue(static_cast<int>(controller_.position() * 1000));
    const QString now = minutes(controller_.position()), all = minutes(length);
    if (elapsed_->text() != now) elapsed_->setText(now);
    if (total_->text() != all) total_->setText(all);
}

}  // namespace offbeat
