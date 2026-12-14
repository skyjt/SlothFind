#pragma once
#include "core/query.h"
#include <QTableView>

namespace sf {
class ResultModel;
struct FileChanges;
class ResultView final : public QTableView {
    Q_OBJECT
  public:
    explicit ResultView(QWidget *parent = nullptr);
    void reorderRows(ResultModel &model, QVector<int> rows);
    static bool unchangedRows(const Catalog &old, const QVector<int> &oldRows, const Catalog &next,
                              const QVector<int> &rows, const FileChanges &changes, const Cancel &cancel,
                              QVector<int> *replacements = nullptr);
    static QVector<int> previousRows(const Catalog &old, const QVector<int> &oldRows, const Catalog &next,
                                     const QVector<int> &rows, const FileChanges &changes, const Cancel &cancel);
    void replaceLiveRows(ResultModel &model, Snapshot data, QVector<int> rows, const Search &order,
                         const FileChanges &changes, const QVector<int> &previous);
    void setHighlights(const QueryResult &query);
    void restoreScrollWidths();
    const QStringList &terms(bool exact) const {
        return exact ? exact_ : folded_;
    }
    int hoveredRow() const {
        return hover_;
    }
  signals:
    void dragFilesRequested();

  protected:
    bool viewportEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    void startDrag(Qt::DropActions) override;

  private:
    void hoverRow(int row);
    void expandClippedColumns();
    int hover_ = -1;
    int pointerY_ = -1;
    int wheelRemainder_ = 0;
    QStringList exact_, folded_;
};
} // namespace sf
