#include "app/phone.h"

#include <unistd.h>

#include <QBoxLayout>
#include <QDir>
#include <QFileDialog>
#include <QStorageInfo>
#include <QUrl>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

namespace fs = std::filesystem;

namespace offbeat {
namespace {

std::string lower(const std::string& s) { return QString::fromStdString(s).toLower().toStdString(); }  // FAT ignores case

// `name`, or "name (2).ext" and up when that is taken.
std::string free_name(const std::string& folder, const std::string& name, std::set<std::string>& taken) {
    std::string to = folder + name;
    const auto dot = name.rfind('.');
    for (int n = 2; !taken.insert(lower(to)).second; ++n) to = folder + name.substr(0, dot) + " (" + std::to_string(n) + ")" + (dot == std::string::npos ? "" : name.substr(dot));
    return to;
}

using Fill = std::function<void(const fs::path& to, std::error_code& ec)>;

// Written as to.part and then renamed, so that a broken copy never looks whole.
const std::string playlist_mark = "#EXTM3U\n# offbeat\n";

std::string put(const fs::path& to, bool& direct, const Fill& fill) {
    std::error_code ec, ignored;
    fs::create_directories(to.parent_path(), ec);
    if (ec) return "Cannot make the folder " + to.parent_path().string() + ": " + ec.message();
    if (!direct) {
        const fs::path part = to.string() + ".part";
        fill(part, ec);
        if (ec) {
            fs::remove(part, ignored);
            return "Cannot write " + to.string() + ": " + ec.message();
        }
        fs::rename(part, to, ec);
        if (!ec) return {};
        fs::remove(part, ignored);
        direct = true;  // gvfs MTP over FUSE may refuse renames: from now on straight to the final name
    }
    fill(to, ec);
    if (!ec) return {};
    if (!fs::is_directory(to, ignored)) fs::remove(to, ignored);
    return "Cannot write " + to.string() + ": " + ec.message();
}

// A playlist file starts with this, so the next run knows it may replace it.
bool ours(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string head(playlist_mark.size(), '\0');
    return in.read(head.data(), static_cast<std::streamsize>(head.size())) && head == playlist_mark;
}

QString songs(int n) { return n == 1 ? QObject::tr("1 song") : QObject::tr("%1 songs").arg(n); }

}  // namespace

std::string safe_name(std::string name) {
    for (char& c : name)
        if (static_cast<unsigned char>(c) < 32 || std::strchr(":?*\"<>|\\/", c)) c = '_';
    // File systems take 255 bytes a name; this leaves room for ".part" and " (2)", and keeps the extension.
    if (constexpr std::size_t kMax = 240; name.size() > kMax) {
        const auto dot = name.rfind('.');
        const std::string ext = dot != std::string::npos && name.size() - dot <= 16 ? name.substr(dot) : "";
        std::size_t cut = kMax - ext.size();
        while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0) == 0x80) --cut;  // not inside a UTF-8 character
        name = name.substr(0, cut) + ext;
    }
    while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
    return name.empty() ? "_" : name;
}

SyncPlan plan_sync(const std::vector<SyncList>& lists) {
    SyncPlan plan;
    std::map<std::string, std::string> place;  // of each song file
    std::set<std::string> taken;
    for (const SyncList& l : lists) {
        std::string text = playlist_mark;
        for (const Track& t : l.tracks) {
            auto it = place.find(t.path);
            if (it == place.end()) {
                std::error_code ec;
                const auto bytes = fs::file_size(t.path, ec);
                if (ec) continue;
                const std::string& artist = !t.album_artist.empty() ? t.album_artist : !t.artist.empty() ? t.artist : "Unknown artist";
                const std::string folder = safe_name(artist) + '/' + safe_name(t.album.empty() ? "Unknown album" : t.album) + '/';
                it = place.emplace(t.path, free_name(folder, safe_name(fs::path(t.path).filename()), taken)).first;
                plan.files.push_back({t.path, it->second, bytes, t.artist.empty() ? t.title : t.title + " – " + t.artist});
            }
            std::string about = (t.artist.empty() ? "" : t.artist + " - ") + t.title;
            for (char& c : about)
                if (c == '\n' || c == '\r') c = ' ';
            text += "#EXTINF:" + std::to_string(static_cast<int>(t.duration + 0.5)) + ',' + about + '\n' + it->second + '\n';
        }
        plan.lists.emplace_back(free_name({}, safe_name(l.name) + ".m3u8", taken), std::move(text));
    }
    return plan;
}

SyncResult run_sync(const SyncPlan& plan, const std::string& target, const std::function<void(int, int, const std::string&)>& progress,
                    const std::atomic<bool>* cancel) {
    SyncResult r;
    const fs::path music = fs::path(target) / "Music";
    const auto there = [&](const SyncPlan::File& f) {
        std::error_code ec;
        const auto bytes = fs::file_size(music / f.to, ec);
        return !ec && bytes == f.bytes;
    };
    // Anything else of that name may be the user's own file, so it is never replaced.
    const auto taken = [&](const fs::path& to) {
        std::error_code ec;
        return fs::exists(to, ec) || ec;
    };
    // A song in this folder could be overwritten by another one with the same place.
    std::error_code ec;
    const std::string inside = (fs::weakly_canonical(target, ec) / "").string();
    std::uintmax_t need = 0;
    for (const SyncPlan::File& f : plan.files) {
        if ((fs::weakly_canonical(f.from, ec) / "").string().starts_with(inside)) {
            r.error = "This folder holds songs of your library. Choose another one.";
            return r;
        }
        if (!there(f)) need += f.bytes;
    }
    const QStorageInfo disk(QString::fromStdString(target));
    if (disk.isValid() && disk.bytesTotal() > 0 && disk.bytesAvailable() >= 0 && need > static_cast<std::uintmax_t>(disk.bytesAvailable())) {
        r.error = "Not enough space: the songs need " + std::to_string(need >> 20) + " MB and " + std::to_string(disk.bytesAvailable() >> 20) + " MB are free.";
        return r;
    }
    bool direct = false;
    const int total = static_cast<int>(plan.files.size());
    for (int i = 0; i < total; ++i) {
        if (cancel && *cancel) {
            r.cancelled = true;
            return r;
        }
        const SyncPlan::File& f = plan.files[i];
        if (progress) progress(i, total, f.title);
        if (there(f)) {
            ++r.skipped;
            continue;
        }
        if (taken(music / f.to)) {
            ++r.kept;
            continue;
        }
        r.error = put(music / f.to, direct, [&](const fs::path& to, std::error_code& ec) { fs::copy_file(f.from, to, fs::copy_options::overwrite_existing, ec); });
        if (!r.error.empty()) return r;
        ++r.copied;
    }
    if (progress) progress(total, total, {});
    for (const auto& [name, text] : plan.lists) {
        if (taken(music / name) && !ours(music / name)) {
            ++r.kept;
            continue;
        }
        r.error = put(music / name, direct, [&](const fs::path& to, std::error_code& ec) {
            std::ofstream out(to, std::ios::binary | std::ios::trunc);
            out << text;
            out.close();
            if (!out) ec = std::error_code(errno ? errno : EIO, std::generic_category());
        });
        if (!r.error.empty()) return r;
    }
    return r;
}

std::vector<std::pair<QString, QString>> phone_targets() {
    std::vector<std::pair<QString, QString>> found;
    // An Android phone shows up as mtp:host=<name>, with a folder for each storage inside.
    const QDir gvfs(QString("/run/user/%1/gvfs").arg(getuid()));
    for (const QFileInfo& phone : gvfs.entryInfoList({"mtp:*"}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString name = QUrl::fromPercentEncoding(phone.fileName().section("host=", 1).toUtf8()).replace('_', ' ');
        for (const QFileInfo& storage : QDir(phone.filePath()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
            found.emplace_back(storage.fileName() + " – " + name, storage.filePath());
    }
    const QString user = "/run/media/" + qEnvironmentVariable("USER") + '/';
    for (const QStorageInfo& disk : QStorageInfo::mountedVolumes())
        if (disk.isValid() && disk.isReady() && !disk.isReadOnly() && (disk.rootPath().startsWith(user) || disk.rootPath().startsWith("/media/")))
            found.emplace_back(disk.displayName(), disk.rootPath());
    return found;
}

PhoneDialog::PhoneDialog(std::vector<SyncList> lists, int checked, const QString& last_target, QWidget* parent) : QDialog(parent), lists_(std::move(lists)) {
    setWindowTitle(tr("Send to phone"));
    resize(480, 460);
    auto* v = new QVBoxLayout(this);
    v->setSpacing(10);
    v->addWidget(new QLabel(tr("Copy to")));
    target_ = new QComboBox;
    for (const auto& [name, folder] : phone_targets()) target_->addItem(name, folder);
    if (!last_target.isEmpty() && target_->findData(last_target) < 0 && QFileInfo(last_target).isDir()) target_->addItem(last_target, last_target);
    target_->addItem(tr("Other folder…"));
    target_->setCurrentIndex(std::max(0, target_->findData(last_target)));
    previous_ = target_->currentIndex();
    connect(target_, &QComboBox::activated, this, [this](int i) {
        if (!target_->itemData(i).isNull()) {
            previous_ = i;
            return;
        }
        const QString folder = QFileDialog::getExistingDirectory(this, tr("Copy to which folder?"));
        if (folder.isEmpty()) target_->setCurrentIndex(previous_);
        else set_target(folder);
    });
    v->addWidget(target_);
    auto* about = new QLabel(tr("Songs go into Music/Artist/Album, with a playlist file for each list. Songs already there are skipped."));
    about->setWordWrap(true);
    v->addWidget(about);
    choice_ = new QListWidget;
    for (std::size_t i = 0; i < lists_.size(); ++i) {
        auto* item = new QListWidgetItem(QString::fromStdString(lists_[i].name) + " · " + songs(static_cast<int>(lists_[i].tracks.size())), choice_);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(static_cast<int>(i) == checked ? Qt::Checked : Qt::Unchecked);
    }
    v->addWidget(choice_, 1);
    line_ = new QLabel;
    line_->setTextFormat(Qt::PlainText);
    line_->setWordWrap(true);
    v->addWidget(line_);
    progress_ = new QProgressBar;
    progress_->setTextVisible(false);
    progress_->setFixedHeight(4);
    progress_->hide();
    v->addWidget(progress_);
    auto* row = new QHBoxLayout;
    row->addStretch();
    send_ = new QPushButton(tr("Send"));
    send_->setDefault(true);
    close_ = new QPushButton(tr("Close"));
    row->addWidget(close_);
    row->addWidget(send_);
    v->addLayout(row);
    connect(send_, &QPushButton::clicked, this, &PhoneDialog::send);
    connect(close_, &QPushButton::clicked, this, &PhoneDialog::reject);
}

PhoneDialog::~PhoneDialog() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
}

void PhoneDialog::set_target(const QString& folder) {
    int i = target_->findData(folder);
    if (i < 0) target_->insertItem(i = target_->count() - 1, folder, folder);
    target_->setCurrentIndex(previous_ = i);
}

QString PhoneDialog::target() const { return target_->currentData().toString(); }

void PhoneDialog::reject() {
    if (!sending()) return QDialog::reject();
    cancel_ = true;
    close_->setEnabled(false);
    line_->setText(tr("Stopping after this song…"));
}

void PhoneDialog::send() {
    if (sending()) return;
    const QString to = target();
    std::vector<SyncList> chosen;
    for (int i = 0; i < choice_->count(); ++i)
        if (choice_->item(i)->checkState() == Qt::Checked) chosen.push_back(lists_[i]);
    if (to.isEmpty()) return line_->setText(tr("Choose where to copy to."));
    if (chosen.empty()) return line_->setText(tr("Tick at least one list."));
    cancel_ = false;
    for (QWidget* w : std::initializer_list<QWidget*>{send_, target_, choice_}) w->setEnabled(false);
    close_->setText(tr("Cancel"));
    line_->setText(tr("Getting ready…"));
    progress_->setRange(0, 0);
    progress_->show();
    thread_ = std::thread([this, chosen = std::move(chosen), to = to.toStdString()] {
        const SyncResult r = run_sync(plan_sync(chosen), to, [this](int done, int total, const std::string& title) {
            post([this, done, total, title = QString::fromStdString(title)] {
                progress_->setRange(0, total);
                progress_->setValue(done);
                line_->setText(done < total ? tr("Copying %1 of %2: %3").arg(done + 1).arg(total).arg(title) : tr("Writing the playlists…"));
            });
        }, &cancel_);
        post([this, r] {
            thread_.join();
            for (QWidget* w : std::initializer_list<QWidget*>{send_, target_, choice_, close_}) w->setEnabled(true);
            close_->setText(tr("Close"));
            progress_->hide();
            if (!r.error.empty()) line_->setText(tr("Stopped after %1 copied: %2").arg(songs(r.copied), QString::fromStdString(r.error)));
            else if (r.cancelled) line_->setText(tr("Cancelled after %1 copied. No playlist files were written.").arg(songs(r.copied)));
            else line_->setText(tr("Done: %1 copied, %2 already there. Eject the phone or disk before you unplug it.").arg(songs(r.copied), QString::number(r.skipped))
                                   + (r.kept ? tr(" %1 left alone: a different file of yours has that name.").arg(r.kept) : QString()));
            emit sent(r.copied);
        });
    });
}

}  // namespace offbeat
