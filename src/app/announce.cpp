#include "app/announce.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusServiceWatcher>
#include <QNetworkInterface>
#include <QSysInfo>
#include <QTcpServer>
#include <algorithm>
#include <cstdio>

#include "app/party.h"

namespace offbeat {
namespace {

constexpr const char* kAvahi = "org.freedesktop.Avahi";
constexpr const char* kGroup = "org.freedesktop.Avahi.EntryGroup";
constexpr int kProtoIPv4 = 0, kCollision = 3, kFailure = 4;

void warn(const QString& what) { std::fprintf(stderr, "offbeat: not announced on the Wi-Fi (%s); typing the address still works\n", qPrintable(what)); }

QDBusMessage call(const QString& path, const QString& method, const QVariantList& args = {}) {
    auto m = QDBusMessage::createMethodCall(kAvahi, path, kGroup, method);
    m.setArguments(args);
    return QDBusConnection::systemBus().call(m, QDBus::Block, 5000);
}

int interface_of(const QHostAddress& a) {
    for (const QNetworkInterface& i : QNetworkInterface::allInterfaces())
        for (const QNetworkAddressEntry& e : i.addressEntries())
            if (e.ip() == a) return i.index();
    return 0;
}

}  // namespace

QByteArrayList announce_txt(bool party, bool phone) {
    QByteArrayList txt{"api=1", "app=offbeat", "version=" OFFBEAT_VERSION};
    if (party) txt << "party=1";
    if (phone) txt << "phone=1";
    return txt;
}

// DNS-SD names are one DNS label, 63 bytes of UTF-8: Avahi refuses a longer one, and nothing would be announced.
QString announce_name(const QString& host, int n) {
    const QString more = n > 1 ? QString(" (%1)").arg(n) : QString();
    QString name = "offbeat on " + host;
    while (name.toUtf8().size() + more.toUtf8().size() > 63) name.chop(name.size() >= 2 && name.back().isLowSurrogate() ? 2 : 1);
    return name.trimmed() + more;
}

QString firewall_commands(const QString& connection, quint16 port) {
    return QString("sudo nmcli connection modify \"%1\" connection.zone home\n"
                   "sudo firewall-cmd --permanent --zone=home --add-port=%2/tcp\n"
                   "sudo firewall-cmd --reload\n")
        .arg(connection.isEmpty() ? QString("<your Wi-Fi>") : QString(connection).replace('"', "\\\""))
        .arg(port);
}

bool firewall_running() {
    const auto* bus = QDBusConnection::systemBus().interface();
    return bus && bus->isServiceRegistered("org.fedoraproject.FirewallD1");
}

QString home_connection() {
    QDBusInterface nm("org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager", "org.freedesktop.NetworkManager",
                      QDBusConnection::systemBus());
    const auto active = qdbus_cast<QList<QDBusObjectPath>>(nm.property("ActiveConnections"));
    for (const QDBusObjectPath& p : active) {
        QDBusInterface c("org.freedesktop.NetworkManager", p.path(), "org.freedesktop.NetworkManager.Connection.Active",
                         QDBusConnection::systemBus());
        const QString type = c.property("Type").toString();
        if (type == "802-11-wireless" || type == "802-3-ethernet") return c.property("Id").toString();
    }
    return {};
}

Announce::Announce() {
    // Avahi restarted (an update, a crash): its groups are gone, so make ours again.
    auto* watcher = new QDBusServiceWatcher(kAvahi, QDBusConnection::systemBus(), QDBusServiceWatcher::WatchForRegistration | QDBusServiceWatcher::WatchForUnregistration, this);
    connect(watcher, &QDBusServiceWatcher::serviceUnregistered, this, [this] {
        QDBusConnection::systemBus().disconnect(kAvahi, group_, kGroup, "StateChanged", this, SLOT(state(int, QString)));
        group_.clear();
    });
    connect(watcher, &QDBusServiceWatcher::serviceRegistered, this, [this] {
        group_.clear();
        if (!interfaces_.empty()) apply();
    });
}

QString Announce::name() const { return announce_name(QSysInfo::machineHostName(), n_); }

void Announce::publish(const std::vector<QTcpServer*>& servers, bool party, bool phone) {
    std::vector<int> interfaces;
    if (party || phone)
        for (const QTcpServer* s : servers)  // never loopback (tests) or anything listen_all left out
            if (const int i = Party::is_private(s->serverAddress()) ? interface_of(s->serverAddress()) : 0; i > 0) interfaces.push_back(i);
    std::sort(interfaces.begin(), interfaces.end());
    interfaces.erase(std::unique(interfaces.begin(), interfaces.end()), interfaces.end());  // two addresses on one Wi-Fi
    const quint16 port = servers.empty() ? 0 : servers[0]->serverPort();
    const QByteArrayList txt = announce_txt(party, phone);
    if (interfaces.empty()) return stop();
    if (!group_.isEmpty() && interfaces == interfaces_ && port == port_ && txt == txt_) return;
    interfaces_ = interfaces, port_ = port, txt_ = txt;
    apply();
}

void Announce::apply() {
    if (group_.isEmpty()) {
        qDBusRegisterMetaType<QByteArrayList>();  // the TXT, aay
        auto m = QDBusMessage::createMethodCall(kAvahi, "/", "org.freedesktop.Avahi.Server", "EntryGroupNew");
        const QDBusReply<QDBusObjectPath> reply = QDBusConnection::systemBus().call(m, QDBus::Block, 5000);
        if (!reply.isValid()) return warn(reply.error().message());
        group_ = reply.value().path();
        QDBusConnection::systemBus().connect(kAvahi, group_, kGroup, "StateChanged", this, SLOT(state(int, QString)));
    } else {
        call(group_, "Reset");
    }
    if (!add()) drop();
}

bool Announce::add() {
    for (const int i : interfaces_) {
        const auto r = call(group_, "AddService", {i, kProtoIPv4, 0u, name(), "_offbeat._tcp", "", "", QVariant::fromValue(port_), QVariant::fromValue(txt_)});
        if (r.type() == QDBusMessage::ErrorMessage) return warn(r.errorMessage()), false;
    }
    const auto r = call(group_, "Commit");
    if (r.type() == QDBusMessage::ErrorMessage) return warn(r.errorMessage()), false;
    return true;
}

void Announce::state(int state, const QString& error) {
    if (state == kFailure) warn(error);
    if (state != kCollision || group_.isEmpty() || n_ >= 20) return;
    ++n_;  // someone else has the name: "offbeat on host (2)"
    call(group_, "Reset");
    if (!add()) drop();
}

// Frees the group but keeps what to publish, so that Avahi coming back publishes it.
void Announce::drop() {
    if (group_.isEmpty()) return;
    QDBusConnection::systemBus().disconnect(kAvahi, group_, kGroup, "StateChanged", this, SLOT(state(int, QString)));
    call(group_, "Free");
    group_.clear();
}

void Announce::stop() {
    drop();
    interfaces_.clear();
}

}  // namespace offbeat
