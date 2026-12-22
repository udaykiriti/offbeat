#include "app/discord.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTextBoundaryFinder>
#include <QtEndian>

#include "app/lists.h"

namespace offbeat {

QByteArray discord_frame(quint32 op, const QJsonObject& body) {
    const QByteArray json = QJsonDocument(body).toJson(QJsonDocument::Compact);
    QByteArray f(8, '\0');
    qToLittleEndian<quint32>(op, f.data());
    qToLittleEndian<quint32>(static_cast<quint32>(json.size()), f.data() + 4);
    return f + json;
}

bool discord_unframe(QByteArray& buffer, quint32& op, QJsonObject& body) {
    if (buffer.size() < 8) return false;
    const quint32 n = qFromLittleEndian<quint32>(buffer.constData() + 4);
    if (buffer.size() - 8 < static_cast<qint64>(n)) return false;
    op = qFromLittleEndian<quint32>(buffer.constData());
    body = QJsonDocument::fromJson(buffer.mid(8, n)).object();
    buffer.remove(0, 8 + n);
    return true;
}

QString discord_text(const QString& s) {
    constexpr int kMax = 128;
    QString out = s;
    if (s.toUtf8().size() > kMax) {
        const QString dots = QStringLiteral("…");  // 3 bytes
        QTextBoundaryFinder f(QTextBoundaryFinder::Grapheme, s);
        qsizetype keep = 0;
        for (qsizetype at = f.toNextBoundary(); at > 0; at = f.toNextBoundary()) {
            if (s.left(at).toUtf8().size() > kMax - 3) break;
            keep = at;
        }
        out = s.left(keep) + dots;
    }
    while (out.toUtf8().size() < 2) out += QChar(0x200B);  // zero-width space: Discord refuses 1-byte texts
    return out;
}

QStringList discord_sockets() {
    QStringList bases;
    for (const char* v : {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"})
        if (const QString d = qEnvironmentVariable(v); !d.isEmpty() && !bases.contains(d)) bases << d;
    if (!bases.contains("/tmp")) bases << "/tmp";
    QStringList found;
    for (const QString& b : bases)
        for (const char* sub : {"", "app/com.discordapp.Discord/", "snap.discord/"})
            for (int i = 0; i < 10; ++i)
                if (const QString p = QDir(b).filePath(QString("%1discord-ipc-%2").arg(sub).arg(i)); QFileInfo::exists(p)) found << p;
    return found;
}

Discord::Discord(Controller& c, QString id, QObject* parent) : QObject(parent), c_(c), client_id_(std::move(id)) {
    retry_.setSingleShot(true);
    coalesce_.setSingleShot(true);
    coalesce_.setInterval(300);  // a new song sends song_changed and state_changed; Discord allows 5 updates in 20 s
    connect(&retry_, &QTimer::timeout, this, [this] {
        candidates_ = discord_sockets();
        try_next();
    });
    connect(&coalesce_, &QTimer::timeout, this, &Discord::send);
    connect(&socket_, &QLocalSocket::connected, this, [this] {
        in_.clear();
        socket_.write(discord_frame(0, {{"v", 1}, {"client_id", client_id_}}));
    });
    connect(&socket_, &QLocalSocket::readyRead, this, &Discord::read);
    // Queued, so that the socket is not reused inside its own signal.
    connect(&socket_, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError e) {
        if (e != QLocalSocket::PeerClosedError && socket_.state() == QLocalSocket::UnconnectedState)
            QMetaObject::invokeMethod(this, &Discord::try_next, Qt::QueuedConnection);  // nobody at this one
    });
    connect(&socket_, &QLocalSocket::disconnected, this, [this] {
        const bool was = ready_;
        ready_ = false;
        if (was) retry();  // Discord was closed
        else QMetaObject::invokeMethod(this, &Discord::try_next, Qt::QueuedConnection);  // refused the handshake
    });
    connect(&c, &Controller::song_changed, this, &Discord::changed);
    connect(&c, &Controller::state_changed, this, &Discord::changed);
    connect(&c, &Controller::seeked, this, [this](double s) {
        seek_ = s;
        changed();
    });
}

void Discord::set_enabled(bool on) {
    if (on == enabled_) return;
    enabled_ = on;
    backoff_ = 15;
    ready_ = false;
    last_.clear();
    candidates_.clear();
    socket_.abort();  // Discord drops the activity of a client that leaves
    retry_.stop();
    if (on) retry_.start(0);
}

void Discord::try_next() {
    if (!enabled_) return;
    if (candidates_.isEmpty()) return retry();
    socket_.abort();
    socket_.connectToServer(candidates_.takeFirst());
}

void Discord::retry() {
    if (!enabled_ || retry_.isActive()) return;
    retry_.start(backoff_ * 1000);
    backoff_ = std::min(backoff_ * 2, 120);
}

void Discord::read() {
    in_ += socket_.readAll();
    quint32 op = 0;
    QJsonObject body;
    while (discord_unframe(in_, op, body)) {
        if (op == 3) socket_.write(discord_frame(4, body));  // ping
        else if (op == 2) socket_.disconnectFromServer();    // Discord closes: a wrong id, or it quits
        else if (op == 1 && body["evt"] == "READY") {
            ready_ = true;
            backoff_ = 15;
            last_.clear();
            send();
        }
    }
}

void Discord::changed() {
    if (ready_) coalesce_.start();
}

void Discord::send() {
    if (!ready_) return;
    const Track* t = c_.track();
    QJsonObject args{{"pid", static_cast<qint64>(QCoreApplication::applicationPid())}};
    if (t && c_.playing()) {
        const double at = seek_ >= 0 ? seek_ : c_.position();
        const qint64 start = (QDateTime::currentMSecsSinceEpoch() - static_cast<qint64>(at * 1000)) / 1000 * 1000;  // whole seconds, to see a repeat
        QJsonObject a{{"type", 2}, {"details", discord_text(qs(t->title))}};
        const QString artist = qs(t->artist), album = qs(t->album);
        const QString both = artist.isEmpty() || album.isEmpty() ? artist + album : artist + " — " + album;
        if (!both.isEmpty()) a["state"] = discord_text(both.toUtf8().size() <= 128 || artist.isEmpty() ? both : artist);
        const double length = c_.duration();
        a["timestamps"] = length > 0 ? QJsonObject{{"start", start}, {"end", start + static_cast<qint64>(length * 1000)}} : QJsonObject{{"start", start}};
        a["assets"] = QJsonObject{{"large_image", "offbeat"}, {"large_text", "offbeat"}};  // the art asset named offbeat in the Discord application
        args["activity"] = a;
    }
    seek_ = -1;
    const QByteArray key = QJsonDocument(args).toJson(QJsonDocument::Compact);
    if (key == last_) return;  // repeat or shuffle changed, nothing Discord shows
    last_ = key;
    socket_.write(discord_frame(1, {{"cmd", "SET_ACTIVITY"}, {"args", args}, {"nonce", QString::number(++nonce_)}}));
}

}  // namespace offbeat
