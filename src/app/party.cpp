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
#include <chrono>
#include <memory>
#include <optional>
#include <unordered_map>

namespace offbeat {
namespace {

constexpr quint16 kPort = 8642;  // the same address every time when it is free
constexpr qsizetype kMaxHead = 8 * 1024, kMaxBody = 2 * 1024, kMaxHistoryBody = 256 * 1024, kChunk = 64 * 1024;
constexpr int kTimeoutMs = 10'000, kMaxConnections = 32, kMaxTries = 5, kMaxAdds = 5, kMaxResults = 50, kMaxName = 24, kMaxGuests = 64;
constexpr int kMaxDevice = 40, kMaxQueue = 200, kMaxHistory = 500, kMaxEventId = 64;
constexpr std::int64_t kLockMs = 60'000, kAddWindowMs = 60'000, kPairMs = 5 * 60'000;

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

}  // namespace

Party::Party(Controller& controller, const Catalog& catalog, Library& library)
    : clock([] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }),
      controller_(controller), catalog_(catalog), lib_(library) {
    for (const auto signal : {&Controller::song_changed, &Controller::state_changed, &Controller::queue_changed}) connect(&controller_, signal, this, &Party::changed);
    connect(&controller_, &Controller::seeked, this, &Party::changed);
}

Party::~Party() {
    phones_ = false;
    stop();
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
        if (only) listen(*only, prefix, port);
        else listen_all();
    }
    on = running();
    announce_.publish(servers_, party_, phones_);
    return on;
}

void Party::close_if_unused() {
    announce_.publish(servers_, party_, phones_);  // what is on changed, or gone
    if (party_ || phones_) return;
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
    close_if_unused();
}

QString Party::pair_code() {
    pair_code_ = new_code();
    pair_until_ = clock() + kPairMs;
    return pair_code_;
}

void Party::listen_all() {
    for (const QNetworkInterface& i : QNetworkInterface::allInterfaces()) {
        const auto f = i.flags();
        if (!f.testFlag(QNetworkInterface::IsUp) || !f.testFlag(QNetworkInterface::IsRunning) || f.testFlag(QNetworkInterface::IsLoopBack)) continue;
        if (!home_network(i)) continue;
        for (const QNetworkAddressEntry& e : i.addressEntries())
            if (is_private(e.ip()) && !listen(e.ip(), e.prefixLength(), servers_.empty() ? kPort : servers_[0]->serverPort()) && servers_.empty())
                listen(e.ip(), e.prefixLength(), 0);  // the usual port is taken
    }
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
            Reply r;
            try {
                r = read(**in, s);
            } catch (const std::exception&) {  // the library file, as in phone(); an exception must not leave a Qt slot
                r = error(500, "The music library cannot be read");
            }
            if (r.status) {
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
    const QByteArray path = first[1].left(first[1].contains('?') ? first[1].indexOf('?') : first[1].size());
    // A phone sends up to 500 plays at once; only a paired one may.
    if (size > kMaxBody && !(size <= kMaxHistoryBody && path == "/api/history" && phones_ && device(headers))) return error(413, "Body too large");
    if (in.size() < end + 4 + size) return {};
    return handle(first[0], first[1], headers, in.mid(end + 4, size), s->peerAddress());
}

Party::Reply Party::handle(const QByteArray& method, const QByteArray& target, const QHash<QByteArray, QByteArray>& headers,
                           const QByteArray& body, const QHostAddress& peer) {
    const qsizetype q = target.indexOf('?');
    const QByteArray path = q < 0 ? target : target.left(q), query = q < 0 ? QByteArray() : target.mid(q + 1);
    const bool get = method == "GET";
    if (path == "/api/hello" && get) return {200, json({{"app", "offbeat"}, {"version", OFFBEAT_VERSION}, {"api", 1}})};
    if (phones_ && (path == "/api/pair" || path == "/api/unpair" || path == "/api/cover" || path == "/api/history" || path == "/api/likes" || path.startsWith("/api/remote/") ||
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
    Tries& tries = tries_[peer];
    if (tries.locked_until > now) return error(429, "Too many wrong codes. Wait a minute.");
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    if (!same_code(o.value("code").toString().toUtf8(), code_.toUtf8())) {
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
        if (get && path == "/api/remote/state") return state(query);
        if (!get && path == "/api/remote/cmd") return command(body);
        if (!get && path == "/api/unpair") {
            lib_.remove_device(QCryptographicHash::hash(headers.value("authorization").mid(7).trimmed(), QCryptographicHash::Sha256).toStdString());
            emit phones_changed();
            return {200, json({{"ok", true}})};
        }
        if (get && path == "/api/remote/search") return search(words(query), "results");
        if (get && path == "/api/cover") return cover(query);
        if (get && path == "/api/sync/catalog") return sync_catalog();
        if (get && path == "/api/sync/file") return sync_file(query, headers);
        if (get && path == "/api/sync/lyrics") return sync_lyrics(query);
        if (!get && path == "/api/history") return history(body);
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
bool Party::device(const QHash<QByteArray, QByteArray>& headers) const {
    const QByteArray auth = headers.value("authorization");
    if (!auth.startsWith("Bearer ")) return false;
    const QByteArray hash = QCryptographicHash::hash(auth.mid(7).trimmed(), QCryptographicHash::Sha256);
    bool found = false;
    for (const Device& d : lib_.devices()) found |= same_code(hash, QByteArray::fromStdString(d.token_hash));
    return found;
}

Party::Reply Party::pair(const QByteArray& body, const QHostAddress& peer) {
    const std::int64_t now = clock();
    Tries& tries = pair_tries_[peer];
    if (tries.locked_until > now) return error(429, "Too many wrong codes. Wait a minute.");
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    if (pair_until_ <= now || !same_code(o.value("code").toString().toUtf8(), pair_code_.toUtf8())) {
        if (++tries.wrong >= kMaxTries) tries = {0, now + kLockMs};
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

Party::Reply Party::state(const QByteArray& query) const {
    const QUrlQuery q(QString::fromUtf8(query));
    if (q.hasQueryItem("since") && q.queryItemValue("since").toLongLong() == rev_) return {200, json({{"changed", false}})};
    const char* repeat = controller_.repeat() == Controller::Repeat::all ? "all" : controller_.repeat() == Controller::Repeat::one ? "one" : "off";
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

Party::Reply Party::cover(const QByteArray& query) const {
    const QUrlQuery q(QString::fromUtf8(query));
    const auto found = catalog_.now().index.find(q.queryItemValue("id").toLongLong());
    if (found == catalog_.now().index.end()) return error(404, "No such song");
    const int size = q.hasQueryItem("size") ? std::clamp(q.queryItemValue("size").toInt(), 32, 800) : 256;
    const std::vector<unsigned char> bytes = cover_art(catalog_.now().tracks[found->second].path);
    QImage image = QImage::fromData(QByteArrayView(bytes.data(), static_cast<qsizetype>(bytes.size())));
    if (image.isNull()) return error(404, "No cover");
    const int side = std::min(image.width(), image.height());
    image = image.copy((image.width() - side) / 2, (image.height() - side) / 2, side, side).scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QByteArray jpeg;
    QBuffer out(&jpeg);
    out.open(QIODevice::WriteOnly);
    if (!image.convertToFormat(QImage::Format_RGB32).save(&out, "JPEG", 85)) return error(500, "No JPEG writer");
    return {200, jpeg, "image/jpeg"};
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

Party::Reply Party::sync_catalog() const {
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
            songs.append(QJsonObject{{"id", static_cast<qint64>(t.id)}, {"path", qs(it->second->to)}, {"size", static_cast<qint64>(it->second->bytes)},
                                     {"mtime", mtime(t.path)}, {"duration", static_cast<int>(t.duration + 0.5)}, {"title", qs(t.title)},
                                     {"artist", qs(t.artist)}, {"album", qs(t.album)}});
        }
        if (i == 0) liked = ids;
        else playlists.append(QJsonObject{{"name", qs(lists[i].name)}, {"ids", ids}});
    }
    return {200, json({{"playlists", playlists}, {"liked", liked}, {"songs", songs}})};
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

Party::Reply Party::sync_file(const QByteArray& query, const QHash<QByteArray, QByteArray>& headers) const {
    const std::optional<Track> track = sync_track(query);
    if (!track) return error(404, "No such song");
    auto file = std::make_shared<QFile>(file_name(track->path));
    if (!file->open(QIODevice::ReadOnly)) return error(404, "No such song");
    const qint64 size = file->size();
    const QByteArray etag = '"' + QByteArray::number(size) + '-' + QByteArray::number(mtime(track->path)) + '"';
    Reply r{200, {}, "application/octet-stream"};
    r.headers = "ETag: " + etag + "\r\nAccept-Ranges: bytes\r\n";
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
        const qint64 at = e.value("played_at").toInteger();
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
    static const QHash<int, const char*> reasons{{200, "OK"}, {206, "Partial Content"}, {400, "Bad Request"}, {401, "Unauthorized"},
        {403, "Forbidden"}, {404, "Not Found"}, {413, "Content Too Large"}, {416, "Range Not Satisfiable"}, {429, "Too Many Requests"},
        {500, "Internal Server Error"}};
    QByteArray out = "HTTP/1.1 " + QByteArray::number(r.status) + ' ' + reasons.value(r.status, "Error") + "\r\n"
                     "Content-Type: " + r.type + "\r\n"
                     "Content-Length: " + QByteArray::number(r.file ? r.length : r.body.size()) + "\r\n"
                     "Content-Security-Policy: default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; frame-ancestors 'none'\r\n"
                     "X-Content-Type-Options: nosniff\r\n"
                     "Referrer-Policy: no-referrer\r\n"
                     "Cache-Control: no-store\r\n"
                     "Connection: close\r\n";
    if (!r.cookie.isEmpty()) out += "Set-Cookie: " + r.cookie + "\r\n";
    s->write(out + r.headers + "\r\n" + r.body);
    // From now on the timeout is an idle one: a big answer, such as a big library's catalog, may take long on weak Wi-Fi.
    if (auto* timer = s->findChild<QTimer*>()) {
        timer->start(kTimeoutMs);
        QObject::connect(s, &QTcpSocket::bytesWritten, timer, [timer] { timer->start(kTimeoutMs); });
    }
    if (!r.file) return s->disconnectFromHost();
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
