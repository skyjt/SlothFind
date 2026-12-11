#pragma once
#include <QHeaderView>
#include <QVariantMap>
#include <array>
#include <optional>

namespace sf {
class ResultHeader final : public QHeaderView {
    Q_OBJECT
  public:
    explicit ResultHeader(const QVariantMap &saved, QWidget *parent);
    void setModel(QAbstractItemModel *model) override;
  signals:
    void widthsEdited(const QVariantMap &widths);

  protected:
    bool viewportEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

  private:
    using Widths = std::array<int, 4>;
    Widths currentWidths() const;
    void applyWidths();
    void finishEdit();
    Widths preferred_{};
    std::optional<Widths> beforeEdit_;
    bool applying_ = false;
};
} // namespace sf
