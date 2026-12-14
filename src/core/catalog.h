#pragma once

#include "core/entries.h"
#include <QByteArray>
#include <QDateTime>
#include <QStringList>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QVector>
#include <functional>
#include <memory>
#include <sys/stat.h>

namespace sf {
class IndexWatcher;
struct FileChanges;
QVector<QByteArray> defaultExclusions();
struct Scope {
    QByteArray root;
    QVector<QByteArray> excludes;
    QVector<QByteArray> extraRoots{};
    QVector<QByteArray> skipHiddenRoots{};
    QVector<QByteArray> disabledDefaultExclusions{};
    QVector<QByteArray> paths() const;
    void setPaths(QVector<QByteArray> paths);
    QByteArray rootFor(const QByteArray &path) const;
    bool allowsDirectory(const QByteArray &parent, const QByteArray &name) const;
};
struct RootStatus {
    int watches = 0;
    QDateTime checked;
    QString watchError;
};
struct Catalog {
    QHash<QByteArray, RootStatus> status;
    Scope scope;
    QHash<QByteArray, Identity> rootIds;
    QDateTime checked;
    EntryList entries;
    QHash<QByteArray, Identity> directories;
    QSet<QByteArray> hardLinks;
    // Raw names remain unambiguous even when two escaped display paths coincide.
    QMap<QByteArray, QString> failures;
    QStringList issues;
    int skipped = 0;
    int watchCount = 0;
    QString watchError;
    bool partial = false;
    bool nameOrdered = false;
    // Only complete enumerations and their reconciled snapshots have all parent keys.
    bool parentsIndexed = false;
    bool available = false;
    bool cancelled = false;
};
using Snapshot = std::shared_ptr<const Catalog>;

bool within(const QByteArray &path, const QByteArray &root);
bool underChangedTree(QByteArray path, const QSet<QByteArray> &trees);
QString displayPath(const QByteArray &raw);
QString folded(const QString &text);
bool nameBefore(const Entry &a, const Entry &b);
struct CacheHints {
    QHash<QByteArray, Identity> directories;
    QHash<QByteArray, QVector<QByteArray>> names;
};
// Return unused heap pages after a large background index, cache or result-list operation.
void releaseIndexScratch(int entries);
bool localIndexLocation(const QByteArray &path);
Scope effectiveScope(Scope scope);
// Extend a partial result only under the same continuous guard. The caller must
// check that guard for changes before publishing each extension.
Snapshot verifyHints(const Scope &scope, const CacheHints &hints, IndexWatcher &guard,
                     const Cancel &cancel = {}, int siblingBudget = 0, const Snapshot &previous = {});
// The callback runs synchronously on the scanner. Never retain the mutable catalog or its entries.
enum class ScanPhase { Reading, Organizing };
using ScanProgress = std::function<void(const Catalog &, ScanPhase)>;
Snapshot scan(Scope scope, const Cancel &cancel = {}, IndexWatcher *watcher = nullptr,
              const ScanProgress &progress = {});
// Owned O_PATH descriptor for an internal absolute directory, without following symlinks.
int openWatchPath(const QByteArray &path);
void retryFailedPaths(const Catalog &view, FileChanges &batch, const Cancel &cancel);
Snapshot reconcile(const Catalog &previous, const FileChanges &changes, IndexWatcher &watcher,
                   QSet<QByteArray> &reusedDirectories, const Cancel &cancel, const Scope *newScope = nullptr);
// Reopens the recorded root and parent chain. The returned path still belongs to the recorded entry.
bool currentEntry(const Catalog &catalog, const Entry &entry);
QVector<int> currentEntries(const Catalog &catalog, const QVector<int> &indices);
} // namespace sf
