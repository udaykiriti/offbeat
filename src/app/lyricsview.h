// Lyrics of the current song, following it line by line when they carry times.
#pragma once
#include <QAbstractScrollArea>
#include <QElapsedTimer>
#include <QLabel>
#include <QThreadPool>
#include <QVariantAnimation>
#include <vector>

#include "app/controller.h"
#include "app/lists.h"
#include "app/playerbar.h"
#include "lyrics/lyrics.h"

namespace offbeat {

class LyricsText : public QAbstractScrollArea {
    Q_OBJECT
public:
    explicit LyricsText(QWidget* parent = nullptr);
    void show_lyrics(Lyrics lyrics);
    void follow(double seconds);  // repaints only when the line changes
    int line() const { return line_; }

signals:
    void seek_requested(double seconds);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void changeEvent(QEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;

private:
    void lay_out();
    void scroll_to_line(bool smooth);
    void by_hand();  // the user scrolls: leave the view alone for a while
    int line_under(const QPoint& at) const;

    Lyrics lyrics_;
    std::vector<QRect> places_;  // of each line, in the whole text
    int line_ = -1, hovered_ = -1;
    bool hands_off_ = false;
    QElapsedTimer since_hand_;
    QVariantAnimation glide_;
};

class LyricsPage : public QWidget {
    Q_OBJECT
public:
    LyricsPage(Controller& controller, Shared& shared, QWidget* parent = nullptr);
    ~LyricsPage() override { pool_.waitForDone(); }
    void show_song();  // reads the lyrics if the page is open
    void tick();

protected:
    void showEvent(QShowEvent*) override { show_song(); }

private:
    void show_cover();
    Controller& controller_;
    Shared& shared_;
    QLabel *cover_, *message_;
    Elided *title_, *artist_;
    LyricsText* text_;
    TrackId loaded_ = 0;  // the song whose lyrics were asked for
    QThreadPool pool_;
};

}  // namespace offbeat
