#include "core/namecolumn.h"
#include <algorithm>
#include <cstring>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace sf {
namespace {
// A false positive costs a block scan. The exact UTF-16 comparison still decides every hit.
unsigned gram(ushort a, ushort b, ushort c = 0) {
    return ((a * 0x9e3779b1u) ^ (b * 0x85ebca6bu) ^ (c * 0xc2b2ae35u)) >> 21;
}
} // namespace
void NameColumn::reserve(int rows, int units) {
    slabs_.append(Slab{});
    slabs_.last().text.reserve(units);
    slabs_.last().ends.reserve(rows);
}
void NameColumn::append(int row, QStringRef name, bool complex) {
    if (!(row % 64))
        complex_.append(0);
    if (complex)
        complex_.last() |= quint64(1) << (row % 64);
    if (row / slabSize == slabs_.size())
        reserve(0, 0);
    if (row % blockSize == 0)
        filters_.append(std::array<quint64, 32>{});
    auto &filter = filters_.last();
    auto &b = slabs_.last();
    for (int i = 1; i < name.size(); ++i) {
        auto put = [&](unsigned bit) { filter[bit / 64] |= quint64(1) << (bit % 64); };
        put(gram(name.at(i - 1).unicode(), name.at(i).unicode()));
        if (i >= 2)
            put(gram(name.at(i - 2).unicode(), name.at(i - 1).unicode(), name.at(i).unicode()));
    }
    b.text.append(name);
    b.ends.append(b.text.size());
}
QStringRef NameColumn::key(int row) const {
    const auto &b = slabs_.at(row / slabSize);
    const int slot = row % slabSize;
    const int start = slot ? b.ends.at(slot - 1) : 0;
    return QStringRef(&b.text, start, b.ends.at(slot) - start);
}
NameColumn::Pattern::Pattern(const QString &text, bool include)
    : includeComplex(include), needle(text) {
    const int length = needle.size();
    Q_ASSERT(length > 0);
    const ushort *pattern = needle.utf16();
    required.reserve(qMax(1, length - 2));
    if (length == 2)
        required.append(gram(pattern[0], pattern[1]));
    for (int i = 2; i < length; ++i)
        required.append(gram(pattern[i - 2], pattern[i - 1], pattern[i]));
}
bool NameColumn::matches(int first, int count, int outputRow, const Pattern &query, QVector<int> &rows,
                         const Cancel &cancel) const {
    const int length = query.needle.size();
    const ushort *pattern = query.needle.utf16();
    const auto &required = query.required;
#if defined(__SSE2__)
    const auto head = _mm_set1_epi16(pattern[0]), tail = _mm_set1_epi16(pattern[length - 1]);
#endif
    while (count > 0) {
        if (cancel && cancel())
            return false;
        const auto &b = slabs_.at(first / slabSize);
        const auto &filter = filters_.at(first / blockSize);
        const int low = first % slabSize;
        const int high = low + qMin(count, blockSize - first % blockSize);
        const int base = outputRow - low;
        const int block = first / blockSize;
        first += high - low;
        count -= high - low;
        outputRow += high - low;
        // Merge bypass rows in catalog order, including partial blocks of an edited snapshot.
        const int start = low % blockSize;
        const int end = start + high - low;
        int next = start;
        const auto includeUntil = [&](int stop) {
            while (next < stop) {
                const auto bits = complex_.at(block * (blockSize / 64) + next / 64) >> (next % 64);
                if (!bits) {
                    next = (next / 64 + 1) * 64;
                    continue;
                }
                next += __builtin_ctzll(bits);
                if (next >= stop)
                    return;
                rows.append(base + low - start + next++);
            }
        };
        if (std::any_of(required.cbegin(), required.cend(),
                        [&](unsigned bit) { return !(filter[bit / 64] & (quint64(1) << (bit % 64))); })) {
            if (query.includeComplex)
                includeUntil(end);
            continue;
        }
        const ushort *data = b.text.utf16();
        const int begin = low ? b.ends.at(low - 1) : 0;
        const int limit = b.ends.at(high - 1) - length + 1;
        int row = low, last = -1;
        const auto check = [&](int pos) {
            if (length > 2 && std::memcmp(data + pos + 1, pattern + 1, (length - 2) * sizeof(ushort)))
                return;
            if (pos >= b.ends.at(row))
                row = int(std::upper_bound(b.ends.cbegin() + row + 1, b.ends.cbegin() + high, pos) -
                          b.ends.cbegin());
            if (row != last && pos + length <= b.ends.at(row)) {
                if (query.includeComplex) {
                    const int slot = row % blockSize;
                    includeUntil(slot);
                    if (next == slot)
                        ++next;
                }
                rows.append(base + row);
                last = row;
            }
        };
        int pos = begin;
#if defined(__SSE2__)
        // SSE2 is baseline on amd64. Both loads stay inside this slice, including the last code unit.
        for (; pos + 8 <= limit; pos += 8) {
            const auto a = _mm_loadu_si128(reinterpret_cast<const __m128i *>(data + pos));
            const auto z = _mm_loadu_si128(reinterpret_cast<const __m128i *>(data + pos + length - 1));
            unsigned bits = unsigned(_mm_movemask_epi8(
                                _mm_and_si128(_mm_cmpeq_epi16(a, head), _mm_cmpeq_epi16(z, tail)))) &
                            0x5555u;
            while (bits) {
                check(pos + __builtin_ctz(bits) / 2);
                bits &= bits - 1;
            }
        }
#endif
        for (; pos < limit; ++pos)
            if (data[pos] == pattern[0] && data[pos + length - 1] == pattern[length - 1])
                check(pos);
        if (query.includeComplex)
            includeUntil(end);
    }
    return true;
}
} // namespace sf
