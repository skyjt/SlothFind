#pragma once
#include "core/liveindex.h"
#include "core/query.h"

struct sqlite3;
namespace sf {
QByteArray cacheDirectory();
QByteArray scopeDigest(const Scope &scope);

// One owner holds the writer lock for this cache. A reader opens a separate, short-lived connection.
class IndexCache {
  public:
    explicit IndexCache(QByteArray directory = cacheDirectory());
    ~IndexCache();
    IndexCache(const IndexCache &) = delete;
    IndexCache &operator=(const IndexCache &) = delete;
    bool open(const Scope &scope);
    bool store(const Catalog &catalog, const FileChanges &changes, const Cancel &cancel = {});
    bool needsRebuild() const { return needsRebuild_; }
    QString error() const { return error_; }
    qint64 generation() const { return generation_; }
    static CacheHints hints(const QByteArray &directory, const Scope &scope, const Search &query,
                            const Cancel &cancel = {});

  private:
    void closeDatabase();
    QByteArray directory_, digest_;
    QString error_;
    sqlite3 *db_ = nullptr;
    bool needsRebuild_ = false;
    int lock_ = -1;
    qint64 generation_ = 0;
};
} // namespace sf
