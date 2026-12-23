// Pictures: covers loaded in the background, generated covers, and icons. All drawn, as QtSvg may be missing.
#pragma once
#include <QCache>
#include <QIcon>
#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QThreadPool>

#include "app/theme.h"
#include "core/types.h"

namespace offbeat {

enum class Icon { home, library, heart, heart_full, queue, settings, play, pause, next, previous, shuffle, repeat, repeat_one,
                  volume, mute, plus, search, playlist, back, lyrics, equaliser, moon, year };
QPixmap icon_pixmap(Icon icon, int size, const QColor& colour, qreal dpr);
// Drawn when shown, at any scale, in the colours of the theme at that moment: pass a colour:: role.
QIcon icon(Icon i, const QColor* normal = &colour::dim, const QColor* checked = &colour::accent);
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
    // The cover now on show, small: the real one once loaded, else the generated one. For the accent.
    QImage image(const Track& t);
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
