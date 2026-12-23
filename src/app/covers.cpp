#include "app/covers.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QGuiApplication>
#include <QIconEngine>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QPixmapCache>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>

#include "library/library.h"

namespace offbeat {
namespace {

constexpr int kStored = 400;  // pixels, enough for the largest cover shown at twice the size

QString key(const Track& t) {  // one picture per album, not per song
    if (t.album.empty()) return QString::fromUtf8(QByteArray::fromStdString(t.path).toPercentEncoding("/"));
    const std::string folder = std::filesystem::path(t.path).parent_path().native();
    return QString::fromStdString(t.album) + '\n' + QString::fromUtf8(QByteArray::fromStdString(folder).toPercentEncoding("/"));
}

QString cover_name(const Track& t) { return QString::fromStdString(!t.album.empty() ? t.album : t.title); }

QImage decode(const std::vector<unsigned char>& bytes) {
    QByteArray data = QByteArray::fromRawData(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
    QBuffer buffer(&data);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    const QSize full = reader.size();
    if (full.isValid()) reader.setScaledSize(full.scaled(kStored, kStored, Qt::KeepAspectRatioByExpanding));
    const QImage image = reader.read();
    if (image.isNull()) return {};
    const int side = std::min(image.width(), image.height());
    return image.copy((image.width() - side) / 2, (image.height() - side) / 2, side, side)
        .scaled(kStored, kStored, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
}

QPainterPath heart() {
    QPainterPath p({12, 20.5});
    p.cubicTo(4.5, 14.8, 2.8, 11.8, 2.8, 8.9);
    p.cubicTo(2.8, 5.9, 5.1, 4, 7.6, 4);
    p.cubicTo(9.5, 4, 11.1, 5, 12, 6.7);
    p.cubicTo(12.9, 5, 14.5, 4, 16.4, 4);
    p.cubicTo(18.9, 4, 21.2, 5.9, 21.2, 8.9);
    p.cubicTo(21.2, 11.8, 19.5, 14.8, 12, 20.5);
    return p;
}

void draw_icon(QPainter& p, Icon icon, const QColor& c) {  // on a 24 x 24 grid
    const auto line = [&](std::initializer_list<QPointF> points) { p.drawPolyline(QPolygonF(QList<QPointF>(points))); };
    const auto fill = [&](std::initializer_list<QPointF> points) {
        p.setBrush(c);
        p.drawPolygon(QPolygonF(QList<QPointF>(points)));
        p.setBrush(Qt::NoBrush);
    };
    const auto speaker = [&] { fill({{4, 9.5}, {7.5, 9.5}, {11.5, 6}, {11.5, 18}, {7.5, 14.5}, {4, 14.5}}); };
    switch (icon) {
    case Icon::home: line({{4, 11}, {12, 4}, {20, 11}}); line({{6, 10}, {6, 20}, {10, 20}, {10, 14.5}, {14, 14.5}, {14, 20}, {18, 20}, {18, 10}}); break;
    case Icon::library: line({{5, 4}, {5, 20}}); line({{10, 4}, {10, 20}}); line({{14.5, 4.5}, {19.5, 19.5}}); break;
    case Icon::heart: p.drawPath(heart()); break;
    case Icon::heart_full: p.setBrush(c); p.drawPath(heart()); break;
    case Icon::queue: line({{4, 6}, {20, 6}}); line({{4, 12}, {13, 12}}); line({{4, 18}, {13, 18}}); fill({{16.5, 12}, {21, 15}, {16.5, 18}}); break;
    case Icon::settings:
        for (const auto& [y, x] : {std::pair{6., 15.}, {12., 8.}, {18., 13.}}) {
            line({{4, y}, {x - 2.2, y}});
            line({{x + 2.2, y}, {20, y}});
            p.drawEllipse(QPointF(x, y), 2.2, 2.2);
        }
        break;
    case Icon::equaliser:
        for (const auto& [x, y] : {std::pair{6., 9.}, {12., 15.}, {18., 7.}}) {
            line({{x, 4}, {x, 20}});
            p.fillRect(QRectF(x - 2.6, y - 1.6, 5.2, 3.2), c);
        }
        break;
    case Icon::play: fill({{8, 5}, {19, 12}, {8, 19}}); break;
    case Icon::pause: p.fillRect(QRectF(6.5, 5, 4, 14), c); p.fillRect(QRectF(13.5, 5, 4, 14), c); break;
    case Icon::next: fill({{6, 6}, {15, 12}, {6, 18}}); line({{18, 6}, {18, 18}}); break;
    case Icon::previous: fill({{18, 6}, {9, 12}, {18, 18}}); line({{6, 6}, {6, 18}}); break;
    case Icon::shuffle:
        line({{3.5, 7}, {7.5, 7}, {15.5, 17}, {20, 17}});
        line({{3.5, 17}, {7.5, 17}, {9.8, 14.2}});
        line({{13.2, 9.8}, {15.5, 7}, {20, 7}});
        line({{17.5, 4.5}, {20, 7}, {17.5, 9.5}});
        line({{17.5, 14.5}, {20, 17}, {17.5, 19.5}});
        break;
    case Icon::repeat_one:
    case Icon::repeat:
        line({{4, 11}, {4, 7}, {20, 7}});
        line({{17.5, 4.5}, {20, 7}, {17.5, 9.5}});
        line({{20, 13}, {20, 17}, {4, 17}});
        line({{6.5, 14.5}, {4, 17}, {6.5, 19.5}});
        if (icon == Icon::repeat_one) line({{10.8, 11}, {12.3, 10}, {12.3, 14.2}});
        break;
    case Icon::volume: speaker(); p.drawArc(QRectF(10, 8, 7, 8), -60 * 16, 120 * 16); p.drawArc(QRectF(8.5, 5, 12, 14), -60 * 16, 120 * 16); break;
    case Icon::mute: speaker(); line({{15, 9.5}, {20, 14.5}}); line({{20, 9.5}, {15, 14.5}}); break;
    case Icon::plus: line({{12, 5}, {12, 19}}); line({{5, 12}, {19, 12}}); break;
    case Icon::search: p.drawEllipse(QPointF(10.5, 10.5), 6, 6); line({{15, 15}, {20, 20}}); break;
    case Icon::playlist: line({{4, 6}, {17, 6}}); line({{4, 11}, {17, 11}}); line({{4, 16}, {10, 16}}); p.drawEllipse(QPointF(15, 18), 2.4, 2.4); line({{17.4, 18}, {17.4, 11}}); break;
    case Icon::back: line({{14.5, 5}, {7.5, 12}, {14.5, 19}}); break;
    case Icon::lyrics:  // a speech bubble with two lines
        line({{4, 5}, {20, 5}, {20, 16.5}, {11, 16.5}, {7, 20}, {7, 16.5}, {4, 16.5}, {4, 5}});
        line({{8, 9}, {16, 9}});
        line({{8, 12.7}, {13, 12.7}});
        break;
    case Icon::year: {  // a five-pointed star
        QPolygonF star;
        for (int i = 0; i < 10; ++i) {
            const double r = i % 2 ? 3.6 : 8.6, a = std::numbers::pi * (i / 5.0 - 0.5);
            star << QPointF(12 + r * std::cos(a), 12.8 + r * std::sin(a));
        }
        p.drawPolygon(star);
        break;
    }
    case Icon::moon: {  // a crescent: a disc with a smaller one taken out at the top right
        QPainterPath disc, bite;
        disc.addEllipse(QPointF(12, 12), 8, 8);
        bite.addEllipse(QPointF(16.5, 8), 7, 7);
        p.drawPath(disc.subtracted(bite));
        break;
    }
    }
}

}  // namespace

QPixmap icon_pixmap(Icon icon, int size, const QColor& c, qreal dpr) {
    QPixmap pixmap(QSize(size, size) * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 24.0, size / 24.0);
    p.setPen(QPen(c, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    draw_icon(p, icon, c);
    return pixmap;
}

namespace {
class LiveIcon : public QIconEngine {
public:
    LiveIcon(Icon i, const QColor* normal, const QColor* checked) : icon_(i), normal_(normal), checked_(checked) {}
    QIconEngine* clone() const override { return new LiveIcon(*this); }
    void paint(QPainter* p, const QRect& r, QIcon::Mode mode, QIcon::State state) override {
        const qreal dpr = p->device() ? p->device()->devicePixelRatioF() : 1;
        p->drawPixmap(r, scaledPixmap(r.size(), mode, state, dpr));
    }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override { return scaledPixmap(size, mode, state, 1); }
    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        const QColor& c = mode == QIcon::Disabled ? colour::faint : state == QIcon::On ? *checked_ : mode == QIcon::Active ? colour::text : *normal_;
        return icon_pixmap(icon_, std::min(size.width(), size.height()), c, scale);
    }
    QString key() const override { return QStringLiteral("offbeat"); }

private:
    Icon icon_;
    const QColor *normal_, *checked_;
};
}  // namespace

QIcon icon(Icon i, const QColor* normal, const QColor* checked) { return QIcon(new LiveIcon(i, normal, checked)); }

QIcon app_icon() {  // as packaging/offbeat.svg
    QPixmap pixmap(256, 256);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(2, 2);
    p.setPen(Qt::NoPen);
    QLinearGradient back(0, 4, 0, 124);
    back.setColorAt(0, QColor(0xf9, 0xbd, 0x7c));
    back.setColorAt(1, QColor(0xe2, 0x7d, 0x3c));
    p.setBrush(back);
    p.drawRoundedRect(QRectF(4, 4, 120, 120), 28, 28);
    const int tops[] = {50, 34, 44, 18, 48}, heights[] = {28, 60, 40, 60, 32};  // the fourth is off the beat
    for (int i = 0; i < 5; ++i) {
        p.setBrush(i == 3 ? QColor(0xff, 0xf8, 0xee) : QColor(0x2a, 0x1a, 0x12));
        p.drawRoundedRect(QRectF(22 + i * 18, tops[i], 12, heights[i]), 6, 6);
    }
    return pixmap;
}

QImage generated_cover(const QString& name, int size) {
    const QByteArray h = QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Md5);
    const auto at = [&](int i) { return static_cast<int>(static_cast<unsigned char>(h[i])); };
    static constexpr struct { QRgb from, to, ink; } kPalettes[] = {
        {0x27455c, 0x13212e, 0x8fc1d9}, {0x5a3348, 0x26151f, 0xe59aa9}, {0x2d5248, 0x13251f, 0x93cdb1}, {0x5c4426, 0x281c0f, 0xeabd7c},
        {0x3c3b66, 0x19182e, 0xaba9e6}, {0x623a2c, 0x291611, 0xf0a587}, {0x3f4d2a, 0x1a2110, 0xc3d089}, {0x35505f, 0x2a1a2c, 0xf2cfa0},
    };
    const auto& pal = kPalettes[at(0) % std::size(kPalettes)];
    QImage image(size, size, QImage::Format_RGB32);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 100.0, size / 100.0);
    QLinearGradient g(0, 0, at(1) % 100, 100);
    g.setColorAt(0, QColor(pal.from));
    g.setColorAt(1, QColor(pal.to));
    p.fillRect(0, 0, 100, 100, g);
    QColor ink(pal.ink);
    const double x = 25 + at(2) % 50, y = 25 + at(3) % 50;
    switch (at(4) % 5) {
    case 0:  // rings
        for (int r = 8; r < 110; r += 9) {
            ink.setAlphaF(std::max(0.12f, 0.75f - r / 130.f));
            p.setPen(QPen(ink, 2));
            p.drawEllipse(QPointF(x, y), r, r);
        }
        break;
    case 1:  // a sun over waves
        p.setPen(Qt::NoPen);
        ink.setAlphaF(0.9f);
        p.setBrush(ink);
        p.drawEllipse(QPointF(x, 42), 17, 17);
        for (int i = 0; i < 4; ++i) {
            QPainterPath wave({0, 100});
            for (int s = 0; s <= 100; s += 4) wave.lineTo(s, 52 + i * 12 + 4 * std::sin((s + at(5 + i)) / 14.0));
            wave.lineTo(100, 100);
            p.setBrush(QColor(pal.to).lighter(100 + 22 * (4 - i)));
            p.drawPath(wave);
        }
        break;
    case 2:  // bars
        p.setPen(Qt::NoPen);
        for (int i = 0; i < 9; ++i) {
            const double bar = 14 + at(5 + i) % 62;
            ink.setAlphaF(0.35f + 0.06f * i);
            p.setBrush(ink);
            p.drawRoundedRect(QRectF(11 + i * 9, 88 - bar, 6, bar), 3, 3);
        }
        break;
    case 3:  // two discs
        p.setPen(Qt::NoPen);
        ink.setAlphaF(0.55f);
        p.setBrush(ink);
        p.drawEllipse(QPointF(x, 50), 27, 27);
        p.setBrush(QColor(255, 255, 255, 45));
        p.drawEllipse(QPointF(100 - x, 50 + y / 4 - 12), 24, 24);
        break;
    default:  // slanting lines
        p.translate(50, 50);
        p.rotate(25 + at(5) % 40);
        for (int i = -8; i <= 8; ++i) {
            ink.setAlphaF(0.2f + at(6 + (i + 8) % 9) / 400.f);
            p.setPen(QPen(ink, 2 + at(7 + (i + 8) % 8) % 4, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(i * 9, -45 + at(6 + (i + 8) % 9) % 60), QPointF(i * 9, 80));
        }
    }
    return image;
}

QImage square_picture(const QString& file, QString* error) {
    constexpr int kSide = 400;
    QImageReader reader(file);
    reader.setAutoTransform(true);  // photos taken sideways
    reader.setDecideFormatFromContent(true);
    if (const QSize s = reader.size(); std::min(s.width(), s.height()) > kSide)  // saves decoding all of a large photo
        reader.setScaledSize(s.scaled(kSide, kSide, Qt::KeepAspectRatioByExpanding));
    QImage image = reader.read();
    if (image.isNull()) {
        *error = reader.errorString();
        return {};
    }
    const int side = std::min(image.width(), image.height());
    image = image.copy((image.width() - side) / 2, (image.height() - side) / 2, side, side);
    if (side > kSide) image = image.scaled(kSide, kSide, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QImage out(image.size(), QImage::Format_RGB32);
    out.fill(colour::panel);  // behind transparent pictures
    QPainter(&out).drawImage(0, 0, image);
    return out;
}

Covers::Covers() {
    pool_.setMaxThreadCount(2);
    pool_.setThreadPriority(QThread::LowPriority);
    QPixmapCache::setCacheLimit(64 * 1024);
}

Covers::~Covers() {
    pool_.clear();
    pool_.waitForDone();
    if (!temp_.isEmpty()) QDir(temp_).removeRecursively();
}

const QImage* Covers::load(const Track& t) {
    const QString k = key(t);
    if (const QImage* image = images_.object(k)) return image->isNull() ? nullptr : image;
    if (pending_.contains(k)) return nullptr;
    pending_.insert(k);
    // shortcut: an album takes its cover from whichever of its songs is drawn first, look at the others when people miss covers
    pool_.start([this, k, path = t.path] {
        QImage image;
        if (const auto bytes = cover_art(path); !bytes.empty()) image = decode(bytes);
        QMetaObject::invokeMethod(this, [this, k, image] {
            pending_.remove(k);
            images_.insert(k, new QImage(image), image.isNull() ? 1 : kStored * kStored * 4 / 1024);
            if (!image.isNull()) emit loaded();
        }, Qt::QueuedConnection);
    });
    return nullptr;
}

QPixmap Covers::get(const Track& t, int size) {
    const QString name = cover_name(t), real = QString("c%1 %2").arg(size).arg(key(t)), made = QString("g%1 %2").arg(size).arg(name);
    QPixmap pixmap;
    if (QPixmapCache::find(real, &pixmap)) return pixmap;
    if (const QImage* image = load(t)) {
        pixmap = QPixmap::fromImage(image->scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        QPixmapCache::insert(real, pixmap);
    } else if (!QPixmapCache::find(made, &pixmap)) {
        pixmap = QPixmap::fromImage(generated_cover(name, size));
        QPixmapCache::insert(made, pixmap);
    }
    return pixmap;
}

QPixmap Covers::collage(const std::vector<const Track*>& tracks, int size) {
    if (tracks.empty()) return QPixmap::fromImage(generated_cover({}, size));
    if (tracks.size() < 4) return get(*tracks[0], size);
    QPixmap pixmap(size, size);
    QPainter p(&pixmap);
    const int half = (size + 1) / 2;
    for (int i = 0; i < 4; ++i) p.drawPixmap(i % 2 * (size - half), i / 2 * (size - half), get(*tracks[static_cast<std::size_t>(i)], half));
    return pixmap;
}

QImage Covers::image(const Track& t) {
    if (const QImage* image = load(t)) return *image;
    const QString made = "accent " + cover_name(t);  // kept, so that the same song gives the same key
    QImage* cached = images_.object(made);
    if (!cached) images_.insert(made, cached = new QImage(generated_cover(cover_name(t), 48)), 9);
    return *cached;
}

QString Covers::file(const Track& t) {
    if (temp_.isEmpty()) {
        temp_ = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QString("/now-playing-%1").arg(QCoreApplication::applicationPid());
        QDir().mkpath(temp_);
    }
    const QImage* image = load(t);
    const QString name = cover_name(t);
    const QString path = temp_ + '/' + QString::fromLatin1(QCryptographicHash::hash((key(t) + (image ? "c" : "g")).toUtf8(), QCryptographicHash::Md5).toHex()) + ".png";
    if (!QFile::exists(path) && !(image ? *image : generated_cover(name, kStored)).save(path)) return {};
    return path;
}

void Covers::draw(QPainter* p, const QRectF& where, const QPixmap& pixmap, qreal radius) {
    p->save();
    p->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    QBrush brush(pixmap);
    brush.setTransform(QTransform::fromTranslate(where.x(), where.y()).scale(where.width() / pixmap.width(), where.height() / pixmap.height()));
    p->setBrush(brush);
    p->setPen(Qt::NoPen);
    p->drawRoundedRect(where, radius, radius);
    p->restore();
}

}  // namespace offbeat
