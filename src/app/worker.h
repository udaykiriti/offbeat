// Background work: scanning, analysis and preparing snapshots. Each thread has its own Library.
#pragma once
#include <QObject>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app/catalog.h"
#include "library/library.h"

namespace offbeat {

class Worker : public QObject {
    Q_OBJECT
public:
    explicit Worker(std::string db);
    ~Worker() override;

    void scan(std::vector<std::string> folders);  // then analyses what is new
    void refresh();                               // a new snapshot, after plays or likes

signals:  // all in the GUI thread
    void scanning(int done, int total);
    void scanned(const ScanResult& result);
    void analysing(int done, int total);          // done == total: finished
    void ready(const std::shared_ptr<const Snapshot>& snapshot);
    void failed(const QString& message);

private:
    void run();
    void analyse_all(Library& lib);
    void stop_analysis();
    template <class F>
    void post(F f) { QMetaObject::invokeMethod(this, std::move(f), Qt::QueuedConnection); }

    const std::string db_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool scan_ = false, refresh_ = false, analyse_ = true;
    std::vector<std::string> folders_;
    std::atomic<bool> quit_ = false, cancel_scan_ = false, cancel_analysis_ = false;

    std::vector<Track> todo_, strips_;  // read-only while the analysts run
    std::atomic<std::size_t> taken_ = 0, done_ = 0, strips_taken_ = 0;
    std::vector<std::thread> analysts_;
    std::thread thread_;
};

std::shared_ptr<const Snapshot> make_snapshot(const Library& lib, std::int64_t now);
void group_library(Snapshot& s);  // albums and artists of s.tracks; s.index must be filled

}  // namespace offbeat
