#include "core/catalog.h"
#include <QMap>

namespace sf {
EntryList::const_iterator::const_iterator(const EntryList &list) : list_(&list) {
    if (!list.flat_.isEmpty()) {
        ptr_ = list.flat_.constData();
        stop_ = ptr_ + list.flat_.size();
    } else {
        nextSlice();
    }
}
void EntryList::const_iterator::nextSlice() {
    ++slice_;
    if (slice_ >= list_->slices_.size()) {
        ptr_ = nullptr;
        return;
    }
    const auto &s = list_->slices_.at(slice_);
    ptr_ = s.owner.constData() + s.offset;
    stop_ = ptr_ + (s.endRow - list_->start(slice_));
}
int EntryList::lowerBound(const Entry &entry) const {
    int lo = 0, hi = size();
    while (lo < hi) {
        const int i = lo + (hi - lo) / 2;
        if (nameBefore((*this)[i], entry))
            lo = i + 1;
        else
            hi = i;
    }
    return lo;
}
const Entry *EntryList::findPath(const QByteArray &raw) const {
    Entry key;
    key.path = raw;
    key.nameKey = folded(displayPath(raw.mid(raw.lastIndexOf('/') + 1)));
    const int row = lowerBound(key);
    return row < size() && (*this)[row].path == raw ? &(*this)[row] : nullptr;
}
void EntryList::appendSlice(const QVector<Entry> &owner, int offset, int length) {
    if (!length)
        return;
    const int end = size() + length;
    if (!slices_.isEmpty()) {
        auto &last = slices_.last();
        const int used = last.endRow - start(slices_.size() - 1);
        if (last.owner.constData() == owner.constData() && last.offset + used == offset) {
            last.endRow = end;
            return;
        }
    }
    slices_.append({owner, offset, end});
}
void EntryList::appendRange(const EntryList &source, int from, int to) {
    if (from == to)
        return;
    if (source.slices_.isEmpty()) {
        appendSlice(source.flat_, from, to - from);
        return;
    }
    int i = source.sliceFor(from);
    while (from < to) {
        const auto &s = source.slices_.at(i);
        const int stop = qMin(to, s.endRow);
        appendSlice(s.owner, s.offset + from - source.start(i), stop - from);
        from = stop;
        ++i;
    }
}
EntryList EntryList::updated(const QSet<QByteArray> &removed, const QVector<Entry> &added,
                             const Cancel &cancel, bool &cancelled) const {
    struct Edit {
        bool erase = false;
        int first = 0, count = 0;
    };
    QMap<int, Edit> edits;
    for (const auto &path : removed) {
        Entry key;
        key.path = path;
        key.nameKey = folded(displayPath(path.mid(path.lastIndexOf('/') + 1)));
        const int pos = lowerBound(key);
        if (pos < size() && (*this)[pos].path == path)
            edits[pos].erase = true;
    }
    for (int i = 0; i < added.size(); ++i) {
        auto &edit = edits[lowerBound(added.at(i))];
        if (!edit.count)
            edit.first = i;
        ++edit.count;
    }
    EntryList out;
    int from = 0;
    for (auto it = edits.cbegin(); it != edits.cend(); ++it) {
        if (cancel && cancel()) {
            cancelled = true;
            return {};
        }
        out.appendRange(*this, from, it.key());
        out.appendSlice(added, it->first, it->count);
        from = it.key() + int(it->erase);
    }
    out.appendRange(*this, from, size());
    // Bound fragmentation and release backing arrays with too many deleted entries.
    QSet<const Entry *> owners;
    qint64 retained = 0;
    for (const auto &s : qAsConst(out.slices_)) {
        if (!owners.contains(s.owner.constData())) {
            owners.insert(s.owner.constData());
            retained += s.owner.size();
        }
    }
    if (out.slices_.size() > 1024 || retained > 2LL * out.size() + 1024) {
        EntryList compact;
        compact.flat_.reserve(out.size());
        for (const auto &e : out) {
            if (!(compact.flat_.size() % 1024) && cancel && cancel()) {
                cancelled = true;
                return {};
            }
            compact.flat_.append(e);
        }
        return compact;
    }
    int slice = 0;
    for (int row = 0; row < out.size(); row += stride) {
        while (row >= out.slices_.at(slice).endRow)
            ++slice;
        out.anchors_.append(slice);
    }
    return out;
}
} // namespace sf
