#pragma once
#include <QHeaderView>
#include <QStringList>
#include <QVariantMap>
#include <array>
#include <optional>

namespace sf {
class ResultHeader final : public QHeaderView {
    Q_OBJECT
  public:
    explicit ResultHeader(const QVariantMap &saved, QWidget *parent);
    void setModel(QAbstractItemModel *model) override;
    void restoreOrder(const QStringList &order);
    void resetOrder();
    void expandForScroll(int nameWidth, int parentWidth);
    void restoreWidths();
    void resetWidths();
  signals:
    void widthsEdited(const QVariantMap &widths);
    void orderEdited(const QStringList &order);

  protected:
    bool viewportEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void paintSection(QPainter *painter, const QRect &rect, int column) const override;
    void contextMenuEvent(QContextMenuEvent *event) override;

  private:
    using Widths = std::array<int, 4>;
    Widths currentWidths() const;
    Widths normalWidths() const;
    void applyWidths();
    void finishEdit();
    Widths preferred_{};
    Widths expanded_{};
    std::optional<Widths> beforeEdit_;
    bool applying_ = false;
    bool restoringOrder_ = false;
    int hoverDivider_ = -1;
};
} // namespace sf
