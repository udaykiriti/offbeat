// Themes: light, dark and AMOLED black, with one accent mixed into the surfaces. docs/themes.md is the spec.
#pragma once
#include <QColor>
#include <QImage>
#include <QObject>
#include <QString>
#include <QVariantAnimation>

namespace offbeat {

namespace colour {  // the colours in use now, read when painting; set by apply_palette
inline QColor window, panel, hover, line, outline, text, dim, faint, accent, on_accent, error;
}  // namespace colour

enum class Mode { system, light, dark, black };

struct Palette {
    QColor background, surface, surface_variant, divider, outline, text, text_secondary, faint, accent, on_accent, error;
    bool dark = true;
};

struct Accent {
    const char* key;  // the value of the setting theme_accent
    const char* name;
    QRgb dark, light;
};
inline constexpr Accent kAccents[] = {
    {"offbeat", "offbeat", 0xf2a65a, 0x9a4c0c}, {"blue", "Blue", 0x8ab4f8, 0x2f5fb3},  {"teal", "Teal", 0x5fd4c4, 0x00706a},
    {"green", "Green", 0x86d48f, 0x276f31},     {"amber", "Amber", 0xf2c84b, 0x7f5d00}, {"rose", "Rose", 0xf48fa8, 0xb02a55},
};
inline constexpr const char* kModes[] = {"system", "light", "dark", "black"};  // the values of theme_mode, in the order of Mode

Mode mode_from(const QString& key);  // unknown: system
Mode resolved(Mode m);               // system becomes light or dark, as the desktop is
double contrast(const QColor& a, const QColor& b);  // WCAG 2 ratio, 1 to 21
QColor accent_for(const QString& key, Mode m);      // a named accent; unknown, "cover" and "wallpaper": offbeat
Palette make_palette(Mode m, const QColor& accent);  // m is light, dark or black

// The cover's main bright colour, made readable on `background`; `fallback` for grey, black or white covers.
QColor cover_accent(const QImage& cover, const QColor& background, const QColor& fallback);

QString style_sheet(QString tmpl, const Palette& p);  // fills @role@ in style.qss
void apply_palette(const Palette& p, bool style_too = true);

// The theme chosen in the settings, applied to the whole application, following the desktop and the cover.
class Theme : public QObject {
    Q_OBJECT
public:
    Theme(const QString& mode, const QString& accent);
    void set(const QString& mode, const QString& accent);
    void set_cover(const QImage& cover);  // used while the accent is "cover"
    QString mode() const { return mode_; }
    QString accent() const { return accent_; }
    const Palette& palette() const { return palette_; }

signals:
    void changed();  // colours are new: repaint what was drawn with the old ones

private:
    void build(bool animate);
    void show(const QColor& accent, bool final);
    QString mode_, accent_;
    QImage cover_;
    Palette palette_;
    QColor target_;
    QVariantAnimation glide_;
};

}  // namespace offbeat
