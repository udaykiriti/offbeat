// Takes the README screenshots from a made-up library. Run through tools/screenshots.sh, which makes the
// library and keeps everything in a temporary folder. Usage: screenshots MUSIC_FOLDER DB OUT_FOLDER
#include <QAbstractButton>
#include <QApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QThread>
#include <cstdio>
#include <random>

#include "app/app.h"
#include "app/playerbar.h"
#include "app/window.h"

using namespace offbeat;

namespace {

void wait_for(const std::function<bool()>& done, int ms = 120000) {
    QElapsedTimer t;
    t.start();
    while (!done()) {
        if (t.elapsed() > ms) throw std::runtime_error("timed out");
        QApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(20);
    }
}

void settle(int ms = 600) { wait_for([t = QDateTime::currentMSecsSinceEpoch() + ms] { return QDateTime::currentMSecsSinceEpoch() > t; }); }

template <class W = QWidget>
W* find(QWidget* root, const QString& text) {
    for (auto* w : root->findChildren<W*>()) {
        if constexpr (std::is_base_of_v<QAbstractButton, W>) {
            if (w->text() == text) return w;
        } else if (w->text().startsWith(text)) {
            return w;
        }
    }
    throw std::runtime_error("not found: " + text.toStdString());
}

TrackId by_title(const std::vector<Track>& tracks, const std::string& title) {
    for (const Track& t : tracks)
        if (t.title == title) return t.id;
    throw std::runtime_error("no song " + title);
}

void scroll_to(QWidget* w) {  // the settings section, at the top of its page
    QScrollArea* area = nullptr;
    for (QWidget* p = w->parentWidget(); p; p = p->parentWidget())
        if ((area = qobject_cast<QScrollArea*>(p))) break;
    area->verticalScrollBar()->setValue(w->mapTo(area->widget(), QPoint(0, 0)).y() - 24);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) return std::fputs("usage: screenshots MUSIC_FOLDER DB OUT_FOLDER\n", stderr), 2;
    QApplication app(argc, argv);
    QApplication::setApplicationName("offbeat");
    set_style();
    const std::string music = argv[1], db = argv[2];
    const QString out = QString::fromLocal8Bit(argv[3]) + "/";

    // The history, likes, playlists and a paired phone, before the window opens.
    {
        Library lib(db);
        lib.scan({music});
        lib.set_setting("folders", music);
        lib.set_setting("theme_mode", "dark");
        lib.set_setting("theme_accent", "offbeat");
        const auto tracks = lib.tracks();
        std::mt19937 random(7);
        const std::int64_t now = QDateTime::currentSecsSinceEpoch(), day = 86400;
        const auto play = [&](TrackId t, std::int64_t at, bool finished) {
            const Track* track = nullptr;
            for (const Track& x : tracks)
                if (x.id == t) track = &x;
            lib.add_play({t, at, finished ? track->duration : 12, finished ? PlayEnd::finished : PlayEnd::skipped, true});
        };
        // On repeat: lately and often. Rediscover: loved a year ago, not since.
        const char* lately[] = {"Glasshouse", "Lighthouse Keeper", "Night Ferry", "Afterglow", "Satellite Love", "Orchid", "Monsoon Letters", "Polar Radio"};
        for (int i = 0; i < 8; ++i)
            for (int n = 0; n < 14 - i; ++n) play(by_title(tracks, lately[i]), now - (random() % 25 + 1) * day - random() % day, true);
        for (const char* old : {"Campfire Theory", "Pine Smoke", "Snowfield", "Tape Hiss Summer", "Cassette Heart", "Thaw"})
            for (int n = 0; n < 9; ++n) play(by_title(tracks, old), now - (330 + random() % 60) * day, true);
        for (const Track& t : tracks)
            if (random() % 3 == 0) play(t.id, now - (random() % 60 + 1) * day, random() % 4 != 0);
        for (const char* liked : {"Glasshouse", "Lighthouse Keeper", "Orchid", "Night Ferry", "Afterglow", "Pine Smoke", "Rain on Tin", "Aurora Call"})
            lib.set_liked(by_title(tracks, liked), true);
        const auto playlist = [&](const std::string& name, std::initializer_list<const char*> titles, const QString& picture) {
            const auto id = lib.create_playlist(name);
            std::vector<TrackId> ids;
            for (const char* t : titles) ids.push_back(by_title(tracks, t));
            lib.set_playlist_tracks(id, ids);
            if (picture.isEmpty()) return;
            QFile f(picture);
            if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error("no picture " + picture.toStdString());
            lib.set_playlist_image(id, f.readAll().toStdString());
        };
        const QString covers = QString::fromStdString(music);
        playlist("Long drive", {"Night Ferry", "Low Orbit", "Satellite Love", "Afterglow", "Late Checkout", "Polar Radio", "Ice Road Home",
                                "Breakwater", "Tape Hiss Summer", "Rooftop Static", "The Last Crossing", "Re-entry"},
                 covers + "/long-drive.png");
        playlist("Focus", {"Snowfield", "White Noise Pines", "Thaw", "Small Hours", "Water Over Stone", "Rain on Tin", "Chai at Six"},
                 covers + "/focus.png");
        playlist("Sunday kitchen", {"Campfire Theory", "Wild Clover", "Lantern Road", "Paper Boats", "Harbour Lights", "Sunday Circuits"}, {});
        lib.add_device({std::string(32, 'x'), "Mira's phone", now - 9 * day});
    }

    Library lib(db);
    Window w(db, Player::Output::none);
    w.resize(1280, 860);
    w.show();
    wait_for([&] { return lib.unanalysed().empty(); });
    settle(1500);
    const auto tracks = lib.tracks();
    const auto shoot = [&](const char* name) {
        settle();
        if (auto* toast = w.findChild<QLabel*>("toast")) toast->hide();
        const QImage image = w.grab().toImage();
        if (!image.save(out + name)) throw std::runtime_error(std::string("could not save ") + name);
        std::printf("%s %dx%d\n", name, image.width(), image.height());
    };

    // Something is playing, a minute in.
    auto& c = w.controller();
    std::vector<TrackId> glasshouse;
    for (const Track& t : tracks)
        if (t.album == "Glasshouse") glasshouse.push_back(t.id);
    c.play(glasshouse, 0, true);
    c.enqueue({by_title(tracks, "Night Ferry"), by_title(tracks, "Afterglow")});
    for (const char* t : {"Fog Horn Waltz", "Satellite Love", "Rain on Tin", "Polar Radio", "Pine Smoke", "Breakwater", "Late Checkout"})
        c.enqueue({by_title(tracks, t)});
    wait_for([&] { return c.duration() > 0; });
    c.seek(37);
    settle(1000);

    // The player bar close up, the seek bar hovered: its colour strip and time bubble.
    const auto shoot_bar = [&](const char* name) {
        auto* bar = w.findChild<PlayerBar*>();
        SeekBar* seek = nullptr;
        for (auto* c : bar->findChildren<QSlider*>())
            if (auto* s = dynamic_cast<SeekBar*>(c)) seek = s;
        settle();
        seek->set_animated(false);
        seek->hover(seek->width() * 7 / 10);
        settle(200);
        const QRect r(0, bar->y() - 40, w.width(), bar->height() + 40);
        const QImage image = w.grab(r).toImage();
        seek->leave();
        seek->set_animated(true);
        if (!image.save(out + name)) throw std::runtime_error(std::string("could not save ") + name);
        std::printf("%s %dx%d\n", name, image.width(), image.height());
    };
    w.go(Window::home);
    shoot_bar("seekbar-dark.png");
    shoot("screenshot.png");
    w.go(Window::library);
    find<QAbstractButton>(&w, "Albums")->click();
    shoot("library.png");
    w.go(Window::queue);
    shoot("queue.png");
    w.go(Window::lyrics);
    shoot("lyrics.png");
    auto* lists = w.findChild<QListWidget*>("playlists");
    for (int i = 0; i < lists->count(); ++i)
        if (lists->item(i)->text() == "Long drive") emit lists->itemClicked(lists->item(i));
    shoot("playlist.png");
    w.go(Window::equaliser);
    find<QAbstractButton>(&w, "Bass boost")->click();
    shoot("equaliser.png");
    auto* twins = w.findChild<DuplicatesPage*>();
    w.go(Window::duplicates);
    twins->search();
    wait_for([&] { return !twins->searching(); });
    shoot("duplicates.png");

    // Settings. Party mode and the phone app only show what they would say: nothing listens on the network.
    w.go(Window::settings);
    scroll_to(find<QLabel>(&w, "Appearance"));
    shoot("appearance.png");
    auto* party = find<QAbstractButton>(&w, "Party mode");
    party->blockSignals(true);
    party->setChecked(true);
    find<QLabel>(&w, "Friends on this Wi-Fi")->setText("Open http://192.168.1.42:8642 on a phone on this Wi-Fi and enter the code 731905");
    scroll_to(find<QLabel>(&w, "Party"));
    shoot("party.png");
    auto* phones = find<QAbstractButton>(&w, "Phone app");
    phones->blockSignals(true);
    phones->setChecked(true);
    find<QAbstractButton>(&w, "Pair phone")->setEnabled(true);
    find<QLabel>(&w, "The offbeat app on your phone")
        ->setText("In the offbeat app, enter 192.168.1.42:8642 and the code 482913. The code works once, for 5 minutes.");
    scroll_to(find<QLabel>(&w, "Phone app"));
    shoot("phone-app.png");

    find<QAbstractButton>(&w, "Light")->click();
    w.go(Window::home);
    shoot("light.png");
    shoot_bar("seekbar-light.png");
    find<QAbstractButton>(&w, "AMOLED black")->click();
    shoot_bar("seekbar-black.png");
    find<QAbstractButton>(&w, "Dark")->click();  // as it was
    return 0;
}
