// Party mode: friends on the same Wi-Fi add songs to the queue from a phone's browser. A tiny HTTP/1.1
// server of its own, on the private LAN addresses only, behind a join code. Songs go by library id only.
// The same server answers the offbeat phone app (docs/protocol.md): paired phones control the player, copy
// liked songs and playlists, and send back what they played. Party guests never get those rights.
#pragma once
#include <QHash>
#include <QHostAddress>
#include <QObject>
#include <QTcpServer>
#include <deque>
#include <memory>
#include <functional>
#include <optional>
#include <vector>

#include "app/announce.h"
#include "app/controller.h"
#include "app/phone.h"
#include "library/library.h"

class QFile;
class QTcpSocket;

namespace offbeat {

class Party : public QObject {
    Q_OBJECT
public:
    Party(Controller& controller, const Catalog& catalog, Library& library);
    ~Party() override;

    std::function<std::int64_t()> clock;  // milliseconds, steady
    std::function<double()> volume = [] { return 1.0; };  // 0 to 1
    std::function<void(double)> set_volume = [](double) {};

    // Party mode. On every private IPv4 address of the active interfaces. False when there is none.
    bool start();
    // Only on `address`, for tests (127.0.0.1); guests must be in its /prefix.
    bool start(const QHostAddress& address, int prefix, quint16 port = 0);
    void stop();  // and forgets every guest
    // The phone app, the same way; the server keeps running while either is on.
    bool start_phones();
    bool start_phones(const QHostAddress& address, int prefix, quint16 port = 0);
    void stop_phones();
    bool running() const { return !servers_.empty(); }
    QString address() const;  // http://ip:port, the first of them
    QString code() const { return code_; }
    QString pair_code();  // a new one each time, valid for 5 minutes and one phone
    void changed() { ++rev_; }  // something the phone shows, such as the volume

    static bool is_private(const QHostAddress& a);  // 10/8, 172.16/12, 192.168/16
    static bool same_subnet(const QHostAddress& peer, const QHostAddress& local, int prefix);

signals:
    void phones_changed();  // one more paired, or one unpaired itself
    void history_added();   // plays or likes from a phone

private:
    struct Tries {
        int wrong = 0;
        std::int64_t locked_until = 0;
    };
    struct Reply {
        int status = 0;  // 0: not all of the request is here yet
        QByteArray body = {}, type = "application/json", cookie = {}, headers = {};  // headers: more lines, each with \r\n
        std::shared_ptr<QFile> file = {};  // sent after the body from where it stands, `length` bytes
        qint64 length = 0;
    };

    bool serve(bool& on, const QHostAddress* only, int prefix, quint16 port);
    void listen_all();
    bool listen(const QHostAddress& address, int prefix, quint16 port);
    void close_if_unused();
    void accept(QTcpServer* server, int prefix);
    Reply read(QByteArray& in, QTcpSocket* s);
    Reply handle(const QByteArray& method, const QByteArray& target, const QHash<QByteArray, QByteArray>& headers,
                 const QByteArray& body, const QHostAddress& peer);
    QString guest(const QHash<QByteArray, QByteArray>& headers) const;  // the name of a joined guest, or empty
    Reply join(const QByteArray& body, const QHostAddress& peer);
    Reply now() const;
    Reply search(const QString& query, const char* key = "songs") const;
    bool device(const QHash<QByteArray, QByteArray>& headers) const;  // a paired phone's token
    Reply pair(const QByteArray& body, const QHostAddress& peer);
    Reply phone(const QByteArray& method, const QByteArray& path, const QByteArray& query, const QHash<QByteArray, QByteArray>& headers,
                const QByteArray& body, const QHostAddress& peer);
    Reply state(const QByteArray& query) const;
    Reply command(const QByteArray& body);
    Reply cover(const QByteArray& query) const;
    std::vector<SyncList> sync_lists() const;
    Reply sync_catalog() const;
    std::optional<Track> sync_track(const QByteArray& query) const;  // a song of the catalog, by ?id=
    Reply sync_file(const QByteArray& query, const QHash<QByteArray, QByteArray>& headers) const;
    Reply sync_lyrics(const QByteArray& query) const;
    Reply history(const QByteArray& body);
    Reply add(const QByteArray& body, const QString& name, const QHostAddress& peer);
    static Reply error(int status, const char* text);
    static void send(QTcpSocket* socket, const Reply& r);

    Controller& controller_;
    const Catalog& catalog_;
    Library& lib_;
    std::vector<QTcpServer*> servers_;
    bool party_ = false, phones_ = false;
    QString code_, pair_code_;
    std::int64_t pair_until_ = 0;
    QHash<QHostAddress, Tries> pair_tries_;
    std::int64_t rev_ = 1;
    QHash<QByteArray, QString> guests_;  // names by session token
    QHash<QHostAddress, Tries> tries_;
    QHash<QHostAddress, std::deque<std::int64_t>> adds_;  // times of the last ones
    int connections_ = 0;
    Announce announce_;  // _offbeat._tcp on the Wi-Fi while the server runs
};

}  // namespace offbeat
