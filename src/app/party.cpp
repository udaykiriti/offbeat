#include "app/party.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>
#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>

namespace offbeat {
namespace {

constexpr quint16 kPort = 8642;  // the same address every time when it is free
constexpr qsizetype kMaxHead = 8 * 1024, kMaxBody = 2 * 1024;
constexpr int kTimeoutMs = 10'000, kMaxConnections = 32, kMaxTries = 5, kMaxAdds = 5, kMaxResults = 50, kMaxName = 24, kMaxGuests = 64;
constexpr std::int64_t kLockMs = 60'000, kAddWindowMs = 60'000;

// Takes as long for every wrong code of the right length.
bool same_code(const QByteArray& given, const QByteArray& code) {
    unsigned diff = given.size() != code.size();
    for (qsizetype i = 0; i < code.size(); ++i) diff |= static_cast<unsigned char>(i < given.size() ? given[i] : 0) ^ static_cast<unsigned char>(code[i]);
    return diff == 0 && !code.isEmpty();
}

QByteArray json(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }

const char kPage[] = R"(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>offbeat party</title>
<style>
body{font:16px system-ui,sans-serif;background:#121212;color:#eee;max-width:560px;margin:auto;padding:16px}
input,button{font:inherit;padding:10px;border-radius:8px;border:1px solid #444;background:#222;color:#eee}
button{background:#1db954;color:#000;border:0}
input{width:100%;box-sizing:border-box}
ul{list-style:none;padding:0}
li{display:flex;align-items:center;gap:8px;padding:8px 0;border-bottom:1px solid #333}
li span{flex:1;min-width:0}
small{color:#999;display:block}
</style></head><body>
<h1>offbeat party</h1>
<form id="join">
<p><input id="code" inputmode="numeric" autocomplete="off" maxlength="6" placeholder="Join code" required>
<p><input id="name" maxlength="24" placeholder="Your name" required>
<p><button>Join</button>
</form>
<div id="party" hidden>
<p>Now playing: <b id="title"></b><small id="artist"></small>
<p><input id="q" type="search" placeholder="Search songs">
<ul id="songs"></ul>
</div>
<p id="msg"></p>
<script>
const $ = id => document.getElementById(id);
const say = text => { $('msg').textContent = text; };
async function call(path, body) {
  const r = await fetch(path, body ? {method: 'POST', headers: {'Content-Type': 'application/json'}, body: JSON.stringify(body)} : {});
  const j = await r.json().catch(() => ({}));
  if (r.status === 403 && path !== '/api/join') show(false);
  if (!r.ok) throw new Error(j.error || r.statusText);
  return j;
}
function show(joined) {
  $('join').hidden = joined;
  $('party').hidden = !joined;
  if (joined) now();
}
async function now() {
  try {
    const j = await call('/api/now');
    $('title').textContent = j.title || 'Nothing';
    $('artist').textContent = j.artist || '';
  } catch (e) {}
}
async function search() {
  try {
    const j = await call('/api/search?q=' + encodeURIComponent($('q').value));
    const list = $('songs');
    list.replaceChildren();
    for (const s of j.songs) {
      const li = document.createElement('li'), span = document.createElement('span');
      const small = document.createElement('small'), add = document.createElement('button');
      span.textContent = s.title;
      small.textContent = [s.artist, s.album].filter(Boolean).join(' · ');
      span.append(small);
      add.textContent = 'Add';
      add.onclick = async () => {
        try { say('Added ' + (await call('/api/add', {id: s.id})).added); } catch (e) { say(e.message); }
      };
      li.append(span, add);
      list.append(li);
    }
  } catch (e) { say(e.message); }
}
$('join').onsubmit = async e => {
  e.preventDefault();
  try {
    await call('/api/join', {code: $('code').value.trim(), name: $('name').value});
    say('');
    show(true);
  } catch (e) { say(e.message); }
};
let timer;
$('q').oninput = () => { clearTimeout(timer); timer = setTimeout(search, 300); };
call('/api/now').then(() => show(true), () => {});
setInterval(() => { if (!$('party').hidden) now(); }, 5000);
</script></body></html>
)";

}  // namespace

Party::Party(Controller& controller, const Catalog& catalog)
    : clock([] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }),
      controller_(controller), catalog_(catalog) {}

Party::~Party() { stop(); }

bool Party::is_private(const QHostAddress& a) {
    for (const char* net : {"10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"})
        if (a.protocol() == QAbstractSocket::IPv4Protocol && a.isInSubnet(QHostAddress::parseSubnet(net))) return true;
    return false;
}

bool Party::same_subnet(const QHostAddress& peer, const QHostAddress& local, int prefix) {
    return prefix >= 8 && peer.protocol() == QAbstractSocket::IPv4Protocol && peer.isInSubnet(local, prefix);
}

// Wi-Fi or a cable only: not a VPN (that network may be someone else's), Docker, or a virtual machine's bridge.
static bool home_network(const QNetworkInterface& i) {
    if (i.type() != QNetworkInterface::Wifi && i.type() != QNetworkInterface::Ethernet) return false;
    for (const char* virt : {"docker", "br-", "veth", "virbr", "vmnet", "vboxnet", "lxc", "lxd", "podman", "cni", "tun", "tap", "wg"})
        if (i.name().startsWith(virt)) return false;
    return true;
}

bool Party::start() {
    stop();
    code_ = QString("%1").arg(QRandomGenerator::system()->bounded(1'000'000), 6, 10, QChar('0'));
    for (const QNetworkInterface& i : QNetworkInterface::allInterfaces()) {
        const auto f = i.flags();
        if (!f.testFlag(QNetworkInterface::IsUp) || !f.testFlag(QNetworkInterface::IsRunning) || f.testFlag(QNetworkInterface::IsLoopBack)) continue;
        if (!home_network(i)) continue;
        for (const QNetworkAddressEntry& e : i.addressEntries())
            if (is_private(e.ip()) && !listen(e.ip(), e.prefixLength(), servers_.empty() ? kPort : servers_[0]->serverPort()) && servers_.empty())
                listen(e.ip(), e.prefixLength(), 0);  // the usual port is taken
    }
    if (!running()) code_.clear();
    return running();
}

bool Party::start(const QHostAddress& address, int prefix, quint16 port) {
    stop();
    code_ = QString("%1").arg(QRandomGenerator::system()->bounded(1'000'000), 6, 10, QChar('0'));
    return listen(address, prefix, port);
}

void Party::stop() {
    for (QTcpServer* s : servers_) delete s;  // and its connections with it
    servers_.clear();
    guests_.clear();
    tries_.clear();
    adds_.clear();
    code_.clear();
}

QString Party::address() const {
    return running() ? QString("http://%1:%2").arg(servers_[0]->serverAddress().toString()).arg(servers_[0]->serverPort()) : QString();
}

bool Party::listen(const QHostAddress& address, int prefix, quint16 port) {
    auto* server = new QTcpServer(this);
    if (!server->listen(address, port)) {
        delete server;
        return false;
    }
    connect(server, &QTcpServer::newConnection, this, [this, server, prefix] { accept(server, prefix); });
    servers_.push_back(server);
    return true;
}

// --- one request per connection ---------------------------------------------------------------------------------

void Party::accept(QTcpServer* server, int prefix) {
    while (QTcpSocket* s = server->nextPendingConnection()) {
        connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
        if (!same_subnet(s->peerAddress(), server->serverAddress(), prefix)) {
            s->abort();
            s->deleteLater();
            continue;
        }
        if (connections_ >= kMaxConnections) {
            send(s, error(429, "Too many connections"));
            continue;
        }
        ++connections_;
        connect(s, &QObject::destroyed, this, [this] { --connections_; });
        auto* timer = new QTimer(s);
        timer->setSingleShot(true);
        connect(timer, &QTimer::timeout, s, [s] {
            s->abort();
            s->deleteLater();
        });
        timer->start(kTimeoutMs);
        auto in = std::make_shared<std::optional<QByteArray>>(QByteArray());  // empty once answered
        connect(s, &QTcpSocket::readyRead, this, [this, s, in] {
            if (!*in) return void(s->readAll());
            (*in)->append(s->readAll());
            if (const Reply r = read(**in, s); r.status) {
                in->reset();
                send(s, r);
            }
        });
    }
}

Party::Reply Party::read(QByteArray& in, QTcpSocket* s) {
    const qsizetype end = in.indexOf("\r\n\r\n");
    if (end < 0) return in.size() > kMaxHead ? error(413, "Request too large") : Reply{};
    if (end > kMaxHead) return error(413, "Request too large");
    const QList<QByteArray> lines = in.left(end).split('\n');
    const QList<QByteArray> first = lines[0].trimmed().split(' ');
    if (first.size() != 3 || (first[0] != "GET" && first[0] != "POST") || (first[2] != "HTTP/1.1" && first[2] != "HTTP/1.0") || !first[1].startsWith('/'))
        return error(400, "Bad request");
    QHash<QByteArray, QByteArray> headers;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const qsizetype colon = lines[i].indexOf(':');
        if (colon <= 0) return error(400, "Bad header");
        const QByteArray name = lines[i].left(colon).trimmed().toLower();
        if (headers.contains(name) && (name == "content-length" || name == "host")) return error(400, "Bad header");
        headers.insert(name, lines[i].mid(colon + 1).trimmed());
    }
    // A guess at another name for this machine could let a web page elsewhere talk to it (DNS rebinding).
    if (headers.value("host") != s->localAddress().toString().toUtf8() + ':' + QByteArray::number(s->localPort())) return error(400, "Wrong host");
    if (headers.contains("transfer-encoding")) return error(400, "Chunked bodies are not supported");
    const QByteArray length = headers.value("content-length");
    if (first[0] == "POST" && length.isEmpty()) return error(400, "Content-Length is required");
    if (length.size() > 6 || !std::all_of(length.begin(), length.end(), [](char c) { return c >= '0' && c <= '9'; })) return error(400, "Bad length");
    const qsizetype size = length.toLongLong();
    if (size > kMaxBody) return error(413, "Body too large");
    if (in.size() < end + 4 + size) return {};
    return handle(first[0], first[1], headers, in.mid(end + 4, size), s->peerAddress());
}

Party::Reply Party::handle(const QByteArray& method, const QByteArray& target, const QHash<QByteArray, QByteArray>& headers,
                           const QByteArray& body, const QHostAddress& peer) {
    const qsizetype q = target.indexOf('?');
    const QByteArray path = q < 0 ? target : target.left(q), query = q < 0 ? QByteArray() : target.mid(q + 1);
    const bool get = method == "GET";
    if (path == "/" && get) return {200, kPage, "text/html; charset=utf-8"};
    if (path == "/api/join" && !get) return join(body, peer);
    if (!(get && (path == "/api/now" || path == "/api/search")) && !(!get && path == "/api/add")) return error(404, "Not found");
    const QString name = guest(headers);
    if (name.isEmpty()) return error(403, "Join first");
    if (path == "/api/now") return now();
    if (path == "/api/search") return search(QUrlQuery(QString::fromUtf8(query)).queryItemValue("q", QUrl::FullyDecoded));
    return add(body, name, peer);
}

// Every /api call but join goes through here.
QString Party::guest(const QHash<QByteArray, QByteArray>& headers) const {
    for (const QByteArray& c : headers.value("cookie").split(';'))
        if (const QByteArray t = c.trimmed(); t.startsWith("offbeat=")) return guests_.value(t.mid(8));
    return {};
}

Party::Reply Party::join(const QByteArray& body, const QHostAddress& peer) {
    const std::int64_t now = clock();
    Tries& tries = tries_[peer];
    if (tries.locked_until > now) return error(429, "Too many wrong codes. Wait a minute.");
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    if (!same_code(o.value("code").toString().toUtf8(), code_.toUtf8())) {
        if (++tries.wrong >= kMaxTries) tries = {0, now + kLockMs};
        return error(403, "Wrong code");
    }
    tries.wrong = 0;
    QString name;
    for (const QChar c : o.value("name").toString())
        if (c.isPrint() && c != '<' && c != '>' && c != '&') name += c;  // Qt shows tooltips with markup as rich text
    name = name.simplified();
    if (name.isEmpty() || name.size() > kMaxName) return error(400, "A name of 1 to 24 characters, please");
    if (guests_.size() >= kMaxGuests) return error(429, "The party is full");
    QByteArray token(16, 0);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32*>(token.data()), 4);
    token = token.toHex();
    guests_.insert(token, name);
    QJsonObject r;
    r["name"] = name;
    return {200, json(r), "application/json", "offbeat=" + token + "; Path=/; HttpOnly; SameSite=Strict"};
}

Party::Reply Party::now() const {
    QJsonObject r;
    r["playing"] = controller_.playing();
    if (const Track* t = controller_.track()) {
        r["title"] = QString::fromStdString(t->title);
        r["artist"] = QString::fromStdString(t->artist.empty() ? t->album_artist : t->artist);
    }
    return {200, json(r)};
}

Party::Reply Party::search(const QString& query) const {
    const QStringList words = fold(query).split(' ', Qt::SkipEmptyParts);
    const Snapshot& s = catalog_.now();
    QJsonArray songs;
    for (std::size_t i = 0; i < s.tracks.size() && !words.isEmpty() && songs.size() < kMaxResults; ++i) {
        if (!std::all_of(words.begin(), words.end(), [&](const QString& w) { return s.search[i].contains(w); })) continue;
        const Track& t = s.tracks[i];
        songs.append(QJsonObject{{"id", static_cast<qint64>(t.id)}, {"title", QString::fromStdString(t.title)},
                                 {"artist", QString::fromStdString(t.artist.empty() ? t.album_artist : t.artist)},
                                 {"album", QString::fromStdString(t.album)}});
    }
    return {200, json(QJsonObject{{"songs", songs}})};
}

Party::Reply Party::add(const QByteArray& body, const QString& name, const QHostAddress& peer) {
    const TrackId id = QJsonDocument::fromJson(body).object().value("id").toInteger();
    const auto found = catalog_.now().index.find(id);
    if (found == catalog_.now().index.end()) return error(404, "No such song");
    const std::int64_t now = clock();
    auto& times = adds_[peer];  // by address, so that joining again does not reset it
    while (!times.empty() && times.front() <= now - kAddWindowMs) times.pop_front();
    if (static_cast<int>(times.size()) >= kMaxAdds) return error(429, "That is 5 songs this minute. Try again soon.");
    times.push_back(now);
    controller_.enqueue({id}, name);
    return {200, json(QJsonObject{{"added", QString::fromStdString(catalog_.now().tracks[found->second].title)}})};
}

Party::Reply Party::error(int status, const char* text) { return {status, json(QJsonObject{{"error", QString::fromUtf8(text)}})}; }

void Party::send(QTcpSocket* s, const Reply& r) {
    const char* reason = r.status == 200 ? "OK" : r.status == 400 ? "Bad Request" : r.status == 403 ? "Forbidden" : r.status == 404 ? "Not Found"
                       : r.status == 413 ? "Content Too Large" : "Too Many Requests";
    QByteArray out = "HTTP/1.1 " + QByteArray::number(r.status) + ' ' + reason + "\r\n"
                     "Content-Type: " + r.type + "\r\n"
                     "Content-Length: " + QByteArray::number(r.body.size()) + "\r\n"
                     "Content-Security-Policy: default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; frame-ancestors 'none'\r\n"
                     "X-Content-Type-Options: nosniff\r\n"
                     "Referrer-Policy: no-referrer\r\n"
                     "Cache-Control: no-store\r\n"
                     "Connection: close\r\n";
    if (!r.cookie.isEmpty()) out += "Set-Cookie: " + r.cookie + "\r\n";
    s->write(out + "\r\n" + r.body);
    s->disconnectFromHost();
}

}  // namespace offbeat
