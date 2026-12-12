#include "ui/resultheader.h"
#include <QMouseEvent>
#include <QMenu>
#include <QPainter>
#include <QFontDatabase>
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
    setMouseTracking(true);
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
    if (!widths[2] || !widths[3]) {
        auto digits = font();
        digits.setFamily(QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
        const QFontMetrics metrics(digits);
        if (!widths[2])
            widths[2] = qMax(83, metrics.horizontalAdvance("1024.0 KiB") + 18);
        if (!widths[3])
            widths[3] = qMax(125, metrics.horizontalAdvance("2000-12-28 23:58") + 18);
    }
    const int remaining = viewport()->width() - widths[2] - widths[3];
    if (!widths[0])
        widths[0] =
            qMax(minimumSectionSize(), widths[1] ? remaining - widths[1] : remaining * 46 / 100);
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
void ResultHeader::paintSection(QPainter *p, const QRect &rect, int column) const {
    if (!rect.isValid() || !model())
        return;
    p->save();
    const auto pal = palette();
    p->fillRect(rect, pal.window());
    p->setPen(pal.mid().color());
    p->drawLine(rect.bottomLeft(), rect.bottomRight());
    const int x = rect.right(), y = rect.center().y();
    p->setPen(column == hoverDivider_ ? pal.link().color() : pal.mid().color());
    p->drawLine(x, y - 6, x, y + 6);
    const bool active = column == sortIndicatorSection();
    auto f = font();
    f.setBold(active);
    p->setFont(f);
    p->setPen(active ? pal.link().color() : pal.color(QPalette::Dark));
    const auto inner = rect.adjusted(8, 0, -8, -1);
    const auto title = model()->headerData(column, Qt::Horizontal).toString();
    p->drawText(inner, (column == 2 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter,
                p->fontMetrics().elidedText(title, Qt::ElideRight, qMax(0, inner.width())));
    p->restore();
}
void ResultHeader::resetWidths() {
    beforeEdit_.reset();
    preferred_.fill(0);
    applyWidths();
    emit widthsEdited({});
}
void ResultHeader::contextMenuEvent(QContextMenuEvent *e) {
    QMenu menu(this);
    menu.addAction("重置默认列宽", this, &ResultHeader::resetWidths);
    menu.exec(e->globalPos());
}
bool ResultHeader::viewportEvent(QEvent *event) {
    const auto type = event->type();
    if (type == QEvent::MouseMove || type == QEvent::Leave) {
        int next = -1;
        if (type == QEvent::MouseMove) {
            const int x = static_cast<QMouseEvent *>(event)->pos().x();
            for (int i = 0; i < count(); ++i)
                if (qAbs(sectionViewportPosition(i) + sectionSize(i) - 1 - x) <= 3)
                    next = i;
        }
        if (hoverDivider_ != next) {
            const int old = hoverDivider_;
            hoverDivider_ = next;
            if (old >= 0)
                updateSection(old);
            if (next >= 0)
                updateSection(next);
        }
    }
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
