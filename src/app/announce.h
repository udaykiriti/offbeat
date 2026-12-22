// Finding offbeat on the home Wi-Fi: while the server runs, a DNS-SD service _offbeat._tcp is published through
// Avahi on the system bus, so the phone app lists this computer instead of asking for its address.
#pragma once
#include <QByteArrayList>
#include <QObject>
#include <QString>
#include <vector>

class QTcpServer;

namespace offbeat {

QByteArrayList announce_txt(bool party, bool phone);  // api, app, version and what is on; nothing about the user
QString announce_name(const QString& host, int n);    // "offbeat on <host>", then " (2)", " (3)"... after a clash; at most 63 bytes
QString firewall_commands(const QString& connection, quint16 port);  // to put that connection in the home zone
bool firewall_running();                                             // firewalld on the system bus
QString home_connection();  // NetworkManager's name of the active Wi-Fi or cable connection, or empty

class Announce : public QObject {
    Q_OBJECT
public:
    Announce();  // and publishes again when Avahi restarts
    ~Announce() override { stop(); }
    // On the interfaces of the servers' private addresses; removed when both are off or none is private.
    void publish(const std::vector<QTcpServer*>& servers, bool party, bool phone);
    void stop();
    QString group() const { return group_; }  // Avahi's object path while published
    QString name() const;

private slots:
    void state(int state, const QString& error);

private:
    void apply();  // makes the group when there is none and adds the service to it
    void drop();   // frees the group, keeps what to publish
    bool add();

    std::vector<int> interfaces_;
    quint16 port_ = 0;
    QByteArrayList txt_;
    QString group_;
    int n_ = 1;
};

}  // namespace offbeat
