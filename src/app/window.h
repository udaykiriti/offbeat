// The main window: sidebar, pages and player bar, and everything that connects them.
#pragma once
#include <QButtonGroup>
#include <QCheckBox>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QProgressBar>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <map>

#include "app/controller.h"
#include "app/covers.h"
#include "app/duplicates.h"
#include "app/eqpage.h"
#include "app/lists.h"
#include "app/lyricsview.h"
#include "app/phone.h"
#include "app/party.h"
#include "app/playerbar.h"
#include "app/worker.h"
#include "library/library.h"

class QVBoxLayout;

namespace offbeat {

// What the library page says when it shows nothing. tab: 0 songs, 1 albums, 2 artists.
QString library_empty_text(bool loaded, bool no_songs, int tab, const QString& search);

struct Shortcut {
    const char *keys, *what;
};
inline constexpr Shortcut kShortcuts[] = {
    {"Space", "Play or pause (when not typing)"}, {"Ctrl+Right", "Next song"}, {"Ctrl+Left", "Previous song"},
    {"Shift+Right", "Forward 5 seconds"}, {"Shift+Left", "Back 5 seconds"}, {"Ctrl+F", "Search the library"},
    {"Esc", "Clear the search"}, {"L", "Lyrics"}, {"Alt+Left", "Back"}, {"F1", "Keyboard shortcuts"}, {"Ctrl+Q", "Quit"},
};

class Switch : public QCheckBox {
public:
    using QCheckBox::QCheckBox;
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;
    bool hitButton(const QPoint& p) const override { return rect().contains(p); }
};

class Window : public QMainWindow {
    Q_OBJECT
public:
    Window(const std::string& db, Player::Output output);
    ~Window() override;

    enum Page { home, library, songs, queue, settings, lyrics, equaliser, duplicates };
    void go(Page page);
    void open(const std::vector<std::string>& paths);  // files or folders given by the user
    void raise_window();
    void play_anything();
    void set_playlist_image(std::int64_t id, const QString& file);  // empty: back to the covers of its songs
    void set_volume(int percent) { bar_->set_volume(percent); }
    int volume() const { return bar_->volume(); }
    Controller& controller() { return controller_; }
    Covers& covers() { return covers_; }

signals:
    void volume_changed(int percent);
    void loaded();  // a new snapshot is on show

protected:
    void closeEvent(QCloseEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    // What the songs page shows; filled anew when the library changes.
    struct View {
        enum Kind { none, liked, playlist, album, artist, picks } kind = none;
        QString key;            // album, artist
        std::int64_t id = 0;    // playlist
        QString title, line;    // picks
        std::vector<TrackId> tracks;
        std::vector<QString> reasons;
    };
    struct Section {
        QLabel* empty;
        CardView* cards;
    };
    struct Group {  // an album or artist
        QString key, name, line;
        std::vector<TrackId> tracks;
    };

    QWidget* make_sidebar();
    QWidget* make_home();
    QWidget* make_library();
    QWidget* make_songs();
    QWidget* make_queue();
    QWidget* make_settings();
    void make_appearance(QVBoxLayout* v);
    void theme_changed();
    void follow_cover();  // the accent, if it comes from the cover
    void show_shortcuts();
    void show_about();
    Section make_section(QVBoxLayout* to, const QString& title, const QString& hint);
    TrackTable* make_table(bool movable);

    void apply(const std::shared_ptr<const Snapshot>& s);
    void group_library();
    void fill_home();
    void fill_library();
    void fill_songs();
    void fill_queue();
    void fill_playlists();
    void show_view(View v);
    void show_group(View::Kind kind, const QString& key) { show_view({kind, key, 0, {}, {}, {}, {}}); }
    void show_playlist(std::int64_t id) { show_view({View::playlist, {}, id, {}, {}, {}, {}}); }
    void show_status(const QString& text, int done, int total);
    void toast(const QString& text, bool error = false);  // a short note at the bottom, never in the way
    void current_changed();

    void play_table(TrackTable* table, int row);
    void song_menu(TrackTable* table, const QPoint& at);
    void like(TrackId t);
    void new_playlist(const std::vector<TrackId>& tracks);
    void add_to_playlist(std::int64_t id, const std::vector<TrackId>& tracks);
    void playlist_menu(std::int64_t id, const QPoint& at);
    void choose_playlist_image(std::int64_t id);
    void rename_playlist(std::int64_t id);
    void delete_playlist(std::int64_t id);
    void import_playlist();
    void export_playlist(std::int64_t id);
    void send_to_phone(std::int64_t playlist);  // 0: none ticked but the liked songs
    const Playlist* playlist(std::int64_t id) const;
    void move_songs(TrackTable* table, const std::vector<int>& rows, int before);
    void remove_songs(TrackTable* table);

    QStringList folders() const;
    void set_folders(const QStringList& folders);  // and scans them
    void choose_folder();
    void guarded(const std::function<void()>& f);  // shows an error instead of ending the program

    Library lib_;
    Theme theme_{qs(lib_.setting("theme_mode", "system")), qs(lib_.setting("theme_accent", "offbeat"))};
    Catalog catalog_;
    Covers covers_;
    Shared shared_{catalog_, covers_, {}, 0, false};
    Player player_;
    Controller controller_;
    Party party_{controller_, catalog_, lib_};
    std::vector<Playlist> playlists_;
    std::map<std::int64_t, QImage> playlist_images_;  // read once; null for a playlist without one
    std::vector<Group> albums_, artists_;
    View view_;
    Page back_ = home;
    bool loaded_ = false, analysed_ = true;

    QStackedWidget* pages_ = nullptr;
    QButtonGroup* nav_ = nullptr;
    QListWidget* playlist_list_ = nullptr;
    QLabel* playlists_empty_ = nullptr;
    QWidget* library_add_ = nullptr;
    QButtonGroup *modes_ = nullptr, *swatches_ = nullptr;
    QLabel *status_ = nullptr, *toast_ = nullptr;
    QProgressBar* progress_ = nullptr;
    PlayerBar* bar_ = nullptr;
    QTimer toast_timer_, poll_timer_;

    QLabel* greeting_ = nullptr;
    QWidget *welcome_ = nullptr, *sections_ = nullptr;
    Section mixes_{}, on_repeat_{}, discover_{}, rediscover_{};

    QLineEdit* search_ = nullptr;
    QButtonGroup* tabs_ = nullptr;
    QStackedWidget* tab_pages_ = nullptr;
    TrackTable* all_songs_ = nullptr;
    CardView *album_cards_ = nullptr, *artist_cards_ = nullptr;
    QLabel* library_empty_ = nullptr;

    QLabel *head_cover_ = nullptr, *head_kind_ = nullptr, *head_line_ = nullptr, *songs_empty_ = nullptr;
    Elided* head_title_ = nullptr;
    QPushButton *head_play_ = nullptr, *head_shuffle_ = nullptr, *head_more_ = nullptr;
    TrackTable* song_table_ = nullptr;

    QLabel* queue_empty_ = nullptr;
    TrackTable* queue_table_ = nullptr;
    QPushButton* queue_clear_ = nullptr;

    QListWidget* folder_list_ = nullptr;
    LyricsPage* lyrics_ = nullptr;
    EqPage* equaliser_ = nullptr;
    DuplicatesPage* duplicates_ = nullptr;

    std::unique_ptr<Worker> worker_;  // last, so that it stops before everything it talks to
};

}  // namespace offbeat
