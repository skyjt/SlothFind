#pragma once
#include <QString>
#include <QVector>
#include <functional>
#include <array>

namespace sf {
using Cancel = std::function<bool()>;

// Reserve half the logical CPUs for the desktop. Keep at least 128 Ki rows per lane.
inline int nameScanLanes(int logicalCpus, int rows) {
    return qBound(1, qMin(logicalCpus / 2, rows / 131072), 4);
}

// ASCII and unified Han characters preserve scalar boundaries through NFC and case folding.
inline bool simpleSpelling(QStringRef name) {
    for (QChar c : name)
        if (c.unicode() > 0x7f && (c.unicode() < 0x4e00 || c.unicode() > 0x9fff))
            return false;
    return true;
}

// Folded names in result order. Offsets delimit names even for queries that span a block or a row.
class NameColumn {
    static constexpr int blockSize = 256;
    static constexpr int slabSize = 32768;
    struct Slab {
        QString text;
        QVector<int> ends;
    };
    QVector<Slab> slabs_;
    // A wildcard consumes original Unicode scalars. Always verify complex names with the
    // original matcher, even if their folded column does not contain the chosen literal.
    QVector<quint64> complex_;
    QVector<std::array<quint64, 32>> filters_;
    friend class EntryList;
    void reserve(int rows, int units);
    // A query can visit many slices of the same packed column. Build its
    // rejection filter once, then apply it to every surviving slice.
    struct Pattern {
        explicit Pattern(const QString &text, bool includeComplex = false);
        bool includeComplex;
        QString needle;
        QVector<unsigned> required;
    };
    bool matches(int first, int count, int outputRow, const Pattern &query, QVector<int> &rows,
                 const Cancel &cancel) const;

  public:
    void append(int row, QStringRef key, bool complex = false);
    QStringRef key(int row) const;
    bool matches(int first, int count, int outputRow, const QString &needle, QVector<int> &rows,
                 const Cancel &cancel) const {
        return matches(first, count, outputRow, Pattern(needle), rows, cancel);
    }
};
} // namespace sf
