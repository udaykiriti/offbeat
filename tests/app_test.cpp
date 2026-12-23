#include <stdlib.h>

#include <QApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusArgument>
#include <QThread>
#include <QNetworkInterface>
#include <QTcpServer>
#include <QImage>
#include <QJsonObject>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QToolButton>
#include <QMenu>
#include <QTemporaryDir>
#include <QTcpSocket>
#include <QLocalServer>
#include <QLocalSocket>
#include <QUrl>
#include <QDateTime>
#include <sys/socket.h>
#include <sqlite3.h>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <map>
#include <random>
#include <fstream>

#include "analysis/strip.h"
#include "app/announce.h"
#include "app/app.h"
#include "app/controller.h"
#include "app/discord.h"
#include "app/mpris.h"
#include "app/party.h"
#include "app/sleep.h"
#include "app/theme.h"
#include "app/window.h"
#include "app/worker.h"
#include "app/yearpage.h"
#include "wav.h"

namespace fs = std::filesystem;
Q_GUI_EXPORT bool qt_sendShortcutOverrideEvent(QObject* o, ulong timestamp, int k, Qt::KeyboardModifiers mods, const QString& text = QString(),
                                               bool autorep = false, ushort count = 1);  // what Qt Test uses
using namespace offbeat;
using Repeat = Controller::Repeat;
using Ids = std::vector<TrackId>;

namespace {

// Eight songs of 4 seconds, ids 1 to 8, with a recommender that knows only their tags.
std::shared_ptr<const Snapshot> songs(const fs::path& dir) {
    auto s = std::make_shared<Snapshot>();
    for (int i = 1; i <= 8; ++i) {
        Track t;
        t.id = i;
        t.path = dir / (std::to_string(i) + ".wav");
        t.title = "Song " + std::to_string(i);
        t.artist = "Artist " + std::to_string(i % 3);
        t.duration = 4;
        write_wav(t.path, t.title, t.artist, "", 4, 200 + 50 * i);
        s->index.emplace(t.id, s->tracks.size());
        s->search.push_back({});
        s->tracks.push_back(t);
    }
    s->recommender = std::make_shared<Recommender>(s->tracks, s->features, std::vector<Play>{}, std::unordered_set<TrackId>{}, 0);
    return s;
}

struct Rig {
    Catalog catalog;
    Player player{Player::Output::none};
    Controller c{player, catalog};
    std::vector<Play> plays;
    QStringList messages;

    explicit Rig(std::shared_ptr<const Snapshot> s) {
        catalog.set(std::move(s));
        c.record = [this](const Play& p) { plays.push_back(p); };
        c.clock = [] { return std::int64_t{1000}; };
        QObject::connect(&c, &Controller::message, [this](const QString& m) { messages << m; });
        c.set_autoplay(false);
    }
    void run(double seconds) {  // as fast as it goes, polled every 100 ms of music
        std::vector<float> out(2 * 4800);
        for (int i = 0; i < seconds * 10 - 0.5; ++i) {
            player.render(out.data(), 4800);
            c.poll();
        }
    }
    Ids upcoming() const {
        Ids ids;
        for (auto i = static_cast<std::size_t>(c.index() + 1); i < c.queue().size(); ++i) ids.push_back(c.queue()[i].track);
        return ids;
    }
};

bool near(double a, double b, double by = 0.25) {
    if (std::abs(a - b) <= by) return true;
    std::printf("%f is not near %f\n", a, b);
    return false;
}

void test_order(const std::shared_ptr<const Snapshot>& s) {
    Rig r(s);
    r.c.play({1, 2, 3, 4}, 1, false);
    assert(r.c.current() == 2 && (r.upcoming() == Ids{3, 4}));
    r.c.enqueue({5});
    r.c.enqueue({6});
    r.c.play_next({7});
    assert((r.upcoming() == Ids{7, 5, 6, 3, 4}));
    r.c.move(2, 5);  // 7 behind 3: indexes count from the start of the queue
    assert((r.upcoming() == Ids{5, 6, 3, 7, 4}));
    r.c.remove(3);
    r.c.remove(0);  // what has been played stays
    r.c.remove(99);
    assert((r.upcoming() == Ids{5, 3, 7, 4}));
    r.run(1);
    r.c.next();
    assert(r.c.current() == 5 && (r.upcoming() == Ids{3, 7, 4}));
    r.c.previous();
    assert(r.c.current() == 2);
    r.c.jump(3);
    assert(r.c.current() == 3);
    r.c.clear_upcoming();
    assert(r.upcoming().empty() && r.c.current() == 3);
    r.c.play({}, 0, true);  // nothing happens
    assert(r.c.current() == 3);
}

void test_records(const std::shared_ptr<const Snapshot>& s) {
    Rig r(s);
    r.c.play({1, 2, 3}, 0, false);
    r.run(9);  // 1 and 2 to the end, 1 s of 3
    assert(r.c.current() == 3 && r.plays.size() == 2);
    assert(r.plays[0].track == 1 && r.plays[0].end == PlayEnd::finished && r.plays[0].chosen && r.plays[0].started_at == 1000);
    assert(r.plays[1].track == 2 && !r.plays[1].chosen && near(r.plays[0].seconds, 4) && near(r.plays[1].seconds, 4));
    r.c.previous();  // within 3 s: back to 2
    assert(r.c.current() == 2 && r.plays.size() == 3 && r.plays[2].end == PlayEnd::skipped && near(r.plays[2].seconds, 1));
    r.run(1);
    r.c.toggle();
    assert(!r.c.playing());
    r.run(2);  // a pause is not heard
    r.c.toggle();
    assert(r.c.playing());
    r.run(0.5);
    r.c.seek(3);  // nor is what a seek jumps over
    r.run(0.5);
    assert(near(r.c.position(), 3.5));
    r.c.quit();
    assert(r.plays.size() == 4 && r.plays[3].end == PlayEnd::stopped && near(r.plays[3].seconds, 2));
    r.c.quit();
    assert(r.plays.size() == 4);

    Rig end(s);  // the queue ends, and starts again on demand
    end.c.play({1}, 0, true);
    end.run(5);
    assert(!end.c.playing() && !end.c.loaded() && end.plays.size() == 1 && end.plays[0].end == PlayEnd::finished);
    end.c.toggle();
    end.run(1);
    assert(end.c.playing() && end.c.current() == 1);
    end.c.next();  // past the end: stops
    assert(!end.c.loaded() && end.plays.size() == 2 && end.plays[1].end == PlayEnd::skipped);
    end.c.enqueue({4});  // and goes on when there is more
    assert(end.c.current() == 4 && end.c.loaded());
}

void test_crossfade(const std::shared_ptr<const Snapshot>& base) {
    auto s = std::make_shared<Snapshot>(*base);
    Features f;
    f.audible_from = 0.5;
    f.audible_to = 3.5;
    f.loudness = -16;
    f.peak = 0.5;
    s->features[1] = s->features[2] = f;
    Rig r(s);
    r.c.set_crossfade(1);
    r.c.play({1, 2}, 0, true);
    r.run(8);
    assert(r.plays.size() == 2 && r.plays[0].end == PlayEnd::finished && r.plays[1].end == PlayEnd::finished);
    assert(near(r.plays[0].seconds, 3.75, 0.5) && near(r.plays[1].seconds, 3.5, 0.3));  // the second fades in at 0.5 s
}

void test_repeat(const std::shared_ptr<const Snapshot>& s) {
    Rig r(s);
    r.c.set_repeat(Repeat::one);
    r.c.play({1, 2}, 0, true);
    r.run(9);
    assert(r.c.current() == 1 && r.plays.size() == 2 && r.plays[1].track == 1);
    r.c.next();  // the user still gets on
    assert(r.c.current() == 2);
    r.c.set_repeat(Repeat::all);
    r.run(5);
    assert(r.c.current() == 1 && r.c.index() == 0);
    r.c.set_repeat(Repeat::off);
    r.run(9);
    assert(!r.c.loaded() && r.c.current() == 2);
}

// The sleep timer on a clock that is set by hand: no waiting.
void test_sleep(const std::shared_ptr<const Snapshot>& s) {
    {  // counting down, the fade over the last 10 s, then paused and the volume back
        Rig r(s);
        double now = 0;
        std::vector<float> fades;
        int changes = 0;
        SleepTimer t(r.c);
        t.clock = [&] { return now; };
        t.fade = [&](float g) { fades.push_back(g); };
        QObject::connect(&t, &SleepTimer::changed, [&] { ++changes; });
        r.c.play({1, 2, 3, 4, 5, 6, 7, 8}, 0, true);
        r.run(0.5);
        t.start(15 * 60);
        assert(t.counting() && t.left() == 15 * 60 && changes == 1);
        now = 15 * 60 - 10;
        t.tick();
        assert(fades.empty() && t.gain() == 1);
        now += 5;
        t.tick();
        assert(t.gain() == 0.5f && fades.back() == 0.5f);
        r.c.pause();  // by hand: the timer goes on
        now += 3;
        t.tick();
        assert(t.counting() && fades.back() == 0.2f);
        r.c.toggle();
        assert(r.c.playing());
        now += 2;
        t.tick();
        assert(!t.counting() && fades.back() == 0 && changes == 2);
        assert(!r.c.playing() && r.c.loaded() && r.c.current() == 1);  // paused, not stopped
        now += 0.1;
        t.tick();
        assert(t.gain() == 0);  // the pause is still going quiet
        now += 0.2;
        t.tick();
        assert(t.gain() == 1 && fades.back() == 1 && fades.size() == 4);
        r.c.toggle();
        assert(r.c.playing() && r.c.current() == 1);
    }
    {  // Off cancels, also in the middle of the fade
        Rig r(s);
        double now = 0;
        SleepTimer t(r.c);
        t.clock = [&] { return now; };
        r.c.play({1, 2}, 0, true);
        t.start(30 * 60);
        now = 30 * 60 - 4;
        t.tick();
        assert(t.gain() < 1);
        t.off();
        assert(!t.counting() && t.gain() == 1);
        now += 100;
        t.tick();
        assert(r.c.playing() && t.gain() == 1);
        t.start(60);  // a new choice replaces the old one
        t.start(2 * 60 * 60);
        now += 61;
        t.tick();
        assert(t.counting() && r.c.playing());
    }
    {  // the end of this song: paused there, the next one waits at its start
        Rig r(s);
        r.c.set_crossfade(1);  // not even faded in
        SleepTimer t(r.c);
        int changes = 0;
        QObject::connect(&t, &SleepTimer::changed, [&] { ++changes; });
        r.c.play({1, 2, 3}, 0, true);
        r.run(1);
        t.end_of_song();
        assert(t.at_end_of_song() && r.c.pause_at_end() && changes == 1);
        r.run(4);
        assert(r.c.current() == 2 && r.c.loaded() && !r.c.playing() && near(r.c.position(), 0, 0.05));
        assert(!t.at_end_of_song() && !r.c.pause_at_end() && changes == 2);
        assert(r.plays.size() == 1 && r.plays[0].track == 1 && r.plays[0].end == PlayEnd::finished);
        r.run(2);
        assert(r.c.current() == 2 && near(r.c.position(), 0, 0.05));
        r.c.toggle();  // and goes on from there, into the song after it as usual
        r.run(4.5);
        assert(r.c.current() == 3 && r.c.playing());
        t.end_of_song();
        t.off();  // cancelled
        assert(!r.c.pause_at_end());
        r.run(4);
        assert(!r.c.loaded());  // the queue ended as it would have
        r.c.play({1}, 0, true);
        t.end_of_song();
        r.run(5);  // the last song: nothing to wait at, so it stops as always
        assert(!r.c.loaded() && !t.at_end_of_song());
    }
}

void test_shuffle(const std::shared_ptr<const Snapshot>& s) {
    Rig r(s);
    const Ids all{1, 2, 3, 4, 5, 6, 7, 8};
    r.c.set_shuffle(true);
    r.c.play(all, 2, true);
    Ids rest = r.upcoming();
    assert(r.c.current() == 3 && rest.size() == 7);
    std::sort(rest.begin(), rest.end());
    assert((rest == Ids{1, 2, 4, 5, 6, 7, 8}));
    r.c.set_shuffle(false);
    assert(r.c.current() == 3 && (r.upcoming() == Ids{4, 5, 6, 7, 8}) && r.c.index() == 2);
    r.c.play_next({1});
    r.c.set_shuffle(true);
    assert(r.upcoming()[0] == 1 && r.upcoming().size() == 6);
    r.c.set_shuffle(false);
    assert((r.upcoming() == Ids{1, 4, 5, 6, 7, 8}));
    r.c.set_shuffle(true);
    for (int i = 0; i < 20; ++i) {
        r.c.play(all, -1, true);
        assert(r.c.queue().size() == 8 && r.c.index() == 0);
    }
}

void test_autoplay(const std::shared_ptr<const Snapshot>& s) {
    Rig r(s);
    r.c.set_autoplay(true);
    r.c.play({1}, 0, true);
    const Ids more = r.upcoming();
    assert(!more.empty() && r.c.queue()[1].autoplay && std::find(more.begin(), more.end(), 1) == more.end());
    r.run(5);
    assert(r.c.index() == 1 && r.c.playing());
    r.c.next();
    assert(r.plays.size() == 2 && r.plays[0].chosen && !r.plays[1].chosen);
    r.c.enqueue({1});  // in front of what autoplay found
    assert(r.upcoming()[0] == 1);
    r.c.set_autoplay(false);
    assert((r.upcoming() == Ids{1}));
    r.c.set_autoplay(true);
    for (int i = 0; i < 40; ++i) r.c.next();
    assert(r.c.loaded());  // it never ends, even in a small library

    Rig radio(s);
    radio.c.set_shuffle(true);
    radio.c.radio(4);
    assert(radio.c.current() == 4 && !radio.upcoming().empty() && radio.c.shuffle() && radio.c.queue()[0].chosen && !radio.c.queue()[1].chosen);
}

void test_failures(const std::shared_ptr<const Snapshot>& base) {
    auto s = std::make_shared<Snapshot>(*base);
    s->tracks[1].path = "/nonexistent/2.wav";
    Rig r(s);
    r.c.play({1, 2, 3}, 0, true);
    r.run(5);
    assert(r.c.current() == 3 && r.messages.size() == 1 && r.messages[0].contains("Song 2") && r.plays.size() == 1);
    r.c.play({2, 1}, 0, true);
    r.run(1);
    assert(r.c.current() == 1 && r.c.playing());
    r.c.set_repeat(Repeat::all);  // nothing playable must not spin for ever
    r.c.play({2}, 0, true);
    r.run(10);
    assert(!r.c.loaded() && r.messages.size() < 60);

    // The song ends long before the length that its header claims: finished, and on to the next.
    fs::resize_file(s->tracks[4].path, 8000 * 2);
    s->tracks[4].duration = 300;
    Rig cut(s);
    cut.c.play({5, 6}, 0, true);
    cut.run(2.5);
    assert(cut.c.current() == 6 && cut.plays.size() == 1 && cut.plays[0].end == PlayEnd::finished && cut.plays[0].seconds < 2.2);
}

void test_gain() {
    Features f;
    f.loudness = -16;
    f.peak = 0.9f;
    assert(Controller::gain(nullptr) == 1 && near(Controller::gain(&f), 1, 0.001));
    f.loudness = -10;
    assert(near(Controller::gain(&f), 0.501, 0.001));
    f.loudness = -22;  // wants 2, 1 dB below full scale allows none
    assert(near(Controller::gain(&f), 1, 0.001));
    f.peak = 0.5f;  // allows 1.78
    assert(near(Controller::gain(&f), 1 / (0.5 * 1.122), 0.001));
    f.peak = 0.1f;
    assert(near(Controller::gain(&f), 1.995, 0.001));
    f.loudness = -70;  // silence: not more than 12 dB
    f.peak = 0;
    assert(near(Controller::gain(&f), 3.981, 0.001));
    // An album: one loud and one quiet song of the same length are about as loud as the loud one less 2.6 dB.
    Features loud, quiet;
    loud.loudness = -10, loud.peak = 0.9f, quiet.loudness = -20, quiet.peak = 0.3f;
    assert(near(Controller::album_gain({{&loud, 200}, {&quiet, 200}, {nullptr, 100}}), std::pow(10, (-16 + 12.596) / 20), 0.001));
    assert(Controller::album_gain({}) == 1 && near(Controller::album_gain({{&quiet, 1}}), Controller::gain(&quiet), 0.001));
}

void test_models(const std::shared_ptr<const Snapshot>& s) {
    assert((moved_order(5, {1, 3}, 5) == std::vector{0, 2, 4, 1, 3}));
    assert((moved_order(5, {1, 3}, 0) == std::vector{1, 3, 0, 2, 4}));
    assert((moved_order(5, {1, 3}, 2) == std::vector{0, 1, 3, 2, 4}));
    Catalog catalog;
    catalog.set(s);
    Covers covers;
    Shared shared{catalog, covers, {2}, 0, false};
    TrackModel m(shared, nullptr);
    m.movable = true;
    m.set({1, 2, 999});
    assert(m.index(1, 0).data() == "Song 2" && m.index(1, TrackModel::time).data() == "0:04" && !m.index(2, 0).data().isValid());
    std::vector<int> rows;
    int before = -1;
    QObject::connect(&m, &TrackModel::move_requested, [&](const std::vector<int>& r, int b) { rows = r; before = b; });
    const std::unique_ptr<QMimeData> data(m.mimeData({m.index(1, 0), m.index(1, 1)}));
    assert(!m.dropMimeData(data.get(), Qt::MoveAction, -1, -1, {}) && rows == std::vector{1} && before == 3);

    assert(fold("Éxposé ÀB") == "expose ab" && minutes(3 * 60 + 7) == "3:07" && minutes(3725) == "1:02:05");
    // the seek bar's bubble: the time under the mouse, then how far that is from where the song is
    assert(hover_label(230, 4) == "3:50 · +3:46" && hover_label(52, 64) == "0:52 · −0:12" && hover_label(10, 10) == "0:10 · +0:00");
    assert(hover_label(3725, 0.4) == "1:02:05 · +1:02:05" && hover_label(0, 3725) == "0:00 · −1:02:05" && hover_label(9.6, 9.4) == "0:10 · +0:01");
    assert(fold(QString::fromUtf8("పాట")) == QString::fromUtf8("పాట"));  // vowel signs are no accents
    const std::string odd = "/a b/caf\xE9%.mp3";
    assert(from_uri(to_uri(odd)) == odd && from_uri("http://x/y").empty());
    assert(generated_cover("A", 64) == generated_cover("A", 64) && generated_cover("A", 64) != generated_cover("B", 64));
}

template <class F>
void wait_for(F done) {
    QElapsedTimer t;
    t.start();
    while (!done()) {
        assert(t.elapsed() < 30000);
        QApplication::processEvents(QEventLoop::WaitForMoreEvents);
    }
}

void press(QWidget* w, Qt::Key key) {  // as from the keyboard, shortcuts included
    w->activateWindow();
    wait_for([&] { return w->isActiveWindow(); });
    qt_sendShortcutOverrideEvent(w, 0, key, {}, QString(QChar(static_cast<char16_t>(key))).toLower());
}

void test_window(const fs::path& dir) {
    const fs::path music = dir / "window";
    fs::create_directory(music);
    for (int i = 0; i < 6; ++i) write_wav(music / (std::to_string(i) + ".wav"), i ? "Title " + std::to_string(i) : "Ünique", "Band", "Album", 3, 300 + 40 * i);
    std::ofstream(music / "2.lrc") << "[00:00.50]First made-up line\n[00:01.20]Second made-up line\n";
    const std::string db = dir / "window.db";
    Library lib(db);
    lib.set_setting("folders", music);
    {
        Window w(db, Player::Output::none);
        w.show();
        wait_for([&] { return lib.tracks().size() == 6 && lib.unanalysed().empty(); });
        assert(lib.features().size() == 6);
        for (const auto* b : w.findChildren<QAbstractButton*>())  // a screen reader can name every icon-only button
            if (b->text().isEmpty() && b->focusPolicy() != Qt::NoFocus && !qobject_cast<const QLineEdit*>(b->parentWidget()))  // Qt's own: not ours
                assert((!b->accessibleName().isEmpty()));
        int moons = 0;
        for (auto* moon : w.findChildren<QToolButton*>())  // the sleep timer's menu reaches the controller
            if (moon->accessibleName() == "Sleep timer") {
                ++moons;
                const auto choices = moon->menu()->actions();
                choices.back()->trigger();
                assert(w.controller().pause_at_end() && moon->isChecked() && moon->accessibleName() != "Sleep timer");
                choices.front()->trigger();
                assert(!w.controller().pause_at_end() && !moon->isChecked() && moon->accessibleName() == "Sleep timer");
            }
        assert(moons == 1);
        auto* table = w.findChild<TrackTable*>("allsongs");
        wait_for([&] { return table->songs().rowCount() == 6; });
        for (const auto page : {Window::library, Window::queue, Window::settings, Window::equaliser, Window::duplicates, Window::home}) {
            w.go(page);
            assert(!w.grab().isNull());
        }
        auto* search = w.findChild<QLineEdit*>();
        search->setText("uni band");
        assert(table->songs().rowCount() == 1);
        search->setText("nothing like it");
        assert(table->songs().rowCount() == 0);
        search->clear();
        w.open({(music / "2.wav").string(), (dir / "1.wav").string(), "/nonexistent.mp3"});  // one known, one guest, one missing
        assert(w.controller().queue().size() >= 2 && w.controller().current() > 0 && w.controller().queue()[1].track < 0);
        // lyrics follow the song, and the key opens and closes the page
        w.controller().play({w.controller().current()}, 0, true);
        press(&w, Qt::Key_L);
        auto* text = w.findChild<LyricsText*>();
        wait_for([&] { return text->isVisible(); });
        assert(text->line() == -1);
        w.controller().seek(1.5);
        wait_for([&] { return text->line() == 1; });
        text->follow(0.6);
        assert(text->line() == 0);
        press(&w, Qt::Key_L);
        assert(!text->isVisible());
        // a playlist image: a wide picture is cut to its middle, kept without the file, and can be removed
        const auto list = lib.create_playlist("Pictured");
        QImage wide(1200, 500, QImage::Format_RGB32);
        wide.fill(Qt::red);
        for (int y = 0; y < 500; ++y)
            for (int x = 350; x < 850; ++x) wide.setPixelColor(x, y, Qt::blue);
        const fs::path picture = dir / "wide.png";
        assert(wide.save(QString::fromStdString(picture)));
        w.set_playlist_image(list, QString::fromStdString(picture));
        fs::remove(picture);
        const std::string kept = lib.playlist_image(list);
        const QImage square = QImage::fromData(reinterpret_cast<const uchar*>(kept.data()), static_cast<int>(kept.size()));
        assert(square.size() == QSize(400, 400) && square.pixelColor(10, 200).blue() > 200 && square.pixelColor(390, 200).blue() > 200);
        w.set_playlist_image(list, QString::fromStdString(music / "2.lrc"));  // no picture: the old one stays
        w.set_playlist_image(list, "/nonexistent.png");
        assert(lib.playlist_image(list) == kept);
        w.set_playlist_image(list, {});
        assert(lib.playlist_image(list).empty());
        // every analysed song has a colour strip, and the seek bar paints the playing one's
        for (const Track& t : lib.tracks()) assert(lib.strip(t.id).size() == StripMaker::kSlices * 3);
        SeekBar* seek = nullptr;
        Spectrum* spectrum = nullptr;
        for (auto* c : w.findChildren<QWidget*>()) {
            if (auto* s = dynamic_cast<SeekBar*>(c)) seek = s;
            if (auto* s = dynamic_cast<Spectrum*>(c)) spectrum = s;
        }
        w.controller().play({lib.tracks()[3].id}, 0, true);
        wait_for([&] { return w.controller().duration() > 0; });
        assert(seek && seek->has_strip() && !seek->grab().isNull());
        seek->setFocus();
        assert(!seek->grab().isNull());  // with its focus ring
        seek->hover(seek->width() / 2);
        assert(seek->bubble() && seek->bubble()->isVisible());
        seek->leave();
        assert(!seek->bubble()->isVisible());
        // the Animations switch takes the spectrum away
        w.resize(1400, 860);
        wait_for([&] { return spectrum->isVisible(); });
        QAbstractButton* animations = nullptr;
        for (auto* b : w.findChildren<QAbstractButton*>())
            if (b->text() == "Animations") animations = b;
        assert(animations && animations->isChecked());
        animations->click();
        assert(!spectrum->isVisible() && lib.setting("animations") == "0");
        animations->click();
        assert(spectrum->isVisible() && lib.setting("animations") == "1");
    }  // closes while a song is loaded
    // Songs from before strips get one in the background, without being analysed again.
    {
        sqlite3* raw = nullptr;
        sqlite3_open(db.c_str(), &raw);
        assert(sqlite3_exec(raw, "DELETE FROM strips; UPDATE analysis SET loudness=-99", nullptr, nullptr, nullptr) == SQLITE_OK);
        sqlite3_close(raw);
        Worker worker(db);
        worker.refresh();
        wait_for([&] { return lib.unstriped().empty(); });
        for (const Track& t : lib.tracks()) assert(lib.strip(t.id).size() == StripMaker::kSlices * 3);
        for (const auto& [id, f] : lib.features()) assert(f.loudness == -99);  // not measured again
    }
    Window again(db, Player::Output::none);  // and at once while it is still starting
}

void test_theme(const fs::path& dir) {
    // every mode and accent: text readable on its background, the black one truly black
    std::printf("contrast, lowest over the accents (text/bg, secondary/variant, accent/variant, on-accent/accent):\n");
    for (const Mode m : {Mode::light, Mode::dark, Mode::black}) {
        double low[4] = {99, 99, 99, 99};
        for (const Accent& a : kAccents) {
            const Palette p = make_palette(m, accent_for(a.key, m));
            assert(p.dark == (m != Mode::light) && (m != Mode::black || p.background == QColor(Qt::black)));
            for (const QColor& back : {p.background, p.surface, p.surface_variant})
                for (const QColor& fore : {p.text, p.text_secondary, p.accent}) assert(contrast(fore, back) >= 4.5);
            assert(contrast(p.on_accent, p.accent) >= 4.5 && contrast(p.error, p.background) >= 4.5);
            const double now[] = {contrast(p.text, p.background), contrast(p.text_secondary, p.surface_variant),
                                  contrast(p.accent, p.surface_variant), contrast(p.on_accent, p.accent)};
            for (int i = 0; i < 4; ++i) low[i] = std::min(low[i], now[i]);
        }
        std::printf("  %-5s %5.1f %5.1f %5.1f %5.1f\n", kModes[static_cast<int>(m)], low[0], low[1], low[2], low[3]);
    }
    assert(mode_from("black") == Mode::black && mode_from("nonsense") == Mode::system && resolved(Mode::system) != Mode::system);
    assert(accent_for("teal", Mode::dark) == QColor(0x5fd4c4) && accent_for("cover", Mode::light) == QColor(kAccents[0].light));
    assert(std::abs(contrast(Qt::black, Qt::white) - 21) < 0.01 && contrast(Qt::red, Qt::red) == 1);

    // the cover's colour, readable on the background; grey, black and nearly grey covers keep the fallback
    const auto filled = [](QColor c) {
        QImage i(64, 64, QImage::Format_RGB32);
        i.fill(c);
        return i;
    };
    const QColor fallback(0x123456);
    for (const Mode m : {Mode::dark, Mode::light, Mode::black}) {
        const QColor back = make_palette(m, fallback).background;
        const QColor red = cover_accent(filled(QColor(200, 20, 30)), back, fallback);
        assert(red != fallback && contrast(red, back) >= 4.5 && (red.hslHue() < 15 || red.hslHue() > 345));
        assert(cover_accent(filled(QColor(128, 128, 128)), back, fallback) == fallback);
        assert(cover_accent(filled(Qt::black), back, fallback) == fallback);
        assert(cover_accent(filled(Qt::white), back, fallback) == fallback);
        assert(cover_accent(QImage(), back, fallback) == fallback);
    }
    // any cover colour, the way Theme picks it: the whole contrast rule holds for the palette it makes
    for (const Mode m : {Mode::dark, Mode::light, Mode::black})
        for (int h = 0; h < 360; h += 10)
            for (const float s : {0.35f, 0.7f, 1.f})
                for (const float v : {0.3f, 0.6f, 1.f}) {
                    const QColor offbeat = accent_for("offbeat", m);
                    const Palette p = make_palette(m, cover_accent(filled(QColor::fromHsvF(h / 360.f, s, v)), make_palette(m, offbeat).background, offbeat));
                    for (const QColor& back : {p.background, p.surface, p.surface_variant}) assert(contrast(p.accent, back) >= 4.5);
                    assert(contrast(p.on_accent, p.accent) >= 4.5);
                }
    QImage most = filled(QColor(90, 90, 90));  // grey with a blue half and a green corner: blue wins
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x)
            if (x < 32) most.setPixelColor(x, y, QColor(20, 60, 220));
            else if (y < 10) most.setPixelColor(x, y, QColor(30, 200, 40));
    const QColor blue = cover_accent(most, Qt::black, fallback);
    assert(blue.hslHue() > 200 && blue.hslHue() < 250);
    QImage speck = filled(QColor(90, 90, 90));
    for (int x = 0; x < 6; ++x) speck.setPixelColor(x, 0, Qt::red);  // a speck is not a colour
    assert(cover_accent(speck, Qt::black, fallback) == fallback);

    // the style sheet: every role filled in
    assert(!qApp->styleSheet().isEmpty() && !qApp->styleSheet().contains('@'));
    assert(style_sheet("a { color: @accent@; background: @background@ }", make_palette(Mode::black, QColor(0xf2a65a))) == "a { color: #f2a65a; background: #000000 }");

    // settings: read at start, changed live from the page, remembered
    const std::string db = dir / "theme.db";
    {
        Library lib(db);
        lib.set_setting("theme_mode", "black");
        lib.set_setting("theme_accent", "teal");
    }
    QIcon play = icon(Icon::play);
    {
        Window w(db, Player::Output::none);
        assert(colour::window == QColor(Qt::black) && colour::accent == accent_for("teal", Mode::black));
        const QImage dark_icon = play.pixmap(24).toImage();
        w.go(Window::settings);
        QPushButton* light = nullptr;
        for (auto* b : w.findChildren<QPushButton*>())
            if (b->text() == "Light") light = b;
            else if (b->text() == "AMOLED black") assert(b->isChecked());
        light->click();
        assert(colour::window.lightnessF() > 0.9 && colour::accent == accent_for("teal", Mode::light));
        assert(play.pixmap(24).toImage() != dark_icon);  // icons follow the theme without being made again
        auto swatches = w.findChildren<QToolButton*>("swatch");
        assert(swatches.size() == 7 && swatches[2]->isChecked() && !swatches[2]->accessibleName().isEmpty());
        swatches[6]->click();  // cover colours
        w.grab();
    }
    Library lib(db);
    assert(lib.setting("theme_mode") == "light" && lib.setting("theme_accent") == "cover");

    // what an empty library page says
    assert(library_empty_text(false, true, 0, {}).contains("Loading"));
    assert(library_empty_text(true, true, 2, "x").contains("Add the folder"));
    assert(library_empty_text(true, false, 0, "zz top").contains("“zz top”"));
    assert(library_empty_text(true, false, 1, {}).contains("album") && library_empty_text(true, false, 0, {}).isEmpty());
    set_style();  // dark again, for the tests after this one
}

void test_equaliser() {
    const QByteArray info = R"({"default_sink_name":"b"})";
    const auto kind = [&](const char* sink) { return output_kind(info, QByteArray(R"([{"name":"a","active_port":"Headphones"},)") + sink + "]"); };
    assert(kind(R"({"name":"b","active_port":"[Out] Speaker","ports":[{"name":"[Out] Speaker","type":"Speaker"}]})") == Output::speakers);
    assert(kind(R"({"name":"b","active_port":"[Out] Headphones","ports":[{"name":"[Out] Headphones","type":"Headphones"}]})") == Output::headphones);
    assert(kind(R"({"name":"b","active_port":"x","ports":[{"name":"x","type":"Headset"},{"name":"y","type":"Speaker"}]})") == Output::headphones);
    assert(kind(R"({"name":"b","active_port":"x","ports":[{"name":"x","type":"HDMI"},{"name":"y","type":"Headphones"}]})") == Output::speakers);
    assert(kind(R"({"name":"b","active_port":"headphone-output","properties":{"device.form_factor":"speaker"}})") == Output::speakers);
    assert(kind(R"({"name":"b","active_port":null,"properties":{"device.form_factor":"headset"}})") == Output::headphones);
    assert(!kind(R"({"name":"c"})") && !output_kind("", "") && !output_kind(info, "oops") && !output_kind("{}", "[{}]"));

    const Equaliser::Curve mine{1, -2.5, 0, 0, 0, 0, 0, 0, 0, 12};
    assert(to_curve(to_text(mine)) == mine && to_curve("") == Equaliser::Curve{} && to_curve("1,2,3") == Equaliser::Curve{});
    assert(to_curve("99,0,0,0,0,0,0,0,0,0") == Equaliser::Curve{} && to_curve("nan,0,0,0,0,0,0,0,0,0") == Equaliser::Curve{});
    EqPage page(to_text(mine), "");
    std::vector<Equaliser::Curve> heard;
    QStringList saved;
    QObject::connect(&page, &EqPage::heard, [&](const Equaliser::Curve& c) { heard.push_back(c); });
    QObject::connect(&page, &EqPage::edited, [&](Output o, const QString& c) { saved << (o == Output::headphones ? "h " : "s ") + c; });
    const auto click = [&](const char* text) {
        for (auto* b : page.findChildren<QPushButton*>())
            if (b->text() == text) return b->click();
        assert(!"no such button");
    };
    page.set_output(Output::headphones);
    click("Bass boost");
    assert(heard.size() == 2 && heard[0] == Equaliser::Curve{} && heard[1][0] == 6 && saved.size() == 1 && saved[0].startsWith("h 6,"));
    page.set_output(Output::speakers);  // unplugged: the other curve is back
    assert(heard.size() == 3 && heard[2] == mine);
    click("Headphones");  // a look at the other one changes nothing that is heard
    click("Vocal");
    assert(heard.size() == 3 && saved.size() == 2 && saved[1].startsWith("h -4,"));
    page.set_output(Output::headphones);
    assert(heard.size() == 4 && heard[3][0] == -4);
    page.findChild<QSlider*>()->setValue(5);
    assert(heard.back()[0] == 2.5F && heard.back()[5] == 3.5F);

    // Sound modes: off by default, the strength only for a mode that is on, and both reported together.
    std::vector<std::pair<int, int>> modes;
    QObject::connect(&page, &EqPage::mode_changed, [&](int m, int percent) { modes.emplace_back(m, percent); });
    QSlider* strength = nullptr;
    for (auto* s : page.findChildren<QSlider*>())
        if (s->accessibleName() == "Sound mode strength in per cent") strength = s;
    assert(strength && !strength->isEnabled() && strength->value() == 70);
    click("Vocal mode");
    assert((modes.size() == 1 && modes[0] == std::pair{1, 70} && strength->isEnabled()));
    strength->setValue(40);
    click("Off");
    assert((modes.size() == 3 && modes[1] == std::pair{1, 40} && modes[2] == std::pair{0, 40} && !strength->isEnabled()));
    EqPage night("", "", 2, 55);
    for (auto* b : night.findChildren<QPushButton*>())
        if (b->text() == "Night") assert((b->isChecked() && b->accessibleName() == "Sound mode: Night" && !b->accessibleDescription().isEmpty()));
}

void test_duplicates(const fs::path& dir) {
    const auto copy = [](const char* path, double seconds, int kbps, bool lossless) {
        Copy c;
        c.track.path = path, c.seconds = seconds, c.kbps = kbps, c.lossless = lossless;
        return c;
    };
    Copies order{copy("cut.flac", 100, 900, true), copy("b.mp3", 200, 128, false), copy("a.mp3", 199, 320, false), copy("c.flac", 198, 700, true)};
    sort_copies(order);
    assert(order[0].track.path == "c.flac" && order[1].track.path == "a.mp3" && order[2].track.path == "b.mp3" && order[3].track.path == "cut.flac");

    const fs::path music = dir / "twins";
    fs::create_directory(music);
    const auto tune = [&](const char* name, unsigned seed, std::size_t from, float gain) {  // 20 s of random notes, less the first `from` samples
        std::mt19937 rng(seed);
        std::vector<float> x;
        for (int note = 0; note < 80; ++note) {
            const double low = 220 * std::pow(2, rng() % 36 / 12.0), high = 330 * std::pow(2, rng() % 24 / 12.0);
            for (int i = 0; i < 5512; ++i)
                x.push_back(static_cast<float>(0.2 * std::exp(-i / 4000.0) * (std::sin(6.2831853 * low * i / 22050) + std::sin(6.2831853 * high * i / 22050))) * gain);
        }
        const auto n = static_cast<std::uint32_t>((x.size() - from) * 4);
        std::ofstream f(music / name, std::ios::binary);
        const auto u4 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
        f << "RIFF", u4(36 + n), f << "WAVEfmt ", u4(16), u4(0x00010003), u4(22050), u4(22050 * 4), u4(0x00200004), f << "data", u4(n);
        f.write(reinterpret_cast<const char*>(x.data() + from), n);
    };
    tune("one.wav", 1, 0, 1), tune("other.wav", 2, 0, 1), tune("one again.wav", 1, 30000, 0.3F);
    const std::string db = dir / "twins.db";
    Library lib(db);
    lib.scan({music});
    DuplicatesPage page(db);
    int groups = -1;
    QObject::connect(&page, &DuplicatesPage::searched, [&](int n) { groups = n; });
    page.search();
    wait_for([&] { return groups >= 0; });
    assert(groups == 1 && !page.searching() && lib.fingerprints().size() == 3);
    const auto titles = page.findChildren<QLabel*>("songtitle");
    assert(titles.size() == 2 && titles[0]->text().startsWith("one") && titles[1]->text().startsWith("one"));
    page.search();
    page.stop();  // at once
    assert(!page.searching());
    fs::remove(music / "one again.wav");  // gone, but the library has not been scanned since
    groups = -1;
    page.search();
    wait_for([&] { return groups >= 0; });
    assert(groups == 0);
    tune("one.wav", 3, 0, 0.5F);  // a changed file is listened to again
    fs::last_write_time(music / "one.wav", fs::file_time_type::clock::now() + std::chrono::hours(1));
    lib.scan({music});
    assert(lib.fingerprints().size() == 2);
}

void test_phone(const fs::path& dir) {
    assert(safe_name("AC/DC: Live? <1> \"x\" *|\\ ..  ") == "AC_DC_ Live_ _1_ _x_ ___" && safe_name("...") == "_" && safe_name("a\tb") == "a_b");
    const fs::path music = dir / "phone-music";
    fs::create_directories(music / "x");
    const auto song = [&](const std::string& file, const std::string& artist, const std::string& album, double seconds) {
        Track t;
        t.path = music / file, t.title = fs::path(file).stem(), t.artist = artist, t.album = album, t.duration = 1;
        write_wav(t.path, t.title, artist, album, seconds);
        return t;
    };
    const Track a = song("a.wav", "AC/DC", "Live?", 1), b = song("b.wav", "", "", 1.5), c = song("x/a.wav", "AC/DC", "Live?", 0.5);
    Track gone = a;
    gone.path = music / "gone.wav";
    const SyncPlan plan = plan_sync({{"Road: trip", {a, b, gone}}, {"Liked songs", {c, a}}});
    assert(plan.files.size() == 3 && plan.files[0].to == "AC_DC/Live_/a.wav" && plan.files[1].to == "Unknown artist/Unknown album/b.wav");
    assert(plan.files[2].to == "AC_DC/Live_/a (2).wav" && plan.lists.size() == 2 && plan.lists[0].first == "Road_ trip.m3u8");
    assert(plan.lists[1].second == "#EXTM3U\n# offbeat\n#EXTINF:1,AC/DC - a\nAC_DC/Live_/a (2).wav\n#EXTINF:1,AC/DC - a\nAC_DC/Live_/a.wav\n");
    const auto read = [](const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto no_parts = [](const QTemporaryDir& d) {
        for (const auto& e : fs::recursive_directory_iterator(d.path().toStdString())) assert(e.path().extension() != ".part");
    };

    QTemporaryDir phone;
    const fs::path to = phone.path().toStdString(), copy_b = to / "Music/Unknown artist/Unknown album/b.wav";
    std::vector<int> seen;
    SyncResult r = run_sync(plan, to, [&](int done, int total, const std::string&) { seen.push_back(done), assert(total == 3); });
    assert(r.error.empty() && r.copied == 3 && r.skipped == 0 && !r.cancelled && (seen == std::vector{0, 1, 2, 3}));
    assert(read(to / "Music/AC_DC/Live_/a (2).wav") == read(c.path) && read(copy_b) == read(b.path));
    assert(read(to / "Music/Road_ trip.m3u8") == plan.lists[0].second && read(to / "Music/Liked songs.m3u8") == plan.lists[1].second);
    no_parts(phone);
    std::ofstream(copy_b, std::ios::binary) << std::string(fs::file_size(b.path), 'z');  // same size: left alone
    r = run_sync(plan, to);
    assert(r.error.empty() && r.copied == 0 && r.skipped == 3 && read(copy_b)[0] == 'z');
    fs::resize_file(copy_b, 10);  // another size: maybe the user's own file, so left alone too
    std::ofstream(to / "Music/Road_ trip.m3u8", std::ios::binary) << "#EXTM3U\nmine.mp3\n";  // not ours: kept
    r = run_sync(plan, to);
    assert(r.error.empty() && r.copied == 0 && r.skipped == 2 && r.kept == 2 && fs::file_size(copy_b) == 10);
    assert(read(to / "Music/Road_ trip.m3u8") == "#EXTM3U\nmine.mp3\n" && read(to / "Music/Liked songs.m3u8") == plan.lists[1].second);
    assert(run_sync(plan, dir).error.find("holds songs of your library") != std::string::npos && fs::file_size(a.path) > 100);

    QTemporaryDir cancelled;
    std::atomic<bool> stop{false};
    r = run_sync(plan, cancelled.path().toStdString(), [&](int done, int, const std::string&) { stop = done == 1; }, &stop);
    assert(r.cancelled && r.copied == 2 && r.error.empty() && !fs::exists(cancelled.path().toStdString() + "/Music/Road_ trip.m3u8"));
    no_parts(cancelled);

    QTemporaryDir locked;  // the folder cannot be made
    const fs::path ro = locked.path().toStdString() + "/Music";
    fs::create_directory(ro);
    fs::permissions(ro, fs::perms::owner_read | fs::perms::owner_exec);
    r = run_sync(plan, locked.path().toStdString());
    assert(r.copied == 0 && r.error.starts_with("Cannot make the folder"));
    fs::permissions(ro, fs::perms::owner_all);

    QTemporaryDir blocked;  // a folder where a song goes is not ours, so it stays
    const fs::path place = blocked.path().toStdString() + "/Music/Unknown artist/Unknown album/b.wav";
    fs::create_directories(place);
    std::ofstream(place / "keep") << "x";
    r = run_sync(plan, blocked.path().toStdString());
    assert(r.error.empty() && r.copied == 2 && r.kept == 1 && fs::exists(place / "keep"));
    const fs::path album = blocked.path().toStdString() + "/Music/AC_DC/Live_";  // and a song that cannot be written
    fs::remove_all(album / "a (2).wav");
    fs::permissions(album, fs::perms::owner_read | fs::perms::owner_exec);
    r = run_sync(plan, blocked.path().toStdString());
    fs::permissions(album, fs::perms::owner_all);
    assert(r.error.starts_with("Cannot write") && !fs::exists(album / "a (2).wav"));
    no_parts(blocked);

    // Names a file system cannot hold are cut, keeping the extension and whole UTF-8 characters.
    const Track tall = song(std::string(247, 'n') + ".wav", "Band", [] { std::string s; for (int i = 0; i < 150; ++i) s += "\xC3\xA9"; return s; }(), 1);
    const SyncPlan long_plan = plan_sync({{"Long", {tall}}});
    const std::string& long_to = long_plan.files[0].to;
    for (const auto& part : fs::path(long_to)) assert(part.string().size() <= 240);
    assert(long_to.ends_with(".wav") && QString::fromStdString(long_to).toStdString() == long_to);
    QTemporaryDir long_dir;
    r = run_sync(long_plan, long_dir.path().toStdString());
    assert(r.error.empty() && r.copied == 1 && read(long_dir.path().toStdString() + "/Music/" + long_to) == read(tall.path));
    fs::remove(tall.path);

    QTemporaryDir sent_to;
    PhoneDialog d({{"Liked songs", {a}}, {"Road", {a, b}}}, 1, {});
    d.set_target(sent_to.path());
    int sent = -1;
    QObject::connect(&d, &PhoneDialog::sent, [&](int n) { sent = n; });
    d.send();
    assert(d.sending());
    wait_for([&] { return sent >= 0; });
    const fs::path out = sent_to.path().toStdString() + "/Music";
    assert(sent == 2 && !d.sending() && d.target() == sent_to.path() && fs::exists(out / "Road.m3u8") && !fs::exists(out / "Liked songs.m3u8"));
}

// Without ffmpeg an opus file is skipped with a reason, and not given up for good.
void test_without_ffmpeg(const fs::path& dir) {
    const fs::path music = dir / "opus";
    fs::create_directory(music);
    if (std::system(("ffmpeg -v error -f lavfi -i sine=440:duration=2 -c:a libopus '" + (music / "a.opus").string() + "'").c_str()) != 0) {
        std::puts("SKIPPED: playing without ffmpeg, because there is no ffmpeg to make the file");
        return;
    }
    const QByteArray path = qgetenv("PATH");
    qputenv("PATH", "/nonexistent");
    const std::string db = dir / "opus.db";
    Library lib(db);
    {
        Worker worker(db);
        bool done = false;
        QObject::connect(&worker, &Worker::analysing, qApp, [&](int n, int total) { done = n == total; });
        worker.scan({music});
        wait_for([&] { return done; });
    }
    assert(lib.unanalysed().size() == 1 && lib.features().empty());
    auto s = std::make_shared<Snapshot>();
    s->tracks = lib.tracks();
    s->index.emplace(s->tracks[0].id, 0);
    Rig r(s);
    r.c.play({s->tracks[0].id}, 0, true);
    r.run(1);
    assert(!r.c.loaded() && r.plays.empty() && r.messages.size() == 1 && r.messages[0].contains("needs ffmpeg, which is not installed"));
    qputenv("PATH", path);
}

// --- party mode ------------------------------------------------------------------------------------------------

// From 127.0.0.1, or another loopback address to be another machine on the Wi-Fi.
QByteArray http(quint16 port, const QByteArray& raw, const char* from = nullptr) {
    QTcpSocket s;
    if (from) assert(s.bind(QHostAddress(QString(from))));
    s.connectToHost(QHostAddress::LocalHost, port);
    s.write(raw);
    QByteArray out;
    wait_for([&] {
        out += s.readAll();
        return s.state() == QAbstractSocket::UnconnectedState;
    });
    return out + s.readAll();
}

QByteArray request(quint16 port, const QByteArray& method, const QByteArray& path, const QByteArray& body = {}, const QByteArray& cookie = {}) {
    QByteArray r = method + ' ' + path + " HTTP/1.1\r\nHost: 127.0.0.1:" + QByteArray::number(port) + "\r\nConnection: close\r\n";
    if (!cookie.isEmpty()) r += "Cookie: " + cookie + "\r\n";
    if (method == "POST") r += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    return r + "\r\n" + body;
}

int status(const QByteArray& reply) { return reply.mid(9, 3).toInt(); }

// offbeat's gzip back to bytes through qUncompress, which wants zlib's wrapping: its Adler-32 is of `expected`,
// so anything but those bytes comes out empty.
QByteArray gunzip(const QByteArray& gz, const QByteArray& expected) {
    assert(gz.size() >= 18 && gz.startsWith("\x1f\x8b\x08"));
    const auto le = [&](qsizetype at) {
        quint32 v = 0;
        for (int i = 3; i >= 0; --i) v = v << 8 | static_cast<unsigned char>(gz[at + i]);
        return v;
    };
    if (le(gz.size() - 4) != static_cast<quint32>(expected.size()) || le(gz.size() - 8) != crc32(expected)) return {};
    quint32 a = 1, b = 0;
    for (const char c : expected) b = (b + (a = (a + static_cast<unsigned char>(c)) % 65521)) % 65521;
    QByteArray z;  // qUncompress: the length, then zlib: a header, the deflate stream, Adler-32
    for (const int i : {3, 2, 1, 0}) z += static_cast<char>(expected.size() >> (8 * i));
    z += "\x78\x9c" + gz.mid(10, gz.size() - 18);
    for (const int i : {3, 2, 1, 0}) z += static_cast<char>((b << 16 | a) >> (8 * i));
    return qUncompress(z);
}
QJsonObject body(const QByteArray& reply) { return QJsonDocument::fromJson(reply.mid(reply.indexOf("\r\n\r\n") + 4)).object(); }

void test_party(const std::shared_ptr<const Snapshot>& base) {
    const auto ip = [](const char* a) { return QHostAddress(QString(a)); };
    assert(Party::is_private(ip("10.1.2.3")) && Party::is_private(ip("172.31.0.1")) && Party::is_private(ip("192.168.1.20")));
    assert(!Party::is_private(ip("172.32.0.1")) && !Party::is_private(ip("8.8.8.8")) && !Party::is_private(ip("127.0.0.1")) && !Party::is_private(ip("::1")));
    assert(Party::same_subnet(ip("192.168.1.77"), ip("192.168.1.20"), 24) && !Party::same_subnet(ip("192.168.2.77"), ip("192.168.1.20"), 24));
    assert(!Party::same_subnet(ip("8.8.8.8"), ip("10.0.0.1"), 0) && !Party::same_subnet(ip("::ffff:1.2.3.4"), ip("10.0.0.1"), 8));

    auto snapshot = std::make_shared<Snapshot>(*base);
    snapshot->search.clear();
    for (int i = 0; i < 61; ++i) {
        Track t;
        t.id = 100 + i;
        t.title = i ? "Tune " + std::to_string(i) : "<b>\"Odd\" & tune</b>";
        snapshot->index.emplace(t.id, snapshot->tracks.size());
        snapshot->tracks.push_back(t);
    }
    for (const Track& t : snapshot->tracks) snapshot->search.push_back(fold(QString::fromStdString(t.title + '\n' + t.artist + '\n' + t.album)));
    Rig rig(snapshot);
    Library lib(":memory:");
    Party party(rig.c, rig.catalog, lib);
    std::int64_t now = 1'000'000;
    party.clock = [&] { return now; };
    assert(party.start(QHostAddress::LocalHost, 8) && party.code().size() == 6);
    const auto port = static_cast<quint16>(QUrl(party.address()).port());
    const auto join = [&](const QString& code, const QString& name) {
        return http(port, request(port, "POST", "/api/join", QJsonDocument(QJsonObject{{"code", code}, {"name", name}}).toJson()));
    };

    const QByteArray page = http(port, request(port, "GET", "/"));
    assert(status(page) == 200 && page.contains("Content-Security-Policy: default-src 'self'") && page.contains("X-Content-Type-Options: nosniff"));
    assert(status(http(port, request(port, "GET", "/api/now"))) == 403);
    assert(status(http(port, request(port, "GET", "/nothing"))) == 404);

    // Five wrong codes lock the address out for a minute, also for the right code.
    const QString wrong = party.code() == "000000" ? "111111" : "000000";
    for (int i = 0; i < 5; ++i) assert(status(join(wrong, "Eve")) == 403);
    assert(status(join(party.code(), "Eve")) == 429);
    now += 61'000;
    assert(status(join(party.code(), QString(25, 'x'))) == 400);
    const QByteArray joined = join(party.code(), "  Ann <b>\n ");
    assert(status(joined) == 200 && body(joined)["name"] == "Ann b" && joined.contains("; HttpOnly; SameSite=Strict"));
    const qsizetype at = joined.indexOf("offbeat=");
    const QByteArray cookie = joined.mid(at, joined.indexOf(';', at) - at);
    assert(cookie.size() == 8 + 32);
    assert(status(http(port, request(port, "GET", "/api/now", {}, "offbeat=" + QByteArray(32, '0')))) == 403);
    assert(body(join(party.code(), QString::fromUtf8("Bo \xF0\x9F\x8E\x89")))["name"] == QString::fromUtf8("Bo \xF0\x9F\x8E\x89"));  // emoji stay
    assert(status(http(port, request(port, "GET", "/api/now", {}, cookie))) == 200);

    // Search: at most 50, text comes back as it is, as JSON.
    const QByteArray many = http(port, request(port, "GET", "/api/search?q=tune", {}, cookie));
    assert(status(many) == 200 && body(many)["songs"].toArray().size() == 50);
    const QByteArray odd = http(port, request(port, "GET", "/api/search?q=%22odd%22", {}, cookie));
    assert(body(odd)["songs"].toArray().size() == 1 && body(odd)["songs"][0]["title"] == "<b>\"Odd\" & tune</b>" && odd.contains("\\\"Odd\\\""));
    assert(!odd.contains("path") && body(http(port, request(port, "GET", "/api/search?q=", {}, cookie)))["songs"].toArray().isEmpty());

    // Five songs a minute; they go to the queue with the guest's name.
    const auto add = [&](TrackId id) { return status(http(port, request(port, "POST", "/api/add", "{\"id\":" + QByteArray::number(id) + "}", cookie))); };
    assert(add(2) == 200 && rig.c.queue().size() == 1 && rig.c.queue()[0].by == "Ann b");  // nothing was playing
    now += 61'000;
    rig.c.play({1}, 0, true);
    assert(add(99999) == 404 && add(-1) == 404);
    for (TrackId id = 2; id <= 6; ++id) assert(add(id) == 200);
    assert(add(7) == 429);
    assert((rig.upcoming() == Ids{2, 3, 4, 5, 6}) && rig.c.queue()[1].by == "Ann b");
    now += 61'000;
    assert(add(7) == 200);

    // Limits on what a request may be.
    const QByteArray host = "Host: 127.0.0.1:" + QByteArray::number(port) + "\r\n";
    assert(status(http(port, "GET / HTTP/1.1\r\n" + host + "X-Pad: " + QByteArray(9000, 'a') + "\r\n\r\n")) == 413);
    assert(status(http(port, "POST /api/add HTTP/1.1\r\n" + host + "Cookie: " + cookie + "\r\nContent-Length: 3000\r\n\r\n")) == 413);
    assert(status(http(port, "POST /api/add HTTP/1.1\r\n" + host + "Cookie: " + cookie + "\r\n\r\n{\"id\":1}")) == 400);
    assert(status(http(port, "GET / HTTP/1.1\r\nHost: evil.example:" + QByteArray::number(port) + "\r\n\r\n")) == 400);
    assert(status(http(port, "BREW / HTTP/1.1\r\n" + host + "\r\n")) == 400);
    assert(status(http(port, "GET / HTTP/1.1\r\n" + host + "Content-Length : 0\r\n\r\n")) == 400);  // no space before the colon
    assert(status(http(port, "GET / HTTP/1.1\r\n" + host + " folded: line\r\n\r\n")) == 400);
    assert(status(http(port, "GET / HTTP/1.1\r\n" + host + "Content-Length: 99999999\r\n\r\n")) == 400);

    // JSON of 1 KiB and more goes gzipped to whoever takes it.
    assert(crc32("123456789") == 0xCBF43926u && gunzip(gzip({}), {}).isEmpty() && gzip({}).size() == 20);
    const QByteArray zipped = http(port, "GET /api/search?q=tune HTTP/1.1\r\n" + host + "Cookie: " + cookie + "\r\nAccept-Encoding: gzip, deflate\r\n\r\n");
    const auto payload = [](const QByteArray& reply) { return reply.mid(reply.indexOf("\r\n\r\n") + 4); };
    assert(status(zipped) == 200 && zipped.contains("Content-Encoding: gzip\r\n") && zipped.contains("Connection: close"));
    assert(zipped.contains("Content-Length: " + QByteArray::number(payload(zipped).size()) + "\r\n"));
    const QByteArray plain = http(port, request(port, "GET", "/api/search?q=tune", {}, cookie));
    assert(!plain.contains("Content-Encoding") && gunzip(payload(zipped), payload(plain)) == payload(plain) && payload(zipped).size() * 3 < payload(plain).size());

    // 16 connections from one machine, 32 in all.
    std::vector<std::unique_ptr<QTcpSocket>> idle;
    const auto hold = [&](const char* from, int n) {
        for (int i = 0; i < n; ++i) {
            idle.push_back(std::make_unique<QTcpSocket>());
            assert(idle.back()->bind(QHostAddress(QString(from))));
            idle.back()->connectToHost(QHostAddress::LocalHost, port);
            wait_for([&] { return idle.back()->state() == QAbstractSocket::ConnectedState; });
        }
        for (int i = 0; i < 20; ++i) QApplication::processEvents();
    };
    hold("127.0.0.1", 16);
    assert(status(http(port, request(port, "GET", "/"))) == 429 && status(http(port, request(port, "GET", "/"), "127.0.0.2")) == 200);
    hold("127.0.0.2", 16);
    assert(status(http(port, request(port, "GET", "/"), "127.0.0.3")) == 429);
    idle.clear();
    for (int i = 0; i < 20; ++i) QApplication::processEvents();
    assert(status(http(port, request(port, "GET", "/"))) == 200);

    // Wrong codes from many addresses: 30 a minute for all of them together.
    for (int i = 0; i < 30; ++i) {
        const QByteArray from = "127.0.1." + QByteArray::number(i / 4 + 1);
        assert(status(http(port, request(port, "POST", "/api/join", QJsonDocument(QJsonObject{{"code", wrong}, {"name", "Eve"}}).toJson()), from.constData())) == 403);
    }
    assert(status(http(port, request(port, "POST", "/api/join", QJsonDocument(QJsonObject{{"code", party.code()}, {"name", "Al"}}).toJson()), "127.0.2.1")) == 429);
    now += 61'000;

    // Off forgets every guest; on again has a new code.
    party.stop();
    assert(!party.running() && party.code().isEmpty());
    assert(party.start(QHostAddress::LocalHost, 8, port));
    assert(status(http(port, request(port, "GET", "/api/now", {}, cookie))) == 403);
    for (int i = 0; i < 64; ++i) assert(status(join(party.code(), "Guest")) == 200);  // 64 guests at most
    assert(status(join(party.code(), "One more")) == 429);
    party.stop();
}

// --- the phone app -----------------------------------------------------------------------------------------

// Random and broken requests, the same ones every run: every answer is HTTP or nothing, none hangs, and the server
// still answers afterwards. Each connection is half closed after the request, so that a short one ends at once.
void fuzz(quint16 port, const QByteArray& token) {
    const QByteArray host = "Host: 127.0.0.1:" + QByteArray::number(port) + "\r\n", auth = "Authorization: Bearer " + token + "\r\n";
    const QList<QByteArray> seeds{
        "GET /api/remote/state?since=1&wait=1 HTTP/1.1\r\n" + host + auth + "\r\n",
        "GET /api/sync/file?id=1 HTTP/1.1\r\n" + host + auth + "Range: bytes=18446744073709551615-\r\nIf-Range: \"1-2\"\r\n\r\n",
        "POST /api/remote/cmd HTTP/1.1\r\n" + host + auth + "Content-Length: 27\r\n\r\n{\"cmd\":\"seek\",\"value\":1e308}",
        "POST /api/history HTTP/1.1\r\n" + host + auth + "Content-Length: 40\r\n\r\n{\"entries\":[{\"event_id\":\"\\u0000\"}]}xx",
        "GET /api/cover?id=-9223372036854775808&size=-1 HTTP/1.1\r\n" + host + auth + "If-None-Match: \"\"\r\n\r\n",
        "GET /api/sync/catalog HTTP/1.1\r\n" + host + auth + "Accept-Encoding: gzip\r\n\r\nGET /api/likes HTTP/1.1\r\n" + host + auth + "\r\n",
        "POST /api/pair HTTP/1.1\r\n" + host + "Content-Length: 2\r\nContent-Length: 3\r\n\r\n{}",
        "GET /api/remote/search?q=%ZZ%00%F0%9F HTTP/1.0\r\n" + host + auth + "\r\n"};
    std::mt19937 random(42);
    const auto pick = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    std::map<int, int> seen;  // answers by status
    for (int round = 0; round < 300; ++round) {
        QByteArray r = seeds[pick(seeds.size())];
        for (int k = pick(6); k > 0; --k) {
            const int at = pick(r.size());
            switch (pick(5)) {
            case 0: r[at] = static_cast<char>(random()); break;
            case 1: r.insert(at, "\r\n"); break;
            case 2: r.remove(at, pick(8)); break;
            case 3: r.insert(at, QByteArray(pick(3000), static_cast<char>('0' + pick(10)))); break;
            default: r.insert(at, r.mid(pick(r.size()), pick(40))); break;
            }
        }
        QTcpSocket s;
        s.connectToHost(QHostAddress::LocalHost, port);
        assert(s.waitForConnected(2000));
        s.write(r);
        s.waitForBytesWritten(2000);
        ::shutdown(static_cast<int>(s.socketDescriptor()), SHUT_WR);
        QByteArray out;
        QElapsedTimer t;
        t.start();
        while (s.state() != QAbstractSocket::UnconnectedState) {
            assert(t.elapsed() < 25'000);  // nothing holds on longer than a long poll
            QApplication::processEvents(QEventLoop::AllEvents, 20);
            out += s.readAll();
        }
        out += s.readAll();
        assert(out.isEmpty() || (out.startsWith("HTTP/1.1 ") && status(out) >= 200 && status(out) < 600));
        ++seen[out.isEmpty() ? 0 : status(out)];
    }
    for (const auto& [code, n] : seen) std::printf("fuzz: %d x %d\n", n, code);
    std::fflush(stdout);
    assert(seen[400] > 100 && seen[200] > 5 && seen[404] > 5);  // broken ones refused, some still whole
    for (int i = 0; i < 20; ++i) QApplication::processEvents();
    assert(status(http(port, "GET /api/hello HTTP/1.1\r\n" + host + "\r\n")) == 200);
}

void test_phone_app(const fs::path& dir) {
    const fs::path music = dir / "app-music";
    fs::create_directories(music / "covered");
    write_wav(music / "one.wav", "One", "Band", "Album", 30);  // big enough to go in several chunks
    write_wav(music / "two.wav", "Two", "Band", "Album", 2);
    write_wav(music / "covered/three.wav", "Three", "", "", 1);
    write_wav(music / "four.wav", "Four", "Other", "", 1);  // in no list: never served
    QImage art(300, 200, QImage::Format_RGB32);
    art.fill(Qt::red);
    assert(art.save(QString::fromStdString((music / "covered/cover.jpg").string())));
    const std::string db = (dir / "phone-app.db").string();
    Library lib(db);
    lib.scan({music.string()});
    Rig rig(make_snapshot(lib, 0));
    const auto id = [&](const char* title) {
        for (const Track& t : rig.catalog.now().tracks)
            if (t.title == title) return t.id;
        std::abort();
    };
    const TrackId one = id("One"), two = id("Two"), three = id("Three"), four = id("Four");
    lib.set_liked(one, true);
    lib.set_playlist_tracks(lib.create_playlist("Road: trip"), {two, one, three});

    auto party = std::make_unique<Party>(rig.c, rig.catalog, lib);
    std::int64_t now = 1'000'000;
    double volume = 0.5;
    const auto setup = [&] {
        party->clock = [&] { return now; };
        party->volume = [&] { return volume; };
        party->set_volume = [&](double v) { volume = v; };
    };
    setup();
    assert(party->start_phones(QHostAddress::LocalHost, 8));
    const auto port = static_cast<quint16>(QUrl(party->address()).port());
    const auto call = [&](const QByteArray& method, const QByteArray& path, const QByteArray& token = {}, const QByteArray& body = {},
                          const QByteArray& more = {}) {
        QByteArray r = method + ' ' + path + " HTTP/1.1\r\nHost: 127.0.0.1:" + QByteArray::number(port) + "\r\nConnection: close\r\n" + more;
        if (!token.isEmpty()) r += "Authorization: Bearer " + token + "\r\n";
        if (method == "POST") r += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        return http(port, r + "\r\n" + body);
    };
    const auto payload = [](const QByteArray& reply) { return reply.mid(reply.indexOf("\r\n\r\n") + 4); };
    const auto pair = [&](const QString& code, const QString& device = "Pixel 8") {
        return call("POST", "/api/pair", {}, QJsonDocument(QJsonObject{{"code", code}, {"device", device}}).toJson());
    };

    // Hello without a token; party routes stay off while only the phone app is on.
    const QByteArray hello = call("GET", "/api/hello");
    assert(status(hello) == 200 && body(hello)["app"] == "offbeat" && body(hello)["api"] == 1 && body(hello)["features"].toArray().contains("wait"));
    assert(body(hello)["features"].toArray().contains("strip"));
    assert(status(call("GET", "/")) == 404 && status(call("GET", "/api/remote/state")) == 401);

    // Pairing: no code yet, five wrong ones lock out, a code works once and for 5 minutes.
    assert(status(pair("123456")) == 401);
    const QString code = party->pair_code(), wrong = code == "000000" ? "111111" : "000000";
    for (int i = 0; i < 4; ++i) assert(status(pair(wrong)) == 401);  // five with the one above
    assert(status(pair(code)) == 429);
    now += 61'000;
    const QByteArray paired = pair(code, "  <Pixel> 8 ");
    const QByteArray token = body(paired)["token"].toString().toLatin1();
    assert(status(paired) == 200 && token.size() == 32 && !body(paired)["host_name"].toString().isEmpty());
    assert(status(pair(code)) == 401);  // used up
    const QString old = party->pair_code();
    now += 5 * 60'000 + 1;
    assert(status(pair(old)) == 401);
    const QByteArray second = body(pair(party->pair_code(), "Old phone"))["token"].toString().toLatin1();
    const auto devices = lib.devices();
    assert(devices.size() == 2 && devices[0].name == "Pixel 8" && devices[1].name == "Old phone");
    assert(devices[0].token_hash == QCryptographicHash::hash(token, QCryptographicHash::Sha256).toStdString());
    assert(status(pair(party->pair_code(), QString(39, 'x') + QString::fromUtf8("\xF0\x9F\x8E\x89"))) == 200);  // cut, but not inside a character
    assert(lib.devices()[2].name == std::string(39, 'x'));
    lib.remove_device(lib.devices()[2].token_hash);  // the later counts are of the two phones above
    // Ten wrong codes from any number of addresses spend the code: guessing from many machines gets no further.
    const QString spent = party->pair_code(), miss = spent == "000000" ? "111111" : "000000";
    for (int i = 0; i < 10; ++i) {
        const QByteArray from = "127.0.3." + QByteArray::number(i / 4 + 1);
        assert(status(http(port, request(port, "POST", "/api/pair", QJsonDocument(QJsonObject{{"code", miss}, {"device", "x"}}).toJson()), from.constData())) == 401);
    }
    assert(status(pair(spent)) == 401 && lib.devices().size() == 2);

    // A party guest has no remote rights; a paired phone needs no party code; a removed one is refused.
    assert(party->start(QHostAddress::LocalHost, 8, port) && status(call("GET", "/")) == 200);
    const QByteArray joined = http(port, request(port, "POST", "/api/join", QJsonDocument(QJsonObject{{"code", party->code()}, {"name", "Ann"}}).toJson()));
    const QByteArray cookie = joined.mid(joined.indexOf("offbeat="), 40);
    assert(status(http(port, request(port, "GET", "/api/now", {}, cookie))) == 200);
    assert(status(http(port, request(port, "GET", "/api/remote/state", {}, cookie))) == 401);
    assert(status(http(port, request(port, "GET", "/api/sync/catalog", {}, cookie))) == 401);
    assert(status(http(port, request(port, "GET", "/api/sync/lyrics?id=" + QByteArray::number(one), {}, cookie))) == 401);
    assert(status(http(port, request(port, "POST", "/api/unpair", {}, cookie))) == 401 && lib.devices().size() == 2);
    assert(status(call("GET", "/api/remote/state", QByteArray(32, '0'))) == 401);
    party->stop();
    assert(party->running() && status(call("GET", "/")) == 404 && status(call("GET", "/api/remote/state", token)) == 200);
    assert(status(call("GET", "/api/remote/state", second)) == 200);
    lib.remove_device(devices[1].token_hash);
    assert(status(call("GET", "/api/remote/state", second)) == 401);

    // State and since. rev starts from the clock, so a phone's rev from before a restart never matches.
    QJsonObject state = body(call("GET", "/api/remote/state", token));
    assert(state["track"].isNull() && state["queue"].toArray().isEmpty() && state["volume"] == 0.5 && state["repeat"] == "off");
    const qint64 rev = state["rev"].toInteger();
    assert(rev > 1'700'000'000'000);
    assert(body(call("GET", "/api/remote/state?since=" + QByteArray::number(rev), token)) == (QJsonObject{{"changed", false}}));
    const auto cmd = [&](const char* name, const QJsonValue& value = {}) {
        QJsonObject o{{"cmd", name}};
        if (!value.isNull()) o["value"] = value;
        return status(call("POST", "/api/remote/cmd", token, QJsonDocument(o).toJson(QJsonDocument::Compact)));
    };
    // Long poll: with wait the answer comes when something changes, or "not changed" when the time is up.
    QElapsedTimer waited;
    waited.start();
    assert(body(call("GET", "/api/remote/state?since=" + QByteArray::number(rev) + "&wait=1", token)) == (QJsonObject{{"changed", false}}));
    assert(waited.elapsed() >= 900);
    QTcpSocket poll;
    poll.connectToHost(QHostAddress::LocalHost, port);
    poll.write("GET /api/remote/state?since=" + QByteArray::number(rev) + "&wait=20 HTTP/1.1\r\nHost: 127.0.0.1:" + QByteArray::number(port) +
               "\r\nAuthorization: Bearer " + token + "\r\n\r\n");
    for (int i = 0; i < 20; ++i) QApplication::processEvents(QEventLoop::AllEvents, 10);
    assert(poll.bytesAvailable() == 0);  // still waiting
    waited.restart();
    assert(cmd("volume", 7) == 200 && volume == 1);
    QByteArray woken;
    wait_for([&] { return (woken += poll.readAll()), poll.state() == QAbstractSocket::UnconnectedState; });
    assert(status(woken) == 200 && body(woken)["rev"].toInteger() > rev && body(woken)["volume"] == 1 && waited.elapsed() < 2000);
    state = body(call("GET", "/api/remote/state?since=" + QByteArray::number(rev), token));
    assert(state["rev"].toInteger() > rev && state["volume"] == 1);

    // A paired phone keeps its connection: two requests in one go get two answers in order, and the line stays open.
    QTcpSocket kept;
    kept.connectToHost(QHostAddress::LocalHost, port);
    const QByteArray get = "GET /api/likes HTTP/1.1\r\nHost: 127.0.0.1:" + QByteArray::number(port) + "\r\nAuthorization: Bearer " + token + "\r\n\r\n";
    kept.write(get + "GET /api/hello HTTP/1.1\r\nHost: 127.0.0.1:" + QByteArray::number(port) + "\r\nAuthorization: Bearer " + token + "\r\n\r\n");
    QByteArray both;
    wait_for([&] { return (both += kept.readAll()).count("HTTP/1.1 200") == 2 && both.endsWith("}"); });
    assert(both.indexOf("\"ids\"") < both.indexOf("\"app\"") && both.contains("Connection: keep-alive") && kept.state() == QAbstractSocket::ConnectedState);
    kept.write(QByteArray(get).replace("\r\n\r\n", "\r\nConnection: close\r\n\r\n"));
    wait_for([&] { return kept.state() == QAbstractSocket::UnconnectedState; });

    // Every command goes to the controller.
    assert(cmd("play_id", qint64(one)) == 200 && rig.c.current() == one && rig.c.playing());
    assert(cmd("queue_add", qint64(two)) == 200 && cmd("queue_add", qint64(three)) == 200 && (rig.upcoming() == Ids{two, three}));
    state = body(call("GET", "/api/remote/state", token));
    assert(state["track"].toObject()["id"] == qint64(one) && state["track"].toObject()["artist"] == "Band" && state["queue"].toArray().size() == 2);
    assert(state["queue"][1].toObject()["id"] == qint64(three) && state["duration_ms"].toInteger() == 30'000 && state["playing"] == true);
    assert(cmd("queue_move", QJsonObject{{"from", 1}, {"to", 0}}) == 200 && (rig.upcoming() == Ids{three, two}));
    assert(cmd("queue_move", QJsonObject{{"from", 1}, {"to", 2}}) == 400 && cmd("queue_remove", 2) == 400 && cmd("queue_remove", -1) == 400);
    assert(cmd("queue_remove", 0.5) == 400 && cmd("queue_remove", 1.5) == 400 && (rig.upcoming() == Ids{three, two}));
    assert(cmd("queue_remove", 0) == 200 && (rig.upcoming() == Ids{two}));
    assert(cmd("pause") == 200 && !rig.c.playing() && cmd("play") == 200 && rig.c.playing() && cmd("toggle") == 200 && !rig.c.playing());
    int seeks = 0;
    const auto seeked = QObject::connect(&rig.c, &Controller::seeked, [&](double s) { seeks += s == 2; });
    assert(cmd("seek", 2000) == 200 && seeks == 1);
    QObject::disconnect(seeked);
    assert(cmd("next") == 200 && rig.c.current() == two && cmd("prev") == 200 && rig.c.current() == one);
    assert(cmd("play_id", qint64(three)) == 200 && rig.c.current() == three && (rig.upcoming() == Ids{two}));
    assert(cmd("fly") == 400 && cmd("seek", "soon") == 400 && cmd("play_id") == 400 && cmd("play_id", 99999) == 404 && cmd("queue_add", -1) == 404);
    qint64 seen = body(call("GET", "/api/remote/state", token))["rev"].toInteger();
    assert(cmd("shuffle", true) == 200 && rig.c.shuffle() && cmd("repeat", "one") == 200 && rig.c.repeat() == Controller::Repeat::one);
    state = body(call("GET", "/api/remote/state?since=" + QByteArray::number(seen), token));
    assert(state["rev"].toInteger() > seen && state["shuffle"] == true && state["repeat"] == "one");
    seen = state["rev"].toInteger();
    assert(cmd("shuffle", false) == 200 && !rig.c.shuffle() && cmd("repeat", "off") == 200 && rig.c.repeat() == Controller::Repeat::off);
    assert(body(call("GET", "/api/remote/state", token))["rev"].toInteger() > seen);
    assert(cmd("shuffle", 1) == 400 && cmd("shuffle") == 400 && cmd("repeat", "twice") == 400 && cmd("repeat", 2) == 400 && !rig.c.shuffle());

    // Search and covers.
    const QByteArray found = call("GET", "/api/remote/search?q=band", token);
    assert(status(found) == 200 && body(found)["results"].toArray().size() == 2 && !found.contains("path"));
    assert(body(call("GET", "/api/remote/search?q=band+one", token))["results"].toArray().size() == 1);  // a form-encoded space, as Android sends it
    assert(status(call("GET", "/api/cover?id=" + QByteArray::number(one), token)) == 404 && status(call("GET", "/api/cover?id=99999", token)) == 404);
    const QByteArray cover = call("GET", "/api/cover?id=" + QByteArray::number(three) + "&size=64", token);
    // Colour strips: the raw bytes with an ETag, 304 when the phone has them already.
    const QByteArray strip_path = "/api/sync/strip?id=" + QByteArray::number(three);
    assert(status(call("GET", strip_path, token)) == 404 && status(call("GET", strip_path)) == 401);  // none yet; and only for a phone
    std::string rgb(StripMaker::kSlices * 3, '\0');
    for (std::size_t i = 0; i < rgb.size(); ++i) rgb[i] = static_cast<char>(i % 3 == 0 ? 255 : i % 251);
    lib.set_strip(three, rgb);
    const QByteArray strip = call("GET", strip_path, token);
    assert(status(strip) == 200 && payload(strip) == QByteArray(rgb.data(), static_cast<qsizetype>(rgb.size())));
    assert(strip.contains("Content-Type: application/octet-stream\r\n") && strip.contains("X-Strip-Slices: 512\r\n") && strip.contains("ETag: \""));
    const qsizetype tag_at = strip.indexOf("ETag: ") + 6;
    const QByteArray strip_tag = strip.mid(tag_at, strip.indexOf("\r\n", tag_at) - tag_at);
    const QByteArray kept_strip = call("GET", strip_path, token, {}, "If-None-Match: " + strip_tag + "\r\n");
    assert(status(kept_strip) == 304 && payload(kept_strip).isEmpty() && kept_strip.contains("ETag: " + strip_tag));
    assert(status(call("GET", strip_path, token, {}, "If-None-Match: \"old\"\r\n")) == 200);
    for (const QByteArray bad : {"99999", "x", "", "-1"}) assert(status(call("GET", "/api/sync/strip?id=" + bad, token)) == 404);
    assert(status(cover) == 200 && cover.contains("Content-Type: image/jpeg") && QImage::fromData(payload(cover), "JPEG").size() == QSize(64, 64));
    assert(QImage::fromData(payload(call("GET", "/api/cover?id=" + QByteArray::number(three) + "&size=99999", token))).width() == 800);
    const auto etag_of = [](const QByteArray& reply) {
        const qsizetype at = reply.indexOf("ETag: ") + 6;
        return reply.mid(at, reply.indexOf("\r\n", at) - at);
    };
    const QByteArray cover_tag = etag_of(cover);  // the phone has this one: no picture again, not even decoded
    const QByteArray same = call("GET", "/api/cover?id=" + QByteArray::number(three) + "&size=64", token, {}, "If-None-Match: " + cover_tag + "\r\n");
    assert(cover.contains("Cache-Control: private, no-cache") && status(same) == 304 && payload(same).isEmpty() && etag_of(same) == cover_tag);
    assert(status(call("GET", "/api/cover?id=" + QByteArray::number(three) + "&size=65", token, {}, "If-None-Match: " + cover_tag + "\r\n")) == 200);

    // The catalog lays songs out exactly as USB sync does.
    std::vector<SyncList> lists{{"Liked songs", {*rig.catalog.find(one)}}, {"Road: trip", {*rig.catalog.find(two), *rig.catalog.find(one), *rig.catalog.find(three)}}};
    const SyncPlan plan = plan_sync(lists);
    const QJsonObject catalog = body(call("GET", "/api/sync/catalog", token));
    const QJsonArray songs = catalog["songs"].toArray();
    assert(songs.size() == 3 && plan.files.size() == 3);
    for (int i = 0; i < 3; ++i) {
        assert(songs[i]["path"].toString().toStdString() == plan.files[i].to && songs[i]["size"].toInteger() == qint64(plan.files[i].bytes));
        assert(rig.catalog.find(songs[i]["id"].toInteger())->path == plan.files[i].from);
    }
    assert(songs[0]["duration"] == 30 && songs[0]["artist"] == "Band" && songs[0]["mtime"].toInteger() > 0);
    assert(!songs[0].toObject().contains("lufs") && !songs[0].toObject().contains("peak"));  // not analysed yet
    assert(catalog["liked"].toArray() == QJsonArray{qint64(one)} && catalog["playlists"][0].toObject()["name"] == "Road: trip");
    assert(catalog["playlists"][0].toObject()["ids"].toArray() == (QJsonArray{qint64(two), qint64(one), qint64(three)}));
    // Analysed songs carry their loudness and peak, for the phone's even volume.
    Features loud;
    loud.loudness = -9.4567F;
    loud.peak = 0.98766F;
    lib.set_features(one, loud);
    rig.catalog.set(make_snapshot(lib, 0));
    const QJsonArray measured = body(call("GET", "/api/sync/catalog", token))["songs"].toArray();
    assert(measured[0]["id"].toInteger() == one && measured[0]["lufs"].toDouble() == -9.46 && measured[0]["peak"].toDouble() == 0.9877);
    assert(!measured[1].toObject().contains("lufs"));
    const QByteArray listed = call("GET", "/api/sync/catalog", token);
    const QByteArray unchanged = call("GET", "/api/sync/catalog", token, {}, "If-None-Match: " + etag_of(listed) + "\r\n");
    assert(status(unchanged) == 304 && payload(unchanged).isEmpty() && status(call("GET", "/api/sync/catalog", token, {}, "If-None-Match: \"x\"\r\n")) == 200);

    // Files: whole, resumed, changed in between, past the end; only songs of the catalog.
    const auto read = [](const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return QByteArray::fromStdString(std::string(std::istreambuf_iterator<char>(in), {}));
    };
    const QByteArray bytes = read(music / "one.wav"), file = "/api/sync/file?id=" + QByteArray::number(one);
    assert(bytes.size() > 400'000);
    const QByteArray whole = call("GET", file, token);
    assert(status(whole) == 200 && payload(whole) == bytes && whole.contains("Content-Length: " + QByteArray::number(bytes.size())));
    // Every song with its SHA-256, the same for a resumed answer: it is the whole file's.
    const QByteArray sha = "Repr-Digest: sha-256=:" + QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toBase64() + ":\r\n";
    assert(whole.contains(sha) && whole.contains("Connection: close"));
    const qsizetype at = whole.indexOf("ETag: ") + 6;
    const QByteArray etag = whole.mid(at, whole.indexOf("\r\n", at) - at);
    const QByteArray resumed = call("GET", file, token, {}, "Range: bytes=1000-\r\nIf-Range: " + etag + "\r\n");
    assert(status(resumed) == 206 && payload(resumed) == bytes.mid(1000) && resumed.contains(sha));
    assert(resumed.contains("Content-Range: bytes 1000-" + QByteArray::number(bytes.size() - 1) + '/' + QByteArray::number(bytes.size())));
    assert(status(call("GET", file, token, {}, "Range: bytes=1000-\r\nIf-Range: \"1-2\"\r\n")) == 200);
    assert(status(call("GET", file, token, {}, "Range: bytes=" + QByteArray::number(bytes.size()) + "-\r\n")) == 416);
    assert(status(call("GET", "/api/sync/file?id=" + QByteArray::number(four), token)) == 404);
    assert(status(call("GET", "/api/sync/file?id=../one.wav", token)) == 404 && status(call("GET", file)) == 401);
    // Deleted after the catalog: 404 for that song only. An empty file is a song too.
    fs::rename(music / "one.wav", music / "one.away");
    assert(status(call("GET", file, token)) == 404);
    fs::rename(music / "one.away", music / "one.wav");
    std::ofstream(music / "two.wav", std::ios::trunc).close();
    const QByteArray empty = call("GET", "/api/sync/file?id=" + QByteArray::number(two), token);
    assert(status(empty) == 200 && empty.contains("Content-Length: 0\r\n") && payload(empty).isEmpty());
    assert(empty.contains("Repr-Digest: sha-256=:47DEQpj8HBSa+/TImW+5JCeuQeRkm5NMpJWZG3hSuFU=:"));
    write_wav(music / "two.wav", "Two", "Band", "Album", 2);

    // Lyrics: what offbeat's own reader finds, timed ones as LRC with the offset applied; only songs of the catalog.
    std::ofstream(music / "one.lrc") << "[ar:Band]\n[offset:+500]\n[00:01.50][01:02.00]La <00:02.00>la\n[00:10.00]Héé\n";
    std::ofstream(music / "two.txt") << "\nFirst line\nSecond\n";
    std::ofstream(music / "four.txt") << "Not in a list\n";
    const QByteArray timed = call("GET", "/api/sync/lyrics?id=" + QByteArray::number(one), token);
    assert(status(timed) == 200 && timed.contains("Content-Type: text/plain; charset=utf-8") && timed.contains("X-Lyrics: timed"));
    assert(payload(timed) == "[00:01.00]La la\n[00:09.50]H\xC3\xA9\xC3\xA9\n[01:01.50]La la\n");
    const QByteArray plain = call("GET", "/api/sync/lyrics?id=" + QByteArray::number(two), token);
    assert(status(plain) == 200 && plain.contains("X-Lyrics: plain") && payload(plain) == "First line\nSecond\n");
    assert(status(call("GET", "/api/sync/lyrics?id=" + QByteArray::number(three), token)) == 404);
    assert(status(call("GET", "/api/sync/lyrics?id=" + QByteArray::number(four), token)) == 404);
    assert(status(call("GET", "/api/sync/lyrics?id=" + QByteArray::number(one))) == 401);

    // History: matched by id or by name and length, each event once, also after a restart.
    const auto entry = [](const char* event, const QJsonValue& song, const char* artist, const char* title, int length_ms, int heard_ms,
                          const char* end, const QJsonValue& like) {
        return QJsonObject{{"event_id", event}, {"id", song}, {"artist", artist}, {"title", title}, {"duration_ms", length_ms},
                           {"played_at", qint64(1766400000000)}, {"ms_played", heard_ms}, {"end", end}, {"chosen", true}, {"liked_change", like}};
    };
    const QJsonArray batch = {entry("a", qint64(one), "", "", 0, 5000, "skipped", QJsonValue::Null),
                           entry("b", QJsonValue::Null, " band ", "TWO", 2500, 0, "stopped", "like"),
                           entry("c", QJsonValue::Null, "Nobody", "Two", 2000, 9000, "finished", QJsonValue::Null),
                           entry("d", QJsonValue::Null, "Band", "Two", 9000, 9000, "finished", QJsonValue::Null)};
    const auto send = [&](const QJsonArray& entries, const QByteArray& with) {
        return call("POST", "/api/history", with, QJsonDocument(QJsonObject{{"entries", entries}}).toJson(QJsonDocument::Compact));
    };
    int added = 0;
    QObject::connect(party.get(), &Party::history_added, [&] { ++added; });
    const std::size_t before = lib.plays().size();
    QJsonArray bad = batch;
    bad.append(entry("e", qint64(one), "", "", 0, 1, "paused", QJsonValue::Null));
    assert(status(send(bad, token)) == 400 && lib.plays().size() == before);
    const QByteArray taken = send(batch, token);
    assert(status(taken) == 200 && body(taken)["accepted"] == 4 && body(taken)["duplicate"] == 0 && added == 1);
    auto plays = lib.plays();
    assert(plays.size() == before + 1 && plays.back().track == one && plays.back().seconds == 5 && plays.back().end == PlayEnd::skipped);
    assert(plays.back().chosen && plays.back().started_at == 1766400000 && lib.liked() == (std::unordered_set<TrackId>{one, two}));

    party = std::make_unique<Party>(rig.c, rig.catalog, lib);
    setup();
    assert(party->start_phones(QHostAddress::LocalHost, 8, port));
    const QByteArray again = send(batch, token);
    assert(status(again) == 200 && body(again)["accepted"] == 0 && body(again)["duplicate"] == 4 && lib.plays().size() == before + 1);
    fuzz(port, token);
    // A phone clock two hours slow sends its time too, and its plays move by the difference; a play in the future is a play now.
    const qint64 real = QDateTime::currentMSecsSinceEpoch();
    QJsonObject late = entry("late", qint64(one), "", "", 0, 4000, "finished", QJsonValue::Null), ahead = entry("ahead", qint64(one), "", "", 0, 4000, "finished", QJsonValue::Null);
    late["played_at"] = real - 7'200'000 - 60'000;
    ahead["played_at"] = real + 86'400'000;
    assert(status(call("POST", "/api/history", token, QJsonDocument(QJsonObject{{"entries", QJsonArray{late}}, {"sent_at", real - 7'200'000}}).toJson())) == 200);
    assert(std::abs(lib.plays().back().started_at - (real - 60'000) / 1000) <= 5);
    assert(status(send(QJsonArray{ahead}, token)) == 200 && lib.plays().back().started_at <= QDateTime::currentSecsSinceEpoch());
    assert(lib.plays().back().started_at >= real / 1000 - 5);
    QJsonArray many;  // a big batch, only with a token, and at most 500
    for (int i = 0; i < 501; ++i) many.append(entry("m", qint64(one), "", "", 0, 0, "stopped", QJsonValue::Null));
    assert(status(send(many, token)) == 400 && status(send(many, {})) == 413);
    many.removeLast();
    assert(status(send(many, token)) == 200);
    const QJsonArray likes = body(call("GET", "/api/likes", token))["ids"].toArray();
    assert(likes.size() == 2 && likes.contains(qint64(one)) && likes.contains(qint64(two)));

    // Handoff: the phone takes this queue by id and the place in the song; or sends its own, which replaces this one.
    assert(body(call("GET", "/api/hello"))["features"].toArray().contains("handoff"));
    assert(status(call("GET", "/api/handoff")) == 401 && status(call("POST", "/api/handoff", {}, "{}")) == 401);
    assert(cmd("play_id", qint64(one)) == 200 && cmd("queue_add", qint64(two)) == 200 && cmd("seek", 4000) == 200);
    QJsonObject taken_over = body(call("GET", "/api/handoff", token));
    const QJsonArray ids_here = taken_over["queue"].toArray();
    assert(ids_here.size() == static_cast<qsizetype>(rig.c.queue().size()) && taken_over["index"].toInt() == rig.c.index());
    assert(ids_here[rig.c.index()] == qint64(one) && ids_here.last() == qint64(two) && taken_over["position_ms"].isDouble());
    assert(taken_over["repeat"] == "off" && taken_over["shuffle"] == false && taken_over["playing"].isBool());
    const auto hand = [&](const QJsonObject& o, const QByteArray& with) { return call("POST", "/api/handoff", with, QJsonDocument(o).toJson(QJsonDocument::Compact)); };
    rig.messages.clear();
    int last_seek = -1;
    const auto seek_seen = QObject::connect(&rig.c, &Controller::seeked, [&](double s) { last_seek = qRound(s * 1000); });
    QByteArray handed = hand({{"queue", QJsonArray{qint64(three), qint64(two), qint64(one)}}, {"index", 1}, {"position_ms", 1500}, {"shuffle", true}, {"repeat", "all"}}, token);
    assert(status(handed) == 200 && body(handed)["index"] == 1 && body(handed)["skipped"] == 0);
    assert(rig.c.current() == two && rig.c.index() == 1 && (rig.upcoming() == Ids{one}) && rig.c.shuffle() && rig.c.repeat() == Controller::Repeat::all);
    assert(last_seek == 1500 && rig.messages == QStringList{"Continued from Pixel 8"});
    assert(cmd("shuffle", false) == 200 && rig.c.queue()[0].track == three && rig.c.current() == two);  // the phone's order stays
    // Unknown songs are left out in order; a missing current one starts the next one here, from its start.
    last_seek = -1;
    handed = hand({{"queue", QJsonArray{qint64(two), 99999, qint64(three), -4, qint64(one)}}, {"index", 1}, {"position_ms", 9000}}, token);
    assert(status(handed) == 200 && body(handed)["index"] == 1 && body(handed)["skipped"] == 2 && rig.c.current() == three && last_seek == -1);
    assert((rig.upcoming() == Ids{one}) && rig.c.repeat() == Controller::Repeat::all);
    assert(status(hand({{"queue", QJsonArray{99999, 88888}}, {"index", 0}}, token)) == 404 && rig.c.current() == three);
    assert(status(hand({{"queue", QJsonArray{qint64(one), 99999}}, {"index", 1}}, token)) == 404);  // nothing here from the current one on
    // A place past the end of the song stops at its end.
    assert(status(hand({{"queue", QJsonArray{qint64(two)}}, {"index", 0}, {"position_ms", 1e12}}, token)) == 200 && rig.c.current() == two);
    assert(last_seek >= 0 && last_seek <= 2000);
    QObject::disconnect(seek_seen);
    // Out of range, wrong types, too many, too big, no token: refused, and the queue stays.
    for (const QJsonObject& o : {QJsonObject{{"queue", QJsonArray{qint64(one)}}, {"index", 1}}, QJsonObject{{"queue", QJsonArray{qint64(one)}}, {"index", -1}},
                                 QJsonObject{{"queue", QJsonArray{qint64(one)}}}, QJsonObject{{"queue", QJsonArray{qint64(one)}}, {"index", 0.5}},
                                 QJsonObject{{"queue", QJsonArray{}}, {"index", 0}}, QJsonObject{{"queue", QJsonArray{"7"}}, {"index", 0}},
                                 QJsonObject{{"queue", QJsonArray{qint64(one)}}, {"index", 0}, {"position_ms", "soon"}},
                                 QJsonObject{{"queue", QJsonArray{qint64(one)}}, {"index", 0}, {"repeat", "twice"}},
                                 QJsonObject{{"queue", QJsonArray{qint64(one)}}, {"index", 0}, {"shuffle", 1}}})
        assert(status(hand(o, token)) == 400);
    QJsonArray lots;
    for (int i = 0; i < 2001; ++i) lots.append(qint64(one));
    assert(status(hand({{"queue", lots}, {"index", 0}}, token)) == 400);
    assert(status(call("POST", "/api/handoff", token, "{" + QByteArray(70 * 1024, ' ') + "}")) == 413);
    assert(status(hand({{"queue", QJsonArray{qint64(one)}}, {"index", 0}}, {})) == 401 && status(call("POST", "/api/handoff", {}, QByteArray(3000, ' '))) == 413);
    assert(rig.c.current() == two && rig.c.queue().size() == 1);

    // Unpair removes this phone, and its token stops working.
    assert(lib.devices().size() == 1 && status(call("POST", "/api/unpair", token)) == 200 && lib.devices().empty());
    assert(status(call("GET", "/api/remote/state", token)) == 401 && status(call("POST", "/api/unpair", token)) == 401);
    // A library that cannot be read is an error answer, never a crash, also for a big history body.
    sqlite3* raw = nullptr;
    assert(sqlite3_open(db.c_str(), &raw) == SQLITE_OK && sqlite3_exec(raw, "DROP TABLE devices", nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(raw);
    assert(status(call("GET", "/api/remote/state", token)) == 500);
    assert(status(call("POST", "/api/history", token, QByteArray(3000, ' '))) == 500);
    party->stop_phones();
    assert(!party->running());
    rig.c.quit();
}

}  // namespace

// The DNS-SD parts. The live publish shows offbeat on the real network, so only with OFFBEAT_LIVE_AVAHI=1.
void test_announce() {
    assert(announce_txt(true, false) == QByteArrayList({"api=1", "app=offbeat", "version=" OFFBEAT_VERSION, "party=1"}));
    assert(announce_txt(false, true).last() == "phone=1" && announce_txt(false, false).size() == 3);
    assert(announce_name("box", 1) == "offbeat on box" && announce_name("box", 2) == "offbeat on box (2)");
    // One DNS label: 63 bytes at most, never half a character, the number kept.
    const QString emoji = QString::fromUtf8("\xF0\x9F\x8E\x89").repeated(20), long_name = announce_name(QString(80, 'h'), 3);
    assert(long_name.toUtf8().size() == 63 && long_name.endsWith("h (3)") && announce_name(emoji, 1).toUtf8().size() <= 63);
    assert(QString::fromUtf8(announce_name(emoji, 1).toUtf8()) == announce_name(emoji, 1) && announce_name(emoji, 1).startsWith("offbeat on \xF0\x9F\x8E\x89"));
    assert(firewall_commands("Home \"5G\"", 8642) == "sudo nmcli connection modify \"Home \\\"5G\\\"\" connection.zone home\n"
                                                    "sudo firewall-cmd --permanent --zone=home --add-port=8642/tcp\nsudo firewall-cmd --reload\n");
    assert(firewall_commands("", 9000).contains("<your Wi-Fi>") && firewall_commands("", 9000).contains("9000/tcp"));
    QTcpServer loop;
    assert(loop.listen(QHostAddress::LocalHost));
    Announce a;
    a.publish({&loop}, true, true);
    assert(a.group().isEmpty());  // never on loopback
    if (qgetenv("OFFBEAT_LIVE_AVAHI") != "1") return void(std::puts("announce: live publish skipped (OFFBEAT_LIVE_AVAHI=1 runs it)"));
    QTcpServer lan;
    for (const QHostAddress& ip : QNetworkInterface::allAddresses())
        if (Party::is_private(ip) && lan.listen(ip)) break;
    if (!lan.isListening()) return void(std::puts("announce: no private address, live publish skipped"));
    const auto* bus = QDBusConnection::systemBus().interface();
    if (!bus || !bus->isServiceRegistered("org.freedesktop.Avahi")) return void(std::puts("announce: no Avahi, live publish skipped"));
    a.publish({&lan}, false, true);
    assert(!a.group().isEmpty());
    auto get = QDBusMessage::createMethodCall("org.freedesktop.Avahi", a.group(), "org.freedesktop.Avahi.EntryGroup", "GetState");
    int state = 0;
    for (int i = 0; i < 40 && (state = QDBusConnection::systemBus().call(get).arguments().value(0).toInt()) == 1; ++i) QThread::msleep(100);
    std::printf("announce: \"%s\" on port %d, Avahi state %d (2: established)\n", qPrintable(a.name()), lan.serverPort(), state);
    assert(state == 2);
    // Resolving goes out and back over multicast, so a firewall that drops mDNS (firewalld's public zone) makes it time out.
    auto m = QDBusMessage::createMethodCall("org.freedesktop.Avahi", "/", "org.freedesktop.Avahi.Server", "ResolveService");
    m.setArguments({-1, 0, a.name(), "_offbeat._tcp", "local", 0, 0u});
    const QDBusMessage r = QDBusConnection::systemBus().call(m, QDBus::Block, 2000);
    std::printf("announce: resolved %s\n", qPrintable(r.type() == QDBusMessage::ReplyMessage
        ? QString("%1:%2, %3 TXT").arg(r.arguments()[7].toString(), r.arguments()[8].toString()).arg(qdbus_cast<QByteArrayList>(r.arguments()[9]).size())
        : "nothing: " + r.errorName()));
    std::fflush(stdout);
    a.stop();
    assert(a.group().isEmpty());
}

// Albums and artists come with the snapshot, made by the worker, so the window does not group 20,000 songs itself.
void test_groups() {
    Snapshot s;
    const auto add = [&](TrackId id, const char* path, const char* title, const char* artist, const char* album, const char* album_artist, int no) {
        Track t;
        t.id = id, t.path = path, t.title = title, t.artist = artist, t.album = album, t.album_artist = album_artist, t.track_no = no;
        s.index.emplace(id, s.tracks.size());
        s.tracks.push_back(t);
    };
    add(1, "/m/a/2.mp3", "Two", "Ana", "Blue", "", 2);
    add(2, "/m/a/1.mp3", "One", "Bo", "Blue", "", 1);    // same folder, other artist: various
    add(3, "/m/b/1.mp3", "Uno", "Ana", "blue", "", 1);   // same name, other folder: another album
    add(4, "/m/c/1.mp3", "Solo", "Céline", "", "", 0);   // no album
    add(5, "/m/d/1.mp3", "Ein", "CELINE", "Rot", "Céline", 1);
    group_library(s);
    assert(s.albums.size() == 3);
    const auto blue = std::find_if(s.albums.begin(), s.albums.end(), [](const Group& g) { return g.tracks.size() == 2; });
    assert(blue != s.albums.end() && blue->name == "Blue" && blue->line == "Various artists");
    assert((blue->tracks == Ids{2, 1}));  // by track number
    assert(s.artists.size() == 3);        // Ana, Bo, and Céline with CELINE: case and accents do not matter
    const auto celine = std::find_if(s.artists.begin(), s.artists.end(), [](const Group& g) { return g.tracks.size() == 2; });
    assert(celine != s.artists.end() && celine->line == "2 songs");
    Snapshot empty;
    group_library(empty);
    assert(empty.albums.empty() && empty.artists.empty());
}

void test_discord(const std::shared_ptr<const Snapshot>& base) {
    // Frames: little-endian opcode and length, then the JSON; half a frame waits for the rest.
    QByteArray f = discord_frame(1, {{"cmd", "SET_ACTIVITY"}});
    assert(f.size() == 8 + 22 && f.startsWith(QByteArray("\x01\0\0\0\x16\0\0\0", 8)));
    QByteArray buf = f + discord_frame(3, {{"x", 2}}) + f.left(5);
    quint32 op = 0;
    QJsonObject body;
    assert(discord_unframe(buf, op, body) && op == 1 && body["cmd"] == "SET_ACTIVITY");
    assert(discord_unframe(buf, op, body) && op == 3 && body["x"] == 2);
    assert(!discord_unframe(buf, op, body) && buf.size() == 5);

    // Texts: 2 to 128 bytes, cut between characters.
    assert(discord_text("Hello") == "Hello");
    assert(discord_text("A").toUtf8().size() == 4 && discord_text("A").startsWith('A'));  // padded
    assert(discord_text("é") == "é");                                                      // 2 bytes already
    const QString emoji = QString("🎵").repeated(40), cjk = QString("音楽").repeated(30), mixed = QString("a") + QString("👩‍👩‍👧").repeated(10);
    for (const QString& s : {emoji, cjk, mixed, QString("x").repeated(200)}) {
        const QString cut = discord_text(s);
        const QByteArray u = cut.toUtf8();
        assert(u.size() <= 128 && u.size() >= 100 && cut.endsWith("…"));
        assert(QString::fromUtf8(u) == cut && s.startsWith(cut.chopped(1)));  // valid UTF-8, a prefix of the whole
    }
    assert(discord_text(mixed).chopped(1).size() % 8 == 1);  // a family emoji (8 UTF-16 units) is kept whole or left out
    assert(discord_text(QString("x").repeated(128)).size() == 128);

    // End to end, against a fake Discord in a temporary XDG_RUNTIME_DIR.
    QTemporaryDir run;
    const QByteArray old_run = qgetenv("XDG_RUNTIME_DIR");
    qputenv("XDG_RUNTIME_DIR", run.path().toUtf8());
    auto s = std::make_shared<Snapshot>(*base);
    s->tracks[0].album = "Album 1";
    Rig r(s);
    Discord d(r.c, "1234");
    d.set_enabled(true);  // nobody listens yet: quiet
    QLocalServer server;
    assert(server.listen(run.path() + "/discord-ipc-0"));
    assert((discord_sockets() == QStringList{run.path() + "/discord-ipc-0"}));
    d.set_enabled(false);
    d.set_enabled(true);  // tries again at once
    wait_for([&] { return server.hasPendingConnections(); });
    QLocalSocket* peer = server.nextPendingConnection();
    QByteArray in;
    const auto next = [&] {
        wait_for([&] {
            in += peer->readAll();
            return discord_unframe(in, op, body);
        });
        return body;
    };
    body = next();
    assert(op == 0 && body["v"] == 1 && body["client_id"] == "1234");
    peer->write(discord_frame(1, {{"cmd", "DISPATCH"}, {"evt", "READY"}}));
    body = next();  // nothing plays: an empty activity
    assert(op == 1 && body["cmd"] == "SET_ACTIVITY" && body["args"].toObject()["pid"].toInteger() == QCoreApplication::applicationPid());
    assert(!body["args"].toObject().contains("activity") && !body["nonce"].toString().isEmpty());
    assert(d.ready());

    r.c.play({1}, 0, false);
    r.run(0.5);
    body = next();
    QJsonObject a = body["args"].toObject()["activity"].toObject();
    assert(a["type"] == 2 && a["details"] == "Song 1" && a["state"] == "Artist 1 — Album 1");
    const auto ts = a["timestamps"].toObject();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    assert(ts["end"].toInteger() - ts["start"].toInteger() == 4000 && std::abs(ts["start"].toInteger() - now) < 3000);

    r.c.seek(3);
    body = next();
    a = body["args"].toObject()["activity"].toObject();
    assert(std::abs(a["timestamps"].toObject()["start"].toInteger() - (now - 3000)) < 3000);

    r.c.pause();
    body = next();
    assert(!body["args"].toObject().contains("activity"));  // cleared

    // Discord quits: no error, no retry storm; off drops the connection.
    peer->disconnectFromServer();
    wait_for([&] { return !d.ready(); });
    d.set_enabled(false);
    qputenv("XDG_RUNTIME_DIR", old_run);
}

void test_year(const fs::path& dir) {
    assert(sound_words(120.4, 0.7) == "Mostly upbeat, around 120 BPM" && sound_words(0, 0.2) == "Mostly calm" && sound_words(100, -1).isEmpty());
    const fs::path music = dir / "year";
    fs::create_directory(music);
    for (int i = 0; i < 6; ++i)
        write_wav(music / (std::to_string(i) + ".wav"), "Song " + std::to_string(i), "Artist " + std::to_string(i % 3), "Album " + std::to_string(i % 2));
    const std::string db = dir / "year.db";
    Library lib(db);
    lib.scan({music});
    const auto tracks = lib.tracks();
    const int now = QDate::currentDate().year();
    const std::int64_t jan = QDateTime(QDate(now, 1, 1), QTime(0, 0)).toSecsSinceEpoch();
    for (int d = 0; d < 40; ++d) lib.add_play({tracks[static_cast<std::size_t>(d % 6)].id, jan + d * 86400 + 20 * 3600, 200, PlayEnd::finished, true});
    lib.add_play({tracks[0].id, jan - 86400, 600, PlayEnd::finished, true});  // last year: ten minutes
    Catalog catalog;
    catalog.set(make_snapshot(lib, QDateTime::currentSecsSinceEpoch()));
    Covers covers;
    Shared shared{catalog, covers, {}, 0, false};
    YearPage page(db, shared);
    page.resize(1100, 900);
    page.show();
    wait_for([&] { return page.stats().year != 0 && !page.loading(); });
    const YearStats s = page.stats();
    assert(s.year == now && s.songs == 6 && s.seconds == 8000 && s.streak == 40 && s.top_songs.size() == 5);
    assert((page.years() == std::vector<int>{now, now - 1}) && page.findChildren<QPushButton*>("tab").size() == 2);
    auto* save = page.findChild<QPushButton*>();
    assert(save->text() == "Save as picture" && save->isEnabled() && !page.findChild<QLabel*>("empty"));
    assert(page.findChildren<QLabel*>("songtitle").size() >= 5 + 3 + 2);
    QPushButton* last_year = nullptr;
    for (auto* b : page.findChildren<QPushButton*>("tab"))
        if (b->text() == QString::number(now - 1)) last_year = b;
    last_year->click();
    wait_for([&] { return page.stats().year == now - 1 && !page.loading(); });
    auto* empty = page.findChild<QLabel*>("empty");
    assert(empty && empty->isVisible() && empty->text().contains("10 min") && !save->isEnabled() && last_year->isChecked());
    const QImage picture = year_picture(s, catalog);
    assert(picture.size() == QSize(1080, 1920) && !picture.isNull());
}

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    set_style();
    char name[] = "/tmp/offbeat-app-XXXXXX";
    const fs::path dir = mkdtemp(name);
    const auto s = songs(dir);
    test_order(s);
    test_records(s);
    test_crossfade(s);
    test_repeat(s);
    test_sleep(s);
    test_shuffle(s);
    test_autoplay(s);
    test_gain();
    test_groups();
    test_models(s);
    test_window(dir);
    test_theme(dir);
    test_equaliser();
    test_duplicates(dir);
    test_year(dir);
    test_phone(dir);
    test_party(s);
    test_phone_app(dir);
    test_without_ffmpeg(dir);
    test_announce();
    test_discord(s);
    test_failures(s);  // last: it damages a file
    fs::remove_all(dir);
    std::puts("app ok");
}
