// Party mode: friends on the same Wi-Fi add songs to the queue from a phone's browser. A tiny HTTP/1.1
// server of its own, on the private LAN addresses only, behind a join code. Songs go by library id only.
// The same server answers the offbeat phone app (docs/protocol.md): paired phones control the player, copy
// liked songs and playlists, and send back what they played. Party guests never get those rights.
#pragma once
#include <QHash>
#include <QHostAddress>
#include <QObject>
#include <QPointer>
#include <QTcpServer>
#include <QThreadPool>
#include <QTimer>
#include <deque>
#include <memory>
#include <functional>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include "app/announce.h"
#include "app/controller.h"
#include "app/phone.h"
#include "library/library.h"

class QFile;
class QTcpSocket;

namespace offbeat {

quint32 crc32(QByteArrayView data);       // as zlib's
QByteArray gzip(const QByteArray& data);  // RFC 1952, from qCompress's deflate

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
    void changed();  // something the phone shows, such as the volume; wakes the phones that wait for it

    static bool is_private(const QHostAddress& a);  // 10/8, 172.16/12, 192.168/16
    static bool same_subnet(const QHostAddress& peer, const QHostAddress& local, int prefix);

signals:
    void phones_changed();  // one more paired, or one unpaired itself
    void moved();           // the computer got another address (DHCP, another Wi-Fi): address() changed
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
        QByteArray cache = "no-store";  // Cache-Control
        std::function<void(QTcpSocket*)> park = {};  // set: the answer comes later, from this, on a connection of its own
        qsizetype used = 0;  // bytes of the request, for the next one on a kept connection
        bool keep = false;   // keep the connection open after this answer
    };
    struct Waiting {  // a phone waiting for the state to change
        QPointer<QTcpSocket> socket;
        std::int64_t since = 0;
        bool gzip = false;
    };

    bool serve(bool& on, const QHostAddress* only, int prefix, quint16 port);
    void listen_all(quint16 port);
    bool listen(const QHostAddress& address, int prefix, quint16 port);
    void close_if_unused();
    void accept(QTcpServer* server, int prefix);
    void serve_requests(QTcpSocket* s, QByteArray& in, bool& done);
    Reply read(QByteArray& in, QTcpSocket* s);
    Reply handle(const QByteArray& method, const QByteArray& target, const QHash<QByteArray, QByteArray>& headers,
                 const QByteArray& body, const QHostAddress& peer);
    QString guest(const QHash<QByteArray, QByteArray>& headers) const;  // the name of a joined guest, or empty
    Reply join(const QByteArray& body, const QHostAddress& peer);
    Reply now() const;
    Reply search(const QString& query, const char* key = "songs") const;
    bool device(const QHash<QByteArray, QByteArray>& headers) const;  // a paired phone's token
    std::optional<QString> device_name(const QHash<QByteArray, QByteArray>& headers) const;  // that phone's name
    Reply pair(const QByteArray& body, const QHostAddress& peer);
    Reply phone(const QByteArray& method, const QByteArray& path, const QByteArray& query, const QHash<QByteArray, QByteArray>& headers,
                const QByteArray& body, const QHostAddress& peer);
    Reply state(const QByteArray& query, bool gzip);
    void wake();     // answers the waiting phones whose state changed
    void relisten(); // when the computer's addresses changed
    Reply command(const QByteArray& body);
    QString repeat_name() const;
    Reply handoff() const;
    Reply handoff(const QByteArray& body, const QString& from);
    Reply cover(const QByteArray& query, const QByteArray& seen) const;
    std::vector<SyncList> sync_lists() const;
    Reply sync_catalog(const QByteArray& seen) const;
    std::optional<Track> sync_track(const QByteArray& query) const;  // a song of the catalog, by ?id=
    Reply sync_file(const QByteArray& query, const QHash<QByteArray, QByteArray>& headers, bool hashed = false);
    Reply sync_lyrics(const QByteArray& query) const;
    Reply sync_strip(const QByteArray& query, const QByteArray& seen) const;
    Reply history(const QByteArray& body);
    Reply add(const QByteArray& body, const QString& name, const QHostAddress& peer);
    static Reply error(int status, const char* text);
    static Reply zipped(Reply r, bool gzip);
    static void send(QTcpSocket* socket, const Reply& r);

    Controller& controller_;
    const Catalog& catalog_;
    Library& lib_;
    std::vector<QTcpServer*> servers_;
    bool party_ = false, phones_ = false, everywhere_ = false;  // everywhere_: on every home address, not one given
    QString code_, pair_code_;
    std::int64_t pair_until_ = 0;
    int pair_wrong_ = 0;  // wrong codes for this pairing code, from any address
    QHash<QHostAddress, Tries> pair_tries_;
    std::int64_t rev_;
    QHash<QByteArray, QString> guests_;  // names by session token
    QHash<QHostAddress, Tries> tries_;
    std::deque<std::int64_t> wrong_joins_;  // times of the last wrong party codes, from any address
    QHash<QHostAddress, std::deque<std::int64_t>> adds_;  // times of the last ones
    int connections_ = 0;
    QHash<QHostAddress, int> peers_;  // connections by address
    std::vector<Waiting> waiting_;
    QTimer wake_, watch_;  // wake_: a few changes in a row answer once; watch_: the computer's addresses
    std::mutex hashes_mutex_;
    std::unordered_map<std::string, std::pair<QByteArray, QByteArray>> hashes_;  // path -> (ETag, SHA-256), filled by pool_
    QThreadPool pool_;
    Announce announce_;  // _offbeat._tcp on the Wi-Fi while the server runs
};

}  // namespace offbeat
