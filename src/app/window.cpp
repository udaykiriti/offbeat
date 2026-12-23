#include "app/window.h"

#include <QApplication>
#include <QBoxLayout>
#include <QBuffer>
#include <QClipboard>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QDateTime>
#include <QGridLayout>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QInputDialog>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPainter>
#include <QScrollArea>
#include <QShortcut>
#include <QStandardPaths>
#include <QTime>
#include <QUrl>
#include <algorithm>
#include <filesystem>
#include <map>

#include "app/announce.h"
#include "app/mpris.h"
#include "library/tags.h"

namespace offbeat {
namespace {

constexpr int kLikedButton = 100;  // in the sidebar, next to the pages

QLabel* label(const QString& text, const char* name) {
    auto* l = new QLabel(text);
    l->setObjectName(name);
    l->setTextFormat(Qt::PlainText);
    return l;
}

QPushButton* button(const QString& text, const char* name) {
    auto* b = new QPushButton(text);
    b->setObjectName(name);
    b->setFocusPolicy(Qt::TabFocus);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

QPushButton* button(const QString& text, const char* name, Icon i, const QColor* c) {
    auto* b = button(text, name);
    b->setIcon(icon(i, c, c));
    return b;
}

QString count_songs(std::size_t n) { return n == 1 ? QObject::tr("1 song") : QObject::tr("%1 songs").arg(n); }

QString songs_and_time(const std::vector<TrackId>& tracks, const Catalog& catalog) {
    double seconds = 0;
    for (const TrackId t : tracks)
        if (const Track* track = catalog.find(t)) seconds += track->duration;
    const int m = static_cast<int>(seconds / 60 + 0.5);
    return count_songs(tracks.size()) + " · " + (m < 60 ? QObject::tr("%1 min").arg(m) : QObject::tr("%1 h %2 min").arg(m / 60).arg(m % 60));
}

QString sentence(const std::string& reason) {
    QString s = qs(reason);
    if (!s.isEmpty()) s[0] = s[0].toUpper();
    return s;
}

bool matches(const QString& folded, const QStringList& words) {
    return std::all_of(words.begin(), words.end(), [&](const QString& w) { return folded.contains(w); });
}

// Up to four songs of different albums, for a collage.
std::vector<TrackId> collage_of(const std::vector<TrackId>& tracks, const Catalog& catalog) {
    std::vector<TrackId> out;
    QSet<QString> seen;
    for (const TrackId id : tracks) {
        const Track* t = catalog.find(id);
        if (!t) continue;
        const QString key = qs(t->album.empty() ? t->title : t->album);
        if (seen.contains(key)) continue;
        seen.insert(key);
        out.push_back(id);
        if (out.size() == 4) break;
    }
    return out;
}

}  // namespace

// --- a switch instead of a tick box ---------------------------------------------------------------------------

QSize Switch::sizeHint() const { return {fontMetrics().horizontalAdvance(text()) + 64, 34}; }

void Switch::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF track(1, (height() - 22) / 2.0, 40, 22);
    p.setPen(hasFocus() ? QPen(colour::text, 1.5) : QPen(Qt::NoPen));
    p.setBrush(isChecked() ? colour::accent : colour::line);
    p.drawRoundedRect(track, 11, 11);
    p.setPen(Qt::NoPen);
    p.setBrush(isChecked() ? colour::on_accent : colour::dim);
    p.drawEllipse(QPointF(isChecked() ? track.right() - 11 : track.left() + 11, track.center().y()), 7, 7);
    p.setPen(colour::text);
    p.drawText(rect().adjusted(54, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, text());
}

// --- building -------------------------------------------------------------------------------------------------

Window::Window(const std::string& db, Player::Output output) : lib_(db), player_(output), controller_(player_, catalog_) {
    setWindowTitle("offbeat");
    setMinimumSize(900, 560);
    resize(1280, 820);

    pages_ = new QStackedWidget;
    lyrics_ = new LyricsPage(controller_, shared_);
    const int mode = std::clamp(std::atoi(lib_.setting("sound_mode", "0").c_str()), 0, 3), strength = std::clamp(std::atoi(lib_.setting("sound_strength", "70").c_str()), 0, 100);
    equaliser_ = new EqPage(qs(lib_.setting("eq_speakers")), qs(lib_.setting("eq_headphones")), mode, strength);
    player_.set_equaliser(equaliser_->curve());
    player_.set_mode(static_cast<SoundMode::Mode>(mode), static_cast<float>(strength) / 100);
    connect(equaliser_, &EqPage::mode_changed, this, [this](int m, int percent) {
        player_.set_mode(static_cast<SoundMode::Mode>(m), static_cast<float>(percent) / 100);
        guarded([&] {
            lib_.set_setting("sound_mode", std::to_string(m));
            lib_.set_setting("sound_strength", std::to_string(percent));
        });
    });
    connect(equaliser_, &EqPage::heard, this, [this](const Equaliser::Curve& c) { player_.set_equaliser(c); });
    connect(equaliser_, &EqPage::edited, this, [this](Output o, const QString& curve) {
        guarded([&] { lib_.set_setting(o == Output::headphones ? "eq_headphones" : "eq_speakers", curve.toStdString()); });
    });
    duplicates_ = new DuplicatesPage(db);
    connect(duplicates_, &DuplicatesPage::back_requested, this, [this] { go(settings); });
    connect(duplicates_, &DuplicatesPage::play_requested, this, [this](TrackId t) {
        if (catalog_.find(t)) controller_.play({t}, 0, true);
    });
    year_ = new YearPage(db, shared_);
    if (output == Player::Output::device) connect(new Outputs(this), &Outputs::changed, equaliser_, &EqPage::set_output);
    for (QWidget* page : {make_home(), make_library(), make_songs(), make_queue(), make_settings(), static_cast<QWidget*>(lyrics_), static_cast<QWidget*>(equaliser_), static_cast<QWidget*>(duplicates_), static_cast<QWidget*>(year_)}) pages_->addWidget(page);
    bar_ = new PlayerBar(controller_, player_, shared_);
    bar_->strip_of = [this](TrackId id) {
        std::string rgb;
        guarded([&] { rgb = lib_.strip(id); });
        return rgb;
    };
    bar_->set_animations(lib_.setting("animations", "1") == "1");
    bar_->show_song();
    auto* middle = new QHBoxLayout;
    middle->setSpacing(0);
    middle->addWidget(make_sidebar());
    middle->addWidget(pages_, 1);
    auto* central = new QWidget;
    auto* all = new QVBoxLayout(central);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(0);
    all->addLayout(middle, 1);
    all->addWidget(bar_);
    setCentralWidget(central);
    toast_ = label({}, "toast");
    toast_->setParent(central);
    toast_->hide();
    toast_timer_.setSingleShot(true);
    connect(&toast_timer_, &QTimer::timeout, toast_, &QWidget::hide);

    controller_.record = [this](const Play& p) {
        guarded([&] { lib_.add_play(p); });
        if (worker_) worker_->refresh();
    };
    controller_.set_shuffle(lib_.setting("shuffle", "0") == "1");
    controller_.set_repeat(static_cast<Controller::Repeat>(std::clamp(std::atoi(lib_.setting("repeat", "0").c_str()), 0, 2)));
    bar_->show_state();
    connect(&controller_, &Controller::song_changed, this, &Window::current_changed);
    connect(&controller_, &Controller::state_changed, this, [this] {
        shared_.playing = controller_.playing();
        bar_->show_state();
        for (auto* t : {all_songs_, song_table_, queue_table_}) t->viewport()->update();
    });
    connect(&controller_, &Controller::queue_changed, this, &Window::fill_queue);
    connect(&controller_, &Controller::message, this, [this](const QString& m) { toast(m); });
    connect(&poll_timer_, &QTimer::timeout, this, [this] {
        controller_.poll();
        bar_->tick();
        lyrics_->tick();
    });
    poll_timer_.start(100);

    connect(bar_, &PlayerBar::like_requested, this, &Window::like);
    const auto flip = [this](Page page) { go(pages_->currentIndex() == page ? back_ : page); };  // open, or close again
    connect(bar_, &PlayerBar::queue_requested, this, [flip] { flip(queue); });
    connect(bar_, &PlayerBar::lyrics_requested, this, [flip] { flip(lyrics); });
    connect(bar_, &PlayerBar::play_anything, this, &Window::play_anything);
    const int volume = std::clamp(std::atoi(lib_.setting("volume", "70").c_str()), 0, 100);
    player_.set_volume(static_cast<float>(volume) / 100);
    bar_->set_volume(volume);
    bar_->sleep().fade = [this](float g) { player_.set_volume(static_cast<float>(bar_->volume()) / 100 * g); };
    connect(bar_, &PlayerBar::volume_changed, this, [this](int v) {
        player_.set_volume(static_cast<float>(v) / 100 * bar_->sleep().gain());
        emit volume_changed(v);
    });
    party_.volume = [this] { return bar_->volume() / 100.0; };
    party_.set_volume = [this](double v) { bar_->set_volume(qRound(v * 100)); };
    connect(this, &Window::volume_changed, &party_, &Party::changed);
    connect(&party_, &Party::history_added, this, [this] {  // plays and likes from the phone app
        guarded([&] { shared_.liked = lib_.liked(); });
        bar_->show_liked();
        for (auto* t : {all_songs_, song_table_, queue_table_}) t->viewport()->update();
        if (view_.kind == View::liked) fill_songs();
        if (worker_) worker_->refresh();
    });

    connect(&theme_, &Theme::changed, this, &Window::theme_changed);
    connect(&covers_, &Covers::loaded, this, &Window::follow_cover);
    const auto shortcut = [this](const QKeySequence& keys, auto f) { connect(new QShortcut(keys, this), &QShortcut::activated, this, f); };
    shortcut(Qt::Key_Space, [this] { controller_.index() < 0 ? play_anything() : controller_.toggle(); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_F), [this] {
        go(library);
        search_->setFocus(Qt::ShortcutFocusReason);
        search_->selectAll();
    });
    shortcut(Qt::Key_L, [flip] { flip(lyrics); });  // text fields take the letter by themselves
    shortcut(Qt::CTRL | Qt::Key_Left, [this] { controller_.previous(); });
    shortcut(Qt::CTRL | Qt::Key_Right, [this] { controller_.next(); });
    shortcut(Qt::ALT | Qt::Key_Left, [this] { if (const int p = pages_->currentIndex(); p == songs || p == lyrics || p == duplicates) go(p == duplicates ? settings : back_); });
    const auto seek_by = [this](double s) {
        if (controller_.index() >= 0) controller_.seek(std::clamp(controller_.position() + s, 0.0, std::max(0.0, controller_.duration() - 0.5)));
    };
    shortcut(Qt::SHIFT | Qt::Key_Left, [seek_by] { seek_by(-5); });  // text fields keep it for selecting
    shortcut(Qt::SHIFT | Qt::Key_Right, [seek_by] { seek_by(5); });
    shortcut(Qt::Key_F1, [this] { show_shortcuts(); });
    shortcut(Qt::CTRL | Qt::Key_Q, [this] { close(); });
    qApp->installEventFilter(this);

    pages_->setFocus();  // not the first button, whose ring would look like a choice

    worker_ = std::make_unique<Worker>(db);
    connect(worker_.get(), &Worker::ready, this, &Window::apply);
    connect(worker_.get(), &Worker::failed, this, [this](const QString& why) {
        toast(tr("Your music could not be read: %1. offbeat tries again at the next scan.").arg(why), true);
    });
    connect(worker_.get(), &Worker::scanning, this, [this](int done, int total) {
        show_status(total ? tr("Reading tags, %1 of %2").arg(done).arg(total) : tr("Looking for music…"), done, total);
    });
    connect(worker_.get(), &Worker::scanned, this, [this](const ScanResult& r) {
        show_status({}, 0, 0);
        QStringList parts;
        if (r.added) parts << (r.added == 1 ? tr("1 new song") : tr("%1 new songs").arg(r.added));
        if (r.missing) parts << (r.missing == 1 ? tr("1 song is gone") : tr("%1 songs are gone").arg(r.missing));
        if (!parts.isEmpty()) toast(parts.join(", "));
    });
    connect(worker_.get(), &Worker::analysing, this, [this](int done, int total) {
        analysed_ = done == total;
        show_status(analysed_ ? QString() : tr("Listening to your songs, %1 of %2").arg(done).arg(total), done, total);
    });

    shared_.liked = lib_.liked();
    fill_playlists();
    fill_home();
    fill_queue();
    go(home);
    worker_->refresh();  // the known songs; what has changed follows when the scan is done
    if (!folders().isEmpty()) set_folders(folders());
}

Window::~Window() {
    qApp->removeEventFilter(this);
    controller_.quit();
    worker_.reset();
    disconnect(&controller_, nullptr, this, nullptr);
    guarded([&] {
        lib_.set_setting("volume", std::to_string(bar_->volume()));
        lib_.set_setting("shuffle", controller_.shuffle() ? "1" : "0");
        lib_.set_setting("repeat", std::to_string(static_cast<int>(controller_.repeat())));
    });
}

QWidget* Window::make_sidebar() {
    auto* side = new QFrame;
    side->setObjectName("sidebar");
    side->setFixedWidth(232);
    auto* v = new QVBoxLayout(side);
    v->setContentsMargins(16, 24, 16, 16);
    v->setSpacing(4);
    auto* brand = new QHBoxLayout;
    brand->setContentsMargins(8, 0, 0, 0);
    brand->setSpacing(8);
    auto* logo = new QLabel;
    logo->setPixmap(app_icon().pixmap(QSize(30, 30), devicePixelRatioF()));
    brand->addWidget(logo);
    brand->addWidget(label("offbeat", "brand"), 1);
    v->addLayout(brand);
    v->addSpacing(16);
    nav_ = new QButtonGroup(this);
    const auto add = [&](int id, Icon i, const QString& text) {
        auto* b = button(text, "nav", i, &colour::dim);
        b->setIconSize({20, 20});
        b->setCheckable(true);
        nav_->addButton(b, id);
        v->addWidget(b);
    };
    add(home, Icon::home, tr("Home"));
    add(library, Icon::library, tr("Library"));
    add(kLikedButton, Icon::heart, tr("Liked songs"));
    add(queue, Icon::queue, tr("Queue"));
    add(year, Icon::year, tr("Your year"));
    add(equaliser, Icon::equaliser, tr("Equaliser"));
    add(settings, Icon::settings, tr("Settings"));
    connect(nav_, &QButtonGroup::idClicked, this, [this](int id) {
        if (id == kLikedButton) show_group(View::liked, {});
        else go(static_cast<Page>(id));
    });
    v->addSpacing(16);
    auto* row = new QHBoxLayout;
    row->addWidget(label(tr("Playlists"), "sidehead"), 1);
    auto* plus = tool_button(Icon::plus, tr("New playlist or import"), 18);
    auto* menu = new QMenu(plus);
    menu->addAction(tr("New playlist…"), this, [this] { new_playlist({}); });
    menu->addAction(tr("Import M3U…"), this, &Window::import_playlist);
    plus->setMenu(menu);
    plus->setPopupMode(QToolButton::InstantPopup);
    row->addWidget(plus);
    v->addLayout(row);
    playlist_list_ = new QListWidget;
    playlist_list_->setObjectName("playlists");
    playlist_list_->setFrameShape(QFrame::NoFrame);
    playlist_list_->setIconSize({28, 28});
    playlist_list_->setAccessibleName(tr("Playlists"));
    playlist_list_->setContextMenuPolicy(Qt::CustomContextMenu);
    playlist_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    const auto show = [this](const QListWidgetItem* i) { show_playlist(i->data(Qt::UserRole).toLongLong()); };
    connect(playlist_list_, &QListWidget::itemClicked, this, show);
    connect(playlist_list_, &QListWidget::itemActivated, this, show);
    connect(playlist_list_, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        if (const auto* i = playlist_list_->itemAt(at)) playlist_menu(i->data(Qt::UserRole).toLongLong(), playlist_list_->viewport()->mapToGlobal(at));
    });
    playlists_empty_ = label(tr("No playlists yet. Click + to make one, or right-click songs and choose “Add to playlist”."), "status");
    playlists_empty_->setWordWrap(true);
    playlists_empty_->setContentsMargins(6, 0, 0, 0);
    v->addWidget(playlists_empty_);
    v->addWidget(playlist_list_, 1);
    status_ = label({}, "status");
    status_->setWordWrap(true);
    progress_ = new QProgressBar;
    progress_->setTextVisible(false);
    progress_->setFixedHeight(4);
    v->addWidget(status_);
    v->addWidget(progress_);
    show_status({}, 0, 0);
    return side;
}

Window::Section Window::make_section(QVBoxLayout* to, const QString& title, const QString& hint) {
    auto* head = label(title, "section");
    auto* about = label(hint, "dim");
    for (auto* l : {head, about}) l->setContentsMargins(10, 0, 0, 0);
    auto* cards = new CardView(shared_, true, true);
    cards->setAccessibleName(title);
    auto* empty = label({}, "empty");
    empty->setWordWrap(true);
    to->addWidget(head);
    to->addWidget(about);
    to->addSpacing(4);
    to->addWidget(cards);
    to->addWidget(empty);
    to->addSpacing(20);
    return {empty, cards};
}

QWidget* Window::make_home() {
    auto* page = new QWidget;
    page->setObjectName("page");
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(24, 24, 16, 8);
    v->setSpacing(2);
    greeting_ = label({}, "title");
    greeting_->setContentsMargins(8, 0, 0, 16);
    v->addWidget(greeting_);

    welcome_ = new QFrame;
    welcome_->setObjectName("welcome");
    auto* w = new QVBoxLayout(welcome_);
    w->setContentsMargins(32, 24, 32, 32);
    w->setSpacing(8);
    w->addWidget(label(tr("Welcome to offbeat"), "section"));
    auto* text = label(tr("offbeat plays the music files you already have, and listens to them to find songs that go together.\n"
                          "Daily mixes, radio and lyrics follow by themselves once it knows your songs."), "dim");
    text->setWordWrap(true);
    w->addWidget(text);
    auto* privacy = label(tr("It works offline: your files are never changed, and nothing leaves this computer."), "dim");
    privacy->setWordWrap(true);
    w->addWidget(privacy);
    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    const QString music = QStandardPaths::writableLocation(QStandardPaths::MusicLocation), at_home = QDir::homePath() + '/';
    if (music.size() > at_home.size() && QDir(music).exists()) {  // without the setting it is the home folder itself
        auto* use = button(tr("Use %1").arg(music.startsWith(at_home) ? "~/" + music.mid(at_home.size()) : music), "primary", Icon::library, &colour::on_accent);
        connect(use, &QPushButton::clicked, this, [this, music] { set_folders({music}); });
        row->addWidget(use);
    }
    auto* other = button(tr("Add music folder…"), "secondary", Icon::plus, &colour::text);
    connect(other, &QPushButton::clicked, this, &Window::choose_folder);
    row->addWidget(other);
    row->addStretch();
    w->addSpacing(16);
    w->addLayout(row);
    v->addWidget(welcome_);

    sections_ = new QWidget;
    auto* s = new QVBoxLayout(sections_);
    s->setContentsMargins(0, 0, 0, 0);
    s->setSpacing(2);
    mixes_ = make_section(s, tr("Daily mixes"), tr("Songs that go together, new every day"));
    on_repeat_ = make_section(s, tr("On repeat"), tr("What you have played most in the last 30 days"));
    discover_ = make_section(s, tr("Discover"), tr("Songs you hardly know, close to your taste"));
    rediscover_ = make_section(s, tr("Rediscover"), tr("Old favourites you have not heard for a while"));
    v->addWidget(sections_);
    v->addStretch();

    for (const Section& section : {mixes_, on_repeat_, discover_, rediscover_}) {
        CardView* cards = section.cards;
        const bool mix = cards == mixes_.cards;
        const auto play = [this, cards, mix](int row) {
            if (mix) return controller_.play(cards->card(row).tracks, -1, false);
            std::vector<TrackId> all;  // the picked one, then the others on this shelf
            for (int i = 0; i < cards->model()->rowCount(); ++i) all.push_back(cards->card(i).tracks[0]);
            controller_.play(all, row, false);
        };
        connect(cards, &CardView::play_requested, this, play);
        connect(cards, &CardView::opened, this, [this, play, mix](int row) {
            if (!mix) return play(row);
            const Mix& m = catalog_.now().mixes[static_cast<std::size_t>(row)];
            View view{View::picks, {}, 0, tr("Daily mix %1").arg(row + 1), qs(m.name), {}, {}};
            for (const Pick& p : m.picks) {
                view.tracks.push_back(p.track);
                view.reasons.push_back(sentence(p.reason));
            }
            show_view(std::move(view));
        });
    }
    auto* scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFocusPolicy(Qt::NoFocus);
    scroll->setWidget(page);
    return scroll;
}

TrackTable* Window::make_table(bool movable) {
    auto* t = new TrackTable(shared_);
    t->set_movable(movable);
    connect(t, &TrackTable::play_requested, this, [this, t](int row) { play_table(t, row); });
    connect(t, &TrackTable::like_requested, this, &Window::like);
    connect(t, &TrackTable::menu_requested, this, [this, t](const QPoint& at) { song_menu(t, at); });
    connect(t, &TrackTable::remove_requested, this, [this, t] { remove_songs(t); });
    connect(&t->songs(), &TrackModel::move_requested, this, [this, t](const std::vector<int>& rows, int before) { move_songs(t, rows, before); });
    return t;
}

QWidget* Window::make_library() {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(24, 24, 16, 0);
    v->setSpacing(16);
    auto* top = new QHBoxLayout;
    top->setContentsMargins(8, 0, 8, 0);
    top->addWidget(label(tr("Library"), "title"));
    top->addSpacing(24);
    tabs_ = new QButtonGroup(this);
    const QString names[] = {tr("Songs"), tr("Albums"), tr("Artists")};
    for (int i = 0; i < 3; ++i) {
        auto* b = button(names[i], "tab");
        b->setCheckable(true);
        tabs_->addButton(b, i);
        top->addWidget(b);
    }
    tabs_->button(0)->setChecked(true);
    top->addSpacing(24);
    top->addStretch(1);
    search_ = new QLineEdit;
    search_->setPlaceholderText(tr("Search title, artist or album"));
    search_->setAccessibleName(tr("Search"));
    search_->addAction(icon(Icon::search), QLineEdit::LeadingPosition);
    search_->setMinimumWidth(140);
    search_->setMaximumWidth(300);
    top->addWidget(search_, 1000);
    v->addLayout(top);
    all_songs_ = make_table(false);
    all_songs_->setObjectName("allsongs");
    album_cards_ = new CardView(shared_, false, false);
    album_cards_->setAccessibleName(tr("Albums"));
    artist_cards_ = new CardView(shared_, false, false);
    artist_cards_->setAccessibleName(tr("Artists"));
    library_empty_ = label({}, "empty");
    library_empty_->setWordWrap(true);
    auto* add = button(tr("Add music folder…"), "primary", Icon::plus, &colour::on_accent);
    connect(add, &QPushButton::clicked, this, &Window::choose_folder);
    library_add_ = new QWidget;
    auto* add_row = new QHBoxLayout(library_add_);
    add_row->setContentsMargins(8, 0, 0, 0);
    add_row->addWidget(add);
    add_row->addStretch();
    tab_pages_ = new QStackedWidget;
    for (QWidget* w : std::initializer_list<QWidget*>{all_songs_, album_cards_, artist_cards_}) tab_pages_->addWidget(w);
    v->addWidget(library_empty_);
    v->addWidget(library_add_);
    v->addWidget(tab_pages_, 1);
    v->addStretch();
    connect(tabs_, &QButtonGroup::idClicked, this, [this](int i) {
        tab_pages_->setCurrentIndex(i);
        fill_library();
    });
    connect(search_, &QLineEdit::textChanged, this, [this] {
        fill_library();
        for (auto* view : std::initializer_list<QAbstractItemView*>{all_songs_, album_cards_, artist_cards_}) view->scrollToTop();
    });
    connect(search_, &QLineEdit::returnPressed, this, [this] {
        if (tab_pages_->currentIndex() == 0 && all_songs_->songs().rowCount()) play_table(all_songs_, 0);
    });
    connect(new QShortcut(Qt::Key_Escape, search_, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated, search_, &QLineEdit::clear);
    for (CardView* cards : {album_cards_, artist_cards_}) {
        connect(cards, &CardView::play_requested, this, [this, cards](int row) { controller_.play(cards->card(row).tracks, -1, true); });
        connect(cards, &CardView::opened, this, [this, cards](int row) {
            show_group(cards == album_cards_ ? View::album : View::artist, cards->card(row).key);
        });
    }
    return page;
}

QWidget* Window::make_songs() {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(24, 16, 16, 0);
    v->setSpacing(16);
    auto* head = new QHBoxLayout;
    head->setSpacing(24);
    auto* back = tool_button(Icon::back, tr("Back (Alt+Left)"), 22);
    connect(back, &QToolButton::clicked, this, [this] { go(back_); });
    head->addWidget(back, 0, Qt::AlignTop);
    head_cover_ = new QLabel;
    head_cover_->setFixedSize(172, 172);
    head->addWidget(head_cover_);
    auto* words = new QVBoxLayout;
    words->setSpacing(4);
    words->addStretch();
    head_kind_ = label({}, "kind");
    head_title_ = new Elided;
    head_title_->setObjectName("bigtitle");
    head_title_->setTextFormat(Qt::PlainText);
    head_line_ = label({}, "dim");
    head_line_->setWordWrap(true);
    for (QWidget* w : std::initializer_list<QWidget*>{head_kind_, head_title_, head_line_}) words->addWidget(w);
    words->addSpacing(16);
    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    head_play_ = button(tr("Play"), "primary", Icon::play, &colour::on_accent);
    head_shuffle_ = button(tr("Shuffle"), "secondary", Icon::shuffle, &colour::text);
    head_more_ = button(tr("Edit playlist"), "secondary", Icon::playlist, &colour::text);
    for (auto* b : {head_play_, head_shuffle_, head_more_}) row->addWidget(b);
    row->addStretch();
    words->addLayout(row);
    head->addLayout(words, 1);
    v->addLayout(head);
    songs_empty_ = label({}, "empty");
    songs_empty_->setWordWrap(true);
    v->addWidget(songs_empty_);
    song_table_ = make_table(false);
    v->addWidget(song_table_, 1);
    v->addStretch();
    const auto play = [this](bool shuffled) {
        controller_.set_shuffle(shuffled);
        controller_.play(song_table_->songs().tracks(), -1, view_.kind != View::picks);
    };
    connect(head_play_, &QPushButton::clicked, this, [play] { play(false); });
    connect(head_shuffle_, &QPushButton::clicked, this, [play] { play(true); });
    connect(head_more_, &QPushButton::clicked, this, [this] { playlist_menu(view_.id, head_more_->mapToGlobal(QPoint(0, head_more_->height() + 4))); });
    return page;
}

QWidget* Window::make_queue() {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(24, 24, 16, 0);
    v->setSpacing(16);
    auto* top = new QHBoxLayout;
    top->setContentsMargins(8, 0, 8, 0);
    top->addWidget(label(tr("Playing next"), "title"));
    top->addStretch();
    queue_clear_ = button(tr("Clear"), "secondary");
    connect(queue_clear_, &QPushButton::clicked, &controller_, &Controller::clear_upcoming);
    top->addWidget(queue_clear_);
    v->addLayout(top);
    queue_empty_ = label(tr("Nothing is waiting. Right-click a song and choose “Add to queue”, or play an album."), "empty");
    v->addWidget(queue_empty_);
    queue_table_ = make_table(true);
    v->addWidget(queue_table_, 1);
    v->addStretch();
    return page;
}

QWidget* Window::make_settings() {
    auto* page = new QWidget;
    auto* v = new QVBoxLayout(page);
    v->setContentsMargins(32, 24, 32, 32);
    v->setSpacing(8);
    v->addWidget(label(tr("Settings"), "title"));
    v->addSpacing(16);
    v->addWidget(label(tr("Music folders"), "section"));
    folder_list_ = new QListWidget;
    folder_list_->setObjectName("folders");
    folder_list_->setAccessibleName(tr("Music folders"));
    folder_list_->setFixedHeight(130);
    folder_list_->addItems(folders());
    v->addWidget(folder_list_);
    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    auto* add = button(tr("Add folder…"), "secondary", Icon::plus, &colour::text);
    auto* remove = button(tr("Remove"), "secondary");
    auto* rescan = button(tr("Scan again"), "secondary");
    auto* twins = button(tr("Find duplicates…"), "secondary");
    auto* phone = button(tr("Send to phone…"), "secondary");
    for (auto* b : {add, remove, rescan, twins, phone}) row->addWidget(b);
    row->addStretch();
    connect(twins, &QPushButton::clicked, this, [this] {
        go(duplicates);
        if (!duplicates_->searching()) duplicates_->search();
    });
    connect(phone, &QPushButton::clicked, this, [this] { send_to_phone(0); });
    v->addLayout(row);
    v->addWidget(label(tr("Removing a folder here deletes nothing. Likes, playlists and history come back when you add it again."), "dim"));
    connect(add, &QPushButton::clicked, this, &Window::choose_folder);
    connect(remove, &QPushButton::clicked, this, [this] {
        QStringList all = folders();
        if (const int i = folder_list_->currentRow(); i >= 0 && i < all.size()) {
            all.removeAt(i);
            set_folders(all);
        }
    });
    connect(rescan, &QPushButton::clicked, this, [this] { set_folders(folders()); });

    const auto add_switch = [&](const QString& text, const QString& hint, const char* key, auto apply) {
        auto* s = new Switch(text);
        s->setChecked(lib_.setting(key, "1") == "1");
        apply(s->isChecked());
        auto* about = label(hint, "dim");
        about->setContentsMargins(54, 0, 0, 0);
        auto* both = new QVBoxLayout;
        both->setSpacing(0);
        both->addWidget(s, 0, Qt::AlignLeft);
        both->addWidget(about);
        v->addLayout(both);
        connect(s, &QCheckBox::toggled, this, [this, key, apply](bool on) {
            apply(on);
            guarded([&] { lib_.set_setting(key, on ? "1" : "0"); });
        });
    };
    v->addSpacing(24);
    make_appearance(v);
    add_switch(tr("Animations"), tr("The spectrum beside the volume, and the time bubble gliding along the seek bar"), "animations",
               [this](bool on) { if (bar_) bar_->set_animations(on); });
    v->addSpacing(24);
    v->addWidget(label(tr("Playback"), "section"));
    auto* fade = new QHBoxLayout;
    fade->setSpacing(16);
    auto* fade_label = label({}, "plain");
    fade_label->setMinimumWidth(190);
    auto* fade_slider = new JumpSlider(Qt::Horizontal);
    fade_slider->setRange(0, 12);
    fade_slider->setPageStep(1);
    fade_slider->setFixedWidth(260);
    fade_slider->setAccessibleName(tr("Crossfade in seconds"));
    fade->addWidget(fade_label);
    fade->addWidget(fade_slider);
    fade->addStretch();
    v->addLayout(fade);
    const auto use_fade = [this, fade_label](int s) {
        fade_label->setText(s ? tr("Crossfade: %1 s").arg(s) : tr("Crossfade: off (gapless)"));
        controller_.set_crossfade(s);
    };
    fade_slider->setValue(std::clamp(std::atoi(lib_.setting("crossfade", "0").c_str()), 0, 12));
    use_fade(fade_slider->value());
    connect(fade_slider, &QSlider::valueChanged, this, [this, use_fade](int s) {
        use_fade(s);
        guarded([&] { lib_.set_setting("crossfade", std::to_string(s)); });
    });
    add_switch(tr("Even loudness"), tr("Brings quiet and loud songs to the same level, from the next song on"), "even_loudness",
               [this](bool on) { controller_.set_even_loudness(on); });
    add_switch(tr("Autoplay"), tr("Goes on with similar songs when the queue ends"), "autoplay", [this](bool on) { controller_.set_autoplay(on); });

    // Party mode: off at every start, never remembered.
    v->addSpacing(24);
    v->addWidget(label(tr("Party"), "section"));
    auto* party = new Switch(tr("Party mode"));
    const QString party_hint = tr("Friends on this Wi-Fi add songs to the queue from their phone's browser");
    auto* party_about = label(party_hint, "dim");
    party_about->setContentsMargins(54, 0, 0, 0);
    party_about->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addWidget(party, 0, Qt::AlignLeft);
    v->addWidget(party_about);
    connect(party, &QCheckBox::toggled, this, [this, party, party_about, party_hint](bool on) {
        if (!on) {
            party_.stop();  // drops every guest
            return party_about->setText(party_hint);
        }
        if (!party_.start()) {
            const QSignalBlocker quiet(party);
            party->setChecked(false);
            return party_about->setText(tr("No home network found. Party mode works only on a private Wi-Fi or LAN."));
        }
        party_about->setText(tr("Open %1 on a phone on this Wi-Fi and enter the code %2").arg(party_.address(), party_.code()));
    });

    // The phone app: remembered, since a paired phone is meant to stay paired.
    v->addSpacing(24);
    v->addWidget(label(tr("Phone app"), "section"));
    auto* phones = new Switch(tr("Phone app"));
    const QString phones_hint = tr("The offbeat app on your phone controls this player, copies songs over Wi-Fi and sends back what it played");
    auto* phones_about = label(phones_hint, "dim");
    phones_about->setContentsMargins(54, 0, 0, 0);
    phones_about->setTextInteractionFlags(Qt::TextSelectableByMouse);
    v->addWidget(phones, 0, Qt::AlignLeft);
    v->addWidget(phones_about);
    auto* paired = new QListWidget;
    paired->setAccessibleName(tr("Paired phones"));
    v->addWidget(paired);
    auto* phone_row = new QHBoxLayout;
    phone_row->setSpacing(8);
    auto* pair = button(tr("Pair phone"), "secondary");
    auto* unpair = button(tr("Remove"), "secondary");
    phone_row->addWidget(pair);
    phone_row->addWidget(unpair);
    phone_row->addStretch();
    v->addLayout(phone_row);
    const auto show_paired = [this, paired, unpair] {
        paired->clear();
        guarded([&] {
            for (const Device& d : lib_.devices()) {
                const QString day = QLocale().toString(QDateTime::fromSecsSinceEpoch(d.paired_at).date(), QLocale::ShortFormat);
                auto* item = new QListWidgetItem(tr("%1, paired on %2").arg(qs(d.name), day), paired);
                item->setData(Qt::UserRole, QByteArray::fromStdString(d.token_hash));
            }
        });
        // As tall as its rows, so no empty box sits under one or two phones.
        paired->setVisible(paired->count() > 0);
        paired->setFixedHeight(paired->count() * paired->sizeHintForRow(0) + 2 * paired->frameWidth());
        unpair->setEnabled(paired->count() > 0);
    };
    show_paired();
    connect(&party_, &Party::phones_changed, this, [show_paired, phones_about, phones_hint] {
        show_paired();
        phones_about->setText(phones_hint);  // the code is used up
    });
    connect(unpair, &QPushButton::clicked, this, [this, paired, show_paired] {
        if (QListWidgetItem* item = paired->currentItem()) guarded([&] { lib_.remove_device(item->data(Qt::UserRole).toByteArray().toStdString()); });
        show_paired();
    });
    const auto pair_text = [this](const QString& code) {
        return tr("In the offbeat app, enter %1 and the code %2. The code works once, for 5 minutes.").arg(QUrl(party_.address()).authority(), code);
    };
    connect(pair, &QPushButton::clicked, this, [this, phones_about, pair_text] {
        const QString code = party_.pair_code();
        phones_about->setProperty("pair_code", code);
        phones_about->setText(pair_text(code));
    });
    // Another Wi-Fi or a new DHCP lease: show the new address, keeping a pairing code already given out.
    connect(&party_, &Party::moved, this, [this, party, party_about, phones_about, phones_hint, pair_text] {
        if (party->isChecked()) party_about->setText(tr("Open %1 on a phone on this Wi-Fi and enter the code %2").arg(party_.address(), party_.code()));
        const QString code = phones_about->property("pair_code").toString();
        if (!code.isEmpty() && phones_about->text() != phones_hint) phones_about->setText(pair_text(code));
    });
    const auto use_phones = [this, phones, phones_about, phones_hint, pair](bool on) {
        pair->setEnabled(on);
        if (!on) {
            party_.stop_phones();
            return phones_about->setText(phones_hint);
        }
        if (party_.start_phones()) return phones_about->setText(phones_hint);
        const QSignalBlocker quiet(phones);
        phones->setChecked(false);
        pair->setEnabled(false);
        phones_about->setText(tr("No home network found. The phone app works only on a private Wi-Fi or LAN."));
    };
    phones->setChecked(lib_.setting("phone_app", "0") == "1");
    use_phones(phones->isChecked());
    connect(phones, &QCheckBox::toggled, this, [this, use_phones](bool on) {
        use_phones(on);
        guarded([&] { lib_.set_setting("phone_app", on ? "1" : "0"); });  // what the user wants, also while there is no network
    });
    if (firewall_running()) {  // firewalld's public zone, the default for a new Wi-Fi, blocks both the port and mDNS
        auto* wall_row = new QHBoxLayout;
        wall_row->addWidget(label(tr("Phone can't find this computer? Your firewall may block it:"), "dim"));
        auto* how = button(tr("Show how"), "secondary");
        wall_row->addWidget(how);
        wall_row->addStretch();
        v->addSpacing(8);
        v->addLayout(wall_row);
        connect(how, &QPushButton::clicked, this, [this] {
            QDialog d(this);
            d.setWindowTitle(tr("Let phones find this computer"));
            auto* l = new QVBoxLayout(&d);
            auto* why = label(tr("Run these in a terminal. They put only your home Wi-Fi in the \"home\" zone and open offbeat's port there; "
                                 "\"public\" stays closed, for networks you don't trust, such as a café's."), "");
            why->setWordWrap(true);
            l->addWidget(why);
            auto* text = new QPlainTextEdit(firewall_commands(home_connection(), QUrl(party_.address()).port(8642)));
            text->setReadOnly(true);
            text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
            l->addWidget(text);
            auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
            auto* copy = buttons->addButton(tr("Copy"), QDialogButtonBox::ActionRole);
            connect(copy, &QPushButton::clicked, &d, [text] { QApplication::clipboard()->setText(text->toPlainText()); });
            connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
            l->addWidget(buttons);
            d.resize(620, 260);
            d.exec();
        });
    }
    // Discord: the only thing that tells another program what you play, so off until turned on.
    if (!QString(OFFBEAT_DISCORD_CLIENT_ID).isEmpty()) {
        v->addSpacing(24);
        v->addWidget(label(tr("Discord"), "section"));
        auto* discord = new Switch(tr("Show what I'm listening to on Discord"));
        discord->setObjectName("discord");
        auto* discord_about = label(tr("The Discord app on this computer shows the song, artist and album to your friends"), "dim");
        discord_about->setContentsMargins(54, 0, 0, 0);
        v->addWidget(discord, 0, Qt::AlignLeft);
        v->addWidget(discord_about);
        discord->setChecked(lib_.setting("discord", "0") == "1");
        discord_.set_enabled(discord->isChecked());
        connect(discord, &QCheckBox::toggled, this, [this](bool on) {
            discord_.set_enabled(on);
            guarded([&] { lib_.set_setting("discord", on ? "1" : "0"); });
        });
    }
    v->addSpacing(24);
    v->addWidget(label(tr("Help"), "section"));
    auto* help = new QHBoxLayout;
    help->setSpacing(8);
    auto* keys = button(tr("Keyboard shortcuts (F1)"), "secondary");
    auto* about = button(tr("About offbeat"), "secondary");
    connect(keys, &QPushButton::clicked, this, &Window::show_shortcuts);
    connect(about, &QPushButton::clicked, this, &Window::show_about);
    help->addWidget(keys);
    help->addWidget(about);
    help->addStretch();
    v->addLayout(help);
    v->addStretch();
    auto* scroll = new QScrollArea;  // more than fits on a small screen
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFocusPolicy(Qt::NoFocus);
    page->setObjectName("page");
    scroll->setWidget(page);
    return scroll;
}

// --- navigation and contents ------------------------------------------------------------------------------------

void Window::go(Page page) {
    if (page == songs && view_.kind == View::none) page = home;
    // Back from an album leads to the list it was found in, back from the lyrics to whatever was open.
    if (const auto now = static_cast<Page>(pages_->currentIndex()); now != page && now != lyrics && (now != songs || page == lyrics)) back_ = now;
    pages_->setCurrentIndex(page);
    bar_->show_page(page == queue, page == lyrics);
    nav_->setExclusive(false);
    for (auto* b : nav_->buttons()) b->setChecked(nav_->id(b) == (page == songs && view_.kind == View::liked ? kLikedButton : static_cast<int>(page)));
    nav_->setExclusive(true);
    if (page != songs || view_.kind != View::playlist) playlist_list_->clearSelection();
}

void Window::apply(const std::shared_ptr<const Snapshot>& s) {
    if (const Track* t = controller_.track()) catalog_.keep(*t);
    const bool first = !loaded_;
    catalog_.set(s);
    loaded_ = true;
    guarded([&] {
        shared_.liked = lib_.liked();  // not from the snapshot, which may be older than the last click
        fill_playlists();
    });
    controller_.drop_missing();
    if (first) controller_.set_autoplay(controller_.autoplay());  // possible from now on
    fill_home();
    fill_library();
    fill_songs();
    bar_->show_song();
    emit loaded();
}

void Window::fill_home() {
    const int hour = QTime::currentTime().hour();
    greeting_->setText(hour < 5 ? tr("Still up?") : hour < 12 ? tr("Good morning") : hour < 18 ? tr("Good afternoon") : tr("Good evening"));
    const Snapshot& s = catalog_.now();
    const bool none = s.tracks.empty(), welcome = none && folders().isEmpty();
    welcome_->setVisible(welcome);
    sections_->setVisible(!welcome);

    const auto fill = [](const Section& section, std::vector<Card> cards, const QString& empty) {
        section.cards->setVisible(!cards.empty());
        section.empty->setVisible(cards.empty());
        section.empty->setText(empty);
        section.cards->show_cards(std::move(cards));
    };
    std::vector<Card> mixes;
    for (const Mix& m : s.mixes) {
        Card c;
        for (const Pick& p : m.picks) c.tracks.push_back(p.track);
        c.title = tr("Daily mix %1").arg(mixes.size() + 1);
        c.line = songs_and_time(c.tracks, catalog_);
        c.reason = qs(m.name);
        c.covers = collage_of(c.tracks, catalog_);
        mixes.push_back(std::move(c));
    }
    const auto shelf = [&](const std::vector<Pick>& picks) {
        std::vector<Card> cards;
        for (const Pick& p : picks)
            if (const Track* t = catalog_.find(p.track)) cards.push_back({qs(t->title), artist_of(*t), sentence(p.reason), {p.track}, false, {p.track}, {}});
        return cards;
    };
    const auto or_wait = [&](const QString& text) {
        return !loaded_ ? tr("Loading…") : none ? tr("No songs found in your music folders yet.") : text;
    };
    fill(mixes_, std::move(mixes), or_wait(analysed_ ? tr("Mixes need a few more songs in your library.")
                                                     : tr("offbeat is listening to your songs for the first time. Your mixes appear here soon.")));
    fill(on_repeat_, shelf(s.on_repeat), or_wait(tr("Play some music, and the songs you return to gather here.")));
    fill(discover_, shelf(s.discover), or_wait(s.has_history ? tr("You know your whole library. Add some music to discover more.")
                                                             : tr("Play or like a few songs, so that offbeat learns what you enjoy.")));
    fill(rediscover_, shelf(s.rediscover), or_wait(tr("Songs you loved and then left alone for two months come back here.")));
}

void Window::fill_library() {
    const Snapshot& s = catalog_.now();
    const QStringList words = fold(search_->text()).split(' ', Qt::SkipEmptyParts);
    std::size_t found = 0;
    if (tab_pages_->currentIndex() == 0) {
        std::vector<TrackId> tracks;
        for (std::size_t i = 0; i < s.tracks.size(); ++i)
            if (matches(s.search[i], words)) tracks.push_back(s.tracks[i].id);
        found = tracks.size();
        all_songs_->show_tracks(std::move(tracks));
    } else {
        const bool artists = tab_pages_->currentIndex() == 2;
        std::vector<Card> cards;
        for (const Group& g : artists ? s.artists : s.albums)
            if (std::any_of(g.tracks.begin(), g.tracks.end(), [&](TrackId t) { return matches(s.search[s.index.at(t)], words); }))
                cards.push_back({g.name, g.line, {}, {g.tracks[0]}, artists, g.tracks, g.key});
        found = cards.size();
        (artists ? artist_cards_ : album_cards_)->show_cards(std::move(cards));
    }
    library_empty_->setVisible(found == 0);
    tab_pages_->setVisible(found != 0);  // no headings over nothing
    library_empty_->setText(library_empty_text(loaded_, s.tracks.empty(), tab_pages_->currentIndex(), words.isEmpty() ? QString() : search_->text().trimmed()));
    library_add_->setVisible(loaded_ && s.tracks.empty());
}

void Window::show_view(View v) {
    const bool same = v.kind == view_.kind && v.id == view_.id && v.key == view_.key && v.title == view_.title;
    view_ = std::move(v);
    fill_songs();
    if (!same) {
        song_table_->clearSelection();
        song_table_->setCurrentIndex({});
        song_table_->scrollToTop();
    }
    go(songs);
}

void Window::fill_songs() {
    std::vector<TrackId> tracks;
    QString kind, title, line, empty;
    switch (view_.kind) {
    case View::none: return;
    case View::liked:
        title = tr("Liked songs");
        for (const Track& t : catalog_.now().tracks)
            if (shared_.liked.contains(t.id)) tracks.push_back(t.id);
        empty = tr("No liked songs yet. Click the heart next to a song; likes also teach offbeat your taste.");
        break;
    case View::playlist: {
        const Playlist* p = playlist(view_.id);
        if (!p) {  // deleted
            view_ = {};
            if (pages_->currentIndex() == songs) go(back_);
            return;
        }
        kind = tr("PLAYLIST");
        title = qs(p->name);
        tracks = p->tracks;
        empty = tr("This playlist is empty. Right-click songs and choose “Add to playlist”.");
        break;
    }
    case View::album:
    case View::artist: {
        const bool album = view_.kind == View::album;
        kind = album ? tr("ALBUM") : tr("ARTIST");
        for (const Group& g : album ? catalog_.now().albums : catalog_.now().artists)
            if (g.key == view_.key) {
                title = g.name;
                tracks = g.tracks;
                if (album) line = g.line;
            }
        if (album && !tracks.empty())
            if (const int year = catalog_.find(tracks[0])->year) line += QString(" · %1").arg(year);
        empty = tr("These songs are no longer in your library.");
        break;
    }
    case View::picks:
        kind = tr("MADE FOR YOU");
        title = view_.title;
        line = view_.line;
        tracks = view_.tracks;
        break;
    }
    if (!tracks.empty()) line += (line.isEmpty() ? "" : " · ") + songs_and_time(tracks, catalog_);
    head_kind_->setText(kind);
    head_kind_->setVisible(!kind.isEmpty());
    head_title_->setText(title);
    head_title_->setToolTip(title.toHtmlEscaped());  // a long name is cut
    head_line_->setText(line);
    head_line_->setVisible(!line.isEmpty());
    head_more_->setVisible(view_.kind == View::playlist);
    head_play_->setEnabled(!tracks.empty());
    head_shuffle_->setEnabled(!tracks.empty());
    songs_empty_->setText(empty);
    songs_empty_->setVisible(tracks.empty());
    song_table_->setVisible(!tracks.empty());

    const qreal dpr = devicePixelRatioF();
    const int px = qRound(172 * dpr);
    std::vector<const Track*> art;
    for (const TrackId t : collage_of(tracks, catalog_)) art.push_back(catalog_.find(t));
    if (!art.empty() && (view_.kind == View::album || view_.kind == View::artist)) art.erase(art.begin() + 1, art.end());
    QPixmap cover(px, px);
    cover.setDevicePixelRatio(dpr);
    cover.fill(Qt::transparent);
    QPainter p(&cover);
    const auto own = view_.kind == View::playlist ? playlist_images_.find(view_.id) : playlist_images_.end();
    const bool has_own = own != playlist_images_.end() && !own->second.isNull();
    Covers::draw(&p, QRectF(0, 0, 172, 172),
                 has_own ? QPixmap::fromImage(own->second.scaled(px, px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation))
                 : art.empty() ? QPixmap::fromImage(generated_cover(title, px)) : covers_.collage(art, px),
                 view_.kind == View::artist ? 86 : 10);
    p.end();
    head_cover_->setPixmap(cover);
    song_table_->set_movable(view_.kind == View::playlist);
    song_table_->show_tracks(std::move(tracks), view_.kind == View::picks ? view_.reasons : std::vector<QString>{});
}

void Window::fill_queue() {
    std::vector<TrackId> next;
    std::vector<QString> notes;
    const auto& q = controller_.queue();
    for (auto i = static_cast<std::size_t>(controller_.index() + 1); i < q.size(); ++i) {
        next.push_back(q[i].track);
        notes.push_back(!q[i].by.isEmpty() ? tr("Added by %1").arg(q[i].by) : q[i].queued ? tr("You added this") : q[i].autoplay ? tr("Autoplay") : QString());
    }
    queue_empty_->setVisible(next.empty());
    queue_table_->setVisible(!next.empty());
    queue_clear_->setEnabled(!next.empty());
    queue_table_->show_tracks(std::move(next), std::move(notes));
}

void Window::fill_playlists() {
    playlists_ = lib_.playlists();
    playlists_empty_->setVisible(playlists_.empty());
    const QSignalBlocker quiet(playlist_list_);
    playlist_list_->clear();
    for (const Playlist& p : playlists_) {
        auto* item = new QListWidgetItem(qs(p.name).simplified(), playlist_list_);
        item->setData(Qt::UserRole, static_cast<qlonglong>(p.id));
        item->setToolTip(item->text().toHtmlEscaped());  // the sidebar cuts long names
        auto found = playlist_images_.find(p.id);
        if (found == playlist_images_.end()) {
            const std::string bytes = lib_.playlist_image(p.id);
            found = playlist_images_.emplace(p.id, QImage::fromData(reinterpret_cast<const uchar*>(bytes.data()), static_cast<int>(bytes.size()))).first;
        }
        const qreal dpr = devicePixelRatioF();
        QPixmap small(qRound(28 * dpr), qRound(28 * dpr));
        small.setDevicePixelRatio(dpr);
        small.fill(Qt::transparent);
        QPainter painter(&small);
        if (const QImage& image = found->second; !image.isNull()) {
            Covers::draw(&painter, QRectF(0, 0, 28, 28), QPixmap::fromImage(image.scaled(small.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)), 5);
        } else {
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(colour::line);
            painter.drawRoundedRect(QRectF(0, 0, 28, 28), 5, 5);
            painter.drawPixmap(6, 6, icon_pixmap(Icon::playlist, 16, colour::dim, dpr));
        }
        painter.end();
        QIcon both(small);
        both.addPixmap(small, QIcon::Selected);  // Qt would tint it
        item->setIcon(both);
        if (view_.kind == View::playlist && view_.id == p.id && pages_->currentIndex() == songs) playlist_list_->setCurrentItem(item);
    }
}

void Window::show_status(const QString& text, int done, int total) {
    status_->setText(text);
    status_->setVisible(!text.isEmpty());
    progress_->setVisible(!text.isEmpty());
    progress_->setRange(0, total);
    progress_->setValue(done);
}

void Window::toast(const QString& text, bool error) {
    toast_->setProperty("error", error);
    toast_->style()->unpolish(toast_);
    toast_->style()->polish(toast_);
    toast_->setWordWrap(false);
    toast_->setText(text);
    toast_->adjustSize();
    if (toast_->width() > width() - 80) {  // long: wrapped over two lines or more
        toast_->setWordWrap(true);
        toast_->resize(width() - 80, toast_->heightForWidth(width() - 80));
    }
    toast_->move((width() - toast_->width()) / 2, height() - bar_->height() - toast_->height() - 18);
    toast_->raise();
    toast_->show();
    toast_timer_.start(error ? 8000 : 5000);
}

void Window::current_changed() {
    shared_.current = controller_.current();
    const Track* t = controller_.track();
    setWindowTitle(t ? QString("%1 – %2").arg(qs(t->title), artist_of(*t)) : QString("offbeat"));
    bar_->show_song();
    lyrics_->show_song();
    follow_cover();
    for (auto* v : std::initializer_list<QAbstractItemView*>{all_songs_, song_table_, queue_table_, on_repeat_.cards, discover_.cards, rediscover_.cards})
        v->viewport()->update();
}

// --- actions ----------------------------------------------------------------------------------------------------

void Window::guarded(const std::function<void()>& f) {
    try {
        f();
    } catch (const std::exception& e) {
        toast(tr("The library could not be read or saved: %1. Your music files are not affected.").arg(QString::fromUtf8(e.what())), true);
    }
}

void Window::play_anything() {
    std::vector<TrackId> all;
    for (const Track& t : catalog_.now().tracks) all.push_back(t.id);
    if (all.empty()) return toast(tr("There are no songs to play yet."));
    controller_.set_shuffle(true);
    controller_.play(all, -1, false);
}

void Window::play_table(TrackTable* table, int row) {
    if (table == queue_table_) return controller_.jump(controller_.index() + 1 + row);
    controller_.play(table->songs().tracks(), row, table == song_table_ && view_.kind != View::picks);
}

void Window::like(TrackId t) {
    if (t <= 0) return;
    const bool on = !shared_.liked.contains(t);
    guarded([&] {
        lib_.set_liked(t, on);
        if (on) shared_.liked.insert(t);
        else shared_.liked.erase(t);
    });
    bar_->show_liked();
    for (auto* v : {all_songs_, song_table_, queue_table_}) v->viewport()->update();
    if (view_.kind == View::liked) fill_songs();
    worker_->refresh();
}

void Window::song_menu(TrackTable* table, const QPoint& at) {
    std::vector<TrackId> tracks;
    for (const int r : table->selected_rows()) tracks.push_back(table->songs().tracks()[static_cast<std::size_t>(r)]);
    const Track* first = tracks.empty() ? nullptr : catalog_.find(tracks[0]);
    if (!first) return;
    const bool in_library = std::all_of(tracks.begin(), tracks.end(), [](TrackId t) { return t > 0; }), one = tracks.size() == 1 && in_library;
    QMenu menu;
    if (table != queue_table_) {
        menu.addAction(tr("Play next"), this, [&] { controller_.play_next(tracks); });
        menu.addAction(tr("Add to queue"), this, [&] {
            controller_.enqueue(tracks);
            toast(tr("Added to the queue"));
        });
    }
    if (one) {
        menu.addAction(tr("Song radio"), this, [&] { controller_.radio(tracks[0]); });
        menu.addSeparator();
        menu.addAction(shared_.liked.contains(tracks[0]) ? tr("Remove from liked songs") : tr("Like"), this, [&] { like(tracks[0]); });
    }
    if (in_library) {
        auto* add = menu.addMenu(tr("Add to playlist"));
        add->addAction(tr("New playlist…"), this, [&] { new_playlist(tracks); });
        add->addSeparator();
        for (const Playlist& p : playlists_)
            add->addAction(qs(p.name).replace('&', "&&"), this, [this, id = p.id, &tracks] { add_to_playlist(id, tracks); });
    }
    if (table == queue_table_ || (table == song_table_ && view_.kind == View::playlist))
        menu.addAction(table == queue_table_ ? tr("Remove from queue") : tr("Remove from playlist"), this, [&] { remove_songs(table); });
    if (one) {
        menu.addSeparator();
        for (const Group& g : catalog_.now().albums)
            if (std::find(g.tracks.begin(), g.tracks.end(), tracks[0]) != g.tracks.end()) {
                menu.addAction(tr("Go to album"), this, [this, key = g.key] { show_group(View::album, key); });
                break;
            }
        menu.addAction(tr("Go to artist"), this, [this, key = fold(artist_of(*first))] { show_group(View::artist, key); });
    }
    menu.exec(at);
}

void Window::remove_songs(TrackTable* table) {
    const auto rows = table->selected_rows();
    if (table == queue_table_) {
        for (auto r = rows.rbegin(); r != rows.rend(); ++r) controller_.remove(controller_.index() + 1 + *r);
    } else if (table == song_table_ && view_.kind == View::playlist) {
        auto tracks = table->songs().tracks();
        for (auto r = rows.rbegin(); r != rows.rend(); ++r) tracks.erase(tracks.begin() + *r);
        guarded([&] { lib_.set_playlist_tracks(view_.id, tracks); });
        fill_playlists();
        fill_songs();
    }
}

void Window::move_songs(TrackTable* table, const std::vector<int>& rows, int before) {
    if (table == queue_table_) {
        const int base = controller_.index() + 1;
        int above = 0, below = 0;
        for (const int r : rows) {
            if (r < before) controller_.move(base + r - above++, base + before - 1);
            else controller_.move(base + r, base + before + below++);
        }
    } else if (view_.kind == View::playlist) {
        const auto& old = table->songs().tracks();
        std::vector<TrackId> tracks;
        for (const int i : moved_order(static_cast<int>(old.size()), rows, before)) tracks.push_back(old[static_cast<std::size_t>(i)]);
        guarded([&] { lib_.set_playlist_tracks(view_.id, tracks); });
        fill_playlists();
        fill_songs();
    }
}

const Playlist* Window::playlist(std::int64_t id) const {
    const auto it = std::find_if(playlists_.begin(), playlists_.end(), [&](const Playlist& p) { return p.id == id; });
    return it == playlists_.end() ? nullptr : &*it;
}

void Window::new_playlist(const std::vector<TrackId>& tracks) {
    const QString name = QInputDialog::getText(this, tr("New playlist"), tr("Name")).trimmed();
    if (name.isEmpty()) return;
    guarded([&] {
        const auto id = lib_.create_playlist(name.toStdString());
        if (!tracks.empty()) lib_.set_playlist_tracks(id, tracks);
        fill_playlists();
        if (tracks.empty()) show_playlist(id);
        else toast(tr("Added to “%1”").arg(name));
    });
}

void Window::add_to_playlist(std::int64_t id, const std::vector<TrackId>& tracks) {
    const Playlist* p = playlist(id);
    if (!p) return;
    auto all = p->tracks;
    all.insert(all.end(), tracks.begin(), tracks.end());
    const QString name = qs(p->name);
    guarded([&] {
        lib_.set_playlist_tracks(id, all);
        toast(tr("Added to “%1”").arg(name));
    });
    fill_playlists();
    fill_songs();
}

void Window::playlist_menu(std::int64_t id, const QPoint& at) {
    QMenu menu;
    menu.addAction(tr("Rename…"), this, [&] { rename_playlist(id); });
    menu.addAction(tr("Choose image…"), this, [&] { choose_playlist_image(id); });
    if (const auto i = playlist_images_.find(id); i != playlist_images_.end() && !i->second.isNull())
        menu.addAction(tr("Remove image"), this, [&] { set_playlist_image(id, {}); });
    menu.addAction(tr("Export as M3U…"), this, [&] { export_playlist(id); });
    menu.addAction(tr("Send to phone…"), this, [&] { send_to_phone(id); });
    menu.addSeparator();
    menu.addAction(tr("Delete…"), this, [&] { delete_playlist(id); });
    menu.exec(at);
}

void Window::choose_playlist_image(std::int64_t id) {
    QStringList kinds;
    for (const QByteArray& f : QImageReader::supportedImageFormats()) kinds << "*." + QString::fromLatin1(f);
    const QString file = QFileDialog::getOpenFileName(this, tr("Choose an image for the playlist"),
                                                      QStandardPaths::writableLocation(QStandardPaths::PicturesLocation), tr("Images (%1)").arg(kinds.join(' ')));
    if (!file.isEmpty()) set_playlist_image(id, file);
}

// The library keeps its own small copy, so the file may go away later.
void Window::set_playlist_image(std::int64_t id, const QString& file) {
    QByteArray bytes;
    if (!file.isEmpty()) {
        QString why;
        const QImage image = square_picture(file, &why);
        QBuffer buffer(&bytes);
        if (image.isNull() || !image.save(&buffer, "JPG", 90)) return toast(tr("This image cannot be used: %1").arg(why));
    }
    guarded([&] {
        lib_.set_playlist_image(id, bytes.toStdString());
        playlist_images_.erase(id);
        fill_playlists();
    });
    fill_songs();
}

void Window::rename_playlist(std::int64_t id) {
    const Playlist* p = playlist(id);
    if (!p) return;
    const QString name = QInputDialog::getText(this, tr("Rename playlist"), tr("Name"), QLineEdit::Normal, qs(p->name)).trimmed();
    if (name.isEmpty()) return;
    guarded([&] { lib_.rename_playlist(id, name.toStdString()); });
    fill_playlists();
    fill_songs();
}

void Window::delete_playlist(std::int64_t id) {
    const Playlist* p = playlist(id);
    if (!p) return;
    QMessageBox ask(QMessageBox::Question, tr("Delete playlist"), tr("Delete the playlist “%1”? The songs stay in your library.").arg(qs(p->name)),
                    QMessageBox::Cancel, this);
    ask.setTextFormat(Qt::PlainText);
    const auto* yes = ask.addButton(tr("Delete"), QMessageBox::DestructiveRole);
    ask.exec();
    if (ask.clickedButton() != yes) return;
    guarded([&] { lib_.delete_playlist(id); });
    fill_playlists();
    fill_songs();
}

void Window::import_playlist() {
    const QString file = QFileDialog::getOpenFileName(this, tr("Import playlist"), {}, tr("Playlists (*.m3u *.m3u8)"));
    if (file.isEmpty()) return;
    guarded([&] {
        const auto id = lib_.create_playlist(QFileInfo(file).completeBaseName().toStdString());
        int lost = 0;
        try {
            lost = lib_.import_m3u(QFile::encodeName(file).toStdString(), id);
        } catch (...) {
            lib_.delete_playlist(id);
            throw;
        }
        fill_playlists();
        show_playlist(id);
        if (lost) toast(lost == 1 ? tr("1 entry is not in your library") : tr("%1 entries are not in your library").arg(lost));
    });
}

void Window::export_playlist(std::int64_t id) {
    const Playlist* p = playlist(id);
    if (!p) return;
    const QString file = QFileDialog::getSaveFileName(this, tr("Export playlist"), qs(p->name).replace('/', '-') + ".m3u8", tr("Playlists (*.m3u8 *.m3u)"));
    if (file.isEmpty()) return;
    guarded([&] {
        lib_.export_m3u(QFile::encodeName(file).toStdString(), id);
        toast(tr("Playlist exported"));
    });
}

void Window::send_to_phone(std::int64_t playlist) {
    std::vector<SyncList> lists{{tr("Liked songs").toStdString(), {}}};
    for (const Track& t : catalog_.now().tracks)
        if (shared_.liked.contains(t.id)) lists[0].tracks.push_back(t);
    int checked = playlist ? -1 : 0;
    for (const Playlist& p : playlists_) {
        if (p.id == playlist) checked = static_cast<int>(lists.size());
        SyncList& l = lists.emplace_back(SyncList{p.name, {}});
        for (const TrackId id : p.tracks)
            if (const Track* t = catalog_.find(id)) l.tracks.push_back(*t);
    }
    PhoneDialog d(std::move(lists), checked, qs(lib_.setting("phone_target")), this);
    connect(&d, &PhoneDialog::sent, this, [&] { guarded([&] { lib_.set_setting("phone_target", d.target().toStdString()); }); });
    d.exec();
}

QStringList Window::folders() const { return qs(lib_.setting("folders")).split('\n', Qt::SkipEmptyParts); }

void Window::set_folders(const QStringList& all) {
    guarded([&] { lib_.set_setting("folders", all.join('\n').toStdString()); });
    folder_list_->clear();
    folder_list_->addItems(all);
    std::vector<std::string> paths;
    for (const QString& f : all) paths.push_back(QFile::encodeName(f).toStdString());
    worker_->scan(std::move(paths));
    fill_home();
}

void Window::choose_folder() {
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Add a music folder"), QStandardPaths::writableLocation(QStandardPaths::MusicLocation));
    QStringList all = folders();
    if (!folder.isEmpty() && !all.contains(folder)) set_folders(all << folder);
}

void Window::open(const std::vector<std::string>& paths) {
    std::vector<std::string> files;
    for (const std::string& p : paths) {
        std::error_code ec;
        const auto full = std::filesystem::path(p).lexically_normal();
        if (!std::filesystem::is_directory(full, ec)) {
            files.push_back(full.native());
            continue;
        }
        const auto first = static_cast<std::ptrdiff_t>(files.size());
        for (std::filesystem::directory_iterator it(full, ec), end; !ec && it != end; it.increment(ec))
            if (is_music_file(it->path().native())) files.push_back(it->path().native());
        std::sort(files.begin() + first, files.end());
    }
    std::unordered_map<std::string, Track> known;
    guarded([&] {
        for (Track& t : lib_.tracks()) known.emplace(t.path, std::move(t));
    });
    std::vector<TrackId> tracks;
    for (const std::string& f : files) {
        Track t;
        if (const auto it = known.find(f); it != known.end()) {
            if (!catalog_.find(it->second.id)) catalog_.keep(it->second);  // the first snapshot is still on its way
            tracks.push_back(it->second.id);
        } else if (const std::string why = is_music_file(f) ? read_tags(f, t) : "this kind of file is not supported"; why.empty()) {
            tracks.push_back(catalog_.add_guest(std::move(t)));
        } else {
            toast(tr("Cannot open %1: %2").arg(qs(clean_text(std::filesystem::path(f).filename().native())), qs(why)));
        }
    }
    if (tracks.empty()) return;
    controller_.set_shuffle(false);
    controller_.play(tracks, 0, true);
}

void Window::raise_window() {
    setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    activateWindow();
}

void Window::closeEvent(QCloseEvent* e) {
    e->accept();
    qApp->quit();  // the rest is in the destructor
}

void Window::resizeEvent(QResizeEvent* e) {
    QMainWindow::resizeEvent(e);
    if (toast_ && toast_->isVisible()) toast_->move((width() - toast_->width()) / 2, height() - bar_->height() - toast_->height() - 18);
}

// The space bar plays and pauses, except on a button reached with the Tab key. Text fields take it by themselves.
bool Window::eventFilter(QObject* o, QEvent* e) {
    if (e->type() == QEvent::ShortcutOverride && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Space && qobject_cast<QAbstractButton*>(o)) {
        e->accept();
        return true;
    }
    return QMainWindow::eventFilter(o, e);
}

// --- appearance and help ----------------------------------------------------------------------------------------

QString library_empty_text(bool loaded, bool no_songs, int tab, const QString& search) {
    if (!loaded) return QObject::tr("Loading your library…");
    if (no_songs) return QObject::tr("Your library is empty. Add the folder where your music is, and offbeat finds the songs in it.");
    if (!search.isEmpty()) return QObject::tr("Nothing matches “%1”. Try fewer words, or part of a title, artist or album.").arg(search);
    return tab == 1 ? QObject::tr("None of your songs names an album.") : QString();
}

namespace {

QIcon swatch(const QString& key, Mode mode) {
    QIcon out;
    for (const qreal dpr : {1.0, 2.0, 3.0}) {
        QPixmap pixmap(QSize(24, 24) * dpr);
        pixmap.setDevicePixelRatio(dpr);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        if (key == "cover") {  // a little of every accent
            for (int i = 0; i < 4; ++i) {
                p.setBrush(accent_for(kAccents[(i + 1) % std::size(kAccents)].key, mode));
                p.drawPie(QRectF(1, 1, 22, 22), i * 90 * 16, 90 * 16);
            }
        } else {
            p.setBrush(accent_for(key, mode));
            p.drawEllipse(QRectF(1, 1, 22, 22));
        }
        out.addPixmap(pixmap);
    }
    return out;
}

}  // namespace

void Window::make_appearance(QVBoxLayout* v) {
    v->addWidget(label(tr("Appearance"), "section"));
    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    modes_ = new QButtonGroup(this);
    const QString names[] = {tr("System"), tr("Light"), tr("Dark"), tr("AMOLED black")};
    for (int i = 0; i < 4; ++i) {
        auto* b = button(names[i], "tab");
        b->setCheckable(true);
        b->setChecked(mode_from(theme_.mode()) == static_cast<Mode>(i));
        b->setToolTip(i == 0 ? tr("Light or dark, as your desktop is") : i == 3 ? tr("True black, for OLED screens") : QString());
        modes_->addButton(b, i);
        row->addWidget(b);
    }
    row->addStretch();
    v->addLayout(row);
    auto* colours = new QHBoxLayout;
    colours->setSpacing(8);
    swatches_ = new QButtonGroup(this);
    QStringList keys;
    for (const Accent& a : kAccents) keys << a.key;
    keys << "cover";
    for (int i = 0; i < keys.size(); ++i) {
        auto* b = new QToolButton;
        b->setObjectName("swatch");
        b->setCheckable(true);
        b->setIconSize({24, 24});
        b->setFixedSize(36, 36);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::TabFocus);
        const QString name = i < static_cast<int>(std::size(kAccents)) ? tr(kAccents[i].name) : tr("Cover colours: the accent follows the playing song's cover");
        b->setToolTip(name);
        b->setAccessibleName(i == 0 ? tr("offbeat orange") : name);
        b->setProperty("key", keys[i]);
        b->setChecked(theme_.accent() == keys[i] || (i == 0 && !keys.contains(theme_.accent())));
        swatches_->addButton(b, i);
        colours->addWidget(b);
    }
    colours->addStretch();
    v->addLayout(colours);
    auto* about = label(tr("The accent also tints the surfaces. “Cover colours” takes it from the song that is playing."), "dim");
    about->setWordWrap(true);
    v->addWidget(about);
    const auto use = [this] {
        const QString mode = kModes[std::max(0, modes_->checkedId())], accent = swatches_->checkedButton()->property("key").toString();
        theme_.set(mode, accent);
        guarded([&] {
            lib_.set_setting("theme_mode", mode.toStdString());
            lib_.set_setting("theme_accent", accent.toStdString());
        });
        follow_cover();
    };
    connect(modes_, &QButtonGroup::idClicked, this, use);
    connect(swatches_, &QButtonGroup::idClicked, this, use);
    theme_changed();
}

void Window::theme_changed() {
    if (swatches_)
        for (QAbstractButton* b : swatches_->buttons()) b->setIcon(swatch(b->property("key").toString(), mode_from(theme_.mode())));
    if (!bar_) return;  // still building
    fill_playlists();  // drawn once, in the colours of then
    bar_->show_song();
    for (QWidget* w : QApplication::allWidgets()) w->update();
}

void Window::follow_cover() {
    if (theme_.accent() != "cover") return;
    const Track* t = controller_.track();
    theme_.set_cover(t ? covers_.image(*t) : QImage());
}

void Window::show_shortcuts() {
    QDialog d(this);
    d.setWindowTitle(tr("Keyboard shortcuts"));
    auto* grid = new QGridLayout(&d);
    grid->setContentsMargins(24, 24, 24, 24);
    grid->setHorizontalSpacing(24);
    grid->setVerticalSpacing(8);
    int row = 0;
    for (const Shortcut& s : kShortcuts) {
        auto* keys = label(QKeySequence(QString::fromLatin1(s.keys)).toString(QKeySequence::NativeText), "keys");
        if (keys->text().isEmpty()) keys->setText(QString::fromLatin1(s.keys));
        grid->addWidget(keys, row, 0);
        grid->addWidget(label(tr(s.what), "plain"), row++, 1);
    }
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(close, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    grid->addWidget(close, row, 0, 1, 2);
    d.exec();
}

void Window::show_about() {
    QDialog d(this);
    d.setWindowTitle(tr("About offbeat"));
    auto* v = new QVBoxLayout(&d);
    v->setContentsMargins(32, 24, 32, 24);
    v->setSpacing(8);
    auto* logo = new QLabel;
    logo->setPixmap(app_icon().pixmap(QSize(64, 64), devicePixelRatioF()));
    v->addWidget(logo, 0, Qt::AlignHCenter);
    auto* name = label(tr("offbeat %1").arg(QStringLiteral(OFFBEAT_VERSION)), "section");
    name->setAlignment(Qt::AlignHCenter);
    v->addWidget(name);
    auto* what = label(tr("An offline music player that picks songs from your own library.\nNothing leaves this computer."), "dim");
    what->setAlignment(Qt::AlignHCenter);
    v->addWidget(what);
    v->addSpacing(8);
    auto* licences = new QLabel(tr(
        "<p>offbeat is free software under the <a href='https://github.com/udaykiriti/offbeat/blob/main/LICENSE'>MIT licence</a>.</p>"
        "<p>It includes:</p><ul>"
        "<li><a href='https://sqlite.org/copyright.html'>SQLite</a>: public domain</li>"
        "<li><a href='https://taglib.org'>TagLib</a>: LGPL 2.1 or MPL 1.1</li>"
        "<li><a href='https://miniaud.io'>miniaudio</a>: public domain or MIT-0</li>"
        "<li><a href='https://github.com/nothings/stb'>stb_vorbis</a>: public domain or MIT</li>"
        "<li><a href='https://www.qt.io/licensing'>Qt</a>: LGPL 3</li></ul>"));
    licences->setTextFormat(Qt::RichText);
    licences->setOpenExternalLinks(true);
    licences->setTextInteractionFlags(Qt::TextBrowserInteraction);
    v->addWidget(licences);
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(close, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    v->addWidget(close);
    d.exec();
}

}  // namespace offbeat
