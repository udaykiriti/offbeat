#include "app/theme.h"

#include <QApplication>
#include <QFile>
#include <QPalette>
#include <QStyleHints>
#include <algorithm>
#include <cmath>

namespace offbeat {
namespace {

// Each role: the accent's hue with this lightness and saturation (HSL), the way Material 3 tints its surfaces.
struct Tone {
    double l, s;
};
struct Roles {
    Tone background, surface, surface_variant, divider, outline, text, text_secondary, faint;
};
constexpr Roles kDark{{.08, .12}, {.115, .12}, {.16, .11}, {.195, .12}, {.26, .12}, {.91, .12}, {.66, .05}, {.44, .05}};
constexpr Roles kBlack{{0, 0}, {.06, .10}, {.11, .10}, {.15, .10}, {.22, .10}, {.91, .12}, {.66, .05}, {.44, .05}};
constexpr Roles kLight{{.97, .25}, {.935, .20}, {.89, .16}, {.845, .14}, {.74, .10}, {.10, .08}, {.35, .05}, {.60, .04}};

double linear(double c) { return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
double luminance(const QColor& c) { return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) + 0.0722 * linear(c.blueF()); }
QColor mix(const QColor& a, const QColor& b, double t) {
    const auto at = [t](int x, int y) { return static_cast<int>(std::lround(x * (1 - t) + y * t)); };
    return QColor(at(a.red(), b.red()), at(a.green(), b.green()), at(a.blue(), b.blue()));
}

// Lighter on a dark background, darker on a light one, until text in this colour is readable there and on the
// surface and surface-variant tinted with its hue (dark's are the lightest of dark and black).
QColor readable(QColor c, const QColor& background) {
    const bool dark = luminance(background) < 0.2;
    float h, s, l;
    c.getHslF(&h, &s, &l);
    s = std::max(s, 0.45f);  // a dull cover colour still makes a clear accent
    const Roles& r = dark ? kDark : kLight;
    const auto low = [&] {
        for (const Tone t : {r.background, r.surface, r.surface_variant})
            if (contrast(c, QColor::fromHslF(std::max(0.f, h), static_cast<float>(t.s), static_cast<float>(t.l))) < 4.5) return true;
        return contrast(c, background) < 4.5;
    };
    for (int i = 0; i < 60 && (c = QColor::fromHslF(h, s, l), low()); ++i) l = std::clamp(l + (dark ? 0.02f : -0.02f), 0.f, 1.f);
    return c;
}

}  // namespace

Mode mode_from(const QString& key) {
    for (std::size_t i = 0; i < std::size(kModes); ++i)
        if (key == kModes[i]) return static_cast<Mode>(i);
    return Mode::system;
}

Mode resolved(Mode m) {
    if (m != Mode::system) return m;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Light ? Mode::light : Mode::dark;
#else
    return Mode::dark;  // shortcut: Qt before 6.5 does not tell, dark as before themes
#endif
}

double contrast(const QColor& a, const QColor& b) {
    const double x = luminance(a), y = luminance(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

QColor accent_for(const QString& key, Mode m) {
    const Accent* a = &kAccents[0];
    for (const Accent& each : kAccents)
        if (key == each.key) a = &each;
    return QColor(resolved(m) == Mode::light ? a->light : a->dark);
}

Palette make_palette(Mode m, const QColor& accent) {
    m = resolved(m);
    const Roles& r = m == Mode::light ? kLight : m == Mode::black ? kBlack : kDark;
    const float hue = std::max(0.f, accent.hslHueF());
    const auto tone = [hue](Tone t) { return QColor::fromHslF(hue, static_cast<float>(t.s), static_cast<float>(t.l)).toRgb(); };
    Palette p;
    p.dark = m != Mode::light;
    p.background = tone(r.background);
    p.surface = tone(r.surface);
    p.surface_variant = tone(r.surface_variant);
    p.divider = tone(r.divider);
    p.outline = tone(r.outline);
    p.text = tone(r.text);
    p.text_secondary = tone(r.text_secondary);
    p.faint = tone(r.faint);
    p.accent = accent.toRgb();
    p.on_accent = p.dark ? mix(p.accent, Qt::black, 0.8) : QColor(Qt::white);
    if (contrast(p.on_accent, p.accent) < 4.5) p.on_accent = p.dark ? QColor(Qt::white) : mix(p.accent, Qt::black, 0.8);
    p.error = p.dark ? QColor(0xffb4ab) : QColor(0xb3261e);
    return p;
}

QColor cover_accent(const QImage& cover, const QColor& background, const QColor& fallback) {
    if (cover.isNull()) return fallback;
    const QImage small = cover.scaled(24, 24, Qt::IgnoreAspectRatio, Qt::FastTransformation).convertToFormat(QImage::Format_RGB32);
    constexpr int kBins = 12;  // hues
    double weight[kBins] = {}, red[kBins] = {}, green[kBins] = {}, blue[kBins] = {};
    int colourful = 0;
    for (int y = 0; y < small.height(); ++y)
        for (int x = 0; x < small.width(); ++x) {
            const QColor c = small.pixelColor(x, y);
            const float s = c.hsvSaturationF(), v = c.valueF();
            if (s < 0.3f || v < 0.25f) continue;  // grey, black or white
            ++colourful;
            const int bin = std::min(kBins - 1, static_cast<int>(std::max(0.f, c.hsvHueF()) * kBins));
            const double w = s * v;
            weight[bin] += w;
            red[bin] += w * c.redF();
            green[bin] += w * c.greenF();
            blue[bin] += w * c.blueF();
        }
    if (colourful * 20 < small.width() * small.height()) return fallback;  // under 5 % has a colour
    const int best = static_cast<int>(std::max_element(weight, weight + kBins) - weight);
    const double w = weight[best];
    return readable(QColor::fromRgbF(static_cast<float>(red[best] / w), static_cast<float>(green[best] / w), static_cast<float>(blue[best] / w)), background);
}

QString style_sheet(QString tmpl, const Palette& p) {
    const std::pair<const char*, QColor> roles[] = {
        {"@background@", p.background}, {"@surface@", p.surface}, {"@surface_variant@", p.surface_variant}, {"@divider@", p.divider},
        {"@outline@", p.outline}, {"@text@", p.text}, {"@text_secondary@", p.text_secondary}, {"@faint@", p.faint},
        {"@accent@", p.accent}, {"@accent_hover@", mix(p.accent, p.text, 0.2)}, {"@on_accent@", p.on_accent}, {"@error@", p.error},
        {"@on_error@", p.background},
    };
    for (const auto& [key, c] : roles) tmpl.replace(QLatin1String(key), c.name());
    return tmpl;
}

void apply_palette(const Palette& p, bool style_too) {
    colour::window = p.background;
    colour::panel = p.surface;
    colour::hover = p.surface_variant;
    colour::line = p.divider;
    colour::outline = p.outline;
    colour::text = p.text;
    colour::dim = p.text_secondary;
    colour::faint = p.faint;
    colour::accent = p.accent;
    colour::on_accent = p.on_accent;
    colour::error = p.error;
    if (!qApp) return;
    QPalette q;
    q.setColor(QPalette::Window, p.background);
    q.setColor(QPalette::Base, p.background);
    q.setColor(QPalette::AlternateBase, p.surface);
    q.setColor(QPalette::Button, p.surface);
    q.setColor(QPalette::ToolTipBase, p.surface_variant);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText, QPalette::BrightText}) {
        q.setColor(role, p.text);
        q.setColor(QPalette::Disabled, role, p.faint);
    }
    q.setColor(QPalette::PlaceholderText, p.text_secondary);
    q.setColor(QPalette::Mid, p.divider);
    q.setColor(QPalette::Dark, p.outline);
    q.setColor(QPalette::Highlight, p.accent);
    q.setColor(QPalette::HighlightedText, p.on_accent);
    q.setColor(QPalette::Link, p.accent);
    QApplication::setPalette(q);
    if (!style_too) return;
    static const QString tmpl = [] {
        QFile css(":/style.qss");
        return css.open(QIODevice::ReadOnly) ? QString::fromUtf8(css.readAll()) : QString();
    }();
    qApp->setStyleSheet(style_sheet(tmpl, p));
}

Theme::Theme(const QString& mode, const QString& accent) : mode_(mode), accent_(accent) {
    glide_.setDuration(300);
    glide_.setEasingCurve(QEasingCurve::InOutQuad);
    connect(&glide_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        if (glide_.state() == QAbstractAnimation::Running) show(v.value<QColor>(), false);
    });
    connect(&glide_, &QVariantAnimation::finished, this, [this] { show(target_, true); });
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        if (mode_from(mode_) == Mode::system) build(false);
    });
#endif
    build(false);
}

void Theme::set(const QString& mode, const QString& accent) {
    const bool same_mode = mode == mode_;
    mode_ = mode;
    accent_ = accent;
    build(same_mode);
}

void Theme::set_cover(const QImage& cover) {
    if (cover.cacheKey() == cover_.cacheKey()) return;
    cover_ = cover;
    if (accent_ == "cover") build(true);
}

void Theme::build(bool animate) {
    const Mode m = mode_from(mode_);
    const QColor chosen = accent_for(accent_, m);
    target_ = accent_ == "cover" ? cover_accent(cover_, make_palette(m, chosen).background, chosen) : chosen;
    glide_.stop();
    if (!animate || !palette_.accent.isValid() || palette_.accent == target_) return show(target_, true);
    glide_.setStartValue(palette_.accent);
    glide_.setEndValue(target_);
    glide_.start();
}

void Theme::show(const QColor& accent, bool final) {
    palette_ = make_palette(mode_from(mode_), accent);
    // A new style sheet restyles every widget (about 50 ms): only at the end of the glide; the painted parts follow every step.
    apply_palette(palette_, final);
    emit changed();
}

}  // namespace offbeat
