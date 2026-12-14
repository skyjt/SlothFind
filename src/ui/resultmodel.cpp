#include "ui/resultmodel.h"
#include "ui/icons.h"
#include <QColor>
#include <QDateTime>
#include <QLocale>
#include <QTableView>
#include <algorithm>
namespace sf {
QString displaySize(qint64 bytes) {
    if (bytes < 0)
        return QStringLiteral("—");
    static const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
    double value = double(bytes);
    int unit = 0;
    while (value >= 1024 && unit < 6) {
        value /= 1024;
        ++unit;
    }
    return QString::number(value, 'f', unit ? 1 : 0) + ' ' + units[unit];
}
static QString displayTime(qint64 modified) {
    const auto time = QDateTime::fromSecsSinceEpoch(modified);
    // Qt's ISO formatter avoids interpreting a date pattern for every painted row.
    auto stamp = time.toString(Qt::ISODate);
    if (stamp.size() < 16)
        return time.toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    stamp.truncate(16);
    stamp[10] = ' ';
    return stamp;
}
ResultModel::ResultModel(QObject *parent) : QAbstractTableModel(parent) {
    // Bound the lifetime of the previous pixels even when the worker is
    // blocked. Repeated events must never restart this deadline.
    concealTimer_.setSingleShot(true);
    concealTimer_.setInterval(32);
    connect(&concealTimer_, &QTimer::timeout, this, [this] { finishAttributeCheck({}); });
}
int ResultModel::rowCount(const QModelIndex &p) const {
    return p.isValid() ? 0 : rows_.size();
}
QPair<int, int> ResultModel::visibleRows() const {
    // The desktop model belongs to its single table. Offscreen rows always
    // read the latest snapshot and restrictions through data() and flags().
    const auto *table = qobject_cast<QTableView *>(parent());
    if (!table || table->model() != this)
        return {0, rowCount()};
    if (!table->isVisible() || table->viewport()->height() <= 0)
        return {};
    const int first = table->rowAt(0);
    if (first < 0)
        return {};
    const int last = table->rowAt(table->viewport()->height() - 1);
    return {first, last < 0 ? rowCount() : qMin(last + 1, rowCount())};
}
void ResultModel::refreshRow(int row) {
    // Qt 5 repaints the full viewport for a multi-cell dataChanged range.
    for (int column = 0; column < columnCount(); ++column) {
        const auto cell = index(row, column);
        emit dataChanged(cell, cell);
    }
}
void ResultModel::refreshPaths(const QSet<QByteArray> &paths) {
    if (paths.isEmpty())
        return;
    const auto visible = visibleRows();
    for (int row = visible.first; row < visible.second; ++row)
        if (underChangedTree(data_->entries[rows_.at(row)].path(), paths))
            refreshRow(row);
}
void ResultModel::withhold(const QSet<QByteArray> &paths, const QSet<QByteArray> &attributes) {
    // Revoke data, flags and actions synchronously. For a possible touch or
    // chmod only, let the worker check access before painting an empty row.
    QSet<QByteArray> immediate;
    for (const auto &path : paths) {
        if (withheld_.contains(path)) {
            if (!attributes.contains(path) && deferred_.remove(path))
                immediate.insert(path); // A move/delete supersedes the check.
            continue;
        }
        withheld_.insert(path);
        if (attributes.contains(path))
            deferred_.insert(path);
        else
            immediate.insert(path);
    }
    if (deferred_.isEmpty())
        clearDeferred();
    else if (!concealTimer_.isActive())
        concealTimer_.start();
    refreshPaths(immediate);
}
void ResultModel::clearDeferred() {
    concealTimer_.stop();
    deferred_.clear();
    readWhileDeferred_ = false;
}
void ResultModel::finishAttributeCheck(const QSet<QByteArray> &verified) {
    if (deferred_.isEmpty())
        return;
    // The worker reopened these exact directories and checked their
    // identities and permissions. A scroll during the check may have
    // requested blank cells; restore those even if the results didn't change.
    const auto valid = deferred_ & verified;
    withheld_.subtract(valid);
    const auto repaint = readWhileDeferred_ ? deferred_ : deferred_ - valid;
    clearDeferred();
    refreshPaths(repaint);
}
void ResultModel::replace(Snapshot d, QVector<int> rows) {
    beginResetModel();
    clearDeferred();
    if (d != data_)
        withheld_.clear();
    data_ = std::move(d);
    rows_ = std::move(rows);
    endResetModel();
}
bool ResultModel::referencesRows(const QVector<int> &rows) const {
    if (rows.isEmpty())
        return false;
    // The selection may have changed while the worker was comparing snapshots.
    // Ranges can contain replaced rows even when their endpoints are stable.
    const auto *table = qobject_cast<QTableView *>(parent());
    if (!table || table->model() != this || !withheld_.isEmpty())
        return true;
    for (const auto &range : table->selectionModel()->selection()) {
        const auto it = std::lower_bound(rows.cbegin(), rows.cend(), range.top());
        if (it != rows.cend() && *it <= range.bottom())
            return true;
    }
    for (const auto &idx : persistentIndexList())
        if (std::binary_search(rows.cbegin(), rows.cend(), idx.row()))
            return true;
    return false;
}
void ResultModel::adopt(Snapshot data, QVector<int> rows) {
    Q_ASSERT(rows.size() == rowCount());
    clearDeferred();
    QSet<QByteArray> restored;
    if (data != data_)
        restored.swap(withheld_);
    const auto old = std::move(data_);
    const auto oldRows = std::move(rows_);
    data_ = std::move(data);
    rows_ = std::move(rows);
    const auto visible = visibleRows();
    for (int row = visible.first; row < visible.second; ++row) {
        const auto &before = old->entries[oldRows.at(row)];
        const auto &after = data_->entries[rows_.at(row)];
        if (!restored.isEmpty() && underChangedTree(after.path(), restored)) {
            refreshRow(row);
            continue;
        }
        if (before.size != after.size && displaySize(before.size) != displaySize(after.size))
            emit dataChanged(index(row, 2), index(row, 2), {Qt::DisplayRole});
        if (before.modified != after.modified && displayTime(before.modified) != displayTime(after.modified))
            emit dataChanged(index(row, 3), index(row, 3), {Qt::DisplayRole});
    }
}
void ResultModel::reorder(QVector<int> rows) {
    emit layoutAboutToBeChanged({}, VerticalSortHint);
    const auto old = persistentIndexList();
    QHash<int, int> positions;
    for (const auto &idx : old)
        positions.insert(rows_.at(idx.row()), -1);
    if (positions.size() == 1) {
        auto it = positions.begin();
        it.value() = rows.indexOf(it.key());
    }
    int remaining = positions.size() > 1 ? positions.size() : 0;
    for (int i = 0; remaining && i < rows.size(); ++i) {
        auto it = positions.find(rows.at(i));
        if (it != positions.end()) {
            it.value() = i;
            --remaining;
        }
    }
    QModelIndexList next;
    for (const auto &idx : old)
        next.append(index(positions.value(rows_.at(idx.row())), idx.column()));
    rows_ = std::move(rows);
    changePersistentIndexList(old, next);
    emit layoutChanged({}, VerticalSortHint);
}
void ResultModel::showSort(int column, bool descending) {
    const int old = sortColumn_;
    sortColumn_ = column;
    descending_ = descending;
    emit headerDataChanged(Qt::Horizontal, qMin(old, column), qMax(old, column));
}
QVariant ResultModel::headerData(int i, Qt::Orientation o, int role) const {
    static const QStringList headers = {"名称", "父目录", "大小", "修改时间"};
    if (o != Qt::Horizontal)
        return {};
    if (role == Qt::ToolTipRole)
        return QStringLiteral("点击按%1排序，再点反向。拖动标题换序，拖动右边界调整列宽。").arg(headers.value(i));
    if (role == Qt::AccessibleTextRole && i == sortColumn_)
        return headers.value(i) + (descending_ ? "，降序" : "，升序");
    if (role == Qt::ForegroundRole && i == sortColumn_)
        return QColor(dark_ ? "#9cb1ff" : "#3153c9");
    if (role != Qt::DisplayRole)
        return {};
    return i == sortColumn_ ? headers.value(i) + (descending_ ? " ↓" : " ↑") : headers.value(i);
}
QVariant ResultModel::data(const QModelIndex &idx, int role) const {
    if (!idx.isValid() || !data_ || idx.row() >= rows_.size())
        return {};
    const auto &e = data_->entries[rows_.at(idx.row())];
    if (!withheld_.isEmpty() && underChangedTree(e.path(), withheld_)) {
        if (role == Qt::DisplayRole && !deferred_.isEmpty())
            readWhileDeferred_ = true;
        return {};
    }
    if (role == Qt::ToolTipRole)
        return displayPath(e.path());
    if (role == Qt::TextAlignmentRole && idx.column() == 2)
        return int(Qt::AlignRight | Qt::AlignVCenter);
    if (role == Qt::DecorationRole && idx.column() == 0)
        return fileIcon(e, dark_);
    if (role != Qt::DisplayRole)
        return {};
    switch (idx.column()) {
    case 0:
        return e.name().toString();
    case 1:
        return e.parent();
    case 2:
        return displaySize(e.size);
    case 3:
        return displayTime(e.modified);
    default:
        return {};
    }
}
} // namespace sf
