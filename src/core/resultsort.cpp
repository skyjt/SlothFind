#include "core/query.h"
#include <QHash>
#include <algorithm>
#include <array>
#include <limits>
#include <numeric>

namespace sf {
namespace {
int primaryOrder(const Entry &a, const Entry &b, Order field, bool descending) {
    auto cmp = [](const auto &l, const auto &r) { return l < r ? -1 : r < l ? 1 : 0; };
    int result = 0;
    switch (field) {
    case Order::Name: result = cmp(a.nameKey(), b.nameKey()); break;
    case Order::Parent: result = cmp(a.parent(), b.parent()); break;
    case Order::Modified: result = cmp(a.modified, b.modified); break;
    case Order::Size:
        if ((a.size < 0) != (b.size < 0))
            return a.size >= 0 ? -1 : 1;
        result = cmp(a.size, b.size);
        break;
    }
    return descending ? -result : result;
}

struct Obsolete {};
void checkpoint(int index, const Cancel &cancel) {
    if (!(index % 2048) && cancel && cancel())
        throw Obsolete{};
}

// Catalog ranks already encode the full name tie-break, including raw spelling and parent.
// Recover that order linearly when a new header is clicked on a dense, already sorted result.
void restoreNameOrder(int entries, QVector<int> &rows, const Cancel &cancel) {
    int row = 1;
    while (row < rows.size() && rows.at(row - 1) <= rows.at(row)) {
        checkpoint(row, cancel);
        ++row;
    }
    if (row == rows.size())
        return;
    QVector<int> counts(entries, 0);
    for (int i = 0; i < rows.size(); ++i) {
        checkpoint(i, cancel);
        ++counts[rows.at(i)];
    }
    int out = 0;
    for (int row = 0; row < entries; ++row) {
        checkpoint(row, cancel);
        for (int n = counts.at(row); n > 0; --n)
            rows[out++] = row;
    }
}

void reverseGroups(const EntryList &entries, Order field, QVector<int> &rows, const Cancel &cancel) {
    if (rows.size() < 2)
        return;
    int end = rows.size();
    int *order = rows.data();
    if (field == Order::Size) {
        while (end && entries[order[end - 1]].size < 0) {
            checkpoint(end, cancel);
            --end;
        }
    }
    std::reverse(order, order + end);
    const auto equal = [&](int left, int right) {
        if (field == Order::Name)
            return entries.nameKey(left) == entries.nameKey(right);
        const auto &a = entries[left], &b = entries[right];
        if (field == Order::Parent)
            return a.parent() == b.parent();
        return field == Order::Size ? a.size == b.size : a.modified == b.modified;
    };
    int first = 0;
    for (int i = 1; i <= end; ++i) {
        checkpoint(i, cancel);
        if (i == end || !equal(order[i], order[first])) {
            if (i - first > 1)
                std::reverse(order + first, order + i);
            first = i;
        }
    }
}

// A short list of run ends makes the first reversal independent of the number of
// entries in each group. Keep at most 256 KiB for the displayed order.
constexpr int maxGroups = 65536;
void reverseKnownGroups(QVector<int> &rows, const QVector<int> &ends, const Cancel &cancel) {
    const int known = ends.last();
    QVector<int> result(rows.size());
    const auto *source = rows.constData();
    auto *dest = result.data();
    int first = 0;
    for (int i = 0; i < ends.size(); ++i) {
        checkpoint(i, cancel);
        const int end = ends.at(i);
        std::copy(source + first, source + end, dest + (known - end));
        first = end;
    }
    // An unknown size is last in either direction.
    std::copy(source + known, source + rows.size(), dest + known);
    rows.swap(result);
}

// Group by immutable directory block once. Equal display paths (including distinct
// escaped byte spellings) share an output cursor so name and raw-byte ties stay stable.
void sortParents(const EntryList &entries, bool desc, QVector<int> &rows, const Cancel &cancel,
                 SortGroups *runs) {
    struct Group {
        const QString *path;
        int count = 0;
        int bucket = 0;
    };
    QHash<const QString *, int> ids;
    ids.reserve(qMin(rows.size(), 65536));
    QVector<Group> groups;
    QVector<int> membership(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        checkpoint(i, cancel);
        const auto *parent = &entries[rows.at(i)].parent();
        auto it = ids.find(parent);
        if (it == ids.end()) {
            it = ids.insert(parent, groups.size());
            groups.append(Group{parent});
        }
        membership[i] = it.value();
        ++groups[it.value()].count;
    }
    QVector<int> order(groups.size());
    std::iota(order.begin(), order.end(), 0);
    unsigned comparisons = 0;
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        if (!(++comparisons % 2048) && cancel && cancel())
            throw Obsolete{};
        return desc ? *groups.at(b).path < *groups.at(a).path
                    : *groups.at(a).path < *groups.at(b).path;
    });
    QVector<int> next;
    int offset = 0;
    const QString *previous = nullptr;
    for (int i = 0; i < order.size(); ++i) {
        checkpoint(i, cancel);
        const int id = order.at(i);
        auto &group = groups[id];
        if (!previous || *previous != *group.path)
            next.append(offset);
        group.bucket = next.size() - 1;
        offset += group.count;
        previous = group.path;
    }
    QVector<int> sorted(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        checkpoint(i, cancel);
        const int bucket = groups.at(membership.at(i)).bucket;
        sorted[next[bucket]++] = rows.at(i);
    }
    rows.swap(sorted);
    if (runs && next.size() <= maxGroups) {
        next.squeeze();
        runs->ends.swap(next);
    }
}

// A single stable scatter. Empty buckets disappear from the run list and
// unknown sizes never participate in a reversal.
template <typename Bucket>
void countRows(QVector<int> &rows, int buckets, bool missing, const Bucket &bucket,
               const Cancel &cancel, SortGroups *runs) {
    QVector<int> next(buckets + int(missing), 0);
    QVector<quint16> ranks(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        checkpoint(i, cancel);
        const auto rank = bucket(rows.at(i));
        Q_ASSERT(rank < unsigned(next.size()));
        ranks[i] = quint16(rank);
        ++next[int(rank)];
    }
    int offset = 0;
    for (auto &n : next) {
        const int count = n;
        n = offset;
        offset += count;
    }
    QVector<int> buffer(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        checkpoint(i, cancel);
        buffer[next[ranks.at(i)]++] = rows.at(i);
    }
    if (runs) {
        int end = 0;
        runs->ends.reserve(buckets);
        for (int i = 0; i < buckets; ++i) {
            if (next.at(i) > end) {
                end = next.at(i);
                runs->ends.append(end);
            }
        }
    }
    rows.swap(buffer);
}

// Shift away bits shared by every key (e.g. block-aligned sizes), and subtract
// the common base for nearby dates. Reserve the last bucket for unknown sizes.
void sortNumbers(const EntryList &entries, Order field, bool desc, QVector<int> &rows,
                 const Cancel &cancel, SortGroups *runs) {
    const bool size = field == Order::Size;
    constexpr auto unknown = std::numeric_limits<quint64>::max();
    const auto value = [size](const Entry &entry) {
        if (size)
            return entry.size < 0 ? std::numeric_limits<quint64>::max() : quint64(entry.size);
        return quint64(entry.modified) ^ (quint64(1) << 63);
    };
    quint64 low = unknown, high = 0, varying = 0;
    bool missing = false;
    for (int i = 0; i < rows.size(); ++i) {
        checkpoint(i, cancel);
        const auto key = value(entries[rows.at(i)]);
        if (size && key == unknown) {
            missing = true;
            continue;
        }
        if (low <= high)
            varying |= key ^ low;
        low = qMin(low, key);
        high = qMax(high, key);
    }
    if (low > high || (!varying && !missing))
        return;
    const int shift = varying ? __builtin_ctzll(varying) : 0;
    const auto last = (high - low) >> shift;
    const auto rank = [&](int row) {
        const auto key = value(entries[row]);
        if (size && key == unknown)
            return last + 1;
        return (desc ? high - key : key - low) >> shift;
    };
    if (last < 16384) {
        countRows(rows, int(last) + 1, missing, rank, cancel, runs);
        return;
    }

    QVector<int> buffer(rows.size());
    // Wide keys retain exact 64-bit order. Count digits together while the
    // input is contiguous instead of walking a new permutation for each count.
    QVector<quint64> keys(entries.size());
    std::array<std::array<int, 256>, 8> counts{};
    const quint64 maximum = last + quint64(missing);
    const int bytes = (64 - __builtin_clzll(maximum) + 7) / 8;
    for (int i = 0; i < rows.size(); ++i) {
        checkpoint(i, cancel);
        const int row = rows.at(i);
        const quint64 key = rank(row);
        keys[row] = key;
        for (int byte = 0; byte < bytes; ++byte)
            ++counts[byte][(key >> (byte * 8)) & 255];
    }
    for (int byte = 0; byte < bytes; ++byte) {
        auto &next = counts[byte];
        if (std::find(next.begin(), next.end(), rows.size()) != next.end())
            continue;
        int offset = 0;
        for (auto &n : next) {
            const int count = n;
            n = offset;
            offset += count;
        }
        for (int i = 0; i < rows.size(); ++i) {
            checkpoint(i, cancel);
            const int row = rows.at(i);
            buffer[next[(keys.at(row) >> (byte * 8)) & 255]++] = row;
        }
        rows.swap(buffer);
    }
}

void sortDense(const Catalog &catalog, Order field, bool desc, QVector<int> &rows,
               const Cancel &cancel, SortGroups *runs) {
    const auto &entries = catalog.entries;
    restoreNameOrder(entries.size(), rows, cancel);
    if (field == Order::Name) {
        if (desc)
            reverseGroups(entries, field, rows, cancel);
    } else if (field == Order::Parent) {
        const int count = entries.packedParentCount();
        if (count) {
            countRows(rows, count, false, [&](int row) {
                const int id = entries[row].parentSlot();
                return unsigned(desc ? count - 1 - id : id);
            }, cancel, runs);
        } else {
            sortParents(entries, desc, rows, cancel, runs);
        }
    } else {
        sortNumbers(entries, field, desc, rows, cancel, runs);
    }
}
} // namespace

bool resultBefore(const Entry &a, const Entry &b, const Search &order) {
    const int primary = primaryOrder(a, b, order.order, order.descending);
    return primary ? primary < 0 : nameBefore(a, b);
}

bool reverseRows(const Catalog &catalog, Order field, QVector<int> &rows, const Cancel &cancel,
                 const SortGroups &groups) {
    try {
        if (!groups.ends.isEmpty() && groups.field == field &&
            groups.source.constData() == rows.constData() && groups.source.size() == rows.size())
            reverseKnownGroups(rows, groups.ends, cancel);
        else
            reverseGroups(catalog.entries, field, rows, cancel);
        return true;
    } catch (const Obsolete &) {
        rows.clear();
        return false;
    }
}

bool sortRows(const Catalog &c, Order field, bool descending, QVector<int> &rows,
              const Cancel &cancel, SortGroups *groups) {
    if (groups)
        *groups = {};
    const int count = rows.size();
    const bool dense = c.nameOrdered && count >= 4096 && qint64(count) * 4 >= c.entries.size();
    try {
        // Bound scratch by result size. Sparse matches and unordered catalogs use the exact comparator.
        if (dense) {
            sortDense(c, field, descending, rows, cancel, groups);
            if (groups && !groups->ends.isEmpty()) {
                groups->source = rows;
                groups->field = field;
            }
            releaseIndexScratch(count);
        } else {
            unsigned comparisons = 0;
            std::sort(rows.begin(), rows.end(), [&](int left, int right) {
                if (!(++comparisons % 1024) && cancel && cancel())
                    throw Obsolete{};
                const auto &a = c.entries[left], &b = c.entries[right];
                const int order = primaryOrder(a, b, field, descending);
                return order ? order < 0 : c.nameOrdered ? left < right : nameBefore(a, b);
            });
        }
    } catch (const Obsolete &) {
        rows.clear();
        if (dense)
            releaseIndexScratch(count);
        return false;
    }
    return true;
}
} // namespace sf
