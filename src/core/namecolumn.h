#pragma once
#include <QString>
#include <QVector>
#include <functional>
#include <array>

namespace sf {
using Cancel = std::function<bool()>;

// Folded names in result order. Offsets delimit names even for queries that span a block or a row.
class NameColumn {
    static constexpr int blockSize = 256;
    static constexpr int slabSize = 32768;
    struct Slab {
        QString text;
        QVector<int> ends;
    };
    QVector<Slab> slabs_;
    QVector<std::array<quint64, 32>> filters_;
    friend class EntryList;
    void reserve(int rows, int units);
    // A query can visit many slices of the same packed column. Build its
    // rejection filter once, then apply it to every surviving slice.
    struct Pattern {
        explicit Pattern(const QString &text);
        QString needle;
        QVector<unsigned> required;
    };
    bool matches(int first, int count, int outputRow, const Pattern &query, QVector<int> &rows,
                 const Cancel &cancel) const;

  public:
    void append(int row, QStringRef key);
    QStringRef key(int row) const;
    bool matches(int first, int count, int outputRow, const QString &needle, QVector<int> &rows,
                 const Cancel &cancel) const {
        return matches(first, count, outputRow, Pattern(needle), rows, cancel);
    }
};
} // namespace sf
