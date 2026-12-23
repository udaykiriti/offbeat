#include "app/party.h"

#include "lyrics/lyrics.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QSysInfo>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <chrono>
#include <memory>
#include <optional>
#include <unordered_map>

namespace offbeat {
namespace {

constexpr quint16 kPort = 8642;  // the same address every time when it is free
constexpr qsizetype kMaxHead = 8 * 1024, kMaxBody = 2 * 1024, kMaxHistoryBody = 256 * 1024, kMaxHandoffBody = 64 * 1024, kChunk = 64 * 1024;
constexpr int kTimeoutMs = 10'000, kMaxConnections = 32, kMaxPerPeer = 16, kMaxTries = 5, kMaxAdds = 5, kMaxResults = 50, kMaxName = 24, kMaxGuests = 64;
constexpr int kMaxDevice = 40, kMaxQueue = 200, kMaxHistory = 500, kMaxEventId = 64, kMaxWait = 30, kHashMs = 120'000, kMaxHandoff = 2000;
constexpr int kMaxPairWrong = 10, kMaxJoinWrong = 30, kMaxTried = 1024;  // wrong codes from all addresses together
constexpr qsizetype kZipFrom = 1024;  // smaller JSON goes as it is
constexpr std::int64_t kLockMs = 60'000, kAddWindowMs = 60'000, kPairMs = 5 * 60'000, kSkewMs = 5 * 60'000;

// Takes as long for every wrong code of the right length.
bool same_code(const QByteArray& given, const QByteArray& code) {
    unsigned diff = given.size() != code.size();
    for (qsizetype i = 0; i < code.size(); ++i) diff |= static_cast<unsigned char>(i < given.size() ? given[i] : 0) ^ static_cast<unsigned char>(code[i]);
    return diff == 0 && !code.isEmpty();
}

QByteArray json(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }

QString new_code() { return QString("%1").arg(QRandomGenerator::system()->bounded(1'000'000), 6, 10, QChar('0')); }

QByteArray new_token() {  // 128 random bits as 32 hex digits
    QByteArray token(16, 0);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32*>(token.data()), 4);
    return token.toHex();
}

// Printable, no markup, no runs of spaces. By code point, so that emoji stay. At most `max` UTF-16 units, never half a character.
QString clean(const QString& text, qsizetype max = -1) {
    QString name;
    for (const char32_t c : text.toUcs4())
        if (QChar::isPrint(c) && c != '<' && c != '>' && c != '&') name += QString::fromUcs4(&c, 1);  // Qt shows tooltips with markup as rich text
    name = name.simplified();
    if (max >= 0 && name.size() > max) name.truncate(name[max].isLowSurrogate() ? max - 1 : max);
    return name;
}

// ?q=: a + is a space (Android's URLEncoder); the party page sends %20, and %2B for a +.
QString words(const QByteArray& query) { return QUrlQuery(QString::fromUtf8(QByteArray(query).replace('+', "%20"))).queryItemValue("q", QUrl::FullyDecoded); }

QString qs(const std::string& s) { return QString::fromStdString(s); }
QString file_name(const std::string& path) { return QFile::decodeName(QByteArray::fromStdString(path)); }
qint64 mtime(const std::string& path) { return QFileInfo(file_name(path)).lastModified().toSecsSinceEpoch(); }

// Many addresses each trying a few codes must not grow the table without end; the locked ones stay.
template <class T>
void forget_old(QHash<QHostAddress, T>& tries, std::int64_t now) {
    if (tries.size() >= kMaxTried) tries.removeIf([now](const auto& it) { return it.value().locked_until <= now; });
}

QByteArray quoted(const QByteArray& s) { return '"' + s + '"'; }

bool token_char(char c) { return c > 32 && c < 127 && !std::strchr("()<>@,;:\\\"/[]?={}", c); }

QJsonObject song(const Track& t) {
    return {{"id", static_cast<qint64>(t.id)}, {"title", qs(t.title)}, {"artist", qs(t.artist.empty() ? t.album_artist : t.artist)}, {"album", qs(t.album)}};
}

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

// SHA-256 of a whole file, as RFC 9530's Repr-Digest writes it; empty when it cannot be read.
QByteArray digest(const QString& name) {
    QFile f(name);
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!f.open(QIODevice::ReadOnly) || !h.addData(&f)) return {};
    return "sha-256=:" + h.result().toBase64() + ':';
}

}  // namespace

quint32 crc32(QByteArrayView data) {
    static const auto table = [] {
        std::array<quint32, 256> t{};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    quint32 c = 0xFFFFFFFFu;
    for (const char b : data) c = table[(c ^ static_cast<unsigned char>(b)) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

QByteArray gzip(const QByteArray& data) {
    // qCompress: 4 bytes of length, then zlib's 2-byte header, the deflate stream and 4 bytes of Adler-32.
    const QByteArray z = qCompress(data, 6);
    QByteArray out("\x1f\x8b\x08\0\0\0\0\0\0\xff", 10);
    out += z.size() > 10 ? QByteArrayView(z).sliced(6, z.size() - 10) : QByteArrayView("\x03\x00", 2);  // Qt gives no stream for no bytes
    for (const quint32 v : {crc32(data), static_cast<quint32>(data.size())})
        for (int i = 0; i < 4; ++i) out += static_cast<char>(v >> (8 * i) & 0xFF);
    return out;
}

Party::Party(Controller& controller, const Catalog& catalog, Library& library)
    : clock([] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }),
      controller_(controller), catalog_(catalog), lib_(library),
      rev_(QDateTime::currentMSecsSinceEpoch()) {  // a phone's old rev never matches after offbeat restarted
    for (const auto signal : {&Controller::song_changed, &Controller::state_changed, &Controller::queue_changed}) connect(&controller_, signal, this, &Party::changed);
    connect(&controller_, &Controller::seeked, this, &Party::changed);
    wake_.setSingleShot(true);
    wake_.setInterval(20);  // a new song changes song, state and queue one after the other
    connect(&wake_, &QTimer::timeout, this, &Party::wake);
    watch_.setInterval(10'000);
    connect(&watch_, &QTimer::timeout, this, &Party::relisten);
    pool_.setMaxThreadCount(1);  // one file read at a time, so that the music playing here never waits for the disk
}

Party::~Party() {
    pool_.clear();
    pool_.waitForDone();
    phones_ = false;
    stop();
}

void Party::changed() {
    ++rev_;
    if (!waiting_.empty() && !wake_.isActive()) wake_.start();
}

void Party::wake() {
    std::vector<Waiting> still;
    for (const Waiting& w : waiting_) {
        if (!w.socket) continue;
        if (w.since == rev_) still.push_back(w);
        else send(w.socket, zipped(state({}, false), w.gzip));
    }
    waiting_ = std::move(still);
}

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

bool Party::serve(bool& on, const QHostAddress* only, int prefix, quint16 port) {
    if (!running()) {
        everywhere_ = !only;
        if (only) listen(*only, prefix, port);
        else listen_all(kPort);
    }
    on = running();
    if (running() && everywhere_) watch_.start();
    announce_.publish(servers_, party_, phones_);
    return on;
}

void Party::close_if_unused() {
    announce_.publish(servers_, party_, phones_);  // what is on changed, or gone
    if (party_ || phones_) return;
    watch_.stop();
    for (QTcpServer* s : servers_) delete s;  // and its connections with it
    servers_.clear();
}

bool Party::start() {
    stop();
    code_ = new_code();
    if (!serve(party_, nullptr, 0, 0)) code_.clear();
    return party_;
}

bool Party::start(const QHostAddress& address, int prefix, quint16 port) {
    stop();
    code_ = new_code();
    if (!serve(party_, &address, prefix, port)) code_.clear();
    return party_;
}

void Party::stop() {
    party_ = false;
    guests_.clear();
    tries_.clear();
    wrong_joins_.clear();
    adds_.clear();
    code_.clear();
    close_if_unused();
}

bool Party::start_phones() { return serve(phones_, nullptr, 0, 0); }
bool Party::start_phones(const QHostAddress& address, int prefix, quint16 port) { return serve(phones_, &address, prefix, port); }

void Party::stop_phones() {
    phones_ = false;
    pair_code_.clear();
    pair_tries_.clear();
    for (const Waiting& w : waiting_)
        if (w.socket) w.socket->abort();
    waiting_.clear();
    close_if_unused();
}

QString Party::pair_code() {
    pair_wrong_ = 0;
    pair_code_ = new_code();
    pair_until_ = clock() + kPairMs;
    return pair_code_;
}

// The private addresses of the Wi-Fi and cables that are up, with their prefix lengths.
static std::vector<std::pair<QHostAddress, int>> home_addresses() {
    std::vector<std::pair<QHostAddress, int>> all;
    for (const QNetworkInterface& i : QNetworkInterface::allInterfaces()) {
        const auto f = i.flags();
        if (!f.testFlag(QNetworkInterface::IsUp) || !f.testFlag(QNetworkInterface::IsRunning) || f.testFlag(QNetworkInterface::IsLoopBack)) continue;
        if (!home_network(i)) continue;
        for (const QNetworkAddressEntry& e : i.addressEntries())
            if (Party::is_private(e.ip())) all.emplace_back(e.ip(), e.prefixLength());
    }
    return all;
}

void Party::listen_all(quint16 port) {
    for (const auto& [ip, prefix] : home_addresses())
        if (!listen(ip, prefix, servers_.empty() ? port : servers_[0]->serverPort()) && servers_.empty()) listen(ip, prefix, 0);  // the usual port is taken
}

// After a new address from DHCP or another Wi-Fi the old sockets hear nothing, so listen again, on the same port when it is free.
// No address at all (asleep, Wi-Fi off) keeps the old ones: the same address usually comes back.
void Party::relisten() {
    const auto now = home_addresses();
    std::vector<QHostAddress> want, have;
    for (const auto& [ip, prefix] : now) want.push_back(ip);
    for (const QTcpServer* s : servers_) have.push_back(s->serverAddress());
    std::sort(want.begin(), want.end(), [](const auto& a, const auto& b) { return a.toString() < b.toString(); });
    std::sort(have.begin(), have.end(), [](const auto& a, const auto& b) { return a.toString() < b.toString(); });
    if (want.empty() || want == have) return;
    const quint16 port = servers_.empty() ? kPort : servers_[0]->serverPort();
    for (QTcpServer* s : servers_) delete s;
    servers_.clear();
    listen_all(port);
    announce_.publish(servers_, party_, phones_);
    emit moved();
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

// --- requests: one per connection, or several in a row from a paired phone -----------------------------------------

void Party::accept(QTcpServer* server, int prefix) {
    while (QTcpSocket* s = server->nextPendingConnection()) {
        connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
        const QHostAddress peer = s->peerAddress();
        if (!same_subnet(peer, server->serverAddress(), prefix)) {
            s->abort();
            s->deleteLater();
            continue;
        }
        // One machine holding every connection open, a few bytes at a time, would keep everyone else out.
        if (connections_ >= kMaxConnections || peers_.value(peer) >= kMaxPerPeer) {
            send(s, error(429, "Too many connections"));
            continue;
        }
        ++connections_;
        ++peers_[peer];
        connect(s, &QObject::destroyed, this, [this, peer] {
            --connections_;
            if (--peers_[peer] <= 0) peers_.remove(peer);
        });
        auto* timer = new QTimer(s);  // the whole request within 10 s; after an answer, 10 s without traffic
        timer->setSingleShot(true);
        connect(timer, &QTimer::timeout, s, [s] {
            s->abort();
            s->deleteLater();
        });
        connect(s, &QTcpSocket::bytesWritten, timer, [timer] { timer->start(kTimeoutMs); });
        timer->start(kTimeoutMs);
        auto in = std::make_shared<QByteArray>();
        auto done = std::make_shared<bool>(false);  // answered for good: whatever comes now is dropped
        connect(s, &QTcpSocket::readyRead, this, [this, s, in, done] {
            if (*done) return void(s->readAll());
            in->append(s->readAll());
            serve_requests(s, *in, *done);
        });
    }
}

void Party::serve_requests(QTcpSocket* s, QByteArray& in, bool& done) {
    while (!done) {
        Reply r;
        try {
            r = read(in, s);
        } catch (const std::exception&) {  // the library file, as in phone(); an exception must not leave a Qt slot
            r = error(500, "The music library cannot be read");
        }
        if (!r.status && !r.park) return;  // not all of it is here yet
        if (r.park) {
            done = true;
            in.clear();
            return r.park(s);
        }
        if (!r.keep || r.file) {
            done = true;
            in.clear();
            return send(s, r);
        }
        in.remove(0, r.used);  // a pipelined request after this one is answered next, in order
        send(s, r);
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
        const QByteArray name = lines[i].left(colon).toLower();
        // No folded lines and no space before the colon: two readers of one request must never see two different ones.
        if (colon <= 0 || !std::all_of(name.begin(), name.end(), token_char)) return error(400, "Bad header");
        if (headers.contains(name) && (name == "content-length" || name == "host" || name == "authorization")) return error(400, "Bad header");
        headers.insert(name, lines[i].mid(colon + 1).trimmed());
    }
    // A guess at another name for this machine could let a web page elsewhere talk to it (DNS rebinding).
    if (headers.value("host") != s->localAddress().toString().toUtf8() + ':' + QByteArray::number(s->localPort())) return error(400, "Wrong host");
    if (headers.contains("transfer-encoding")) return error(400, "Chunked bodies are not supported");
    const QByteArray length = headers.value("content-length");
    if (first[0] == "POST" && length.isEmpty()) return error(400, "Content-Length is required");
    if (length.size() > 6 || !std::all_of(length.begin(), length.end(), [](char c) { return c >= '0' && c <= '9'; })) return error(400, "Bad length");
    const qsizetype size = length.toLongLong();
    const QByteArray path = first[1].left(first[1].contains('?') ? first[1].indexOf('?') : first[1].size());
    // A phone sends up to 500 plays at once, or its queue; only a paired one may.
    const qsizetype most = path == "/api/history" ? kMaxHistoryBody : path == "/api/handoff" ? kMaxHandoffBody : kMaxBody;
    if (size > kMaxBody && !(size <= most && phones_ && device(headers))) return error(413, "Body too large");
    if (in.size() < end + 4 + size) return {};
    Reply r = handle(first[0], first[1], headers, in.mid(end + 4, size), s->peerAddress());
    r.used = end + 4 + size;
    // Only a paired phone keeps its connection: a party of browsers holding theirs open would fill the 32.
    r.keep = first[2] == "HTTP/1.1" && !headers.value("connection").toLower().contains("close") && r.status < 400 && phones_ && device(headers);
    return zipped(std::move(r), headers.value("accept-encoding").contains("gzip"));
}

// JSON of 1 KiB and more, gzipped for a phone that takes it: a big catalog shrinks to a fifth.
Party::Reply Party::zipped(Reply r, bool gzip) {
    if (!gzip || r.status != 200 || r.file || r.type != "application/json" || r.body.size() < kZipFrom) return r;
    r.body = offbeat::gzip(r.body);
    r.headers += "Content-Encoding: gzip\r\nVary: Accept-Encoding\r\n";
    return r;
}

Party::Reply Party::handle(const QByteArray& method, const QByteArray& target, const QHash<QByteArray, QByteArray>& headers,
                           const QByteArray& body, const QHostAddress& peer) {
    const qsizetype q = target.indexOf('?');
    const QByteArray path = q < 0 ? target : target.left(q), query = q < 0 ? QByteArray() : target.mid(q + 1);
    const bool get = method == "GET";
    // api stays 1: every call of 1 answers as before. A phone uses what `features` lists, and an older offbeat lists nothing.
    if (path == "/api/hello" && get)
        return {200, json({{"app", "offbeat"}, {"version", OFFBEAT_VERSION}, {"api", 1}, {"features", QJsonArray{"wait", "gzip", "etag", "digest", "keep-alive", "sent_at", "strip", "handoff"}}})};
    if (phones_ && (path == "/api/pair" || path == "/api/unpair" || path == "/api/cover" || path == "/api/history" || path == "/api/likes" || path == "/api/handoff" || path.startsWith("/api/remote/") ||
                    path.startsWith("/api/sync/")))
        return phone(method, path, query, headers, body, peer);
    if (!party_) return error(404, "Not found");
    if (path == "/" && get) return {200, kPage, "text/html; charset=utf-8"};
    if (path == "/api/join" && !get) return join(body, peer);
    if (!(get && (path == "/api/now" || path == "/api/search")) && !(!get && path == "/api/add")) return error(404, "Not found");
    const QString name = guest(headers);
    if (name.isEmpty()) return error(403, "Join first");
    if (path == "/api/now") return now();
    if (path == "/api/search") return search(words(query));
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
    forget_old(tries_, now);
    Tries& tries = tries_[peer];
    while (!wrong_joins_.empty() && wrong_joins_.front() <= now - kLockMs) wrong_joins_.pop_front();
    // Per address, and for all together: a machine with many addresses gets no more guesses.
    if (tries.locked_until > now || static_cast<int>(wrong_joins_.size()) >= kMaxJoinWrong) return error(429, "Too many wrong codes. Wait a minute.");
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    if (!same_code(o.value("code").toString().toUtf8(), code_.toUtf8())) {
        wrong_joins_.push_back(now);
        if (++tries.wrong >= kMaxTries) tries = {0, now + kLockMs};
        return error(403, "Wrong code");
    }
    tries.wrong = 0;
    const QString name = clean(o.value("name").toString());
    if (name.isEmpty() || name.size() > kMaxName) return error(400, "A name of 1 to 24 characters, please");
    if (guests_.size() >= kMaxGuests) return error(429, "The party is full");
    const QByteArray token = new_token();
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

Party::Reply Party::search(const QString& query, const char* key) const {
    const QStringList words = fold(query).split(' ', Qt::SkipEmptyParts);
    const Snapshot& s = catalog_.now();
    QJsonArray songs;
    for (std::size_t i = 0; i < s.tracks.size() && !words.isEmpty() && songs.size() < kMaxResults; ++i) {
        if (!std::all_of(words.begin(), words.end(), [&](const QString& w) { return s.search[i].contains(w); })) continue;
        songs.append(song(s.tracks[i]));
    }
    return {200, json(QJsonObject{{key, songs}})};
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

// --- the phone app ---------------------------------------------------------------------------------------------

Party::Reply Party::phone(const QByteArray& method, const QByteArray& path, const QByteArray& query, const QHash<QByteArray, QByteArray>& headers,
                          const QByteArray& body, const QHostAddress& peer) {
    const bool get = method == "GET";
    try {
        if (path == "/api/pair") return get ? error(404, "Not found") : pair(body, peer);
        if (!device(headers)) return error(401, "Pair this phone again");
        if (get && path == "/api/remote/state") return state(query, headers.value("accept-encoding").contains("gzip"));
        if (!get && path == "/api/remote/cmd") return command(body);
        if (!get && path == "/api/unpair") {
            lib_.remove_device(QCryptographicHash::hash(headers.value("authorization").mid(7).trimmed(), QCryptographicHash::Sha256).toStdString());
            emit phones_changed();
            return {200, json({{"ok", true}})};
        }
        if (get && path == "/api/remote/search") return search(words(query), "results");
        if (get && path == "/api/cover") return cover(query, headers.value("if-none-match"));
        if (get && path == "/api/sync/catalog") return sync_catalog(headers.value("if-none-match"));
        if (get && path == "/api/sync/file") return sync_file(query, headers);
        if (get && path == "/api/sync/lyrics") return sync_lyrics(query);
        if (get && path == "/api/sync/strip") return sync_strip(query, headers.value("if-none-match"));
        if (!get && path == "/api/history") return history(body);
        if (path == "/api/handoff") return get ? handoff() : handoff(body, *device_name(headers));
        if (get && path == "/api/likes") {
            QJsonArray ids;
            for (const TrackId id : lib_.liked()) ids.append(static_cast<qint64>(id));
            return {200, json({{"ids", ids}})};
        }
    } catch (const std::exception&) {  // the library file; the window says what went wrong when it meets it
        return error(500, "The music library cannot be read");
    }
    return error(404, "Not found");
}

// Only a hash of each token is kept, so a copy of the library file pairs no phone.
std::optional<QString> Party::device_name(const QHash<QByteArray, QByteArray>& headers) const {
    const QByteArray auth = headers.value("authorization");
    if (!auth.startsWith("Bearer ")) return {};
    const QByteArray hash = QCryptographicHash::hash(auth.mid(7).trimmed(), QCryptographicHash::Sha256);
    std::optional<QString> name;
    for (const Device& d : lib_.devices())
        if (same_code(hash, QByteArray::fromStdString(d.token_hash))) name = qs(d.name);
    return name;
}

bool Party::device(const QHash<QByteArray, QByteArray>& headers) const { return device_name(headers).has_value(); }

Party::Reply Party::pair(const QByteArray& body, const QHostAddress& peer) {
    const std::int64_t now = clock();
    forget_old(pair_tries_, now);
    Tries& tries = pair_tries_[peer];
    if (tries.locked_until > now) return error(429, "Too many wrong codes. Wait a minute.");
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    if (pair_until_ <= now || !same_code(o.value("code").toString().toUtf8(), pair_code_.toUtf8())) {
        if (++tries.wrong >= kMaxTries) tries = {0, now + kLockMs};
        if (++pair_wrong_ >= kMaxPairWrong) pair_code_.clear();  // from many addresses: this code is spent, Settings makes a new one
        return error(401, "Wrong code, or more than 5 minutes old");
    }
    tries.wrong = 0;
    pair_code_.clear();  // one phone per code
    QString name = clean(o.value("device").toString(), kMaxDevice);
    if (name.isEmpty()) name = tr("Phone");
    const QByteArray token = new_token();
    lib_.add_device({QCryptographicHash::hash(token, QCryptographicHash::Sha256).toStdString(), name.toStdString(), QDateTime::currentSecsSinceEpoch()});
    emit phones_changed();
    return {200, json({{"token", QString::fromLatin1(token)}, {"host_name", QSysInfo::machineHostName()}})};
}

Party::Reply Party::state(const QByteArray& query, bool gzip) {
    const QUrlQuery q(QString::fromUtf8(query));
    const int wait = std::clamp(q.queryItemValue("wait").toInt(), 0, kMaxWait);
    if (q.hasQueryItem("since") && q.queryItemValue("since").toLongLong() == rev_) {
        if (wait <= 0) return {200, json({{"changed", false}})};
        // Long poll: the answer goes when something changes, or as "not changed" after `wait` seconds.
        Reply r;
        r.park = [this, since = rev_, wait, gzip](QTcpSocket* s) {
            waiting_.push_back({s, since, gzip});
            if (auto* timer = s->findChild<QTimer*>()) timer->start(wait * 1000 + kTimeoutMs);
            QTimer::singleShot(wait * 1000, s, [this, s] {
                const auto left = std::remove_if(waiting_.begin(), waiting_.end(), [s](const Waiting& w) { return w.socket == s; });
                if (left == waiting_.end()) return;  // answered already
                waiting_.erase(left, waiting_.end());
                send(s, {200, json({{"changed", false}})});
            });
        };
        return r;
    }
    const QString repeat = repeat_name();
    QJsonObject r{{"rev", static_cast<qint64>(rev_)}, {"playing", controller_.playing()},
                  {"position_ms", qRound64(controller_.position() * 1000)}, {"duration_ms", qRound64(controller_.duration() * 1000)},
                  {"volume", volume()}, {"shuffle", controller_.shuffle()}, {"repeat", repeat}};
    const Track* t = controller_.track();
    r["track"] = t ? QJsonValue(song(*t)) : QJsonValue();
    QJsonArray queue;
    const auto& all = controller_.queue();
    for (std::size_t i = static_cast<std::size_t>(controller_.index() + 1); i < all.size() && queue.size() < kMaxQueue; ++i) {
        const Track* u = catalog_.find(all[i].track);
        queue.append(u ? song(*u) : QJsonObject{{"id", static_cast<qint64>(all[i].track)}, {"title", ""}, {"artist", ""}, {"album", ""}});
    }
    r["queue"] = queue;
    return {200, json(r)};
}

QString Party::repeat_name() const {
    return controller_.repeat() == Controller::Repeat::all ? "all" : controller_.repeat() == Controller::Repeat::one ? "one" : "off";
}

// Handoff, docs/protocol-handoff.md: the queue by id, so that a phone carries on with it from the same second.
Party::Reply Party::handoff() const {
    const auto& all = controller_.queue();
    const int index = controller_.index();
    const int from = std::max(0, index - kMaxHandoff / 10);  // a whole library played in order is too much to send
    QJsonArray ids;
    for (std::size_t i = static_cast<std::size_t>(from); i < all.size() && ids.size() < kMaxHandoff; ++i) ids.append(static_cast<qint64>(all[i].track));
    return {200, json({{"queue", ids}, {"index", index < 0 ? -1 : index - from}, {"position_ms", qRound64(controller_.position() * 1000)},
                       {"playing", controller_.playing()}, {"shuffle", controller_.shuffle()}, {"repeat", repeat_name()}})};
}

// The phone's queue replaces this one. Songs this computer no longer has are left out, as the phone leaves out its own.
Party::Reply Party::handoff(const QByteArray& body, const QString& from) {
    QJsonParseError bad;
    const QJsonObject o = QJsonDocument::fromJson(body, &bad).object();
    const QJsonArray queue = o.value("queue").toArray();
    const QJsonValue position = o.value("position_ms"), repeat = o.value("repeat"), shuffle = o.value("shuffle");
    if (bad.error != QJsonParseError::NoError || queue.isEmpty() || queue.size() > kMaxHandoff) return error(400, "1 to 2000 songs, please");
    const qint64 index = o.value("index").toInteger(-1);  // -1 also for 1.5 or "1"
    if (index < 0 || index >= queue.size()) return error(400, "No such place in the queue");
    if (!(position.isDouble() || position.isUndefined()) || !(shuffle.isBool() || shuffle.isUndefined()) ||
        !(repeat.isUndefined() || QStringList{"off", "all", "one"}.contains(repeat.toString())))
        return error(400, "Bad position, shuffle or repeat");
    std::vector<TrackId> ids;
    int start = -1;  // the song at `index`, or the next one here
    for (qsizetype i = 0; i < queue.size(); ++i) {
        if (!queue[i].isDouble()) return error(400, "Song ids, please");
        const TrackId id = queue[i].toInteger(-1);
        if (!catalog_.now().index.contains(id)) continue;
        if (start < 0 && i >= index) start = static_cast<int>(ids.size());
        ids.push_back(id);
    }
    if (start < 0) return error(404, "None of these songs are on this computer");
    const bool same = ids[static_cast<std::size_t>(start)] == static_cast<TrackId>(queue[index].toInteger(-1));
    controller_.handoff(ids, start, shuffle.toBool());
    if (!repeat.isUndefined()) {
        const QString r = repeat.toString();
        controller_.set_repeat(r == "all" ? Controller::Repeat::all : r == "one" ? Controller::Repeat::one : Controller::Repeat::off);
    }
    if (same) controller_.seek(std::max(0.0, position.toDouble()) / 1000);  // the controller stops at the end of the song
    emit controller_.message(tr("Continued from %1").arg(from));
    return {200, json({{"ok", true}, {"index", start}, {"skipped", static_cast<int>(queue.size() - static_cast<qsizetype>(ids.size()))}})};
}

Party::Reply Party::command(const QByteArray& body) {
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    const QString cmd = o.value("cmd").toString();
    const QJsonValue v = o.value("value");
    // Places in the queue count from the song after the current one, as in the state.
    const int first = controller_.index() + 1, upcoming = static_cast<int>(controller_.queue().size()) - first;
    const auto place = [&](const QJsonValue& i) {
        const qint64 n = i.toInteger(-1);  // -1 also for 1.5 or "1"
        return n >= 0 && n < upcoming ? first + static_cast<int>(n) : -1;
    };
    if (cmd == "play") {
        if (!controller_.playing()) controller_.toggle();
    } else if (cmd == "pause") {
        controller_.pause();
    } else if (cmd == "toggle") {
        controller_.toggle();
    } else if (cmd == "next") {
        controller_.next();
    } else if (cmd == "prev") {
        controller_.previous();
    } else if (cmd == "seek" || cmd == "volume") {
        if (!v.isDouble()) return error(400, "A number, please");
        if (cmd == "seek") controller_.seek(std::max(0.0, v.toDouble()) / 1000);  // the controller stops at the end
        else set_volume(std::clamp(v.toDouble(), 0.0, 1.0));
        changed();
    } else if (cmd == "play_id" || cmd == "queue_add") {
        if (!v.isDouble()) return error(400, "A song id, please");
        const TrackId id = v.toInteger();
        if (!catalog_.now().index.contains(id)) return error(404, "No such song");
        const int at = controller_.index() + 1;
        if (cmd == "queue_add") {
            controller_.enqueue({id});
        } else {
            controller_.play_next({id});
            if (controller_.index() != at) controller_.jump(at);  // it started by itself when nothing was playing
        }
    } else if (cmd == "queue_remove") {
        const int i = place(v);
        if (i < 0) return error(400, "No such place in the queue");
        controller_.remove(i);
    } else if (cmd == "queue_move") {
        const int from = place(v.toObject().value("from")), to = place(v.toObject().value("to"));
        if (from < 0 || to < 0) return error(400, "No such place in the queue");
        controller_.move(from, to);
    } else if (cmd == "shuffle") {
        if (!v.isBool()) return error(400, "true or false, please");
        controller_.set_shuffle(v.toBool());
    } else if (cmd == "repeat") {
        using R = Controller::Repeat;
        const QString r = v.toString();
        if (r != "off" && r != "all" && r != "one") return error(400, "off, all or one, please");
        controller_.set_repeat(r == "all" ? R::all : r == "one" ? R::one : R::off);
    } else {
        return error(400, "Unknown command");
    }
    return {200, json({{"ok", true}})};
}

Party::Reply Party::cover(const QByteArray& query, const QByteArray& seen) const {
    const QUrlQuery q(QString::fromUtf8(query));
    const auto found = catalog_.now().index.find(q.queryItemValue("id").toLongLong());
    if (found == catalog_.now().index.end()) return error(404, "No such song");
    const int size = q.hasQueryItem("size") ? std::clamp(q.queryItemValue("size").toInt(), 32, 800) : 256;
    const std::vector<unsigned char> bytes = cover_art(catalog_.now().tracks[found->second].path);
    const QByteArrayView art(bytes.data(), static_cast<qsizetype>(bytes.size()));
    // By the picture itself, so that a new cover.jpg next to the song counts too; a phone that has it is told so before any decoding.
    const QByteArray etag = quoted(QCryptographicHash::hash(art, QCryptographicHash::Sha1).toHex().left(24) + '-' + QByteArray::number(size));
    if (!bytes.empty() && seen == etag) return {304, {}, "image/jpeg", {}, "ETag: " + etag + "\r\n", {}, 0, "private, no-cache"};
    QImage image = QImage::fromData(art);
    if (image.isNull()) return error(404, "No cover");
    const int side = std::min(image.width(), image.height());
    image = image.copy((image.width() - side) / 2, (image.height() - side) / 2, side, side).scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QByteArray jpeg;
    QBuffer out(&jpeg);
    out.open(QIODevice::WriteOnly);
    if (!image.convertToFormat(QImage::Format_RGB32).save(&out, "JPEG", 85)) return error(500, "No JPEG writer");
    return {200, jpeg, "image/jpeg", {}, "ETag: " + etag + "\r\n", {}, 0, "private, no-cache"};
}

// Any song of the library, as for covers: the remote shows the playing song's strip too.
Party::Reply Party::sync_strip(const QByteArray& query, const QByteArray& seen) const {
    bool number = false;
    const TrackId id = QUrlQuery(QString::fromUtf8(query)).queryItemValue("id").toLongLong(&number);
    if (!number || !catalog_.now().index.contains(id)) return error(404, "No such song");
    const std::string rgb = lib_.strip(id);
    if (rgb.empty()) return error(404, "No strip");  // not made yet, or the file could not be read
    const QByteArray bytes(rgb.data(), static_cast<qsizetype>(rgb.size()));
    const QByteArray etag = quoted(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex().left(24));
    const QByteArray headers = "ETag: " + etag + "\r\nX-Strip-Slices: " + QByteArray::number(bytes.size() / 3) + "\r\n";
    if (seen == etag) return {304, {}, "application/octet-stream", {}, headers, {}, 0, "private, no-cache"};
    return {200, bytes, "application/octet-stream", {}, headers, {}, 0, "private, no-cache"};
}

// The same lists, in the same order, as "Send to phone…" with everything ticked, so that both lay songs out alike.
std::vector<SyncList> Party::sync_lists() const {
    std::vector<SyncList> lists{{"Liked songs", {}}};
    const auto liked = lib_.liked();
    for (const Track& t : catalog_.now().tracks)
        if (liked.contains(t.id)) lists[0].tracks.push_back(t);
    for (const Playlist& p : lib_.playlists()) {
        SyncList& l = lists.emplace_back(SyncList{p.name, {}});
        for (const TrackId id : p.tracks)
            if (const auto it = catalog_.now().index.find(id); it != catalog_.now().index.end()) l.tracks.push_back(catalog_.now().tracks[it->second]);
    }
    return lists;
}

Party::Reply Party::sync_catalog(const QByteArray& seen) const {
    const std::vector<SyncList> lists = sync_lists();
    const SyncPlan plan = plan_sync(lists);  // leaves out songs whose file is gone
    std::unordered_map<std::string, const SyncPlan::File*> placed;
    for (const SyncPlan::File& f : plan.files) placed.emplace(f.from, &f);
    QJsonArray songs, liked, playlists;
    std::unordered_map<TrackId, bool> sent;
    for (std::size_t i = 0; i < lists.size(); ++i) {
        QJsonArray ids;
        for (const Track& t : lists[i].tracks) {
            const auto it = placed.find(t.path);
            if (it == placed.end()) continue;
            ids.append(static_cast<qint64>(t.id));
            if (!sent.emplace(t.id, true).second) continue;
            // artist and duration as in the .m3u8 that USB sync writes, so that the phone writes the same text
            QJsonObject song{{"id", static_cast<qint64>(t.id)}, {"path", qs(it->second->to)}, {"size", static_cast<qint64>(it->second->bytes)},
                             {"mtime", mtime(t.path)}, {"duration", static_cast<int>(t.duration + 0.5)}, {"title", qs(t.title)},
                             {"artist", qs(t.artist)}, {"album", qs(t.album)}};
            // Only for analysed songs; the phone evens loudness out with them. Rounded so the catalog's ETag stays put.
            if (const Features* f = catalog_.features(t.id); f && f->peak > 0) {
                song.insert("lufs", std::round(double{f->loudness} * 100) / 100);
                song.insert("peak", std::round(double{f->peak} * 10000) / 10000);
            }
            songs.append(song);
        }
        if (i == 0) liked = ids;
        else playlists.append(QJsonObject{{"name", qs(lists[i].name)}, {"ids", ids}});
    }
    const QByteArray body = json({{"playlists", playlists}, {"liked", liked}, {"songs", songs}});
    const QByteArray etag = quoted(QCryptographicHash::hash(body, QCryptographicHash::Sha1).toHex().left(32));
    // Unchanged since the phone's copy: a few hundred bytes instead of megabytes.
    return {seen == etag ? 304 : 200, seen == etag ? QByteArray() : body, "application/json", {}, "ETag: " + etag + "\r\n", {}, 0, "private, no-cache"};
}

// By library id only, and only a song of the catalog: never a path from the request.
std::optional<Track> Party::sync_track(const QByteArray& query) const {
    bool number = false;
    const TrackId id = QUrlQuery(QString::fromUtf8(query)).queryItemValue("id").toLongLong(&number);
    for (const SyncList& l : sync_lists())
        for (const Track& t : l.tracks)
            if (number && t.id == id) return t;
    return std::nullopt;
}

Party::Reply Party::sync_file(const QByteArray& query, const QHash<QByteArray, QByteArray>& headers, bool hashed) {
    const std::optional<Track> track = sync_track(query);
    if (!track) return error(404, "No such song");
    auto file = std::make_shared<QFile>(file_name(track->path));
    if (!file->open(QIODevice::ReadOnly)) return error(404, "No such song");  // also when it was deleted after the catalog
    const qint64 size = file->size();
    const auto tag = [](const std::string& path) { return '"' + QByteArray::number(QFileInfo(file_name(path)).size()) + '-' + QByteArray::number(mtime(path)) + '"'; };
    const QByteArray etag = tag(track->path);
    QByteArray sha;
    {
        const std::lock_guard lock(hashes_mutex_);
        if (const auto it = hashes_.find(track->path); it != hashes_.end() && it->second.first == etag) sha = it->second.second;
    }
    // The phone checks every song against its SHA-256. Made once per song and version, off this thread, then the answer goes.
    if (sha.isEmpty() && !hashed) {
        Reply later;
        later.park = [this, query, headers, path = track->path, etag, tag](QTcpSocket* s) {
            if (auto* timer = s->findChild<QTimer*>()) timer->start(kHashMs);
            pool_.start([this, socket = QPointer<QTcpSocket>(s), query, headers, path, etag, tag] {
                const QByteArray d = digest(file_name(path));
                if (!d.isEmpty() && tag(path) == etag) {  // not changed while it was read
                    const std::lock_guard lock(hashes_mutex_);
                    hashes_[path] = {etag, d};
                }
                QMetaObject::invokeMethod(this, [this, socket, query, headers] {
                    if (socket) send(socket, sync_file(query, headers, true));
                }, Qt::QueuedConnection);
            });
        };
        return later;
    }
    Reply r{200, {}, "application/octet-stream"};
    r.headers = "ETag: " + etag + "\r\nAccept-Ranges: bytes\r\n";
    if (!sha.isEmpty()) r.headers += "Repr-Digest: " + sha + "\r\n";
    // Only "bytes=N-", the one form the phone sends; anything else gets the whole file.
    const QByteArray range = headers.value("range");
    const QByteArray from = range.mid(6, range.size() - 7);
    if (range.startsWith("bytes=") && range.endsWith('-') && !from.isEmpty() && from.size() <= 18 &&
        std::all_of(from.begin(), from.end(), [](char c) { return c >= '0' && c <= '9'; }) &&
        (!headers.contains("if-range") || headers.value("if-range") == etag)) {
        const qint64 start = from.toLongLong();
        if (start >= size) return {416, json({{"error", "Past the end"}}), "application/json", {}, "Content-Range: bytes */" + QByteArray::number(size) + "\r\n"};
        file->seek(start);
        r.status = 206;
        r.headers += "Content-Range: bytes " + from + '-' + QByteArray::number(size - 1) + '/' + QByteArray::number(size) + "\r\n";
    }
    r.length = size - file->pos();
    r.file = std::move(file);
    return r;
}

// What the lyrics view here would show: timed lines written back as LRC (offset already applied), else plain lines.
Party::Reply Party::sync_lyrics(const QByteArray& query) const {
    const std::optional<Track> track = sync_track(query);
    if (!track) return error(404, "No such song");
    const Lyrics lyrics = find_lyrics(track->path);
    if (lyrics.lines.empty()) return error(404, "No lyrics");
    QByteArray text;
    for (const LyricLine& l : lyrics.lines) {
        if (lyrics.synced) {
            const int cs = static_cast<int>(l.at * 100 + 0.5);
            text += QString::asprintf("[%02d:%02d.%02d]", cs / 6000, cs / 100 % 60, cs % 100).toLatin1();
        }
        text += QByteArray::fromStdString(l.text) + '\n';
    }
    Reply r{200, text, "text/plain; charset=utf-8"};
    r.headers = lyrics.synced ? "X-Lyrics: timed\r\n" : "X-Lyrics: plain\r\n";
    return r;
}

Party::Reply Party::history(const QByteArray& body) {
    QJsonParseError bad;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &bad);
    const QJsonValue list = doc.object().value("entries");
    if (bad.error != QJsonParseError::NoError || !list.isArray() || list.toArray().size() > kMaxHistory) return error(400, "Up to 500 entries, please");
    // A phone whose clock is off by more than a few minutes sends its own time too: its plays move by the difference.
    // Without it, a play in the future is a play now, or it would be the latest one for ever.
    const qint64 now = QDateTime::currentMSecsSinceEpoch(), sent = doc.object().value("sent_at").toInteger(now);
    const qint64 skew = std::abs(now - sent) > kSkewMs ? now - sent : 0;
    std::unordered_multimap<QString, const Track*> by_name;  // made when a song comes without a known id
    const auto key = [](const QString& artist, const QString& title) { return fold(artist).simplified() + '\n' + fold(title).simplified(); };
    std::vector<std::pair<qint64, PhoneEvent>> events;
    for (const QJsonValue& v : list.toArray()) {
        const QJsonObject e = v.toObject();
        const QString id = e.value("event_id").toString(), end = e.value("end").toString(), like = e.value("liked_change").toString();
        if (id.isEmpty() || id.size() > kMaxEventId || (end != "finished" && end != "skipped" && end != "stopped") ||
            !(e.value("liked_change").isNull() || e.value("liked_change").isUndefined() || like == "like" || like == "unlike"))
            return error(400, "Bad entry");
        TrackId track = e.value("id").toInteger();
        if (!catalog_.now().index.contains(track)) {
            track = 0;
            if (by_name.empty())
                for (const Track& t : catalog_.now().tracks) by_name.emplace(key(qs(t.artist.empty() ? t.album_artist : t.artist), qs(t.title)), &t);
            const double ms = e.value("duration_ms").toDouble();
            int matches = 0;  // only one clear match counts; two copies of a song could be either
            for (auto [it, last] = by_name.equal_range(key(e.value("artist").toString(), e.value("title").toString())); it != last; ++it)
                if (std::abs(it->second->duration * 1000 - ms) <= 2000 && ++matches) track = it->second->id;
            if (matches != 1) track = 0;
        }
        const qint64 at = std::min(e.value("played_at").toInteger() + skew, now);
        const PlayEnd how = end == "finished" ? PlayEnd::finished : end == "skipped" ? PlayEnd::skipped : PlayEnd::stopped;
        events.push_back({at, {id.toStdString(), {track, at / 1000, std::max(0.0, e.value("ms_played").toDouble()) / 1000, how, e.value("chosen").toBool()},
                               like.isEmpty() ? -1 : like == "like"}});
    }
    std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.first < b.first; });  // likes in the order they were made
    std::vector<PhoneEvent> all;
    for (auto& [at, e] : events) all.push_back(std::move(e));
    const int accepted = lib_.add_phone_events(all);
    if (accepted) emit history_added();
    return {200, json({{"accepted", accepted}, {"duplicate", static_cast<int>(all.size()) - accepted}})};
}

Party::Reply Party::error(int status, const char* text) { return {status, json(QJsonObject{{"error", QString::fromUtf8(text)}})}; }

void Party::send(QTcpSocket* s, const Reply& r) {
    static const QHash<int, const char*> reasons{{200, "OK"}, {206, "Partial Content"}, {304, "Not Modified"}, {400, "Bad Request"}, {401, "Unauthorized"},
        {403, "Forbidden"}, {404, "Not Found"}, {413, "Content Too Large"}, {416, "Range Not Satisfiable"}, {429, "Too Many Requests"},
        {500, "Internal Server Error"}};
    QByteArray out = "HTTP/1.1 " + QByteArray::number(r.status) + ' ' + reasons.value(r.status, "Error") + "\r\n"
                     "Content-Type: " + r.type + "\r\n"
                     "Content-Length: " + QByteArray::number(r.file ? r.length : r.body.size()) + "\r\n"
                     "Content-Security-Policy: default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; frame-ancestors 'none'\r\n"
                     "X-Content-Type-Options: nosniff\r\n"
                     "Referrer-Policy: no-referrer\r\n"
                     "Cache-Control: " + r.cache + "\r\n"
                     "Connection: " + (r.keep && !r.file ? "keep-alive" : "close") + "\r\n";
    if (!r.cookie.isEmpty()) out += "Set-Cookie: " + r.cookie + "\r\n";
    s->write(out + r.headers + "\r\n" + r.body);
    // From now on the timeout is an idle one (bytesWritten restarts it): a big answer may take long on weak Wi-Fi.
    if (auto* timer = s->findChild<QTimer*>()) timer->start(kTimeoutMs);
    if (!r.file) {
        if (!r.keep) s->disconnectFromHost();
        return;
    }
    // A song: a chunk at a time as the network takes it, never all of it in memory.
    auto left = std::make_shared<qint64>(r.length);
    const auto more = [s, left, file = r.file] {
        while (*left > 0 && s->bytesToWrite() < 4 * kChunk) {
            const QByteArray chunk = file->read(std::min(*left, kChunk));
            if (chunk.isEmpty()) return s->abort();  // the file got shorter or cannot be read: the phone sees a short answer
            *left -= chunk.size();
            s->write(chunk);
        }
        if (*left == 0) {
            *left = -1;
            s->disconnectFromHost();  // after what is still waiting to be written
        }
    };
    QObject::connect(s, &QTcpSocket::bytesWritten, s, more);
    more();
}

}  // namespace offbeat
