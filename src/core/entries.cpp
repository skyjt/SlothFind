#include "core/catalog.h"
#include <QThreadPool>
#include <algorithm>
#include <atomic>
#include <future>
#include <sched.h>
#include <limits>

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
const std::shared_ptr<QString> &ScanText::reserve(int units) {
    constexpr int capacity = 256 * 1024;
    if (!current_ || units > current_->capacity() - current_->size()) {
        current_ = std::make_shared<QString>();
        current_->reserve(qMax(capacity, units));
    }
    return current_;
}
ScanText::~ScanText() {
    if (current_)
        current_->squeeze();
}
DirectoryEntries::DirectoryEntries(QByteArray parent, ScanText *scanText)
    : scanText_(scanText), parent_(std::move(parent)), shownParent_(displayPath(parent_)) {}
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
    const auto shown = displayPath(rawName);
    const auto key = folded(shown);
    const bool storeKey = shown != key;
    const auto *pool =
        scanText_ ? &scanText_->reserve(shown.size() + (storeKey ? key.size() : 0)) : nullptr;
    const quint32 modeHigh = id.mode & 0xffff0000U;
    const qint64 changeBase = id.changeSec & ~qint64(0xffffffffU);
    if (!block_ || count_ == 256 || block_->device != id.device || block_->modeHigh != modeHigh ||
        block_->changeBase != changeBase || (pool && *pool != block_->scanText)) {
        finishBlock();
        block_ = new EntryNames;
        if (pool)
            block_->scanText = *pool;
        block_->device = id.device;
        block_->modeHigh = modeHigh;
        block_->changeBase = changeBase;
        block_->directory = parent_;
        block_->displayDirectory = shownParent_;
        count_ = 0;
    }
    ++count_;
    auto &text = block_->unpackedText();
    Entry e;
    e.inode_ = id.inode;
    e.mode_ = quint16(id.mode);
    e.changeOffset_ = quint32(id.changeSec);
    e.changeNs_ = id.changeNs;
    e.size = size;
    e.modified = modified;
    e.names_ = block_;
    e.textOffset_ = text.size();
    text.append(shown);
    // Qt also consumes a leading UTF-8 BOM. Compare bytes before reusing the display spelling.
    const bool storeBytes = shown.toUtf8() != rawName;
    if (storeBytes || storeKey || shown.size() > std::numeric_limits<qint16>::max()) {
        e.lengthOrIndex_ = -1 - block_->alternates.size();
        block_->alternates.append(
            {shown.size(), storeKey ? key.size() : -1, storeBytes ? block_->originalBytes.size() : -1});
        if (storeBytes)
            block_->originalBytes.append(rawName).append(char(0));
        if (storeKey)
            text.append(key);
    } else {
        e.lengthOrIndex_ = qint16(shown.size());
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
bool EntryList::packNames(const Cancel &cancel, bool freshScan) {
    Q_ASSERT(slices_.isEmpty());
    keys_.reset();
    if (flat_.size() < 4096 && std::none_of(flat_.cbegin(), flat_.cend(),
                                            [](const Entry &e) { return e.names_ && e.names_->column; }))
        return true;
    auto keys = std::make_shared<PackedIndex>();
    // Parent lookup costs one 32-bit link per packed row plus a small bucket table.
    // Skip the table on small lists, even if they still need to repack names.
    if (flat_.size() >= 4096) {
        keys->heads.fill(-1, flat_.size() / 16);
        keys->links.resize(flat_.size());
    }
    QHash<const EntryNames *, QExplicitlySharedDataPointer<EntryNames>> parents;
    QVector<EntryNames *> blocks;
    bool allNamed = true;
    for (int row = 0; row < flat_.size(); ++row) {
        if (!(row % NameColumn::slabSize)) {
            const int count = qMin(NameColumn::slabSize, flat_.size() - row);
            int units = 0;
            for (int i = 0; i < count; ++i)
                units += flat_.at(row + i).nameKey().size();
            keys->reserve(count, units);
        }
        if (!(row % 256) && cancel && cancel())
            return false;
        auto &e = flat_[row];
        if (!keys->heads.isEmpty()) {
            auto &head = keys->heads[qHash(e.rawParent()) % keys->heads.size()];
            keys->links[row] = head;
            head = row;
        }
        const auto key = e.nameKey();
        keys->append(row, key, e.hasRawSpelling() || !simpleSpelling(e.name()));
        if (!e.names_) {
            allNamed = false;
            continue;
        }
        if (freshScan) {
            // Only the unpublished initial enumeration owns these directory blocks.
            auto *parent = e.names_.data();
            Q_ASSERT(parent->scanText && !parent->column);
            if (parent->parentSlot < 0) {
                parent->parentSlot = blocks.size();
                blocks.append(parent);
            }
            if (e.lengthOrIndex_ < 0) {
                auto &extra = parent->alternates[-1 - e.lengthOrIndex_];
                if (extra.keyLength >= 0) {
                    extra.displayOffset = parent->text.size();
                    parent->text.append(e.name());
                }
            }
            e.textOffset_ = row;
            continue;
        }
        auto &parent = parents[e.names_.constData()];
        if (!parent) {
            parent = new EntryNames;
            blocks.append(parent.data());
            parent->column = keys;
            parent->device = e.names_->device;
            parent->modeHigh = e.names_->modeHigh;
            parent->changeBase = e.names_->changeBase;
            parent->directory = e.rawParent();
            parent->displayDirectory = e.parent();
        }
        // Rebuild the sparse original spellings without altering entries held by earlier snapshots.
        if (const auto *alternate = e.alternate()) {
            auto copy = *alternate;
            if (copy.keyLength >= 0) {
                copy.displayOffset = parent->text.size();
                parent->text.append(e.name());
            }
            if (copy.rawOffset >= 0) {
                copy.rawOffset = parent->originalBytes.size();
                parent->originalBytes.append(e.rawName()).append(char(0));
            }
            e.lengthOrIndex_ = -1 - parent->alternates.size();
            parent->alternates.append(copy);
        }
        e.textOffset_ = row;
        e.names_ = parent;
    }
    if (freshScan) {
        for (auto *parent : qAsConst(blocks)) {
            parent->column = keys;
            parent->scanText.reset();
        }
    }
    // Rank a bounded number of directory blocks once, without a second per-file
    // column. Duplicate blocks and escaped byte names can have the same label.
    if (allNamed && blocks.size() <= 65536) {
        if (cancel && cancel())
            return false;
        std::sort(blocks.begin(), blocks.end(), [](const EntryNames *a, const EntryNames *b) {
            return a->displayDirectory < b->displayDirectory;
        });
        const EntryNames *prior = nullptr;
        for (auto *block : qAsConst(blocks)) {
            if (!prior || prior->displayDirectory != block->displayDirectory)
                ++keys->parentCount;
            block->parentSlot = keys->parentCount - 1;
            prior = block;
        }
    }
    keys_ = std::move(keys);
    return true;
}
namespace {
int availableCpus() {
    cpu_set_t cpus;
    return sched_getaffinity(0, sizeof(cpus), &cpus) == 0 ? CPU_COUNT(&cpus) : 1;
}

// The caller is already a query worker. Do not queue more work on its own Qt pool,
// or leave helpers waiting behind a newer search when the desktop is busy.
class NamePool : public QThreadPool {
  public:
    NamePool() {
        setMaxThreadCount(3);
        setExpiryTimeout(5000);
    }
};
class NameTask final : public QRunnable {
  public:
    std::packaged_task<bool()> scan;
    explicit NameTask(std::packaged_task<bool()> task) : scan(std::move(task)) {}
    void run() override { scan(); }
};
} // namespace

bool EntryList::matchingNames(const QString &needle, QVector<int> &rows, const Cancel &cancel,
                              bool includeComplex) const {
    const NameColumn::Pattern query(needle, includeComplex);
    const auto range = [&](int from, int to, QVector<int> &output, const Cancel &stop) {
        const auto visit = [&](const QVector<Entry> &owner, const std::shared_ptr<const PackedIndex> &keys,
                               int offset, int length) {
            if (keys)
                return keys->matches(offset, length, from, query, output, stop);
            for (int i = 0; i < length; ++i) {
                if (!(i % 128) && stop && stop())
                    return false;
                const auto &e = owner.at(offset + i);
                const auto key = e.nameKey();
                if ((includeComplex && (e.hasRawSpelling() || !simpleSpelling(e.name()))) ||
                    std::search(key.begin(), key.end(), needle.cbegin(), needle.cend()) != key.end())
                    output.append(from + i);
            }
            return true;
        };
        if (slices_.isEmpty())
            return visit(flat_, keys_, from, to - from);
        for (int i = sliceFor(from); from < to; ++i) {
            const auto &s = slices_.at(i);
            const int end = qMin(s.endRow, to);
            if (!visit(s.owner, s.keys, s.offset + from - start(i), end - from))
                return false;
            from = end;
        }
        return true;
    };

    const int count = size();
    const int lanes = count < 262144 ? 1 : nameScanLanes(availableCpus(), count);
    if (lanes == 1)
        return range(0, count, rows, cancel);
    if (cancel && cancel())
        return false;

    static NamePool pool;
    std::array<QVector<int>, 3> parts;
    std::atomic_bool stopped{false};
    // Only the caller touches the cancellation callback. Helpers see a shared stop flag.
    const Cancel stop = [&] { return stopped.load(std::memory_order_relaxed); };
    const auto poll = [&] {
        if (!stop() && cancel && cancel())
            stopped.store(true, std::memory_order_relaxed);
        return stop();
    };
    // Drain helpers on exceptional exits too. Their captures reference this stack frame.
    struct Pending {
        std::array<std::future<bool>, 3> tasks;
        ~Pending() {
            for (auto &task : tasks)
                if (task.valid())
                    task.wait();
        }
    } pending;
    const int step = count / lanes;
    int end = count;
    int started = 0;
    // Assign from the end. If the pool is full the caller scans the unscheduled prefix.
    while (started < lanes - 1) {
        const int from = end - step;
        auto *task = new NameTask(std::packaged_task<bool()>([&, from, end, slot = started] {
            return range(from, end, parts[slot], stop);
        }));
        auto ready = task->scan.get_future();
        if (!pool.tryStart(task)) {
            delete task;
            break;
        }
        pending.tasks[started++] = std::move(ready);
        end = from;
    }
    range(0, end, rows, poll);
    for (int i = started - 1; i >= 0; --i) {
        auto &ready = pending.tasks[i];
        while (ready.wait_for(std::chrono::milliseconds(1)) == std::future_status::timeout)
            poll();
        if (ready.get() && !poll())
            rows += parts[i];
    }
    return !stop();
}
void EntryList::appendSlice(const QVector<Entry> &owner, const std::shared_ptr<const PackedIndex> &keys,
                            int offset, int length) {
    if (!length)
        return;
    const int end = size() + length;
    if (!slices_.isEmpty()) {
        auto &last = slices_.last();
        const int used = last.endRow - start(slices_.size() - 1);
        if (last.owner.constData() == owner.constData() && last.keys == keys &&
            last.offset + used == offset) {
            last.endRow = end;
            return;
        }
    }
    slices_.append({owner, keys, offset, end});
}
void EntryList::appendRange(const EntryList &source, int from, int to) {
    if (from == to)
        return;
    if (source.slices_.isEmpty()) {
        appendSlice(source.flat_, source.keys_, from, to - from);
        return;
    }
    int i = source.sliceFor(from);
    while (from < to) {
        const auto &s = source.slices_.at(i);
        const int stop = qMin(to, s.endRow);
        appendSlice(s.owner, s.keys, s.offset + from - source.start(i), stop - from);
        from = stop;
        ++i;
    }
}
bool EntryList::collectRows(QHash<QByteArray, QVector<int>> &members, const Cancel &cancel) const {
    if (members.isEmpty())
        return true;
    const auto append = [&](const Entry &e, int row) {
        auto it = members.find(e.rawParent());
        if (it != members.end())
            it->append(row);
    };
    // A large reconciliation is cheaper as a single sequential pass.
    if (members.size() > size() / 64 || (slices_.isEmpty() && (!keys_ || keys_->heads.isEmpty()))) {
        int row = 0;
        for (const auto &e : *this) {
            if (!(row % 512) && cancel && cancel())
                return false;
            append(e, row++);
        }
        return true;
    }
    // The surviving slices of each packed array stay in original offset order.
    // Translate its row numbers back to this snapshot, ignoring deleted gaps.
    QHash<const PackedIndex *, QVector<int>> ranges;
    if (slices_.isEmpty())
        ranges.insert(keys_.get(), {});
    for (int i = 0; i < slices_.size(); ++i) {
        const auto &s = slices_.at(i);
        if (s.keys && !s.keys->heads.isEmpty()) {
            ranges[s.keys.get()].append(i);
        } else {
            for (int row = start(i); row < s.endRow; ++row) {
                if (!(row % 256) && cancel && cancel())
                    return false;
                append(s.owner.at(s.offset + row - start(i)), row);
            }
        }
    }
    int visited = 0;
    for (auto group = ranges.cbegin(); group != ranges.cend(); ++group) {
        const auto *keys = group.key();
        const auto &packed = group.value();
        const auto &base = packed.isEmpty() ? flat_ : slices_.at(packed.first()).owner;
        for (auto it = members.begin(); it != members.end(); ++it) {
            const int head = keys->heads.at(qHash(it.key()) % keys->heads.size());
            for (int pos = head; pos >= 0; pos = keys->links.at(pos)) {
                if (!(visited++ % 256) && cancel && cancel())
                    return false;
                if (base.at(pos).rawParent() != it.key())
                    continue;
                if (packed.isEmpty()) {
                    it->append(pos);
                    continue;
                }
                auto upper = std::upper_bound(packed.cbegin(), packed.cend(), pos, [&](int row, int i) {
                    return row < slices_.at(i).offset;
                });
                if (upper == packed.cbegin())
                    continue;
                const int i = *--upper;
                const int row = start(i) + (pos - slices_.at(i).offset);
                if (row < slices_.at(i).endRow)
                    it->append(row);
            }
        }
    }
    return true;
}
EntryList EntryList::updated(const QSet<QByteArray> &removed, QVector<Entry> added,
                             const Cancel &cancel, bool &cancelled, QVector<int> removedRows) const {
    for (const auto &path : removed) {
        if (cancel && cancel()) {
            cancelled = true;
            return {};
        }
        const int pos = indexOfPath(path);
        if (pos >= 0)
            removedRows.append(pos);
    }
    std::sort(removedRows.begin(), removedRows.end());
    removedRows.erase(std::unique(removedRows.begin(), removedRows.end()), removedRows.end());
    const int expected = size() - removedRows.size() + added.size();
    // A large batch of adjacent rows can be just a few slices. Bound actual
    // fragmentation instead of forcing a complete copy based on batch size.
    const int sliceLimit = qBound(1024, size() / 16, 65536);
    EntryList out;
    int from = 0, drop = 0, insert = 0;
    int addAt = added.isEmpty() ? size() : lowerBound(added.first());
    while ((drop < removedRows.size() || insert < added.size()) && out.slices_.size() <= sliceLimit) {
        if (cancel && cancel()) {
            cancelled = true;
            return {};
        }
        const int removeAt = drop < removedRows.size() ? removedRows.at(drop) : size();
        const int pos = qMin(removeAt, addAt);
        out.appendRange(*this, from, pos);
        if (addAt == pos && insert < added.size()) {
            const int first = insert++;
            while (insert < added.size() && (pos == size() || !nameBefore((*this)[pos], added.at(insert)))) {
                if (!(insert % 512) && cancel && cancel()) {
                    cancelled = true;
                    return {};
                }
                ++insert;
            }
            out.appendSlice(added, {}, first, insert - first);
            addAt = insert < added.size() ? lowerBound(added.at(insert)) : size();
        }
        from = pos;
        while (drop < removedRows.size() && removedRows.at(drop) == from && from < addAt) {
            if (!(drop % 1024) && cancel && cancel()) {
                cancelled = true;
                return {};
            }
            ++from;
            ++drop;
        }
    }
    if (out.slices_.size() <= sliceLimit)
        out.appendRange(*this, from, size());
    if (out.slices_.size() <= sliceLimit) {
        QSet<const Entry *> owners;
        qint64 retained = 0, unpacked = 0;
        for (const auto &s : qAsConst(out.slices_)) {
            if (!owners.contains(s.owner.constData())) {
                owners.insert(s.owner.constData());
                retained += s.owner.size();
                if (!s.keys && s.owner.constData() != added.constData())
                    unpacked += s.owner.size();
            }
        }
        if (retained <= expected + qMax(1024LL, expected / 4LL) && unpacked <= 8192) {
            if (added.size() >= 4096) {
                // Release all references to the new array before packing it.
                // Published snapshots and their name columns remain immutable.
                for (auto &s : out.slices_)
                    if (s.owner.constData() == added.constData())
                        s.owner = {};
                EntryList delta;
                delta.flat_.swap(added);
                if (!delta.packNames(cancel)) {
                    cancelled = true;
                    return {};
                }
                for (auto &s : out.slices_) {
                    if (s.owner.isEmpty()) {
                        s.owner = delta.flat_;
                        s.keys = delta.keys_;
                    }
                }
            }
            int slice = 0;
            for (int row = 0; row < out.size(); row += stride) {
                while (row >= out.slices_.at(slice).endRow)
                    ++slice;
                out.anchors_.append(slice);
            }
            return out;
        }
    }
    // Fragmented views and mostly deleted owners get one exact-sized merge.
    out = {};
    out.flat_.reserve(expected);
    drop = insert = 0;
    int row = 0;
    for (const auto &entry : *this) {
        if (!(row % 512) && cancel && cancel()) {
            cancelled = true;
            return {};
        }
        if (drop < removedRows.size() && row == removedRows.at(drop)) {
            ++drop;
        } else {
            while (insert < added.size() && nameBefore(added.at(insert), entry))
                out.flat_.append(added.at(insert++));
            out.flat_.append(entry);
        }
        ++row;
    }
    while (insert < added.size())
        out.flat_.append(added.at(insert++));
    added = {};
    removedRows = {};
    cancelled = !out.packNames(cancel);
    return out;
}
} // namespace sf
