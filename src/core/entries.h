#pragma once
#include "core/namecolumn.h"
#include <QByteArray>
#include <QHash>
#include <QSet>
#include <QSharedData>
#include <QString>
#include <QVector>
#include <memory>
#include <iterator>
#include <sys/stat.h>

namespace sf {
struct Identity {
    quint64 device = 0;
    quint64 inode = 0;
    quint32 mode = 0;
    qint32 changeNs = 0; // POSIX nanoseconds are in [0, 999999999].
    qint64 changeSec = 0;
    bool operator==(const Identity &other) const {
        return device == other.device && inode == other.inode && mode == other.mode &&
               changeSec == other.changeSec && changeNs == other.changeNs;
    }
};

// Built by a single directory scan, then shared read-only by entries in any snapshot.
struct EntryNames : QSharedData {
    struct Alternate {
        int displayLength, keyLength, rawOffset, displayOffset = 0;
    };
    // Adjacent siblings normally have the same upper bits. Split the block if they differ.
    quint32 modeHigh = 0;
    // Display order is local to a packed array. Never compare ranks across edited slices.
    int parentSlot = -1;
    qint64 changeBase = 0;
    std::shared_ptr<const NameColumn> column;
    std::shared_ptr<QString> scanText;
    QString &unpackedText() { return scanText ? *scanText : text; }
    const QString &unpackedText() const { return scanText ? *scanText : text; }
    quint64 device = 0;
    QVector<Alternate> alternates;
    QByteArray directory, originalBytes;
    QString displayDirectory, text;
};
class DirectoryEntries;
struct Entry {
    qint64 size = -1;
    qint64 modified = 0;
    bool directory() const { return S_ISDIR(mode_); }
    bool link() const { return S_ISLNK(mode_); }
    Identity identity() const {
        if (!names_)
            return {};
        return {names_->device, inode_, names_->modeHigh | mode_, changeNs_,
                names_->changeBase + changeOffset_};
    }
    QByteArray path() const;
    // Escaped bytes and a leading UTF-8 BOM require the original full-path decoder.
    bool hasRawSpelling() const { return rawOffset() >= 0; }
    const QByteArray &rawParent() const;
    bool samePath(const Entry &other) const;
    int compareRawName(const Entry &other) const;
    const QString &parent() const;
    int parentSlot() const { return names_ ? names_->parentSlot : -1; }
    QByteArray rawName() const;
    QStringRef name() const {
        if (!names_)
            return {};
        const auto *extra = alternate();
        if (names_->column) {
            if (extra && extra->keyLength >= 0)
                return QStringRef(&names_->text, extra->displayOffset, extra->displayLength);
            return names_->column->key(textOffset_);
        }
        return QStringRef(&names_->unpackedText(), textOffset_,
                          extra ? extra->displayLength : lengthOrIndex_);
    }
    QStringRef nameKey() const {
        if (!names_)
            return {};
        if (names_->column)
            return names_->column->key(textOffset_);
        if (lengthOrIndex_ >= 0)
            return QStringRef(&names_->unpackedText(), textOffset_, lengthOrIndex_);
        const auto &extra = *alternate();
        return extra.keyLength < 0
                   ? QStringRef(&names_->unpackedText(), textOffset_, extra.displayLength)
                   : QStringRef(&names_->unpackedText(), textOffset_ + extra.displayLength,
                                extra.keyLength);
    }
  private:
    friend class DirectoryEntries;
    friend class EntryList;
    const EntryNames::Alternate *alternate() const {
        return lengthOrIndex_ >= 0 || !names_ ? nullptr : &names_->alternates.at(-1 - lengthOrIndex_);
    }
    int rawOffset() const {
        const auto *extra = alternate();
        return extra ? extra->rawOffset : -1;
    }
    QExplicitlySharedDataPointer<EntryNames> names_;
    quint64 inode_ = 0;
    quint32 changeOffset_ = 0;
    qint32 changeNs_ = 0;
    int textOffset_ = 0;
    quint16 mode_ = 0;
    // Negative values index the block's alternate spellings, including unusually long names.
    qint16 lengthOrIndex_ = 0;
};

// Initial enumeration accumulates spelling data separately from long-lived directory/watch metadata.
class ScanText {
  public:
    const std::shared_ptr<QString> &reserve(int units);
    ~ScanText();

  private:
    std::shared_ptr<QString> current_;
};

// A builder belongs to one directory and finishes before its entries are published.
class DirectoryEntries {
  public:
    explicit DirectoryEntries(QByteArray parent, ScanText *scanText = nullptr);
    ~DirectoryEntries();
    DirectoryEntries(const DirectoryEntries &) = delete;
    DirectoryEntries &operator=(const DirectoryEntries &) = delete;
    const QByteArray &parentPath() const { return parent_; }
    ScanText *scanText() const { return scanText_; }
    Entry make(const QByteArray &rawName, const Identity &id = {}, qint64 size = -1,
               qint64 modified = 0);

  private:
    void finishBlock();
    ScanText *scanText_;
    QByteArray parent_;
    QString shownParent_;
    QExplicitlySharedDataPointer<EntryNames> block_;
    int count_ = 0;
};

// An initial scan owns one sorted array. File updates reuse unchanged slices of these immutable
// arrays; no published catalog points back to another catalog.
class EntryList {
    // Each packed array owns a parent lookup shared by all surviving slices.
    struct PackedIndex : NameColumn {
        QVector<int> heads, links;
        int parentCount = 0;
    };
    struct Slice {
        QVector<Entry> owner;
        std::shared_ptr<const PackedIndex> keys;
        int offset;
        int endRow; // Exclusive position in the logical result.
    };

  public:
    int size() const { return slices_.isEmpty() ? flat_.size() : slices_.last().endRow; }
    bool isEmpty() const { return size() == 0; }
    const Entry &operator[](int row) const {
        if (slices_.isEmpty())
            return flat_.at(row);
        const int i = sliceFor(row);
        const auto &s = slices_.at(i);
        return s.owner.at(s.offset + row - start(i));
    }
    const Entry &first() const { return (*this)[0]; }
    // A mixed view has no single packed index. Its entries retain their original keys.
    int packedParentCount() const { return keys_ ? keys_->parentCount : 0; }
    QStringRef nameKey(int row) const {
        return keys_ ? keys_->key(row) : (*this)[row].nameKey();
    }
    // Mutable storage is used only while building a fresh scan or a batch of changed entries.
    QVector<Entry> &building() {
        Q_ASSERT(slices_.isEmpty());
        keys_.reset();
        return flat_;
    }
    bool packNames(const Cancel &cancel = {}, bool freshScan = false);
    bool matchingNames(const QString &needle, QVector<int> &rows, const Cancel &cancel,
                       bool includeComplex = false) const;
    int indexOfPath(const QByteArray &path) const;
    const Entry *findPath(const QByteArray &raw) const;
    // Fill the requested parent directories with row numbers in this snapshot.
    bool collectRows(QHash<QByteArray, QVector<int>> &members, const Cancel &cancel) const;
    EntryList updated(const QSet<QByteArray> &removed, QVector<Entry> added, const Cancel &cancel,
                      bool &cancelled, QVector<int> removedRows = {}) const;
    class const_iterator {
      public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = Entry;
        using difference_type = std::ptrdiff_t;
        using pointer = const Entry *;
        using reference = const Entry &;
        const_iterator() = default;
        reference operator*() const { return *ptr_; }
        pointer operator->() const { return ptr_; }
        const_iterator &operator++() {
            if (++ptr_ == stop_)
                nextSlice();
            return *this;
        }
        const_iterator operator++(int) {
            auto old = *this;
            ++*this;
            return old;
        }
        bool operator==(const const_iterator &other) const { return ptr_ == other.ptr_; }
        bool operator!=(const const_iterator &other) const { return !(*this == other); }

      private:
        friend class EntryList;
        explicit const_iterator(const EntryList &list);
        void nextSlice();
        const EntryList *list_ = nullptr;
        pointer ptr_ = nullptr, stop_ = nullptr;
        int slice_ = -1;
    };
    const_iterator cbegin() const { return const_iterator(*this); }
    const_iterator cend() const { return {}; }
    const_iterator begin() const { return cbegin(); }
    const_iterator end() const { return cend(); }

  private:
    static constexpr int stride = 256;
    int start(int slice) const { return slice ? slices_.at(slice - 1).endRow : 0; }
    int sliceFor(int row) const {
        int i = anchors_.at(row / stride);
        while (row >= slices_.at(i).endRow)
            ++i;
        return i;
    }
    int lowerBound(const Entry &entry) const;
    void appendSlice(const QVector<Entry> &owner, const std::shared_ptr<const PackedIndex> &keys,
                     int offset, int length);
    void appendRange(const EntryList &source, int from, int to);
    QVector<Entry> flat_;
    std::shared_ptr<const PackedIndex> keys_;
    QVector<Slice> slices_;
    QVector<int> anchors_;
};
} // namespace sf

Q_DECLARE_TYPEINFO(sf::Entry, Q_RELOCATABLE_TYPE);
