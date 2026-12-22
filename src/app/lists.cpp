#include "app/lists.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDataStream>
#include <QHeaderView>
#include <QIODevice>
#include <QMimeData>
#include <QPainter>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <algorithm>
#include <cmath>

namespace offbeat {
namespace {

constexpr const char* kRowsMime = "application/x-offbeat-rows";
constexpr int kRowHeight = 58, kPad = 12;

QFont sized(const QFont& base, double factor, int weight = QFont::Normal) {
    QFont f = base;
    f.setPointSizeF(base.pointSizeF() * factor);
    f.setWeight(static_cast<QFont::Weight>(weight));
    return f;
}

void text(QPainter* p, const QRect& r, const QString& s, const QFont& f, const QColor& c, int flags = Qt::AlignLeft | Qt::AlignVCenter) {
    p->setFont(f);
    p->setPen(c);
    p->drawText(r, flags | Qt::TextSingleLine, p->fontMetrics().elidedText(s, Qt::ElideRight, r.width()));
}

class TrackDelegate : public QStyledItemDelegate {
public:
    TrackDelegate(Shared& shared, QTableView* view) : QStyledItemDelegate(view), shared_(shared), view_(view) {}

    void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override {
        const auto& model = *static_cast<const TrackModel*>(i.model());
        const TrackId id = model.tracks()[static_cast<std::size_t>(i.row())];
        const Track* t = shared_.catalog.find(id);
        const QPoint mouse = view_->viewport()->mapFromGlobal(QCursor::pos());
        const bool hovered = view_->viewport()->underMouse() && mouse.y() >= o.rect.top() && mouse.y() <= o.rect.bottom();
        const bool selected = o.state & QStyle::State_Selected, current = id == shared_.current;
        if (selected || hovered) p->fillRect(o.rect, selected ? colour::line : colour::hover);
        if (view_->hasFocus() && i.row() == view_->currentIndex().row()) {  // a ring around the whole row, in the accent
            p->setPen(colour::accent);
            p->drawLine(o.rect.topLeft(), o.rect.topRight());
            p->drawLine(o.rect.bottomLeft(), o.rect.bottomRight());
            const auto* header = view_->horizontalHeader();
            if (header->visualIndex(i.column()) == 0) p->drawLine(o.rect.topLeft(), o.rect.bottomLeft());
            int last = header->count() - 1;
            while (last > 0 && header->isSectionHidden(header->logicalIndex(last))) --last;
            if (header->visualIndex(i.column()) == last) p->drawLine(o.rect.topRight(), o.rect.bottomRight());
        }
        if (!t) return;
        const QRect r = o.rect.adjusted(kPad, 0, -kPad, 0);
        const QFont small = sized(o.font, 0.92);
        switch (i.column()) {
        case TrackModel::title: {
            const int side = kRowHeight - 14;
            const QRect art(r.left(), r.top() + 7, side, side);
            Covers::draw(p, art, shared_.covers.get(*t, qRound(side * p->device()->devicePixelRatioF())), 5);
            if (current) {  // bars over the cover: playing now
                p->save();
                p->setRenderHint(QPainter::Antialiasing);
                p->setPen(Qt::NoPen);
                p->setBrush(QColor(0, 0, 0, 150));
                p->drawRoundedRect(art, 5, 5);
                p->setBrush(colour::accent);
                const int bars[] = {10, 18, 13};
                for (int b = 0; b < 3; ++b) {
                    const int h = shared_.playing ? bars[b] : 4;
                    p->drawRoundedRect(art.left() + side / 2 - 10 + b * 8, art.bottom() - 11 - h, 5, h, 2, 2);
                }
                p->restore();
            }
            const QRect words = r.adjusted(side + 14, 0, 0, 0);
            text(p, {words.left(), words.top() + 9, words.width(), 21}, qs(t->title), sized(o.font, 1.04, QFont::Medium),
                 current ? colour::accent : colour::text);
            text(p, {words.left(), words.top() + 30, words.width(), 19}, artist_of(*t), small, colour::dim);
            break;
        }
        case TrackModel::like:
            if (const bool liked = shared_.liked.contains(id); liked || hovered || selected)
                p->drawPixmap(r.center().x() - 8, r.center().y() - 8,
                              icon_pixmap(liked ? Icon::heart_full : Icon::heart, 18, liked ? colour::accent : colour::dim,
                                          p->device()->devicePixelRatioF()));
            break;
        case TrackModel::time: text(p, r, i.data().toString(), small, colour::dim, Qt::AlignRight | Qt::AlignVCenter); break;
        default: text(p, r, i.data().toString(), small, colour::dim); break;
        }
    }
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {100, kRowHeight}; }

private:
    Shared& shared_;
    QTableView* view_;
};

class CardDelegate : public QStyledItemDelegate {
public:
    CardDelegate(Shared& shared, QListView* view, int cover, QSize size)
        : QStyledItemDelegate(view), shared_(shared), cover_(cover), size_(size) {}

    static QRect play_button(const QRect& item, int cover) {
        return {item.left() + 10 + cover - 50, item.top() + 10 + cover - 50, 42, 42};
    }

    void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override {
        const Card& c = static_cast<const CardModel*>(i.model())->card(i.row());
        const bool hovered = o.state & QStyle::State_MouseOver, focused = o.state & QStyle::State_HasFocus;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRect box(o.rect.topLeft(), size_);
        p->setPen(focused ? QPen(colour::accent, 1.5) : QPen(Qt::NoPen));
        p->setBrush(hovered ? colour::hover : Qt::transparent);
        p->drawRoundedRect(QRectF(box).adjusted(1, 1, -1, -1), 12, 12);
        const QRect art(box.left() + 10, box.top() + 10, cover_, cover_);
        std::vector<const Track*> tracks;
        for (const TrackId t : c.covers)
            if (const Track* track = shared_.catalog.find(t)) tracks.push_back(track);
        Covers::draw(p, art, shared_.covers.collage(tracks, qRound(cover_ * p->device()->devicePixelRatioF())), c.round ? cover_ / 2.0 : 9);
        if (hovered || focused) {
            const QRect b = play_button(box, cover_);
            p->setPen(Qt::NoPen);
            p->setBrush(colour::accent);
            p->drawEllipse(b);
            p->drawPixmap(b.adjusted(10, 10, -10, -10), icon_pixmap(Icon::play, 22, colour::on_accent, p->device()->devicePixelRatioF()));
        }
        int y = art.bottom() + 10;
        const bool now = c.tracks.size() == 1 && c.tracks[0] == shared_.current;
        const int align = (c.round ? Qt::AlignHCenter : Qt::AlignLeft) | Qt::AlignVCenter;
        text(p, {art.left(), y, cover_, 21}, c.title, sized(o.font, 1.04, QFont::DemiBold), now ? colour::accent : colour::text, align);
        text(p, {art.left(), y += 21, cover_, 19}, c.line, sized(o.font, 0.92), colour::dim, align);
        if (!c.reason.isEmpty()) {  // up to two lines
            p->setFont(sized(o.font, 0.86));
            p->setPen(colour::dim);
            const QRect where(art.left(), y + 23, cover_, box.bottom() - y - 27);
            QString s = c.reason;
            while (p->fontMetrics().boundingRect(where, Qt::TextWordWrap, s).height() > where.height() && s.size() > 4) s = s.left(s.size() - 4).trimmed() + u'…';
            p->drawText(where, Qt::TextWordWrap, s);
        }
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return size_; }

private:
    Shared& shared_;
    int cover_;
    QSize size_;
};

}  // namespace

QString qs(const std::string& s) { return QString::fromStdString(s); }

QString minutes(double seconds) {
    const int s = std::max(0, static_cast<int>(seconds + 0.5));
    const QString tail = QString("%1").arg(s % 60, 2, 10, QChar('0'));
    if (s < 3600) return QString("%1:%2").arg(s / 60).arg(tail);
    return QString("%1:%2:%3").arg(s / 3600).arg(s / 60 % 60, 2, 10, QChar('0')).arg(tail);
}

QString artist_of(const Track& t) {
    return !t.artist.empty() ? qs(t.artist) : !t.album_artist.empty() ? qs(t.album_artist) : QObject::tr("Unknown artist");
}

// --- songs ---------------------------------------------------------------------------------------------------

void TrackModel::set(std::vector<TrackId> tracks, std::vector<QString> reasons) {
    beginResetModel();
    tracks_ = std::move(tracks);
    reasons_ = std::move(reasons);
    endResetModel();
}

QVariant TrackModel::data(const QModelIndex& i, int role) const {
    if (!i.isValid()) return {};
    const auto row = static_cast<std::size_t>(i.row());
    const Track* t = shared_.catalog.find(tracks_[row]);
    if (!t) return {};
    const QString reason = row < reasons_.size() ? reasons_[row] : QString();
    if (role == Qt::DisplayRole || role == Qt::ToolTipRole || role == Qt::AccessibleTextRole) {
        switch (i.column()) {
        case title: return role == Qt::DisplayRole ? qs(t->title) : qs(t->title) + " – " + artist_of(*t);
        case album: return qs(t->album);
        case why: return reason;
        case like: return role == Qt::DisplayRole ? QString() : shared_.liked.contains(t->id) ? tr("Liked") : tr("Like this song");
        case time: return minutes(t->duration);
        }
    }
    return {};
}

QVariant TrackModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal) return {};
    if (role == Qt::TextAlignmentRole) return static_cast<int>((section == time ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
    if (role != Qt::DisplayRole) return {};
    const QString names[] = {tr("Title"), tr("Album"), tr("Why this song"), {}, tr("Time")};
    return names[section];
}

Qt::ItemFlags TrackModel::flags(const QModelIndex& i) const {
    if (!i.isValid()) return movable ? Qt::ItemIsDropEnabled : Qt::NoItemFlags;  // drops land between rows
    return Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemNeverHasChildren | (movable ? Qt::ItemIsDragEnabled : Qt::NoItemFlags);
}

QStringList TrackModel::mimeTypes() const { return {kRowsMime}; }

QMimeData* TrackModel::mimeData(const QModelIndexList& indexes) const {
    QList<int> rows;
    for (const auto& i : indexes)
        if (!rows.contains(i.row())) rows.push_back(i.row());
    QByteArray bytes;
    QDataStream(&bytes, QIODevice::WriteOnly) << reinterpret_cast<quintptr>(this) << rows;
    auto* data = new QMimeData;
    data->setData(kRowsMime, bytes);
    return data;
}

bool TrackModel::dropMimeData(const QMimeData* data, Qt::DropAction, int row, int, const QModelIndex& parent) {
    if (!movable || !data->hasFormat(kRowsMime)) return false;
    quintptr from = 0;
    QList<int> rows;
    QDataStream(data->data(kRowsMime)) >> from >> rows;
    if (from != reinterpret_cast<quintptr>(this)) return false;  // rows of another table
    std::sort(rows.begin(), rows.end());
    if (row < 0) row = parent.isValid() ? parent.row() : rowCount();
    emit move_requested({rows.begin(), rows.end()}, row);
    return false;  // done: the view must not remove the old rows
}

std::vector<int> moved_order(int count, const std::vector<int>& rows, int before) {
    std::vector<int> order;
    const auto moving = [&](int i) { return std::find(rows.begin(), rows.end(), i) != rows.end(); };
    for (int i = 0; i <= count; ++i) {
        if (i == before) order.insert(order.end(), rows.begin(), rows.end());
        if (i < count && !moving(i)) order.push_back(i);
    }
    return order;
}

TrackTable::TrackTable(Shared& shared, QWidget* parent) : QTableView(parent), shared_(shared), model_(new TrackModel(shared, this)) {
    setModel(model_);
    setItemDelegate(new TrackDelegate(shared, this));
    setSelectionBehavior(SelectRows);
    setSelectionMode(ExtendedSelection);
    setEditTriggers(NoEditTriggers);
    setShowGrid(false);
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollMode(ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setMouseTracking(true);
    setTabKeyNavigation(false);
    setWordWrap(false);
    verticalHeader()->hide();
    verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    verticalHeader()->setDefaultSectionSize(kRowHeight);
    horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    horizontalHeader()->setHighlightSections(false);
    horizontalHeader()->setFixedHeight(34);
    setAccessibleName(tr("Songs"));
    connect(this, &QTableView::entered, viewport(), qOverload<>(&QWidget::update));
    connect(&shared.covers, &Covers::loaded, viewport(), qOverload<>(&QWidget::update));
    connect(this, &QTableView::doubleClicked, this, [this](const QModelIndex& i) {
        if (i.column() != TrackModel::like) emit play_requested(i.row());
    });
}

void TrackTable::show_tracks(std::vector<TrackId> tracks, std::vector<QString> reasons) {
    const int at = verticalScrollBar()->value(), row = currentIndex().row();
    const bool same = tracks == model_->tracks();
    const auto selected = same ? selected_rows() : std::vector<int>();
    model_->set(std::move(tracks), std::move(reasons));
    size_columns();
    if (same) {
        for (const int r : selected)
            selectionModel()->select(model_->index(r, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        if (row >= 0) selectionModel()->setCurrentIndex(model_->index(row, 0), QItemSelectionModel::NoUpdate);
    }
    verticalScrollBar()->setValue(at);
}

void TrackTable::set_movable(bool on) {
    model_->movable = on;
    setDragEnabled(on);
    setAcceptDrops(on);
    setDropIndicatorShown(on);
    setDragDropOverwriteMode(false);
    setDragDropMode(on ? InternalMove : NoDragDrop);
}

std::vector<int> TrackTable::selected_rows() const {
    std::vector<int> rows;
    for (const auto& i : selectionModel()->selectedRows()) rows.push_back(i.row());
    std::sort(rows.begin(), rows.end());
    return rows;
}

void TrackTable::size_columns() {
    bool reasons = false;
    for (int r = 0; r < std::min(model_->rowCount(), 50) && !reasons; ++r) reasons = !model_->index(r, TrackModel::why).data().toString().isEmpty();
    const int width = viewport()->width() - 44 - 74;
    const bool narrow = width < 520;
    setColumnHidden(TrackModel::why, !reasons);
    setColumnHidden(TrackModel::album, narrow);
    const int why = reasons ? width * (narrow ? 45 : 32) / 100 : 0, album = narrow ? 0 : width * (reasons ? 24 : 40) / 100;
    setColumnWidth(TrackModel::title, width - why - album);
    setColumnWidth(TrackModel::album, album);
    setColumnWidth(TrackModel::why, why);
    setColumnWidth(TrackModel::like, 44);
    setColumnWidth(TrackModel::time, 74);
}

void TrackTable::resizeEvent(QResizeEvent* e) {
    QTableView::resizeEvent(e);
    size_columns();
}

void TrackTable::mouseReleaseEvent(QMouseEvent* e) {
    QTableView::mouseReleaseEvent(e);
    const auto i = indexAt(e->position().toPoint());
    if (e->button() == Qt::LeftButton && i.isValid() && i.column() == TrackModel::like && e->modifiers() == Qt::NoModifier)
        emit like_requested(model_->tracks()[static_cast<std::size_t>(i.row())]);
}

void TrackTable::keyPressEvent(QKeyEvent* e) {
    const int row = currentIndex().row(), key = e->key();
    if ((key == Qt::Key_Return || key == Qt::Key_Enter) && row >= 0) return emit play_requested(row);
    if (key == Qt::Key_Delete && !selected_rows().empty()) return emit remove_requested();
    if (e->modifiers() == Qt::AltModifier && (key == Qt::Key_Up || key == Qt::Key_Down) && model_->movable && row >= 0) {
        const int to = row + (key == Qt::Key_Up ? -1 : 1);
        if (to < 0 || to >= model_->rowCount()) return;
        emit model_->move_requested({row}, key == Qt::Key_Up ? to : to + 1);
        return selectRow(to);
    }
    QTableView::keyPressEvent(e);
}

void TrackTable::contextMenuEvent(QContextMenuEvent* e) {
    const bool by_key = e->reason() == QContextMenuEvent::Keyboard;
    if (by_key ? selected_rows().empty() : !indexAt(e->pos()).isValid()) return;
    emit menu_requested(by_key ? viewport()->mapToGlobal(visualRect(currentIndex()).center()) : e->globalPos());
}

// --- cards ---------------------------------------------------------------------------------------------------

QVariant CardModel::data(const QModelIndex& i, int role) const {
    if (!i.isValid()) return {};
    const Card& c = card(i.row());
    if (role == Qt::DisplayRole) return c.title;
    if (role == Qt::ToolTipRole || role == Qt::AccessibleTextRole) {
        QStringList lines{c.title, c.line, c.reason};
        lines.removeAll(QString());
        return lines.join(role == Qt::ToolTipRole ? "\n" : ", ");
    }
    return {};
}

CardView::CardView(Shared& shared, bool one_row, bool reasons, QWidget* parent)
    : QListView(parent), model_(new CardModel(this)), one_row_(one_row) {
    const int cover = one_row ? 164 : 156;
    item_ = {cover + 20, cover + 10 + 10 + 21 + 19 + (reasons ? 42 : 10)};
    setModel(model_);
    setItemDelegate(new CardDelegate(shared, this, cover, item_));
    setFrameShape(NoFrame);
    setMouseTracking(true);
    setUniformItemSizes(true);
    setFlow(LeftToRight);
    setWrapping(!one_row);
    setResizeMode(Adjust);
    setMovement(Static);
    setSelectionMode(SingleSelection);
    setEditTriggers(NoEditTriggers);
    setVerticalScrollMode(ScrollPerPixel);
    setHorizontalScrollMode(ScrollPerPixel);
    setGridSize(item_ + QSize(8, one_row ? 0 : 10));
    viewport()->setCursor(Qt::PointingHandCursor);
    if (!one_row) setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);  // else Qt keeps room for it twice, and a column is lost
    if (one_row) {
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setFixedHeight(item_.height() + 12);
    }
    connect(&shared.covers, &Covers::loaded, viewport(), qOverload<>(&QWidget::update));
    connect(this, &QListView::activated, this, [this](const QModelIndex& i) {  // the Enter key
        if (!QApplication::mouseButtons()) emit opened(i.row());
    });
}

void CardView::show_cards(std::vector<Card> cards) {
    const int x = horizontalScrollBar()->value(), y = verticalScrollBar()->value();
    model_->set(std::move(cards));
    doItemsLayout();
    horizontalScrollBar()->setValue(x);
    verticalScrollBar()->setValue(y);
}

void CardView::resizeEvent(QResizeEvent* e) {
    QListView::resizeEvent(e);
    fit();
}

// Spreads the cards of a grid over the whole width.
void CardView::fit() {
    if (one_row_) return;
    const int width = viewport()->width() - 2, n = std::max(1, width / (item_.width() + 8));
    const QSize grid(width / n, item_.height() + 10);
    if (grid != gridSize()) setGridSize(grid);
}

void CardView::wheelEvent(QWheelEvent* e) {
    // Up and down belongs to the page around a single row.
    if (one_row_ && std::abs(e->angleDelta().y()) >= std::abs(e->angleDelta().x()) && !(e->modifiers() & Qt::ShiftModifier)) return e->ignore();
    QListView::wheelEvent(e);
}

void CardView::mouseReleaseEvent(QMouseEvent* e) {
    QListView::mouseReleaseEvent(e);
    const QPoint at = e->position().toPoint();
    const auto i = indexAt(at);
    if (e->button() != Qt::LeftButton || !i.isValid() || i != currentIndex()) return;
    if (CardDelegate::play_button({visualRect(i).topLeft(), item_}, item_.width() - 20).contains(at)) emit play_requested(i.row());
    else emit opened(i.row());
}

}  // namespace offbeat
