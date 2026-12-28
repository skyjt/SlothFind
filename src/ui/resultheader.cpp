#include "ui/resultheader.h"
#include <QMouseEvent>
#include <QMenu>
#include <QPainter>
#include <QFontDatabase>
#include <QScopedValueRollback>

namespace sf {
namespace {
const QStringList fields{"name", "parent", "size", "modified"};
}
ResultHeader::ResultHeader(const QVariantMap &saved, QWidget *parent)
    : QHeaderView(Qt::Horizontal, parent) {
    setMinimumSectionSize(55);
    setSectionsMovable(true);
    setSectionResizeMode(QHeaderView::Interactive);
    setStretchLastSection(false);
    setCascadingSectionResizes(false);
    setMouseTracking(true);
    for (int i = 0; i < fields.size(); ++i) {
        bool ok = false;
        const int width = saved.value(fields[i]).toInt(&ok);
        if (ok && width >= minimumSectionSize() && width <= maximumSectionSize())
            preferred_[i] = width;
    }
    connect(this, &QHeaderView::sectionMoved, this, [this] {
        hoverDivider_ = -1;
        if (restoringOrder_ || count() != fields.size())
            return;
        QStringList order;
        for (int visual = 0; visual < count(); ++visual)
            order.append(fields.at(logicalIndex(visual)));
        emit orderEdited(order == fields ? QStringList{} : order);
    });
}
void ResultHeader::setModel(QAbstractItemModel *model) {
    QHeaderView::setModel(model);
    applyWidths();
}
void ResultHeader::restoreOrder(const QStringList &order) {
    // Keep widths and sorting keyed by the model's logical columns.
    if (count() != fields.size() || order.size() != fields.size())
        return;
    for (const auto &field : fields)
        if (!order.contains(field))
            return;
    QScopedValueRollback<bool> restoring(restoringOrder_, true);
    for (int visual = 0; visual < count(); ++visual) {
        const int from = visualIndex(fields.indexOf(order.at(visual)));
        if (from != visual)
            moveSection(from, visual);
    }
}
void ResultHeader::resetOrder() {
    restoreOrder(fields);
    emit orderEdited({});
}
ResultHeader::Widths ResultHeader::currentWidths() const {
    return {sectionSize(0), sectionSize(1), sectionSize(2), sectionSize(3)};
}
ResultHeader::Widths ResultHeader::normalWidths() const {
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
    if (!widths[0] && !widths[1]) {
        // Prefer readable names on narrow screens. With very large fonts
        // allow horizontal scrolling instead of leaving only an ellipsis.
        const auto fm = fontMetrics();
        const int minName = 39 + fm.horizontalAdvance("文件….docx");
        const int minParent = 16 + fm.horizontalAdvance("父目录");
        const int target = qMax(remaining * 46 / 100, qMin(185, remaining * 61 / 100));
        widths[0] = qMax(minName, qMin(target, remaining - minParent));
        widths[1] = qMax(minParent, remaining - widths[0]);
    } else if (!widths[0])
        widths[0] = qMax(minimumSectionSize(), remaining - widths[1]);
    if (!widths[1])
        widths[1] = qMax(minimumSectionSize(), remaining - widths[0]);
    return widths;
}
void ResultHeader::applyWidths() {
    if (count() != fields.size() || beforeEdit_ || applying_)
        return;
    QScopedValueRollback<bool> guard(applying_, true);
    const auto widths = normalWidths();
    for (int i = 0; i < count(); ++i) {
        const int width = qMax(widths[i], expanded_[i]);
        if (sectionSize(i) != width)
            resizeSection(i, width);
    }
}
void ResultHeader::expandForScroll(int nameWidth, int parentWidth) {
    if (beforeEdit_ || count() != fields.size())
        return;
    if (nameWidth > sectionSize(0))
        expanded_[0] = qMin(nameWidth, maximumSectionSize());
    if (parentWidth > sectionSize(1))
        expanded_[1] = qMin(parentWidth, maximumSectionSize());
    applyWidths();
}
void ResultHeader::restoreWidths() {
    if (!expanded_[0] && !expanded_[1])
        return;
    expanded_.fill(0);
    applyWidths();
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
    p->setPen(pal.midlight().color());
    p->drawLine(rect.bottomLeft(), rect.bottomRight());
    const int x = rect.right(), y = rect.center().y();
    p->setPen(column == hoverDivider_ ? pal.link().color() : pal.mid().color());
    if (x < viewport()->width() - 1 || column == hoverDivider_)
        p->drawLine(x, y - 5, x, y + 6);
    const bool active = column == sortIndicatorSection();
    auto labelFont = font();
    labelFont.setWeight(QFont::Medium);
    p->setFont(labelFont);
    p->setPen(active ? pal.link().color() : pal.text().color());
    auto inner = rect.adjusted(8, 0, -8, 0);
    auto title = model()->headerData(column, Qt::Horizontal).toString();
    // Keep the model's textual direction for accessibility. Draw a chevron
    // here so its stroke and baseline are consistent across CJK fonts.
    const bool arrow = active && (title.endsWith(" ↑") || title.endsWith(" ↓"));
    if (arrow) {
        const bool up = title.endsWith(" ↑");
        title.chop(2);
        const int offset = qMin(inner.width() - 5, p->fontMetrics().horizontalAdvance(title) + 10);
        const int cx = column == 2 ? inner.right() - 4 : inner.left() + offset;
        const int dy = up ? 2 : -2;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(QPen(pal.link(), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawPolyline(QPolygon() << QPoint(cx - 4, y + dy) << QPoint(cx, y - dy)
                                   << QPoint(cx + 4, y + dy));
        p->restore();
        inner.adjust(0, 0, -15, 0);
    }
    p->drawText(inner, (column == 2 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter,
                p->fontMetrics().elidedText(title, Qt::ElideRight, qMax(0, inner.width())));
    p->restore();
}
void ResultHeader::resetWidths() {
    beforeEdit_.reset();
    expanded_.fill(0);
    preferred_.fill(0);
    applyWidths();
    emit widthsEdited({});
}
void ResultHeader::contextMenuEvent(QContextMenuEvent *e) {
    QMenu menu(this);
    menu.addAction("重置默认列宽", this, &ResultHeader::resetWidths);
    menu.addAction("恢复默认列顺序", this, &ResultHeader::resetOrder);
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
    if (press && left && count() == fields.size())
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
    const auto before = *beforeEdit_;
    beforeEdit_.reset();
    if (widths == before) {
        applyWidths();
        return;
    }
    // Pin the layout, but never save a neighbouring column's temporary scroll width.
    preferred_ = normalWidths();
    QVariantMap saved;
    for (int i = 0; i < fields.size(); ++i) {
        if (widths[i] != before[i]) {
            preferred_[i] = widths[i];
            expanded_[i] = 0;
        }
        saved.insert(fields[i], preferred_[i]);
    }
    applyWidths();
    emit widthsEdited(saved);
}
} // namespace sf
