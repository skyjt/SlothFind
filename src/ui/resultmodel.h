#pragma once
#include "core/query.h"
#include <QAbstractTableModel>
#include <QTimer>
namespace sf {
QString displaySize(qint64 bytes);
class ResultModel : public QAbstractTableModel {
  public:
    explicit ResultModel(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override {
        return parent.isValid() ? 0 : 4;
    }
    void withhold(const QSet<QByteArray> &paths, const QSet<QByteArray> &attributes = {});
    bool checkingAttributes() const { return !deferred_.isEmpty(); }
    void finishAttributeCheck(const QSet<QByteArray> &verified);
    const QSet<QByteArray> &withheld() const { return withheld_; }
    Qt::ItemFlags flags(const QModelIndex &index) const override {
        if (index.isValid() && !withheld_.isEmpty() &&
            underChangedTree(data_->entries[rows_.at(index.row())].path(), withheld_))
            return Qt::NoItemFlags;
        const auto flags = QAbstractTableModel::flags(index);
        return index.isValid() ? flags | Qt::ItemIsDragEnabled : flags;
    }
    QVariant data(const QModelIndex &idx, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    void setDark(bool value) {
        dark_ = value;
        emit headerDataChanged(Qt::Horizontal, sortColumn_, sortColumn_);
        if (rowCount() > 0)
            emit dataChanged(index(0, 0), index(rowCount() - 1, 0), {Qt::DecorationRole});
    }
    void replace(Snapshot data, QVector<int> rows);
    bool referencesRows(const QVector<int> &rows) const;
    // The worker verified the same paths in the same order. No referenced
    // row may have been replaced by a different file at that path.
    void adopt(Snapshot data, QVector<int> rows);
    void showSort(int column, bool descending);
    void reorder(QVector<int> rows);
    Snapshot snapshot() const { return data_; }
    bool shows(const Snapshot &data) const {
        return data && data_ == data;
    }
    const QVector<int> &rows() const {
        return rows_;
    }
    int entryIndex(int row) const {
        return rows_.value(row, -1);
    }

  private:
    QPair<int, int> visibleRows() const;
    void refreshRow(int row);
    void refreshPaths(const QSet<QByteArray> &paths);
    void clearDeferred();
    bool dark_ = false;
    int sortColumn_ = 0;
    bool descending_ = false;
    QSet<QByteArray> withheld_;
    QSet<QByteArray> deferred_;
    QTimer concealTimer_;
    mutable bool readWhileDeferred_ = false;
    Snapshot data_;
    QVector<int> rows_;
};
} // namespace sf
