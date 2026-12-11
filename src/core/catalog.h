#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QStringList>
#include <QHash>
#include <QSet>
#include <QVector>
#include <functional>
#include <memory>
#include <sys/stat.h>

namespace sf {
using Cancel = std::function<bool()>;
class IndexWatcher;
struct FileChanges;
struct Scope {
    QByteArray root;
    QVector<QByteArray> excludes;
    QVector<QByteArray> extraRoots{};
    QVector<QByteArray> paths() const;
    void setPaths(QVector<QByteArray> paths);
};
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
    bool directory() const {
        return S_ISDIR(id.mode);
    }
    bool link() const {
        return S_ISLNK(id.mode);
    }
};
struct Catalog {
    Scope scope;
    QHash<QByteArray, Identity> rootIds;
    QDateTime checked;
    QVector<Entry> entries;
    QHash<QByteArray, Identity> directories;
    QSet<QByteArray> hardLinks;
    QStringList issues;
    int skipped = 0;
    int watchCount = 0;
    QString watchError;
    bool nameOrdered = false;
    bool available = false;
    bool cancelled = false;
};
using Snapshot = std::shared_ptr<const Catalog>;

bool within(const QByteArray &path, const QByteArray &root);
QString displayPath(const QByteArray &raw);
QString folded(const QString &text);
bool nameBefore(const Entry &a, const Entry &b);
Snapshot scan(Scope scope, const Cancel &cancel = {}, IndexWatcher *watcher = nullptr);
Snapshot reconcile(const Catalog &previous, const FileChanges &changes, IndexWatcher &watcher,
                   const Cancel &cancel = {});
// Reopens the recorded root and parent chain. The returned path still belongs to the recorded entry.
bool currentEntry(const Catalog &catalog, const Entry &entry);
bool currentEntries(const Catalog &catalog, const QVector<int> &indices);
} // namespace sf
