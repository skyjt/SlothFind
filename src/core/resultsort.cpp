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
    const auto equal = [field](const Entry &a, const Entry &b) {
        switch (field) {
        case Order::Name: return a.nameKey() == b.nameKey();
        case Order::Parent: return a.parent() == b.parent();
        case Order::Size: return a.size == b.size;
        case Order::Modified: return a.modified == b.modified;
        }
        return false;
    };
    int first = 0;
    for (int i = 1; i <= end; ++i) {
        checkpoint(i, cancel);
        if (i == end || !equal(entries[order[i]], entries[order[first]])) {
            if (i - first > 1)
                std::reverse(order + first, order + i);
            first = i;
        }
    }
}

// Group by immutable directory block once. Equal display paths (including distinct
// escaped byte spellings) share an output cursor so name and raw-byte ties stay stable.
void sortParents(const EntryList &entries, bool desc, QVector<int> &rows, const Cancel &cancel) {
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
}

void sortDense(const Catalog &catalog, Order field, bool desc, QVector<int> &rows, const Cancel &cancel) {
    const auto &entries = catalog.entries;
    restoreNameOrder(entries.size(), rows, cancel);
    if (field == Order::Name) {
        if (desc)
            reverseGroups(entries, field, rows, cancel);
        return;
    }
    if (field == Order::Parent) {
        sortParents(entries, desc, rows, cancel);
        return;
    }
    QVector<quint64> keys(entries.size());
    quint64 varying = 0, first = 0;
    for (int i = 0; i < rows.size(); ++i) {
        checkpoint(i, cancel);
        const int row = rows.at(i);
        const auto &e = entries[row];
        quint64 key;
        if (field == Order::Size) {
            key = e.size < 0 ? std::numeric_limits<quint64>::max()
                             : quint64(desc ? std::numeric_limits<qint64>::max() - e.size : e.size);
        } else {
            key = quint64(e.modified) ^ (quint64(1) << 63);
            if (desc)
                key = ~key;
        }
        keys[row] = key;
        if (!i)
            first = key;
        varying |= key ^ first;
    }
    // Stable byte passes preserve the existing name order within every equal primary key.
    QVector<int> buffer(rows.size());
    for (int shift = 0; shift < 64; shift += 8) {
        if (!((varying >> shift) & 255))
            continue;
        std::array<int, 256> next{};
        const auto digit = [&](int row) { return (keys.at(row) >> shift) & 255; };
        for (int i = 0; i < rows.size(); ++i) {
            checkpoint(i, cancel);
            ++next[digit(rows.at(i))];
        }
        int offset = 0;
        for (auto &n : next) {
            const int count = n;
            n = offset;
            offset += count;
        }
        for (int i = 0; i < rows.size(); ++i) {
            checkpoint(i, cancel);
            const int row = rows.at(i);
            buffer[next[digit(row)]++] = row;
        }
        rows.swap(buffer);
    }
}
} // namespace

bool resultBefore(const Entry &a, const Entry &b, const Search &order) {
    const int primary = primaryOrder(a, b, order.order, order.descending);
    return primary ? primary < 0 : nameBefore(a, b);
}

bool reverseRows(const Catalog &catalog, Order field, QVector<int> &rows, const Cancel &cancel) {
    try {
        reverseGroups(catalog.entries, field, rows, cancel);
        return true;
    } catch (const Obsolete &) {
        rows.clear();
        return false;
    }
}

bool sortRows(const Catalog &c, Order field, bool descending, QVector<int> &rows, const Cancel &cancel) {
    const int count = rows.size();
    const bool dense = c.nameOrdered && count >= 4096 && qint64(count) * 4 >= c.entries.size();
    try {
        // Bound scratch by result size. Sparse matches and unordered catalogs use the exact comparator.
        if (dense) {
            sortDense(c, field, descending, rows, cancel);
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
