// Your year in music: a year's listening summed up from the play history, offline, and a picture of it to share.
#pragma once
#include <QImage>
#include <QThreadPool>
#include <QWidget>
#include <string>
#include <vector>

#include "app/lists.h"
#include "library/library.h"

class QButtonGroup;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QScrollArea;

namespace offbeat {

QString sound_words(double bpm, double energy);  // "Mostly upbeat, around 124 BPM"; empty when there is too little to say
bool enough_music(const YearStats& s);           // an hour or more; less gets a friendly empty page

// The highlights as a 1080 × 1920 picture, in the theme's colours; covers read from the files.
QImage year_picture(const YearStats& s, const Catalog& catalog);

class YearPage : public QWidget {
    Q_OBJECT
public:
    YearPage(std::string db, Shared& shared);
    void load(int year);  // worked out in the background; shown when ready
    bool loading() const { return asked_ != shown_; }
    const YearStats& stats() const { return stats_; }
    const std::vector<int>& years() const { return years_; }

protected:
    void showEvent(QShowEvent* e) override;

private:
    void show_stats(std::vector<int> years, YearStats s);
    void save_picture();

    const std::string db_;
    Shared& shared_;
    YearStats stats_;
    std::vector<int> years_;
    int asked_ = 0, shown_ = 0;
    QHBoxLayout* picker_;
    QButtonGroup* year_buttons_;
    QPushButton* save_;
    QLabel* line_;
    QScrollArea* scroll_;
    QThreadPool pool_;  // last: waits for its work before the rest goes
};

}  // namespace offbeat
