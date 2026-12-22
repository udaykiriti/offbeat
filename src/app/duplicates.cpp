#include "app/duplicates.h"

#include <QApplication>
#include <QBoxLayout>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDesktopServices>
#include <QLocale>
#include <QScrollArea>
#include <QUrl>
#include <algorithm>
#include <thread>
#include <vector>
#include <filesystem>
#include <map>
#include <numeric>

#include "analysis/fingerprint.h"
#include "app/mpris.h"
#include "app/playerbar.h"
#include "library/library.h"
#include "library/tags.h"

namespace offbeat {
namespace {

QLabel* label(const QString& text, const char* name) {
    auto* l = new QLabel(text);
    l->setObjectName(name);
    l->setTextFormat(Qt::PlainText);
    return l;
}

QPushButton* button(const QString& text) {
    auto* b = new QPushButton(text);
    b->setObjectName("secondary");
    b->setFocusPolicy(Qt::TabFocus);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

QString extension(const std::string& path) { return QString::fromStdString(std::filesystem::path(path).extension()).mid(1).toUpper(); }

QString facts(const Copy& c) {
    QStringList parts{extension(c.track.path)};
    if (c.kbps) parts << QObject::tr("%1 kbit/s").arg(c.kbps);
    if (c.hz) parts << QObject::tr("%1 kHz").arg(c.hz / 1000.0);
    const int s = static_cast<int>(c.seconds + 0.5);
    parts << QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0')) << QLocale().formattedDataSize(c.bytes, 1, QLocale::DataSizeTraditionalFormat);
    return parts.join(" · ");
}

void show_in_folder(const std::string& path) {
    QDBusMessage m = QDBusMessage::createMethodCall("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems");
    m << QStringList{to_uri(path)} << QString();
    auto* call = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(m), qApp);
    QObject::connect(call, &QDBusPendingCallWatcher::finished, call, [call, path] {
        if (call->isError()) QDesktopServices::openUrl(QUrl(to_uri(std::filesystem::path(path).parent_path())));
        call->deleteLater();
    });
}

}  // namespace

void sort_copies(Copies& copies) {
    double longest = 0;
    for (const Copy& c : copies) longest = std::max(longest, c.seconds);
    const auto rank = [longest](const Copy& c) { return std::tuple(c.seconds < 0.95 * longest, !c.lossless, -c.kbps, c.track.path); };
    std::sort(copies.begin(), copies.end(), [&](const Copy& a, const Copy& b) { return rank(a) < rank(b); });
}

DuplicatesPage::DuplicatesPage(std::string db) : db_(std::move(db)) {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(24, 26, 12, 0);
    v->setSpacing(12);
    auto* top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 12, 0);
    top->setSpacing(12);
    auto* back = tool_button(Icon::back, tr("Back (Alt+Left)"), 22);
    connect(back, &QToolButton::clicked, this, &DuplicatesPage::back_requested);
    top->addWidget(back);
    top->addWidget(label(tr("Duplicates"), "title"));
    top->addStretch();
    button_ = button({});
    connect(button_, &QPushButton::clicked, this, [this] { searching() ? stop() : search(); });
    top->addWidget(button_);
    v->addLayout(top);
    line_ = label({}, "dim");
    line_->setWordWrap(true);
    line_->setContentsMargins(8, 0, 12, 0);
    v->addWidget(line_);
    progress_ = new QProgressBar;
    progress_->setTextVisible(false);
    progress_->setFixedHeight(4);
    v->addWidget(progress_);
    scroll_ = new QScrollArea;
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->setFocusPolicy(Qt::NoFocus);
    v->addWidget(scroll_, 1);
    stop();
}

DuplicatesPage::~DuplicatesPage() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
}

void DuplicatesPage::stop() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
    progress_->hide();
    button_->setText(tr("Search"));
    line_->setText(tr("Compares how your songs sound, so it also finds copies with other names, tags or formats."));
}

void DuplicatesPage::search() {
    stop();
    show({});
    button_->setText(tr("Stop"));
    line_->setText(tr("Getting ready…"));
    progress_->setRange(0, 0);
    progress_->show();
    cancel_ = false;
    thread_ = std::thread([this] { run(); });
}

void DuplicatesPage::run() {
    // What is posted can arrive after a stop or a new search; `cancel_` and this number tell.
    const auto mine = std::this_thread::get_id();
    const auto say = [this, mine](auto f) {
        post([this, mine, f = std::move(f)] {
            if (!cancel_ && thread_.get_id() == mine) f();
        });
    };
    const auto end = [this](const QString& text) {
        stop();
        button_->setText(tr("Search again"));
        line_->setText(text);
    };
    try {
        Library lib(db_);
        const std::vector<Track> tracks = lib.tracks();
        auto known = lib.fingerprints();
        std::vector<std::vector<std::uint32_t>> prints(tracks.size());
        std::vector<std::size_t> todo;
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            if (const auto it = known.find(tracks[i].id); it != known.end()) prints[i] = std::move(it->second);
            else todo.push_back(i);
        }
        std::atomic<std::size_t> next{0}, done{0};
        std::atomic<bool> broken{false};
        std::string why;
        const auto listen = [&] {
            try {
                Library own(db_);
                for (std::size_t n; !cancel_ && !broken && (n = next++) < todo.size();) {
                    const Track& t = tracks[todo[n]];
                    prints[todo[n]] = fingerprint(t.path, &cancel_);
                    if (cancel_) return;
                    if (!prints[todo[n]].empty()) own.set_fingerprint(t.id, prints[todo[n]]);
                    const int count = static_cast<int>(++done), all = static_cast<int>(todo.size());
                    say([this, count, all] {
                        progress_->setRange(0, all);
                        progress_->setValue(count);
                        line_->setText(tr("Listening to your songs, %1 of %2. Next time this part is quick.").arg(count).arg(all));
                    });
                }
            } catch (const std::exception& e) {
                if (!broken.exchange(true)) why = e.what();
            }
        };
        {
            // Decoding is most of the time and each song is separate: half the machine's threads, 2 to 4.
            const unsigned threads = std::clamp(std::thread::hardware_concurrency() / 2, 2U, 4U);
            std::vector<std::jthread> more;
            for (unsigned k = 1; k < threads; ++k) more.emplace_back(listen);
            listen();
        }
        if (broken) throw std::runtime_error(why);
        const auto pairs = same_recordings(prints, &cancel_);
        if (cancel_) return;

        std::vector<std::size_t> group(tracks.size());  // of each song, named after one member
        std::iota(group.begin(), group.end(), 0);
        const auto of = [&](std::size_t i) {
            while (group[i] != i) i = group[i];
            return i;
        };
        for (const auto& [a, b] : pairs) group[of(b)] = of(a);
        std::map<std::size_t, Copies> by_group;
        for (const auto& [a, b] : pairs)
            for (const std::size_t i : {a, b}) {
                Copies& c = by_group[of(i)];
                if (std::any_of(c.begin(), c.end(), [&](const Copy& x) { return x.track.id == tracks[i].id; })) continue;
                std::error_code ec;
                const auto bytes = std::filesystem::file_size(tracks[i].path, ec);
                if (ec) continue;  // deleted since the last scan
                const AudioFacts f = audio_facts(tracks[i].path);
                c.push_back({tracks[i], fingerprint_seconds(prints[i]), f.kbps, f.hz, static_cast<std::int64_t>(bytes), f.lossless});
            }
        std::vector<Copies> groups;
        for (auto& [id, copies] : by_group)
            if (copies.size() > 1) {
                sort_copies(copies);
                groups.push_back(std::move(copies));
            }
        say([this, end, groups] {
            show(groups);
            const int n = static_cast<int>(groups.size());
            end(n == 0   ? tr("No song is in your library twice.")
                : n == 1 ? tr("1 song is there more than once. offbeat deletes nothing: open the folder to remove a copy yourself.")
                         : tr("%1 songs are there more than once. offbeat deletes nothing: open the folder to remove a copy yourself.").arg(n));
            emit searched(n);
        });
    } catch (const std::exception& e) {
        say([end, text = QString::fromUtf8(e.what())] { end(text); });
    }
}

void DuplicatesPage::show(const std::vector<Copies>& groups) {
    list_ = new QWidget;
    list_->setObjectName("page");
    auto* v = new QVBoxLayout(list_);
    v->setContentsMargins(8, 0, 12, 16);
    v->setSpacing(12);
    // shortcut: at most 300 groups are drawn at once, use a list view when someone has more
    for (std::size_t g = 0; g < std::min<std::size_t>(groups.size(), 300); ++g) {
        auto* card = new QFrame;
        card->setObjectName("card");
        auto* rows = new QVBoxLayout(card);
        rows->setContentsMargins(16, 12, 16, 12);
        rows->setSpacing(10);
        for (const Copy& c : groups[g]) {
            auto* row = new QHBoxLayout;
            row->setSpacing(12);
            auto* play = tool_button(Icon::play, tr("Play"), 18);
            connect(play, &QToolButton::clicked, this, [this, id = c.track.id] { emit play_requested(id); });
            row->addWidget(play);
            auto* words = new QVBoxLayout;
            words->setSpacing(2);
            auto* name = new QHBoxLayout;
            name->setSpacing(10);
            auto* title = new Elided(QString::fromStdString(c.track.artist.empty() ? c.track.title : c.track.title + " – " + c.track.artist));
            title->setObjectName("songtitle");
            title->setTextFormat(Qt::PlainText);
            name->addWidget(title, 1);
            if (&c == &groups[g].front()) name->addWidget(label(tr("BEST COPY"), "kind"));
            name->addWidget(label(facts(c), "dim"));
            words->addLayout(name);
            auto* path = new Elided(QString::fromStdString(c.track.path));
            path->setObjectName("time");
            path->setTextFormat(Qt::PlainText);
            path->setToolTip(QString::fromStdString(c.track.path).toHtmlEscaped());
            words->addWidget(path);
            row->addLayout(words, 1);
            auto* folder = button(tr("Show in folder"));
            connect(folder, &QPushButton::clicked, this, [path = c.track.path] { show_in_folder(path); });
            row->addWidget(folder);
            rows->addLayout(row);
        }
        v->addWidget(card);
    }
    v->addStretch();
    scroll_->setWidget(list_);  // deletes the old one
}

}  // namespace offbeat
