#include "app/lyricsview.h"

#include <QBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <algorithm>

namespace offbeat {
namespace {

constexpr int kWrap = Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop;
constexpr int kHandMs = 4000;

}  // namespace

LyricsText::LyricsText(QWidget* parent) : QAbstractScrollArea(parent) {
    setObjectName("lyrics");
    setFrameShape(NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setAccessibleName(tr("Lyrics"));
    viewport()->setMouseTracking(true);
    glide_.setDuration(450);
    glide_.setEasingCurve(QEasingCurve::OutCubic);
    connect(&glide_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { verticalScrollBar()->setValue(v.toInt()); });
    connect(verticalScrollBar(), &QScrollBar::sliderPressed, this, &LyricsText::by_hand);
    connect(verticalScrollBar(), &QScrollBar::sliderMoved, this, &LyricsText::by_hand);
}

void LyricsText::show_lyrics(Lyrics lyrics) {
    glide_.stop();
    lyrics_ = std::move(lyrics);
    line_ = hovered_ = -1;
    hands_off_ = false;
    viewport()->unsetCursor();
    lay_out();
    verticalScrollBar()->setValue(0);
}

void LyricsText::lay_out() {
    const QFontMetrics fm(font());
    const int width = std::max(50, viewport()->width() - 24), gap = lyrics_.synced ? fm.height() * 2 / 3 : fm.height() / 4;
    // Synced lines can be brought to the middle, also the first and the last.
    const int margin = lyrics_.synced ? viewport()->height() * 2 / 5 : 24;
    int y = margin;
    places_.clear();
    for (const LyricLine& l : lyrics_.lines) {
        const int h = l.text.empty() ? fm.height() / (lyrics_.synced ? 1 : 2) : fm.boundingRect(QRect(0, 0, width, 1 << 20), kWrap, qs(l.text)).height();
        places_.emplace_back(0, y, width, h);
        y += h + gap;
    }
    verticalScrollBar()->setRange(0, std::max(0, y + margin - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(fm.height());
    viewport()->update();
}

void LyricsText::resizeEvent(QResizeEvent*) {
    lay_out();
    scroll_to_line(false);
}

void LyricsText::changeEvent(QEvent* e) {
    QAbstractScrollArea::changeEvent(e);
    if (e->type() == QEvent::FontChange || e->type() == QEvent::StyleChange) lay_out();
}

void LyricsText::follow(double seconds) {
    if (!lyrics_.synced) return;
    const bool resume = hands_off_ && since_hand_.elapsed() > kHandMs;
    if (resume) hands_off_ = false;
    const int now = line_at(lyrics_, seconds);
    if (now == line_ && !resume) return;
    line_ = now;
    viewport()->update();
    scroll_to_line(isVisible());
}

void LyricsText::scroll_to_line(bool smooth) {
    if (hands_off_ || !lyrics_.synced) return;
    glide_.stop();
    const int to = line_ < 0 ? 0 : places_[static_cast<std::size_t>(line_)].center().y() - viewport()->height() * 2 / 5;
    if (!smooth) return verticalScrollBar()->setValue(to);
    glide_.setStartValue(verticalScrollBar()->value());
    glide_.setEndValue(std::clamp(to, 0, verticalScrollBar()->maximum()));
    glide_.start();
}

void LyricsText::by_hand() {
    glide_.stop();
    hands_off_ = true;
    since_hand_.start();
}

void LyricsText::wheelEvent(QWheelEvent* e) {
    by_hand();
    QAbstractScrollArea::wheelEvent(e);
}

void LyricsText::keyPressEvent(QKeyEvent* e) {
    QScrollBar* bar = verticalScrollBar();
    const int key = e->key(), before = bar->value();
    if (key == Qt::Key_Home || key == Qt::Key_End) bar->setValue(key == Qt::Key_Home ? 0 : bar->maximum());
    else QAbstractScrollArea::keyPressEvent(e);
    if (bar->value() != before) by_hand();
}

int LyricsText::line_under(const QPoint& at) const {
    if (!lyrics_.synced) return -1;
    const QPoint p = at + QPoint(0, verticalScrollBar()->value());
    for (std::size_t i = 0; i < places_.size(); ++i)
        if (!lyrics_.lines[i].text.empty() && places_[i].adjusted(0, -4, 0, 4).contains(p)) return static_cast<int>(i);
    return -1;
}

void LyricsText::mousePressEvent(QMouseEvent* e) {
    const int i = e->button() == Qt::LeftButton ? line_under(e->position().toPoint()) : -1;
    if (i < 0) return;
    hands_off_ = false;
    emit seek_requested(lyrics_.lines[static_cast<std::size_t>(i)].at);
}

void LyricsText::mouseMoveEvent(QMouseEvent* e) {
    const int i = line_under(e->position().toPoint());
    if (i == hovered_) return;
    hovered_ = i;
    viewport()->setCursor(i < 0 ? Qt::ArrowCursor : Qt::PointingHandCursor);
    viewport()->update();
}

void LyricsText::paintEvent(QPaintEvent*) {
    QPainter p(viewport());
    p.setFont(font());
    p.translate(0, -verticalScrollBar()->value());
    const QRect shown(0, verticalScrollBar()->value(), viewport()->width(), viewport()->height());
    for (std::size_t i = 0; i < places_.size(); ++i) {
        if (!places_[i].intersects(shown)) continue;
        const int n = static_cast<int>(i);
        p.setPen(!lyrics_.synced || n == line_ ? colour::text : n == hovered_ ? colour::dim : QColor(0x7c, 0x80, 0x88));
        const QString text = qs(lyrics_.lines[i].text);
        p.drawText(places_[i], kWrap, text.isEmpty() && lyrics_.synced && n == line_ ? QStringLiteral("♪") : text);
    }
}

// --- the page ---------------------------------------------------------------------------------------------------

LyricsPage::LyricsPage(Controller& controller, Shared& shared, QWidget* parent) : QWidget(parent), controller_(controller), shared_(shared) {
    pool_.setMaxThreadCount(1);
    cover_ = new QLabel;
    cover_->setFixedSize(300, 300);
    title_ = new Elided;
    title_->setObjectName("title");
    artist_ = new Elided;
    artist_->setObjectName("dim");
    for (auto* l : {title_, artist_}) {
        l->setTextFormat(Qt::PlainText);
        l->setFixedWidth(300);
    }
    message_ = new QLabel;
    message_->setObjectName("empty");
    message_->setTextFormat(Qt::PlainText);
    message_->setWordWrap(true);
    text_ = new LyricsText;
    auto* left = new QVBoxLayout;
    left->setSpacing(4);
    left->addStretch(2);
    left->addWidget(cover_);
    left->addSpacing(14);
    left->addWidget(title_);
    left->addWidget(artist_);
    left->addStretch(3);
    auto* right = new QVBoxLayout;
    right->addWidget(message_, 1);
    right->addWidget(text_, 1);
    auto* all = new QHBoxLayout(this);
    all->setContentsMargins(40, 0, 12, 0);
    all->setSpacing(48);
    all->addLayout(left);
    all->addLayout(right, 1);
    connect(text_, &LyricsText::seek_requested, &controller_, &Controller::seek);
    connect(&shared_.covers, &Covers::loaded, this, [this] { if (isVisible()) show_cover(); });
}

void LyricsPage::show_cover() {
    const Track* t = controller_.track();
    cover_->setVisible(t);
    if (!t) return;
    const qreal dpr = devicePixelRatioF();
    QPixmap pixmap(cover_->size() * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    Covers::draw(&p, cover_->rect(), shared_.covers.get(*t, qRound(300 * dpr)), 14);
    p.end();
    cover_->setPixmap(pixmap);
}

void LyricsPage::show_song() {
    if (!isVisible()) return;
    const Track* t = controller_.track();
    title_->setText(t ? qs(t->title) : QString());
    artist_->setText(t ? artist_of(*t) : QString());
    show_cover();
    const auto tell = [this](const QString& text) {
        message_->setText(text);
        message_->setVisible(!text.isEmpty());
        text_->setVisible(text.isEmpty());
    };
    if (!t) {
        loaded_ = 0;
        return tell(tr("Play a song, and its lyrics show up here."));
    }
    if (t->id == loaded_) return tick();
    loaded_ = t->id;
    tell(tr("Looking for lyrics…"));
    pool_.clear();
    pool_.start([this, tell, id = t->id, path = t->path] {
        Lyrics found;
        try {
            found = find_lyrics(path);
        } catch (const std::exception&) {  // unreadable: as good as none
        }
        QMetaObject::invokeMethod(this, [this, tell, id, found = std::move(found)] {
            if (id != loaded_) return;  // an earlier song
            if (found.lines.empty())
                return tell(tr("No lyrics for this song yet.\n\nPut a text file with the same name next to the song, for example “Song.lrc” for "
                               "“Song.mp3”, or write the lyrics into the song's tags, and they show up here. offbeat never looks for them online."));
            tell({});
            text_->show_lyrics(found);
            tick();
        }, Qt::QueuedConnection);
    });
}

void LyricsPage::tick() {
    if (isVisible()) text_->follow(controller_.position());
}

}  // namespace offbeat
