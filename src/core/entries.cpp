#include "core/catalog.h"
#include <QMap>

namespace sf {
const QByteArray &Entry::rawParent() const {
    static const QByteArray empty;
    return names_ ? names_->directory : empty;
}
const QString &Entry::parent() const {
    static const QString empty;
    return names_ ? names_->displayDirectory : empty;
}
QByteArray Entry::rawName() const {
    if (!names_)
        return {};
    const int offset = rawOffset();
    return offset < 0 ? name().toUtf8() : QByteArray(names_->originalBytes.constData() + offset);
}
QByteArray Entry::path() const {
    if (!names_)
        return {};
    const auto &base = rawParent();
    return (base == "/" ? base : base + '/') + rawName();
}
DirectoryEntries::DirectoryEntries(QByteArray parent)
    : parent_(std::move(parent)), shownParent_(displayPath(parent_)) {}
DirectoryEntries::~DirectoryEntries() { finishBlock(); }
void DirectoryEntries::finishBlock() {
    if (block_) {
        block_->originalBytes.squeeze();
        block_->text.squeeze();
        block_->alternates.squeeze();
    }
}
Entry DirectoryEntries::make(const QByteArray &rawName, const Identity &id, qint64 size,
                             qint64 modified) {
    if (!block_ || count_ == 256 || block_->device != id.device) {
        finishBlock();
        block_ = new EntryNames;
        block_->device = id.device;
        block_->directory = parent_;
        block_->displayDirectory = shownParent_;
        count_ = 0;
    }
    ++count_;
    const auto shown = displayPath(rawName);
    const auto key = folded(shown);
    Entry e;
    e.inode_ = id.inode;
    e.mode_ = id.mode;
    e.changeSec_ = id.changeSec;
    e.changeNs_ = id.changeNs;
    e.size = size;
    e.modified = modified;
    e.names_ = block_;
    e.textOffset_ = block_->text.size();
    e.lengthOrIndex_ = shown.size();
    block_->text.append(shown);
    // Qt also consumes a leading UTF-8 BOM. Compare bytes before reusing the display spelling.
    const bool storeBytes = shown.toUtf8() != rawName;
    const bool storeKey = shown != key;
    if (storeBytes || storeKey) {
        e.lengthOrIndex_ = -1 - block_->alternates.size();
        block_->alternates.append(
            {shown.size(), storeKey ? key.size() : -1, storeBytes ? block_->originalBytes.size() : -1});
        if (storeBytes)
            block_->originalBytes.append(rawName).append(char(0));
        if (storeKey)
            block_->text.append(key);
    }
    return e;
}
int Entry::compareRawName(const Entry &other) const {
    if (rawOffset() < 0 && other.rawOffset() < 0 && name() == other.name())
        return 0;
    return rawName().compare(other.rawName());
}
bool Entry::samePath(const Entry &other) const {
    return rawParent() == other.rawParent() && compareRawName(other) == 0;
}
bool nameBefore(const Entry &a, const Entry &b) {
    const int order = a.nameKey().compare(b.nameKey());
    if (order)
        return order < 0;
    const int bytes = a.compareRawName(b);
    return bytes ? bytes < 0 : a.rawParent() < b.rawParent();
}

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
int EntryList::indexOfPath(const QByteArray &path) const {
    const int slash = path.lastIndexOf('/');
    DirectoryEntries parent(path.left(qMax(1, slash)));
    const auto key = parent.make(path.mid(slash + 1));
    const int row = lowerBound(key);
    return row < size() && (*this)[row].samePath(key) ? row : -1;
}
const Entry *EntryList::findPath(const QByteArray &raw) const {
    const int row = indexOfPath(raw);
    return row >= 0 ? &(*this)[row] : nullptr;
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
        const int pos = indexOfPath(path);
        if (pos >= 0)
            edits[pos].erase = true;
    }
    for (int i = 0; i < added.size(); ++i) {
        const auto &e = added.at(i);
        auto &edit = edits[lowerBound(e)];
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
