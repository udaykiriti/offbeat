// Song tables and card rows: models, painting and views. No widget per row.
#pragma once
#include <QAbstractListModel>
#include <QAbstractTableModel>
#include <QListView>
#include <QTableView>
#include <unordered_set>
#include <vector>

#include "app/catalog.h"
#include "app/covers.h"

namespace offbeat {

QString qs(const std::string& s);
QString minutes(double seconds);                // 3:07
QString artist_of(const Track& t);              // "Unknown artist" when the tag is missing

struct Shared {  // what every list needs to draw itself
    const Catalog& catalog;
    Covers& covers;
    std::unordered_set<TrackId> liked;
    TrackId current = 0;
    bool playing = false;
};

class TrackModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { title, album, why, like, time, columns };
    TrackModel(Shared& shared, QObject* parent) : QAbstractTableModel(parent), shared_(shared) {}

    void set(std::vector<TrackId> tracks, std::vector<QString> reasons = {});
    const std::vector<TrackId>& tracks() const { return tracks_; }
    bool movable = false;

    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(tracks_.size()); }
    int columnCount(const QModelIndex& = {}) const override { return columns; }
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    Qt::DropActions supportedDropActions() const override { return Qt::MoveAction; }
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QModelIndexList& indexes) const override;
    bool dropMimeData(const QMimeData* data, Qt::DropAction action, int row, int column, const QModelIndex& parent) override;

signals:
    void move_requested(std::vector<int> rows, int before);  // the owner of the order does it

private:
    Shared& shared_;
    std::vector<TrackId> tracks_;
    std::vector<QString> reasons_;
};

// The order after rows (ascending) have been moved in front of `before`.
std::vector<int> moved_order(int count, const std::vector<int>& rows, int before);

class TrackTable : public QTableView {
    Q_OBJECT
public:
    TrackTable(Shared& shared, QWidget* parent = nullptr);
    void show_tracks(std::vector<TrackId> tracks, std::vector<QString> reasons = {});  // keeps the place if little changed
    void set_movable(bool on);
    TrackModel& songs() { return *model_; }
    std::vector<int> selected_rows() const;

signals:
    void play_requested(int row);
    void like_requested(offbeat::TrackId track);
    void menu_requested(const QPoint& global);
    void remove_requested();

protected:
    void keyPressEvent(QKeyEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;

private:
    void size_columns();
    Shared& shared_;
    TrackModel* model_;
};

struct Card {
    QString title, line, reason;
    std::vector<TrackId> covers;  // one, or four for a collage
    bool round = false;           // an artist
    std::vector<TrackId> tracks;  // what it plays
    QString key;                  // for the owner
};

class CardModel : public QAbstractListModel {
public:
    using QAbstractListModel::QAbstractListModel;
    void set(std::vector<Card> cards) {
        beginResetModel();
        cards_ = std::move(cards);
        endResetModel();
    }
    const Card& card(int row) const { return cards_[static_cast<std::size_t>(row)]; }
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : static_cast<int>(cards_.size()); }
    QVariant data(const QModelIndex& index, int role) const override;

private:
    std::vector<Card> cards_;
};

// A grid, or one row that scrolls sideways.
class CardView : public QListView {
    Q_OBJECT
public:
    CardView(Shared& shared, bool one_row, bool reasons, QWidget* parent = nullptr);
    void show_cards(std::vector<Card> cards);
    const Card& card(int row) const { return model_->card(row); }

signals:
    void opened(int row);
    void play_requested(int row);

protected:
    void wheelEvent(QWheelEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

private:
    void fit();
    CardModel* model_;
    bool one_row_;
    QSize item_;
};

}  // namespace offbeat
