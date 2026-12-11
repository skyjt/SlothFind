#include "ui/resultheader.h"
#include <QMouseEvent>
#include <QScopedValueRollback>

namespace sf {
namespace {
constexpr std::array<const char *, 4> fields{"name", "parent", "size", "modified"};
}
ResultHeader::ResultHeader(const QVariantMap &saved, QWidget *parent)
    : QHeaderView(Qt::Horizontal, parent) {
    setMinimumSectionSize(55);
    setSectionResizeMode(QHeaderView::Interactive);
    setStretchLastSection(false);
    setCascadingSectionResizes(false);
    for (size_t i = 0; i < fields.size(); ++i) {
        bool ok = false;
        const int width = saved.value(fields[i]).toInt(&ok);
        if (ok && width >= minimumSectionSize() && width <= maximumSectionSize())
            preferred_[i] = width;
    }
}
void ResultHeader::setModel(QAbstractItemModel *model) {
    QHeaderView::setModel(model);
    applyWidths();
}
ResultHeader::Widths ResultHeader::currentWidths() const {
    return {sectionSize(0), sectionSize(1), sectionSize(2), sectionSize(3)};
}
void ResultHeader::applyWidths() {
    if (count() != int(fields.size()) || beforeEdit_ || applying_)
        return;
    QScopedValueRollback<bool> guard(applying_, true);
    auto widths = preferred_;
    if (!widths[2])
        widths[2] = 83;
    if (!widths[3])
        widths[3] = qMax(125, fontMetrics().horizontalAdvance("2000-12-28 23:58") + 14);
    const int remaining = viewport()->width() - widths[2] - widths[3];
    if (!widths[0])
        widths[0] = qMax(minimumSectionSize(), widths[1] ? remaining - widths[1] : remaining / 2);
    if (!widths[1])
        widths[1] = qMax(minimumSectionSize(), remaining - widths[0]);
    for (int i = 0; i < count(); ++i)
        if (sectionSize(i) != widths[i])
            resizeSection(i, widths[i]);
}
void ResultHeader::resizeEvent(QResizeEvent *event) {
    QHeaderView::resizeEvent(event);
    applyWidths();
}
bool ResultHeader::viewportEvent(QEvent *event) {
    const auto type = event->type();
    const bool press = type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick;
    const bool release = type == QEvent::MouseButtonRelease;
    const bool left =
        (press || release) && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton;
    if (press && left && count() == int(fields.size()))
        beforeEdit_ = currentWidths();
    const bool handled = QHeaderView::viewportEvent(event);
    if ((release && left) || type == QEvent::UngrabMouse || type == QEvent::Hide)
        finishEdit();
    return handled;
}
void ResultHeader::finishEdit() {
    if (!beforeEdit_)
        return;
    const auto widths = currentWidths();
    const bool changed = widths != *beforeEdit_;
    beforeEdit_.reset();
    if (!changed) {
        applyWidths();
        return;
    }
    // Pin the whole layout on a deliberate edit, including the columns beside the dragged divider.
    preferred_ = widths;
    QVariantMap saved;
    for (size_t i = 0; i < fields.size(); ++i)
        saved.insert(fields[i], widths[i]);
    emit widthsEdited(saved);
}
} // namespace sf
