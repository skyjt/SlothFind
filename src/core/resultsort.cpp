#include "core/query.h"
#include <QHash>
#include <algorithm>
#include <array>
#include <limits>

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

QHash<const QString *, int> parentRanks(const EntryList &entries, const QVector<int> &rows,
                                        const Cancel &cancel) {
    QHash<const QString *, int> ranks;
    for (int i = 0; i < rows.size(); ++i) {
        checkpoint(i, cancel);
        ranks.insert(&entries[rows.at(i)].parent(), 0);
    }
    auto parents = ranks.keys().toVector();
    unsigned comparisons = 0;
    std::sort(parents.begin(), parents.end(), [&](const QString *a, const QString *b) {
        if (!(++comparisons % 2048) && cancel && cancel())
            throw Obsolete{};
        return *a < *b;
    });
    int rank = 0;
    for (int i = 0; i < parents.size(); ++i) {
        checkpoint(i, cancel);
        if (i && *parents.at(i) != *parents.at(i-1))
            ++rank;
        ranks[parents.at(i)] = rank;
    }
    return ranks;
}

void sortDense(const Catalog &catalog, Order field, bool desc, QVector<int> &rows, const Cancel &cancel) {
    const auto &entries = catalog.entries;
    restoreNameOrder(entries.size(), rows, cancel);
    if (field == Order::Name) {
        if (desc)
            reverseGroups(entries, field, rows, cancel);
        return;
    }
    const auto parents = field == Order::Parent ? parentRanks(entries, rows, cancel) : QHash<const QString *,int>{};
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
            key = field == Order::Parent ? quint64(parents.value(&e.parent()))
                                         : quint64(e.modified) ^ (quint64(1) << 63);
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
