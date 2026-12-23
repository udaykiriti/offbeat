#include "app/yearpage.h"

#include <QApplication>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QGridLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <algorithm>

#include "app/playerbar.h"

namespace offbeat {
namespace {

QLabel* label(const QString& text, const char* name) {
    auto* l = new QLabel(text);
    l->setObjectName(name);
    l->setTextFormat(Qt::PlainText);
    return l;
}

Elided* elided(const QString& text, const char* name) {
    auto* l = new Elided(text);
    l->setObjectName(name);
    l->setTextFormat(Qt::PlainText);
    l->setToolTip(text.toHtmlEscaped());
    return l;
}

QString duration(double seconds) {
    const int m = static_cast<int>(seconds / 60 + 0.5);
    return m < 60 ? QObject::tr("%1 min").arg(m) : QObject::tr("%1 h %2 min").arg(m / 60).arg(m % 60);
}

QString hours(double seconds) { return QObject::tr("%L1 hours").arg(static_cast<int>(seconds / 3600)); }

QString day(std::int64_t t) { return QLocale().toString(QDateTime::fromSecsSinceEpoch(t).date(), "d MMMM"); }

template <std::size_t N>
std::size_t busiest(const std::array<double, N>& a) { return static_cast<std::size_t>(std::max_element(a.begin(), a.end()) - a.begin()); }

QString month_name(std::size_t m) { return QLocale().standaloneMonthName(static_cast<int>(m) + 1); }
QString hour_name(std::size_t h) { return QLocale().toString(QTime(static_cast<int>(h), 0), QLocale::ShortFormat); }

std::vector<QString> month_letters() {
    std::vector<QString> out;
    for (int m = 1; m <= 12; ++m) out.push_back(QLocale().standaloneMonthName(m, QLocale::NarrowFormat));
    return out;
}

std::vector<QString> hour_marks() {
    std::vector<QString> out(24);
    for (int h = 0; h < 24; h += 6) out[static_cast<std::size_t>(h)] = QString::number(h);
    return out;
}

struct Highlight {
    QString kind, text, line;
};

std::vector<Highlight> highlights(const YearStats& s) {
    std::vector<Highlight> out;
    if (s.replayed.track) out.push_back({QObject::tr("ON REPEAT"), qs(s.replayed.name), QObject::tr("%1 times on %2").arg(s.replayed.plays).arg(day(s.replayed_on))});
    if (s.fell_for.track)
        out.push_back({QObject::tr("YOU FELL FOR"), qs(s.fell_for.name),
                       QObject::tr("%1 plays from July on, %2 before").arg(s.fell_for.plays).arg(s.fell_before)});
    if (s.streak >= 2) out.push_back({QObject::tr("LONGEST STREAK"), QObject::tr("%1 days in a row").arg(s.streak), QObject::tr("from %1").arg(day(s.streak_from))});
    if (const QString words = sound_words(s.bpm, s.energy); !words.isEmpty()) {
        const int comma = words.indexOf(", ");
        out.push_back({QObject::tr("YOUR SOUND"), comma < 0 ? words : words.left(comma), comma < 0 ? QString() : words.mid(comma + 2)});
    }
    return out;
}

// Bars with the tallest in the accent; `labels` under them, empty ones left out.
void draw_bars(QPainter& p, const QRectF& r, const double* values, std::size_t n, const std::vector<QString>& labels, const QColor& top,
               const QColor& rest, const QColor& text) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const qreal below = p.fontMetrics().height() + 6, slot = r.width() / static_cast<qreal>(n), width = slot * 0.62;
    const double most = *std::max_element(values, values + n);
    for (std::size_t i = 0; i < n; ++i) {
        const qreal h = std::max<qreal>(most > 0 ? values[i] / most * (r.height() - below) : 0, 3);
        const QRectF bar(r.left() + slot * static_cast<qreal>(i) + (slot - width) / 2, r.bottom() - below - h, width, h);
        p.setPen(Qt::NoPen);
        p.setBrush(most > 0 && values[i] == most ? top : rest);
        p.drawRoundedRect(bar, std::min<qreal>(4, width / 2), std::min<qreal>(4, width / 2));
        if (i < labels.size() && !labels[i].isEmpty()) {
            p.setPen(text);
            p.drawText(QRectF(bar.center().x() - slot, r.bottom() - below + 4, 2 * slot, below - 4), Qt::AlignHCenter | Qt::AlignTop, labels[i]);
        }
    }
    p.restore();
}

class Bars : public QWidget {
public:
    Bars(std::vector<double> values, std::vector<QString> labels) : values_(std::move(values)), labels_(std::move(labels)) {
        setMinimumHeight(130);
        setFocusPolicy(Qt::NoFocus);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        QFont f = font();
        f.setPointSizeF(8.5);
        p.setFont(f);
        draw_bars(p, rect(), values_.data(), values_.size(), labels_, colour::accent, colour::line, colour::dim);
    }

private:
    std::vector<double> values_;
    std::vector<QString> labels_;
};

class Cover : public QWidget {  // the real cover once loaded; a page update repaints it
public:
    Cover(Shared& shared, TrackId track, QString name, int size) : shared_(shared), track_(track), name_(std::move(name)) { setFixedSize(size, size); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const int px = static_cast<int>(width() * devicePixelRatioF());
        const Track* t = shared_.catalog.find(track_);
        Covers::draw(&p, rect(), t ? shared_.covers.get(*t, px) : QPixmap::fromImage(generated_cover(name_, px)), 6);
    }

private:
    Shared& shared_;
    TrackId track_;
    QString name_;
};

QFrame* card(int spacing = 10) {
    auto* f = new QFrame;
    f->setObjectName("card");
    auto* v = new QVBoxLayout(f);
    v->setContentsMargins(18, 16, 18, 16);
    v->setSpacing(spacing);
    return f;
}

QImage cover_of(const Ranked& r, const Catalog& catalog, int size) {
    QImage image;
    if (const Track* t = catalog.find(r.track)) {
        const auto bytes = cover_art(t->path);
        image.loadFromData(bytes.data(), static_cast<int>(bytes.size()));
    }
    if (image.isNull()) return generated_cover(qs(r.name), size);
    const int side = std::min(image.width(), image.height());
    return image.copy((image.width() - side) / 2, (image.height() - side) / 2, side, side).scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

}  // namespace

QString sound_words(double bpm, double energy) {
    if (energy < 0) return {};
    QString words = energy >= 0.6 ? QObject::tr("Mostly upbeat") : energy >= 0.4 ? QObject::tr("Calm and lively by turns") : QObject::tr("Mostly calm");
    if (bpm > 0) words += ", " + QObject::tr("around %1 BPM").arg(qRound(bpm));
    return words;
}

bool enough_music(const YearStats& s) { return s.seconds >= 3600; }

QImage year_picture(const YearStats& s, const Catalog& catalog) {
    constexpr int kWidth = 1080, kHeight = 1920, kMargin = 80, kInner = kWidth - 2 * kMargin;
    QImage image(kWidth, kHeight, QImage::Format_RGB32);
    image.fill(colour::window);
    QPainter p(&image);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    QRadialGradient glow(QPointF(kWidth * 0.85, 120), 900);
    QColor soft = colour::accent;
    soft.setAlpha(70);
    glow.setColorAt(0, soft);
    glow.setColorAt(1, Qt::transparent);
    p.fillRect(image.rect(), glow);

    const auto font = [](int pixels, int weight) {
        QFont f = QApplication::font();
        f.setPixelSize(pixels);
        f.setWeight(static_cast<QFont::Weight>(weight));
        return f;
    };
    const auto text = [&](const QRectF& r, const QString& t, const QFont& f, const QColor& c, int align = Qt::AlignLeft | Qt::AlignVCenter) {
        p.setFont(f);
        p.setPen(c);
        p.drawText(r, align, QFontMetrics(f).elidedText(t, Qt::ElideRight, static_cast<int>(r.width())));
    };
    QFont kicker = font(30, 700);
    kicker.setLetterSpacing(QFont::AbsoluteSpacing, 4);
    text({kMargin, 80, kInner, 50}, QObject::tr("YOUR YEAR IN MUSIC"), kicker, colour::accent);
    text({kMargin, 130, kInner, 190}, QString::number(s.year), font(180, 800), colour::text);
    text({kMargin, 340, kInner, 80}, hours(s.seconds), font(68, 700), colour::text);
    text({kMargin, 420, kInner, 50},
         QObject::tr("%L1 songs · %L2 artists · %L3 new to you").arg(s.songs).arg(s.artists).arg(s.new_artists), font(32, 400), colour::dim);

    const auto heading = [&](qreal x, qreal y, qreal w, const QString& t) { text({x, y, w, 50}, t, font(38, 700), colour::text); };
    heading(kMargin, 510, kInner, QObject::tr("Top songs"));
    for (std::size_t i = 0; i < s.top_songs.size(); ++i) {
        const Ranked& r = s.top_songs[i];
        const qreal y = 575 + 100 * static_cast<qreal>(i);
        text({kMargin, y, 40, 84}, QString::number(i + 1), font(34, 700), colour::accent);
        QPainterPath round;
        round.addRoundedRect(QRectF(kMargin + 50, y, 84, 84), 10, 10);
        p.save();
        p.setClipPath(round);
        p.drawImage(QRectF(kMargin + 50, y, 84, 84), cover_of(r, catalog, 168));
        p.restore();
        text({kMargin + 160, y + 4, kInner - 360.0, 44}, qs(r.name), font(34, 600), colour::text);
        text({kMargin + 160, y + 44, kInner - 360.0, 36}, qs(r.line), font(28, 400), colour::dim);
        text({kMargin + kInner - 190.0, y, 190, 84}, duration(r.seconds), font(28, 400), colour::dim, Qt::AlignRight | Qt::AlignVCenter);
    }

    const qreal half = (kInner - 40) / 2.0;
    for (const auto& [x, title, list] : {std::tuple{qreal(kMargin), QObject::tr("Top artists"), &s.top_artists},
                                         std::tuple{kMargin + half + 40, QObject::tr("Top albums"), &s.top_albums}}) {
        heading(x, 1100, half, title);
        for (std::size_t i = 0; i < list->size(); ++i) {
            const qreal y = 1160 + 52 * static_cast<qreal>(i);
            text({x, y, 40, 48}, QString::number(i + 1), font(30, 700), colour::accent);
            text({x + 44, y, half - 44, 48}, qs((*list)[i].name), font(30, 500), colour::text);
        }
    }

    const QRectF chart(kMargin, 1450, kInner, 200);
    p.setPen(Qt::NoPen);
    p.setBrush(colour::panel);
    p.drawRoundedRect(chart, 24, 24);
    text(chart.adjusted(30, 18, -30, 0).adjusted(0, 0, 0, -140), QObject::tr("Busiest month: %1").arg(month_name(busiest(s.months))), font(30, 600), colour::text);
    p.setFont(font(22, 500));
    draw_bars(p, chart.adjusted(30, 70, -30, -14), s.months.data(), 12, month_letters(), colour::accent, colour::line, colour::dim);

    std::vector<Highlight> tiles = highlights(s);
    if (tiles.size() < 2) tiles.push_back({QObject::tr("FAVOURITE HOUR"), QObject::tr("Around %1").arg(hour_name(busiest(s.hours))), {}});
    for (std::size_t i = 0; i < std::min<std::size_t>(2, tiles.size()); ++i) {
        const QRectF tile(kMargin + (half + 40) * static_cast<qreal>(i), 1680, half, 150);
        p.setPen(Qt::NoPen);
        p.setBrush(colour::panel);
        p.drawRoundedRect(tile, 24, 24);
        QFont small = font(22, 700);
        small.setLetterSpacing(QFont::AbsoluteSpacing, 2);
        text(tile.adjusted(26, 18, -26, -100), tiles[i].kind, small, colour::accent);
        text(tile.adjusted(26, 52, -26, -54), tiles[i].text, font(32, 700), colour::text);
        text(tile.adjusted(26, 98, -26, -16), tiles[i].line, font(24, 400), colour::dim);
    }
    text({kMargin, 1850, kInner, 40}, QObject::tr("offbeat · counted on this computer, nothing sent anywhere"), font(22, 400), colour::dim,
         Qt::AlignHCenter | Qt::AlignVCenter);
    return image;
}

YearPage::YearPage(std::string db, Shared& shared) : db_(std::move(db)), shared_(shared) {
    pool_.setMaxThreadCount(1);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(24, 26, 12, 0);
    v->setSpacing(12);
    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 12, 0);
    top->setSpacing(12);
    top->addWidget(label(tr("Your year in music"), "title"));
    top->addStretch();
    save_ = new QPushButton(tr("Save as picture"));
    save_->setObjectName("secondary");
    save_->setCursor(Qt::PointingHandCursor);
    save_->setFocusPolicy(Qt::TabFocus);
    connect(save_, &QPushButton::clicked, this, &YearPage::save_picture);
    top->addWidget(save_);
    v->addLayout(top);
    picker_ = new QHBoxLayout;
    picker_->setSpacing(8);
    picker_->addStretch();
    year_buttons_ = new QButtonGroup(this);
    connect(year_buttons_, &QButtonGroup::idClicked, this, &YearPage::load);
    v->addLayout(picker_);
    line_ = label(tr("Counted from what you played here and on your phone. Nothing leaves this computer."), "dim");
    line_->setWordWrap(true);
    v->addWidget(line_);
    scroll_ = new QScrollArea;
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->setFocusPolicy(Qt::NoFocus);
    v->addWidget(scroll_, 1);
    save_->setEnabled(false);
    connect(&shared_.covers, &Covers::loaded, this, qOverload<>(&QWidget::update));
}

void YearPage::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    load(stats_.year ? stats_.year : QDate::currentDate().year());  // the history may have grown
}

void YearPage::load(int year) {
    const int ticket = ++asked_;
    pool_.start([this, year, ticket] {
        std::vector<int> years;
        YearStats s;
        QString error;
        try {
            const Library lib(db_);
            years = lib.play_years();
            s = lib.year_stats(year);
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        QMetaObject::invokeMethod(
            this,
            [this, ticket, years = std::move(years), s = std::move(s), error]() mutable {
                if (ticket != asked_) return;  // a newer one is on its way
                shown_ = ticket;
                if (!error.isEmpty()) return line_->setText(error);
                show_stats(std::move(years), std::move(s));
            },
            Qt::QueuedConnection);
    });
}

void YearPage::show_stats(std::vector<int> years, YearStats s) {
    if (years != years_) {
        for (QAbstractButton* b : year_buttons_->buttons()) delete b;
        for (const int y : years) {
            auto* b = new QPushButton(QString::number(y));
            b->setObjectName("tab");
            b->setCheckable(true);
            b->setCursor(Qt::PointingHandCursor);
            b->setFocusPolicy(Qt::TabFocus);
            year_buttons_->addButton(b, y);
            picker_->insertWidget(picker_->count() - 1, b);
        }
        years_ = std::move(years);
    }
    if (auto* b = year_buttons_->button(s.year)) b->setChecked(true);
    stats_ = std::move(s);
    const YearStats& y = stats_;
    const bool enough = enough_music(y);
    save_->setEnabled(enough);
    auto* page = new QWidget;
    page->setObjectName("page");
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(0, 4, 12, 20);
    v->setSpacing(14);
    if (!enough) {
        const bool other = std::any_of(years_.begin(), years_.end(), [&](int x) { return x != y.year; });
        auto* c = card(6);
        c->setObjectName("welcome");
        c->layout()->setContentsMargins(24, 22, 24, 22);
        c->layout()->addWidget(label(tr("Not enough music in %1 yet").arg(y.year), "section"));
        auto* text = label((y.seconds > 0 ? tr("Only %1 so far. After an hour of listening there is enough to sum up.").arg(duration(y.seconds))
                                          : tr("Play some songs here or on your phone, and your year fills in.")) +
                               (other ? " " + tr("Or pick another year above.") : QString()),
                           "empty");
        text->setWordWrap(true);
        text->setStyleSheet("padding: 0");
        c->layout()->addWidget(text);
        v->addWidget(c);
        v->addStretch();
        return scroll_->setWidget(page);
    }

    auto* numbers = new QHBoxLayout;
    numbers->setSpacing(14);
    for (const auto& [big, small] : {std::pair{hours(y.seconds), tr("of music")}, {QLocale().toString(y.songs), tr("songs")},
                                     {QLocale().toString(y.artists), tr("artists")}, {QLocale().toString(y.new_artists), tr("new artists")}}) {
        auto* c = card(2);
        c->layout()->addWidget(label(big, "title"));
        c->layout()->addWidget(label(small, "dim"));
        numbers->addWidget(c, 1);
    }
    v->addLayout(numbers);

    auto* tops = new QHBoxLayout;
    tops->setSpacing(14);
    for (const auto& [title, list] : {std::pair{tr("Top songs"), &y.top_songs}, {tr("Top artists"), &y.top_artists}, {tr("Top albums"), &y.top_albums}}) {
        auto* c = card();
        c->layout()->addWidget(label(title, "section"));
        for (std::size_t i = 0; i < list->size(); ++i) {
            const Ranked& r = (*list)[i];
            auto* row = new QHBoxLayout;
            row->setSpacing(10);
            auto* n = label(QString::number(i + 1), "dim");
            n->setFixedWidth(14);
            row->addWidget(n);
            row->addWidget(new Cover(shared_, r.track, qs(r.name), 42));
            auto* words = new QVBoxLayout;
            words->setSpacing(0);
            words->addWidget(elided(qs(r.name), "songtitle"));
            words->addWidget(elided(r.line.empty() ? duration(r.seconds) : qs(r.line) + " · " + duration(r.seconds), "time"));
            row->addLayout(words, 1);
            static_cast<QVBoxLayout*>(c->layout())->addLayout(row);
        }
        static_cast<QVBoxLayout*>(c->layout())->addStretch();
        tops->addWidget(c, 1);
    }
    v->addLayout(tops);

    auto* charts = new QHBoxLayout;
    charts->setSpacing(14);
    const auto chart = [&](const QString& title, const QString& line, std::vector<double> values, std::vector<QString> labels) {
        auto* c = card(4);
        c->layout()->addWidget(label(title, "section"));
        c->layout()->addWidget(label(line, "dim"));
        c->layout()->addWidget(new Bars(std::move(values), std::move(labels)));
        charts->addWidget(c, 1);
    };
    const std::size_t month = busiest(y.months), hour = busiest(y.hours);
    chart(tr("Busiest month: %1").arg(month_name(month)), tr("%1 of music").arg(duration(y.months[month])), {y.months.begin(), y.months.end()}, month_letters());
    chart(tr("Your hour: around %1").arg(hour_name(hour)), tr("When your songs start, over the day"), {y.hours.begin(), y.hours.end()}, hour_marks());
    v->addLayout(charts);

    auto* grid = new QGridLayout;
    grid->setSpacing(14);
    const auto list = highlights(y);
    for (std::size_t i = 0; i < list.size(); ++i) {
        auto* c = card(2);
        c->layout()->addWidget(label(list[i].kind, "kind"));
        c->layout()->addWidget(elided(list[i].text, "section"));
        if (!list[i].line.isEmpty()) c->layout()->addWidget(label(list[i].line, "dim"));
        grid->addWidget(c, static_cast<int>(i / 2), static_cast<int>(i % 2));
    }
    v->addLayout(grid);
    v->addStretch();
    const int at = scroll_->verticalScrollBar()->value();
    scroll_->setWidget(page);  // deletes the old one
    scroll_->verticalScrollBar()->setValue(at);
}

void YearPage::save_picture() {
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    QString file = QFileDialog::getSaveFileName(this, tr("Save as picture"), folder + "/" + tr("My year in music %1.png").arg(stats_.year),
                                                tr("PNG picture (*.png)"));
    if (file.isEmpty()) return;
    if (!file.endsWith(".png", Qt::CaseInsensitive)) file += ".png";
    line_->setText(year_picture(stats_, shared_.catalog).save(file, "PNG") ? tr("Saved as %1.").arg(QDir::toNativeSeparators(file))
                                                                           : tr("Could not save %1. Is the folder writable?").arg(QDir::toNativeSeparators(file)));
}

}  // namespace offbeat
