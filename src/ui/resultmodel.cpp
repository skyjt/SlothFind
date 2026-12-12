#include "ui/resultmodel.h"
#include "ui/icons.h"
#include <QColor>
#include <QDateTime>
#include <QLocale>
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
int ResultModel::rowCount(const QModelIndex &p) const {
    return p.isValid() ? 0 : rows_.size();
}
void ResultModel::withhold(const QSet<QByteArray> &paths) {
    withheld_.unite(paths);
    if (rowCount())
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
}
void ResultModel::replace(Snapshot d, QVector<int> rows) {
    beginResetModel();
    if (d != data_)
        withheld_.clear();
    data_ = std::move(d);
    rows_ = std::move(rows);
    endResetModel();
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
        return QStringLiteral("点击按%1排序，再点反向。拖动右边界调整列宽。").arg(headers.value(i));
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
    if (!withheld_.isEmpty() && underChangedTree(e.path(), withheld_))
        return {};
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
    case 3: {
        const auto time = QDateTime::fromSecsSinceEpoch(e.modified);
        // Qt's ISO formatter avoids interpreting a date pattern for every painted row.
        auto stamp = time.toString(Qt::ISODate);
        if (stamp.size() < 16)
            return time.toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        stamp.truncate(16);
        stamp[10] = ' ';
        return stamp;
    }
    default:
        return {};
    }
}
} // namespace sf
