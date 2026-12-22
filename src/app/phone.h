// Copies liked songs and playlists to a phone or USB stick, as <target>/Music/<Artist>/<Album>/<file> plus one
// .m3u8 per list. It only writes files of its own run and never changes the songs in the library.
#pragma once
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "core/types.h"

namespace offbeat {

struct SyncList {
    std::string name;
    std::vector<Track> tracks;
};

struct SyncPlan {
    struct File {
        std::string from, to;  // to: below Music/
        std::uintmax_t bytes = 0;
        std::string title;
    };
    std::vector<File> files;                                  // each song once
    std::vector<std::pair<std::string, std::string>> lists;  // file name below Music/, contents
};

struct SyncResult {
    int copied = 0, skipped = 0;  // skipped: already there with the same size
    int kept = 0;                 // not written: another file of that name is there, maybe the user's own
    bool cancelled = false;
    std::string error;            // empty when it went well
};

// Safe on FAT and MTP: no : ? * " < > | \ / or control characters, no trailing dots or spaces, at most 240 bytes.
std::string safe_name(std::string name);

// Songs whose file is gone since the last scan are left out.
SyncPlan plan_sync(const std::vector<SyncList>& lists);

// Any thread. Stops at the first failure and removes the half-written file.
SyncResult run_sync(const SyncPlan& plan, const std::string& target,
                    const std::function<void(int done, int total, const std::string& title)>& progress = {},
                    const std::atomic<bool>* cancel = nullptr);

// Plugged-in phones (gvfs MTP) and removable disks: label, folder.
std::vector<std::pair<QString, QString>> phone_targets();

class PhoneDialog : public QDialog {
    Q_OBJECT
public:
    // lists[0] is usually the liked songs; `checked` is the one ticked at the start, -1 for none.
    PhoneDialog(std::vector<SyncList> lists, int checked, const QString& last_target, QWidget* parent = nullptr);
    ~PhoneDialog() override;
    void set_target(const QString& folder);  // as if chosen under "Other folder…"
    QString target() const;
    void send();
    bool sending() const { return thread_.joinable() && !finished_; }
    void reject() override;  // cancels first while sending

signals:
    void sent(int copied);  // finished, well or not

private:
    template <class F>
    void post(F f) { QMetaObject::invokeMethod(this, std::move(f), Qt::QueuedConnection); }

    std::vector<SyncList> lists_;
    QComboBox* target_;
    QListWidget* choice_;
    QLabel* line_;
    QProgressBar* progress_;
    QPushButton *send_, *close_;
    int previous_ = 0;
    std::atomic<bool> cancel_{false};
    bool finished_ = false;
    std::thread thread_;
};

}  // namespace offbeat
