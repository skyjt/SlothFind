#include "ui/resultview.h"
#include <QFontDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTextBoundaryFinder>
#include <QTextLayout>

namespace sf {
namespace {
// Map normalized matches back to the displayed UTF-16 ranges, including e.g. ß → ss.
void markMatches(const QString &text, const QStringList &terms, bool exact,
                 const QTextCharFormat &style, QVector<QTextLayout::FormatRange> &out) {
    if (terms.isEmpty())
        return;
    auto keyFor = [exact](const QString &s) {
        return exact ? s.normalized(QString::NormalizationForm_C) : folded(s);
    };
    const QString key = keyFor(text);
    QVector<int> starts, ends;
    if (key != text &&
        (key.size() != text.size() || text != text.normalized(QString::NormalizationForm_C))) {
        QTextBoundaryFinder graphemes(QTextBoundaryFinder::Grapheme, text);
        int first = 0;
        for (int end = graphemes.toNextBoundary(); end >= 0; end = graphemes.toNextBoundary()) {
            const int length = keyFor(text.mid(first, end - first)).size();
            for (int k = 0; k < length; ++k) {
                starts.append(first);
                ends.append(end);
            }
            first = end;
        }
        if (starts.size() != key.size())
            return;
    }
    for (const auto &term : terms) {
        int offset = 0;
        while (!term.isEmpty() && (offset = key.indexOf(term, offset)) >= 0) {
            const int last = offset + term.size();
            const int start = starts.isEmpty() ? offset : starts[offset];
            const int end = ends.isEmpty() ? last : ends[last - 1];
            out.append({start, end - start, style});
            offset = last;
        }
    }
}
class RowDelegate final : public QStyledItemDelegate {
  public:
    explicit RowDelegate(ResultView *view)
        : QStyledItemDelegate(view), view_(view),
          fixed_(QFontDatabase::systemFont(QFontDatabase::FixedFont)) {}
    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const override {
        p->save();
        p->setClipRect(o.rect);
        const bool selected = o.state & QStyle::State_Selected;
        const bool dark = o.palette.base().color().lightness() < 128;
        if (selected)
            p->fillRect(o.rect, o.palette.highlight());
        else if (view_->hoveredRow() == idx.row())
            p->fillRect(o.rect, QColor(dark ? "#2b2d36" : "#f4f6fa"));
        auto area = o.rect.adjusted(8, 0, -8, 0);
        const int col = idx.column();
        if (col == 0) {
            if (selected)
                p->fillRect(o.rect.left(), o.rect.top(), 3, o.rect.height(), o.palette.link());
            const QIcon icon = qvariant_cast<QIcon>(idx.data(Qt::DecorationRole));
            icon.paint(p, QRect(area.left(), area.center().y() - 7, 16, 16));
            area.adjust(23, 0, 0, 0);
        }
        QFont f = o.font;
        if (col >= 2)
            f.setFamily(fixed_.family());
        if (selected && col == 0)
            f.setBold(true);
        p->setFont(f);
        p->setPen(selected   ? o.palette.highlightedText().color()
                  : col == 0 ? o.palette.text().color()
                             : o.palette.color(QPalette::Dark));
        const auto shown = p->fontMetrics().elidedText(
            idx.data().toString(), col == 1 ? Qt::ElideMiddle : Qt::ElideRight, qMax(0, area.width()));
        QVector<QTextLayout::FormatRange> ranges;
        if (col == 0 && (!view_->terms(false).isEmpty() || !view_->terms(true).isEmpty())) {
            QTextCharFormat emphasis;
            emphasis.setFontWeight(QFont::Bold);
            emphasis.setForeground(o.palette.link());
            if (!selected)
                emphasis.setBackground(QColor(dark ? "#313b60" : "#eef2ff"));
            markMatches(shown, view_->terms(false), false, emphasis, ranges);
            markMatches(shown, view_->terms(true), true, emphasis, ranges);
        }
        if (ranges.isEmpty()) {
            p->drawText(area,
                        (col == 2 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter |
                            Qt::TextSingleLine,
                        shown);
        } else {
            p->save();
            p->setClipRect(area, Qt::IntersectClip);
            QTextLayout lineLayout(shown, f);
            lineLayout.setFormats(ranges);
            lineLayout.beginLayout();
            const auto line = lineLayout.createLine();
            lineLayout.endLayout();
            if (line.isValid())
                lineLayout.draw(p, QPointF(area.x(), area.y() + (area.height() - line.height()) / 2));
            p->restore();
        }
        if (!selected) {
            p->setPen(o.palette.midlight().color());
            p->drawLine(o.rect.bottomLeft(), o.rect.bottomRight());
        }
        p->restore();
    }

  private:
    ResultView *view_;
    QFont fixed_;
};
} // namespace
ResultView::ResultView(QWidget *parent) : QTableView(parent) {
    viewport()->setMouseTracking(true);
    setDragEnabled(true);
    setDragDropMode(QAbstractItemView::DragOnly);
    setItemDelegate(new RowDelegate(this));
}
void ResultView::setHighlights(const QueryResult &r) {
    if (exact_ == r.exactLiterals && folded_ == r.literals)
        return;
    exact_ = r.exactLiterals;
    folded_ = r.literals;
    viewport()->update();
}
void ResultView::hoverRow(int row) {
    if (row == hover_)
        return;
    const int old = hover_;
    hover_ = row;
    for (int i : {old, row})
        if (i >= 0 && model() && i < model()->rowCount())
            viewport()->update(0, rowViewportPosition(i), viewport()->width(), rowHeight(i));
}
bool ResultView::viewportEvent(QEvent *e) {
    if (e->type() == QEvent::MouseMove)
        hoverRow(rowAt(static_cast<QMouseEvent *>(e)->pos().y()));
    if (e->type() == QEvent::Leave)
        hoverRow(-1);
    return QTableView::viewportEvent(e);
}
void ResultView::scrollContentsBy(int dx, int dy) {
    QTableView::scrollContentsBy(dx, dy);
    hoverRow(viewport()->underMouse() ? rowAt(viewport()->mapFromGlobal(QCursor::pos()).y()) : -1);
}
void ResultView::startDrag(Qt::DropActions) {
    emit dragFilesRequested();
}
} // namespace sf
