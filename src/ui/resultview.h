#pragma once
#include "core/query.h"
#include <QTableView>

namespace sf {
class ResultModel;
class ResultView final : public QTableView {
    Q_OBJECT
  public:
    explicit ResultView(QWidget *parent = nullptr);
    void replaceLiveRows(ResultModel &model, Snapshot data, QVector<int> rows, const Search &order);
    void setHighlights(const QueryResult &query);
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
    void scrollContentsBy(int dx, int dy) override;
    void startDrag(Qt::DropActions) override;

  private:
    void hoverRow(int row);
    int hover_ = -1;
    QStringList exact_, folded_;
};
} // namespace sf
