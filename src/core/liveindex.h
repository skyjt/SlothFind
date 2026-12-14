#pragma once

#include "core/catalog.h"
#include <QMutex>
#include <QSet>

namespace sf {
// One batch describes paths to reconcile with the current filesystem, independent of event order.
struct FileChanges {
    QSet<QByteArray> paths, subtrees, changedNames;
    // Still revoke the entire subtree immediately. Only the worker may narrow the update.
    QSet<QByteArray> directoryAttributes;
    QHash<quint32, QByteArray> departures;
    QHash<QByteArray, QByteArray> moves;
    QSet<QByteArray> ambiguous;
    bool rebuild = false;
    bool retry = false;
    bool empty() const { return !rebuild && paths.isEmpty(); }
    void add(const QByteArray &path, bool subtree, bool changedName = false);
    void addDirectoryAttributes(const QByteArray &path);
    void move(const QByteArray &path, quint32 cookie, bool from);
    void merge(const FileChanges &next);
    void mergeForCache(const FileChanges &next);
};

class IndexWatcher {
  public:
    IndexWatcher();
    ~IndexWatcher();
    IndexWatcher(const IndexWatcher &) = delete;
    IndexWatcher &operator=(const IndexWatcher &) = delete;
    int descriptor() const { return fd_; }
    int count() const { return watches_.size(); }
    QString error() const { return error_; }
    void setScope(const Scope &scope) {
        scope_ = scope;
    }
    // An empty child watches these directory contents. A named child guards one root ancestor.
    void observe(int directoryFd, const QByteArray &base, const QByteArray &child = {});
    void drain(FileChanges &changes);
    void retryWatches(const Scope &scope, FileChanges &batch, const Cancel &cancel);
    void forget(const QSet<QByteArray> &subtrees, const Scope *newScope = nullptr);
    void recordCoverage(Catalog &view, const FileChanges *batch = nullptr) const;

  private:
    struct Watch {
        QByteArray base;
        QSet<QByteArray> edges;
        bool contents = false;
    };
    int fd_;
    // Startup preview workers add guards while the UI consumes their events.
    // All other lifecycle operations remain single-owner.
    QMutex watchMutex_;
    QByteArray quotaPath_;
    QString error_;
    QHash<int, Watch> watches_;
    QSet<int> retired_;
    QSet<QByteArray> failedWatches_;
    Scope scope_;
};

// The caller serializes reads and updates. Drain after each scan before waiting on the descriptor:
// the worker may already have buffered events from the kernel.
class LiveIndex {
  public:
    explicit LiveIndex(Scope scope) : scope_(std::move(scope)) {}
    Snapshot refresh(const Cancel &cancel = {}, const ScanProgress &progress = {});
    Snapshot update(const FileChanges &changes, const Cancel &cancel = {});
    Snapshot changeScope(const Scope &scope, FileChanges batch = {}, const Cancel &cancel = {});
    void drain(FileChanges &changes);
    bool lastWasFull() const { return lastFull_; }
    // Retire this index but keep guarding its displayed rows during a manual rescan.
    std::unique_ptr<IndexWatcher> takeWatcher() { return std::move(watcher_); }
    const QSet<QByteArray> &reusedDirectories() const { return reusedDirectories_; }
    int descriptor() const { return watcher_ ? watcher_->descriptor() : -1; }

  private:
    bool lastFull_ = false;
    Scope scope_;
    Snapshot snapshot_;
    std::unique_ptr<IndexWatcher> watcher_;
    QSet<QByteArray> reusedDirectories_;
    FileChanges duringScan_;
};
} // namespace sf
