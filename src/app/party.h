// Party mode: friends on the same Wi-Fi add songs to the queue from a phone's browser. A tiny HTTP/1.1
// server of its own, on the private LAN addresses only, behind a join code. Songs go by library id only.
#pragma once
#include <QHash>
#include <QHostAddress>
#include <QObject>
#include <QTcpServer>
#include <deque>
#include <functional>
#include <vector>

#include "app/controller.h"

class QTcpSocket;

namespace offbeat {

class Party : public QObject {
    Q_OBJECT
public:
    Party(Controller& controller, const Catalog& catalog);
    ~Party() override;

    std::function<std::int64_t()> clock;  // milliseconds, steady

    // On every private IPv4 address of the active interfaces. False when there is none.
    bool start();
    // Only on `address`, for tests (127.0.0.1); guests must be in its /prefix.
    bool start(const QHostAddress& address, int prefix, quint16 port = 0);
    void stop();  // and forgets every guest
    bool running() const { return !servers_.empty(); }
    QString address() const;  // http://ip:port, the first of them
    QString code() const { return code_; }

    static bool is_private(const QHostAddress& a);  // 10/8, 172.16/12, 192.168/16
    static bool same_subnet(const QHostAddress& peer, const QHostAddress& local, int prefix);

private:
    struct Tries {
        int wrong = 0;
        std::int64_t locked_until = 0;
    };
    struct Reply {
        int status = 0;  // 0: not all of the request is here yet
        QByteArray body = {}, type = "application/json", cookie = {};
    };

    bool listen(const QHostAddress& address, int prefix, quint16 port);
    void accept(QTcpServer* server, int prefix);
    Reply read(QByteArray& in, QTcpSocket* s);
    Reply handle(const QByteArray& method, const QByteArray& target, const QHash<QByteArray, QByteArray>& headers,
                 const QByteArray& body, const QHostAddress& peer);
    QString guest(const QHash<QByteArray, QByteArray>& headers) const;  // the name of a joined guest, or empty
    Reply join(const QByteArray& body, const QHostAddress& peer);
    Reply now() const;
    Reply search(const QString& query) const;
    Reply add(const QByteArray& body, const QString& name, const QHostAddress& peer);
    static Reply error(int status, const char* text);
    static void send(QTcpSocket* socket, const Reply& r);

    Controller& controller_;
    const Catalog& catalog_;
    std::vector<QTcpServer*> servers_;
    QString code_;
    QHash<QByteArray, QString> guests_;  // names by session token
    QHash<QHostAddress, Tries> tries_;
    QHash<QHostAddress, std::deque<std::int64_t>> adds_;  // times of the last ones
    int connections_ = 0;
};

}  // namespace offbeat
