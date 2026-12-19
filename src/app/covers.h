// Pictures: covers loaded in the background, generated covers, and icons. All drawn, as QtSvg may be missing.
#pragma once
#include <QCache>
#include <QIcon>
#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QThreadPool>

#include "core/types.h"

namespace offbeat {

namespace colour {  // the same values as in style.qss
inline const QColor window{0x12, 0x14, 0x18}, panel{0x1a, 0x1d, 0x23}, hover{0x24, 0x28, 0x30}, line{0x2b, 0x30, 0x39};
inline const QColor text{0xec, 0xe9, 0xe3}, dim{0xa6, 0xa8, 0xad}, accent{0xf2, 0xa6, 0x5a}, on_accent{0x1c, 0x13, 0x09};
}  // namespace colour

enum class Icon { home, library, heart, heart_full, queue, settings, play, pause, next, previous, shuffle, repeat, repeat_one,
                  volume, mute, plus, search, playlist, back, lyrics, equaliser };
QPixmap icon_pixmap(Icon icon, int size, const QColor& colour, qreal dpr);
QIcon icon(Icon i, const QColor& normal = colour::dim, const QColor& checked = colour::accent);
QIcon app_icon();

// A quiet pattern that is always the same for one name.
QImage generated_cover(const QString& name, int size);

// A picture of any size as a square of at most 400 pixels, cut around its middle. Null with a reason if unreadable.
QImage square_picture(const QString& file, QString* error);

class Covers : public QObject {
    Q_OBJECT
public:
    Covers();
    ~Covers() override;
    // Square, `size` physical pixels. At once: the generated one until the real one has been loaded.
    QPixmap get(const Track& t, int size);
    // Same, for a mix: four covers in one.
    QPixmap collage(const std::vector<const Track*>& tracks, int size);
    // As a file for other programs (media keys applet); empty while there is none.
    QString file(const Track& t);
    static void draw(QPainter* p, const QRectF& where, const QPixmap& pixmap, qreal radius);

signals:
    void loaded();

private:
    const QImage* load(const Track& t);
    QThreadPool pool_;
    QCache<QString, QImage> images_{96 * 1024};  // KiB; a null image means that there is no cover
    QSet<QString> pending_;
    QString temp_;
};

}  // namespace offbeat
