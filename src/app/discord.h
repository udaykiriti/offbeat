// "Listening to" on Discord, through the Discord app's local socket. Off unless the user turns it on.
#pragma once
#include <QJsonObject>
#include <QLocalSocket>
#include <QStringList>
#include <QTimer>

#include "app/controller.h"

namespace offbeat {

// One IPC frame: opcode and length, both uint32 little-endian, then the JSON.
QByteArray discord_frame(quint32 op, const QJsonObject& body);
// Takes one whole frame off the front of `buffer`; false while it is not all there.
bool discord_unframe(QByteArray& buffer, quint32& op, QJsonObject& body);
// Discord takes 2 to 128 bytes: cut at a character, never inside one, and pad a 1-byte text.
QString discord_text(const QString& s);
// Where the Discord app may listen, those that exist, in the order to try.
QStringList discord_sockets();

class Discord : public QObject {
    Q_OBJECT
public:
    Discord(Controller& controller, QString client_id, QObject* parent = nullptr);
    void set_enabled(bool on);
    bool ready() const { return ready_; }

private:
    void try_next();
    void retry();
    void read();
    void changed();
    void send();

    Controller& c_;
    QString client_id_;
    QLocalSocket socket_;
    QTimer retry_, coalesce_;
    QStringList candidates_;
    QByteArray in_, last_;
    double seek_ = -1;  // the place just sought, which the player may not report yet
    int backoff_ = 15;  // seconds
    bool enabled_ = false, ready_ = false;
    quint64 nonce_ = 0;
};

}  // namespace offbeat
