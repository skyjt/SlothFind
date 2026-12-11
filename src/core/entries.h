#pragma once
#include <QByteArray>
#include <QSet>
#include <QString>
#include <QVector>
#include <functional>
#include <iterator>
#include <sys/stat.h>

namespace sf {
using Cancel = std::function<bool()>;
struct Identity {
    quint64 device = 0;
    quint64 inode = 0;
    quint32 mode = 0;
    qint64 changeSec = 0;
    long changeNs = 0;
};
struct Entry {
    QByteArray path;
    QString name;
    QString parent;
    QString nameKey;
    Identity id;
    qint64 size = -1;
    qint64 modified = 0;
    bool directory() const { return S_ISDIR(id.mode); }
    bool link() const { return S_ISLNK(id.mode); }
};

// An initial scan owns one sorted array. File updates reuse unchanged slices of these immutable
// arrays; no published catalog points back to another catalog.
class EntryList {
    struct Slice {
        QVector<Entry> owner;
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
    // Mutable storage is used only while building a fresh scan or a batch of changed entries.
    QVector<Entry> &building() {
        Q_ASSERT(slices_.isEmpty());
        return flat_;
    }
    const Entry *findPath(const QByteArray &raw) const;
    EntryList updated(const QSet<QByteArray> &removed, const QVector<Entry> &added, const Cancel &cancel,
                      bool &cancelled) const;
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
    void appendSlice(const QVector<Entry> &owner, int offset, int length);
    void appendRange(const EntryList &source, int from, int to);
    QVector<Entry> flat_;
    QVector<Slice> slices_;
    QVector<int> anchors_;
};
} // namespace sf
