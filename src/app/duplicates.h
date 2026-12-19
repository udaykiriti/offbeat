// Finds songs that are in the library more than once, by their sound, and shows the copies side by side.
// It changes no files: which copy goes is decided in the file manager.
#pragma once
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QWidget>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "core/types.h"

class QScrollArea;

namespace offbeat {

struct Copy {
    Track track;
    double seconds = 0;  // that really play; the header may promise more
    int kbps = 0, hz = 0;
    std::int64_t bytes = 0;
    bool lossless = false;
};
using Copies = std::vector<Copy>;  // the best one first

void sort_copies(Copies& copies);  // whole before cut short, then lossless, then bit rate

class DuplicatesPage : public QWidget {
    Q_OBJECT
public:
    explicit DuplicatesPage(std::string db);
    ~DuplicatesPage() override;
    void search();
    void stop();
    bool searching() const { return thread_.joinable(); }

signals:
    void back_requested();
    void play_requested(offbeat::TrackId track);
    void searched(int groups);  // done, not stopped

private:
    void run();
    void show(const std::vector<Copies>& groups);
    template <class F>
    void post(F f) { QMetaObject::invokeMethod(this, std::move(f), Qt::QueuedConnection); }

    const std::string db_;
    QLabel* line_;
    QProgressBar* progress_;
    QPushButton* button_;
    QWidget* list_ = nullptr;
    QScrollArea* scroll_;
    std::atomic<bool> cancel_{false};
    std::thread thread_;
};

}  // namespace offbeat
