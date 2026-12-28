#include "ui/resultview.h"
#include "ui/resultheader.h"
#include "ui/resultmodel.h"
#include "core/liveindex.h"
#include <QApplication>
#include <QBitArray>
#include <QCache>
#include <QStaticText>
#include <QScrollBar>
#include <algorithm>
#include <QFontDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTextBoundaryFinder>
#include <QTextLayout>
#include <QWheelEvent>

namespace sf {
namespace {
constexpr int cellPadding = 8;
constexpr int nameIconSpace = 23;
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
          fixed_(QFontDatabase::systemFont(QFontDatabase::FixedFont)) {
        labels_[0].cache.setMaxCost(1); // Only reuse the adjacent parent label.
    }
    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const override {
        p->save();
        p->setClipRect(o.rect);
        const bool selected = o.state & QStyle::State_Selected;
        const bool dark = o.palette.base().color().lightness() < 128;
        if (selected)
            p->fillRect(o.rect, o.palette.highlight());
        else if (view_->hoveredRow() == idx.row())
            p->fillRect(o.rect, o.palette.alternateBase());
        // A stationary rule helps follow wide rows without alternating the
        // colors of everything below a newly inserted search result.
        if (!selected) {
            auto rule = o.palette.midlight().color();
            rule.setAlpha(120);
            p->setPen(rule);
            p->drawLine(o.rect.bottomLeft(), o.rect.bottomRight());
        }
        auto area = o.rect.adjusted(cellPadding, 0, -cellPadding, 0);
        const int col = idx.column();
        if (col == 0) {
            const QIcon icon = qvariant_cast<QIcon>(idx.data(Qt::DecorationRole));
            icon.paint(p, QRect(area.left(), area.center().y() - 7, 16, 16));
            area.adjust(nameIconSpace, 0, 0, 0);
        }
        QFont f = o.font;
        if (col >= 2)
            f.setFamily(fixed_.family());
        p->setFont(f);
        p->setPen(selected   ? o.palette.highlightedText().color()
                  : col == 0 ? o.palette.text().color()
                             : o.palette.color(QPalette::Dark));
        const auto text = idx.data().toString();
        if (col == 0)
            paintName(p, area, text, o, selected, dark);
        else
            labels_[col - 1].paint(p, area, text, col);
        p->restore();
    }

  private:
    // Always fetch current display data first. Never look up a label by row
    // number: rows can move or lose access between repaints.
    struct Label {
        QString shown;
        QStaticText layout;
        bool useLayout = false;
    };
    struct ColumnLabels {
        QCache<QString, Label> cache{256};
        QFont font;
        int width = -1, dpi = 0;
        qreal scale = 0;

        void paint(QPainter *p, const QRect &area, const QString &text, int column) {
            if (text.isEmpty() || area.isEmpty())
                return;
            if (width != area.width() || font != p->font() || dpi != p->device()->logicalDpiY() ||
                scale != p->device()->devicePixelRatioF()) {
                cache.clear();
                font = p->font();
                width = area.width();
                dpi = p->device()->logicalDpiY();
                scale = p->device()->devicePixelRatioF();
            }
            auto *label = cache.object(text);
            if (!label) {
                const auto mode = column == 1 ? (width < 200 ? Qt::ElideLeft : Qt::ElideMiddle)
                                              : Qt::ElideRight;
                label = new Label;
                label->shown = p->fontMetrics().elidedText(text, mode, width);
                // Qt 5 rounds text origins differently with fractional scaling.
                // Keep its ordinary clipping and alignment for paths and elided text.
                label->useLayout = column >= 2 && scale == int(scale) && label->shown == text;
                if (label->useLayout) {
                    label->layout.setTextFormat(Qt::PlainText);
                    label->layout.setText(text);
                    label->layout.prepare(QTransform(), font);
                }
                cache.insert(text, label);
            }
            const bool right = column == 2;
            if (!label->useLayout) {
                const auto align = right ? Qt::AlignRight : Qt::AlignLeft;
                p->drawText(area, align | Qt::AlignVCenter | Qt::TextSingleLine, label->shown);
                return;
            }
            const auto size = label->layout.size();
            p->drawStaticText(QPointF(area.x() + (right ? width - size.width() : 0),
                                      area.y() + (area.height() - size.height()) / 2), label->layout);
        }
    };
    mutable ColumnLabels labels_[3];

    void paintName(QPainter *p, const QRect &area, const QString &text,
                   const QStyleOptionViewItem &o, bool selected, bool dark) const {
        // Keep the suffix visible and use the same metrics for every state.
        const auto metrics = p->fontMetrics();
        const int width = qMax(0, area.width());
        auto shown = metrics.elidedText(text, Qt::ElideMiddle, width);
        if (shown != text) {
            const int dot = text.lastIndexOf('.');
            if (dot > 0 && !shown.endsWith(text.mid(dot))) {
                const auto suffix = text.mid(dot);
                const int room = width - metrics.horizontalAdvance(suffix);
                if (room >= metrics.horizontalAdvance("目…"))
                    shown = metrics.elidedText(text.left(dot), Qt::ElideRight, room) + suffix;
            }
        }
        QVector<QTextLayout::FormatRange> ranges;
        if (!view_->terms(false).isEmpty() || !view_->terms(true).isEmpty()) {
            QTextCharFormat emphasis;
            emphasis.setForeground(selected ? QColor(dark ? "#c1dafe" : "#2549b9")
                                            : o.palette.link().color());
            markMatches(shown, view_->terms(false), false, emphasis, ranges);
            markMatches(shown, view_->terms(true), true, emphasis, ranges);
        }
        if (ranges.isEmpty()) {
            p->drawText(area, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, shown);
        } else {
            p->save();
            p->setClipRect(area, Qt::IntersectClip);
            QTextLayout lineLayout(shown, p->font());
            lineLayout.beginLayout();
            const auto line = lineLayout.createLine();
            lineLayout.endLayout();
            if (line.isValid())
                lineLayout.draw(p, QPointF(area.x(), area.y() + (area.height() - line.height()) / 2), ranges);
            p->restore();
        }
    }

    ResultView *view_;
    QFont fixed_;
};
} // namespace
ResultView::ResultView(QWidget *parent) : QTableView(parent) {
    viewport()->setMouseTracking(true);
    setDragEnabled(true);
    setDragDropMode(QAbstractItemView::DragOnly);
    setItemDelegate(new RowDelegate(this));
    // Model resets can briefly put the scrollbar at zero before restoring
    // the old position. Resolve that transition before changing widths.
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (!value && !horizontalScrollBar()->value())
            restoreScrollWidths();
    }, Qt::QueuedConnection);
}
void ResultView::setHighlights(const QueryResult &r) {
    if (exact_ == r.exactLiterals && folded_ == r.literals)
        return;
    exact_ = r.exactLiterals;
    folded_ = r.literals;
    viewport()->update(columnViewportPosition(0), 0, columnWidth(0), viewport()->height());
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
void ResultView::endDragGesture() {
    dragOrigin_ = QModelIndex();
    pressedSelection_.clear();
    dragSubmitted_ = false;
}

bool ResultView::viewportEvent(QEvent *e) {
    if (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick) {
        endDragGesture();
        auto *mouse = static_cast<QMouseEvent *>(e);
        if (e->type() == QEvent::MouseButtonPress && mouse->button() == Qt::LeftButton) {
            const auto origin = indexAt(mouse->pos());
            if (origin.isValid() && (origin.flags() & Qt::ItemIsEnabled) &&
                (origin.flags() & Qt::ItemIsDragEnabled)) {
                ++dragSequence_;
                dragOrigin_ = origin;
                if (mouse->modifiers() == Qt::ControlModifier && selectionModel()->isSelected(origin))
                    pressedSelection_ = selectionModel()->selection();
            }
        }
    } else if (e->type() == QEvent::MouseButtonRelease) {
        const bool handled = QTableView::viewportEvent(e);
        endDragGesture();
        return handled;
    } else if (e->type() == QEvent::Hide || e->type() == QEvent::WindowDeactivate ||
               e->type() == QEvent::UngrabMouse) {
        endDragGesture();
    } else if (e->type() == QEvent::MouseMove && dragSubmitted_) {
        // startDrag returns before the worker finishes. Do not let subsequent
        // moves turn the same gesture into a rubber-band selection.
        if (static_cast<QMouseEvent *>(e)->buttons() & Qt::LeftButton)
            return true;
        endDragGesture();
    }
    if (e->type() == QEvent::MouseMove || e->type() == QEvent::Enter ||
        e->type() == QEvent::Wheel || e->type() == QEvent::Leave) {
        if (e->type() == QEvent::MouseMove)
            pointerY_ = static_cast<QMouseEvent *>(e)->pos().y();
        else if (e->type() == QEvent::Enter)
            pointerY_ = viewport()->mapFromGlobal(QCursor::pos()).y();
        else if (e->type() == QEvent::Wheel)
            pointerY_ = static_cast<QWheelEvent *>(e)->pos().y();
        else
            pointerY_ = -1;
        hoverRow(pointerY_ < 0 ? -1 : rowAt(pointerY_));
    }
    return QTableView::viewportEvent(e);
}
void ResultView::expandClippedColumns() {
    auto *header = qobject_cast<ResultHeader *>(horizontalHeader());
    const int first = rowAt(0);
    if (!header || first < 0)
        return;
    // The default header fills the viewport exactly. Measure only the rows
    // being read, without scanning the catalog or saving wider preferences.
    const auto metrics = fontMetrics();
    int nameWidth = columnWidth(0), parentWidth = columnWidth(1);
    const int count = model()->rowCount();
    for (int row = first; row < count && rowViewportPosition(row) < viewport()->height(); ++row) {
        const auto name = model()->index(row, 0).data().toString();
        const auto parent = model()->index(row, 1).data().toString();
        nameWidth = qMax(nameWidth, metrics.horizontalAdvance(name) + nameIconSpace + 2 * cellPadding);
        parentWidth = qMax(parentWidth, metrics.horizontalAdvance(parent) + 2 * cellPadding);
    }
    if (nameWidth > columnWidth(0) || parentWidth > columnWidth(1)) {
        header->expandForScroll(nameWidth, parentWidth);
        updateGeometries();
    }
}
void ResultView::restoreScrollWidths() {
    wheelRemainder_ = 0;
    if (auto *header = qobject_cast<ResultHeader *>(horizontalHeader()))
        header->restoreWidths();
}
void ResultView::wheelEvent(QWheelEvent *event) {
    if (!(event->modifiers() & Qt::ShiftModifier)) {
        wheelRemainder_ = 0;
        QTableView::wheelEvent(event);
        return;
    }
    // Some platforms already map Shift+wheel to the horizontal axis.
    const auto delta = [](QPoint d) { return qAbs(d.y()) >= qAbs(d.x()) ? d.y() : d.x(); };
    int pixels = delta(event->pixelDelta());
    if (pixels) {
        wheelRemainder_ = 0;
    } else {
        const int angle = delta(event->angleDelta());
        if (event->phase() == Qt::ScrollBegin || (angle < 0) != (wheelRemainder_ < 0))
            wheelRemainder_ = 0;
        const int step = QApplication::wheelScrollLines() * fontMetrics().height();
        const int units = angle * step + wheelRemainder_;
        pixels = units / 120;
        wheelRemainder_ = units % 120;
    }
    auto *bar = horizontalScrollBar();
    if (pixels < 0 && !bar->maximum())
        expandClippedColumns();
    else if (pixels > 0 && !bar->maximum())
        // Manually narrowed columns may still fit even after expansion.
        restoreScrollWidths();
    bar->setValue(bar->value() - pixels);
    event->accept();
}
void ResultView::scrollContentsBy(int dx, int dy) {
    QTableView::scrollContentsBy(dx, dy);
    // Avoid a synchronous X server pointer query for every scroll step.
    hoverRow(pointerY_ < 0 ? -1 : rowAt(pointerY_));
}
namespace {
bool sameSelectionTarget(const Entry &old, const Entry &next, const FileChanges &changes) {
    if (&old == &next)
        return true;
    if (!old.samePath(next))
        return false;
    const auto before = old.identity(), after = next.identity();
    if (changes.changedNames.isEmpty() && before == after)
        return true;
    const auto path = old.path();
    if (changes.changedNames.contains(path))
        return false;
    // Only a witnessed in-place update may change ctime and keep the old selection.
    return before == after || (!changes.rebuild && changes.paths.contains(path) &&
           before.device == after.device && before.inode == after.inode && before.mode == after.mode);
}

QByteArray owningRoot(const Catalog &view, const QByteArray &path) {
    QByteArray owner;
    for (auto it = view.rootIds.cbegin(); it != view.rootIds.cend(); ++it)
        if (it.key().size() > owner.size() && within(path, it.key()))
            owner = it.key();
    return owner;
}
// A move cookie is a hint, never proof of identity. Only transfer selection to
// a verified destination under the same configured root, never a queued action.
int movedEntry(const Catalog &old, const Entry &entry, const Catalog &next, const FileChanges &changes) {
    if (changes.rebuild || changes.moves.isEmpty())
        return -1;
    const auto path = entry.path();
    auto source = path;
    while (!changes.moves.contains(source)) {
        if (changes.changedNames.contains(source) || source.size() <= 1)
            return -1;
        source.truncate(qMax(1, source.lastIndexOf('/')));
    }
    const auto dest = changes.moves.value(source);
    const auto target = dest + path.mid(source.size());
    if (changes.ambiguous.contains(source) || changes.ambiguous.contains(dest) ||
        old.hardLinks.contains(path) || next.hardLinks.contains(target) ||
        (source != path && changes.changedNames.contains(target)))
        return -1;
    const int id = next.entries.indexOfPath(target);
    if (id < 0)
        return -1;
    const auto before = entry.identity(), after = next.entries[id].identity();
    if (before.device != after.device || before.inode != after.inode || before.mode != after.mode ||
        (source != path && !(before == after)))
        return -1;
    const auto root = owningRoot(old, path);
    if (root.isEmpty() || root != owningRoot(next, target))
        return -1;
    const auto a = old.rootIds.value(root), b = next.rootIds.value(root);
    return a.device == b.device && a.inode == b.inode ? id : -1;
}

void selectSpan(QItemSelection &out, const ResultModel &model, int first, int last) {
    out.select(model.index(first, 0), model.index(last, model.columnCount()-1));
}

template<typename IsSelected>
QItemSelection collectRanges(const ResultModel &model, IsSelected selected) {
    QItemSelection out;
    int first = -1;
    for (int i = 0; i < model.rowCount(); ++i) {
        if (selected(i)) {
            if (first < 0)
                first = i;
        } else if (first >= 0) {
            selectSpan(out, model, first, i-1);
            first = -1;
        }
    }
    if (first >= 0)
        selectSpan(out, model, first, model.rowCount()-1);
    return out;
}
} // namespace

void ResultView::reorderRows(ResultModel &model, QVector<int> rows) {
    const auto selection = selectionModel()->selection();
    if (selection.isEmpty()) {
        model.reorder(std::move(rows));
        return;
    }
    const bool all = selection.size() == 1 && selection.first().height() == model.rowCount() &&
                     selection.first().width() == model.columnCount();
    QBitArray selected;
    if (!all) {
        selected.resize(model.snapshot()->entries.size());
        for (const auto &range : selection)
            if (range.left() == 0)
                for (int i = range.top(); i <= range.bottom(); ++i)
                    selected.setBit(model.entryIndex(i));
    }
    // Qt 5 otherwise tracks individual persistent indexes for a multi-row selection during a layout change.
    selectionModel()->clearSelection();
    model.reorder(std::move(rows));
    QItemSelection restored;
    if (all)
        selectSpan(restored, model, 0, model.rowCount()-1);
    else
        restored = collectRanges(model, [&](int i) { return selected.testBit(model.entryIndex(i)); });
    selectionModel()->select(restored, QItemSelectionModel::ClearAndSelect);
}

bool ResultView::unchangedRows(const Catalog &old, const QVector<int> &oldRows, const Catalog &next,
                               const QVector<int> &rows, const FileChanges &changes, const Cancel &cancel,
                               QVector<int> *replacements) {
    // Catalog offsets can shift even when the same files are still in the same order.
    if (oldRows.size() != rows.size())
        return false;
    for (int row = 0; row < rows.size(); ++row) {
        if (!(row % 2048) && cancel && cancel())
            return false;
        const auto &before = old.entries[oldRows.at(row)];
        const auto &after = next.entries[rows.at(row)];
        if (sameSelectionTarget(before, after, changes))
            continue;
        // An editor's atomic save can change identity without changing
        // the layout. The GUI must check live references before adopting it.
        if (!replacements || changes.rebuild || !changes.moves.isEmpty() ||
            !before.samePath(after) || before.directory() != after.directory() || before.link() != after.link())
            return false;
        replacements->append(row);
    }
    return true;
}

QVector<int> ResultView::previousRows(const Catalog &old, const QVector<int> &oldRows, const Catalog &next,
                                      const QVector<int> &rows, const FileChanges &changes, const Cancel &cancel) {
    // Small lists resolve individual selected files. Large lists are merged once on the query worker.
    if (oldRows.size() < 4096 || rows.isEmpty() || !old.nameOrdered || !next.nameOrdered)
        return {};
    QVector<int> positions(old.entries.size(), -1), byNewId(next.entries.size(), -1), result(rows.size());
    for (int i = 0; i < oldRows.size(); ++i) {
        if (i % 2048 == 0 && cancel())
            return {};
        positions[oldRows.at(i)] = i;
    }
    const auto tryMove = [&](int id) {
        if (positions.at(id) < 0 || changes.moves.isEmpty() || changes.rebuild)
            return;
        const int destination = movedEntry(old, old.entries[id], next, changes);
        if (destination >= 0)
            byNewId[destination] = positions.at(id);
    };
    int i = 0, j = 0;
    while (i < old.entries.size() && j < next.entries.size()) {
        if (((i+j) % 2048 < 2) && cancel())
            return {};
        const auto &a = old.entries[i], &b = next.entries[j];
        if (&a != &b && nameBefore(a, b)) {
            tryMove(i);
            ++i;
        } else if (&a != &b && nameBefore(b, a)) {
            ++j;
        } else {
            if (positions.at(i) >= 0 && sameSelectionTarget(a, b, changes))
                byNewId[j] = positions.at(i);
            ++i;
            ++j;
        }
    }
    while (i < old.entries.size() && !changes.moves.isEmpty()) {
        if (!(i % 256) && cancel())
            return {};
        tryMove(i++);
    }
    for (int row = 0; row < rows.size(); ++row) {
        if (row % 2048 == 0 && cancel())
            return {};
        result[row] = byNewId.at(rows.at(row));
    }
    return result;
}

void ResultView::replaceLiveRows(ResultModel &model, Snapshot data, QVector<int> rows, const Search &order,
                                 const FileChanges &changes, const QVector<int> &previous) {
    const auto prev = model.snapshot();
    const auto &oldRows = model.rows();
    const auto locate = [&](int oldRow) {
        if (oldRow < 0 || oldRow >= oldRows.size())
            return -1;
        if (!previous.isEmpty())
            return previous.indexOf(oldRow);
        const auto &old = prev->entries[oldRows.at(oldRow)];
        if (oldRow < rows.size() && sameSelectionTarget(old, data->entries[rows.at(oldRow)], changes))
            return oldRow;
        // A file can change size or mtime while selected. Search the new order using its new metadata.
        const auto *now = data->entries.findPath(old.path());
        if (!now || !sameSelectionTarget(old, *now, changes)) {
            const int id = movedEntry(*prev, old, *data, changes);
            if (id < 0)
                return -1;
            now = &data->entries[id];
        }
        const auto it = std::lower_bound(rows.cbegin(), rows.cend(), *now, [&](int id, const Entry &e) {
            return resultBefore(data->entries[id], e, order);
        });
        return it != rows.cend() && &data->entries[*it] == now ? int(it - rows.cbegin()) : -1;
    };
    const int current = locate(currentIndex().row());
    const int anchor = verticalScrollBar()->value() ? locate(rowAt(0)) : -1;
    const int scroll = verticalScrollBar()->value(), horizontal = horizontalScrollBar()->value();
    const auto selection = selectionModel()->selection();
    QBitArray selected;
    QVector<int> individual;
    if (!selection.isEmpty() && !rows.isEmpty()) {
        if (previous.isEmpty()) {
            for (const auto &range : selection) {
                // A moved header can split a single selected row into
                // several logical column ranges. Count it once.
                if (range.left() != 0)
                    continue;
                for (int i = range.top(); i <= range.bottom(); ++i) {
                    const int row = locate(i);
                    if (row >= 0)
                        individual.append(row);
                }
            }
            std::sort(individual.begin(), individual.end());
        } else {
            selected.resize(oldRows.size());
            for (const auto &range : selection)
                if (range.left() == 0)
                    selected.fill(true, range.top(), range.bottom()+1);
        }
    }
    model.replace(std::move(data), std::move(rows));
    QItemSelection restored;
    if (!selected.isEmpty()) {
        restored = collectRanges(model, [&](int row) {
            const int old = previous.at(row);
            return old >= 0 && selected.testBit(old);
        });
    } else {
        for (int i = 0; i < individual.size();) {
            const int first = individual.at(i++);
            while (i < individual.size() && individual.at(i) == individual.at(i-1)+1)
                ++i;
            selectSpan(restored, model, first, individual.at(i-1));
        }
    }
    selectionModel()->select(restored, QItemSelectionModel::ClearAndSelect);
    selectionModel()->setCurrentIndex(model.index(current, 0), QItemSelectionModel::NoUpdate);
    if (anchor >= 0)
        scrollTo(model.index(anchor, 0), QAbstractItemView::PositionAtTop);
    else
        verticalScrollBar()->setValue(scroll);
    horizontalScrollBar()->setValue(horizontal);
}

QItemSelectionModel::SelectionFlags ResultView::selectionCommand(const QModelIndex &index,
                                                               const QEvent *event) const {
    // Qt normally deselects a Ctrl-clicked row on press. Defer that toggle
    // until release so Ctrl-drag can include the row under the pointer.
    if (event && !pressedSelection_.isEmpty() && dragOrigin_ == index && index.isValid()) {
        if (event->type() == QEvent::MouseButtonPress)
            return QItemSelectionModel::NoUpdate;
        if (event->type() == QEvent::MouseButtonRelease && !dragSubmitted_)
            return QItemSelectionModel::Deselect | QItemSelectionModel::Rows;
    }
    return QTableView::selectionCommand(index, event);
}

void ResultView::startDrag(Qt::DropActions) {
    if (dragSubmitted_ || !dragOrigin_.isValid() || !(dragOrigin_.flags() & Qt::ItemIsEnabled) ||
        !(dragOrigin_.flags() & Qt::ItemIsDragEnabled) || !selectionModel()->isSelected(dragOrigin_))
        return;
    const bool group = !pressedSelection_.isEmpty() &&
                       QApplication::keyboardModifiers() == Qt::ControlModifier;
    if (group && pressedSelection_ != selectionModel()->selection())
        return;
    dragSubmitted_ = true;
    if (!group) {
        pressedSelection_.clear();
        selectionModel()->select(dragOrigin_, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    }
    if (dragOrigin_.isValid())
        emit dragFilesRequested(dragOrigin_.row(), group);
}
} // namespace sf
