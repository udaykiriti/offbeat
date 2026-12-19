#include "app/mpris.h"

#include <QDBusMessage>
#include <QUrl>
#include <algorithm>

#include "app/lists.h"

namespace offbeat {
namespace {

constexpr const char *kService = "io.github.udaykiriti.offbeat", *kPath = "/io/github/udaykiriti/offbeat";

}  // namespace

QString to_uri(const std::string& path) { return "file://" + QString::fromLatin1(QByteArray::fromStdString(path).toPercentEncoding("/")); }

std::string from_uri(const QString& uri) {
    if (uri.startsWith('/')) return uri.toStdString();
    if (!uri.startsWith("file:///")) return {};
    return QByteArray::fromPercentEncoding(uri.mid(7).toUtf8()).toStdString();
}

Mpris::Mpris(Controller& c, Covers& cov, QObject* parent) : QObject(parent), controller(c), covers(cov) {
    new MprisRoot(this);
    new MprisPlayer(this);
    auto bus = QDBusConnection::sessionBus();
    if (!bus.registerObject("/org/mpris/MediaPlayer2", this) || !bus.registerService("org.mpris.MediaPlayer2.offbeat")) return;
    connect(&c, &Controller::song_changed, this, [this] { notify({"Metadata", "PlaybackStatus", "CanGoNext", "CanGoPrevious", "CanPause", "CanSeek"}); });
    connect(&c, &Controller::state_changed, this, [this] { notify({"PlaybackStatus", "LoopStatus", "Shuffle"}); });
    connect(&cov, &Covers::loaded, this, [this] { if (controller.track()) notify({"Metadata"}); });
}

void Mpris::set_volume(double v) {
    volume = v;
    notify({"Volume"});
}

void Mpris::notify(const QStringList& properties) {
    const auto* player = findChild<MprisPlayer*>();
    QVariantMap values;
    for (const QString& p : properties) values[p] = player->property(p.toLatin1().constData());
    auto signal = QDBusMessage::createSignal("/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "PropertiesChanged");
    signal << "org.mpris.MediaPlayer2.Player" << values << QStringList();
    QDBusConnection::sessionBus().send(signal);
}

MprisPlayer::MprisPlayer(Mpris* m) : QDBusAbstractAdaptor(m), m_(m), c_(m->controller) {
    connect(&c_, &Controller::seeked, this, [this](double s) { emit Seeked(static_cast<qlonglong>(s * 1e6)); });
}

QString MprisPlayer::status() const { return c_.playing() ? "Playing" : c_.loaded() ? "Paused" : "Stopped"; }

QString MprisPlayer::loop() const {
    return c_.repeat() == Controller::Repeat::one ? "Track" : c_.repeat() == Controller::Repeat::all ? "Playlist" : "None";
}

void MprisPlayer::set_loop(const QString& s) {
    c_.set_repeat(s == "Track" ? Controller::Repeat::one : s == "Playlist" ? Controller::Repeat::all : Controller::Repeat::off);
}

// One path per queue entry, so that a late SetPosition cannot hit the next song.
QDBusObjectPath MprisPlayer::track_path() const {
    if (c_.index() < 0) return QDBusObjectPath("/org/mpris/MediaPlayer2/TrackList/NoTrack");
    return QDBusObjectPath(QString("%1/queue/%2").arg(kPath).arg(c_.queue()[static_cast<std::size_t>(c_.index())].uid));
}

QVariantMap MprisPlayer::metadata() const {
    const Track* t = c_.track();
    QVariantMap m{{"mpris:trackid", QVariant::fromValue(track_path())}};
    if (!t) return m;
    m["mpris:length"] = static_cast<qlonglong>(t->duration * 1e6);
    m["xesam:title"] = qs(t->title);
    m["xesam:url"] = to_uri(t->path);
    if (!t->artist.empty()) m["xesam:artist"] = QStringList{qs(t->artist)};
    if (!t->album.empty()) m["xesam:album"] = qs(t->album);
    if (!t->album_artist.empty()) m["xesam:albumArtist"] = QStringList{qs(t->album_artist)};
    if (!t->genre.empty()) m["xesam:genre"] = QStringList{qs(t->genre)};
    if (t->track_no) m["xesam:trackNumber"] = t->track_no;
    if (const QString art = m_->covers.file(*t); !art.isEmpty()) m["mpris:artUrl"] = QUrl::fromLocalFile(art).toString(QUrl::FullyEncoded);
    return m;
}

void MprisPlayer::Play() {
    if (c_.index() < 0) emit m_->play_anything();
    else if (!c_.playing()) c_.toggle();
}

void MprisPlayer::PlayPause() {
    if (c_.playing()) c_.toggle();
    else Play();
}

void MprisPlayer::Stop() {
    c_.pause();
    c_.seek(0);
}

void MprisPlayer::Seek(qlonglong offset) {
    const double to = c_.position() + static_cast<double>(offset) / 1e6;
    if (c_.duration() > 0 && to > c_.duration()) c_.next();  // as the specification asks
    else c_.seek(std::max(0.0, to));
}

void MprisPlayer::SetPosition(const QDBusObjectPath& track, qlonglong position) {
    const double s = static_cast<double>(position) / 1e6;
    if (track == track_path() && s >= 0 && s <= c_.duration()) c_.seek(s);
}

bool Instance::claim() {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return true;
    bus.registerObject(kPath, this, QDBusConnection::ExportScriptableSlots);
    return bus.registerService(kService);
}

bool Instance::hand_over(const QStringList& uris) {
    auto call = QDBusMessage::createMethodCall(kService, kPath, kService, "Open");
    call << uris << qEnvironmentVariable("XDG_ACTIVATION_TOKEN", qEnvironmentVariable("DESKTOP_STARTUP_ID"));
    return QDBusConnection::sessionBus().call(call, QDBus::Block, 5000).type() == QDBusMessage::ReplyMessage;
}

void Instance::Open(const QStringList& uris, const QString& token) {
    if (!token.isEmpty()) qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8());  // lets the window come to the front on Wayland
    emit opened(uris);
}

}  // namespace offbeat
