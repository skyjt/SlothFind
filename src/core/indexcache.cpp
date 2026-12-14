#include "core/indexcache.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <sqlite3.h>
#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace sf {
namespace {
struct Failure {
    int code;
    QString message;
};
void check(sqlite3 *db, int rc) {
    if (rc == SQLITE_OK)
        return;
    switch (rc) {
    case SQLITE_FULL:
        throw Failure{rc, QStringLiteral("缓存磁盘空间不足")};
    case SQLITE_READONLY:
        throw Failure{rc, QStringLiteral("索引缓存只读")};
    case SQLITE_BUSY:
    case SQLITE_LOCKED:
        throw Failure{rc, QStringLiteral("索引缓存正被占用")};
    default:
        throw Failure{rc, QString::fromUtf8(db ? sqlite3_errmsg(db) : sqlite3_errstr(rc))};
    }
}
void sql(sqlite3 *db, const char *query) {
    check(db, sqlite3_exec(db, query, nullptr, nullptr, nullptr));
}
class Statement {
  public:
    Statement(sqlite3 *db, const char *sql) : db_(db) {
        check(db, sqlite3_prepare_v2(db, sql, -1, &s_, nullptr));
    }
    ~Statement() { sqlite3_finalize(s_); }
    Statement(const Statement &) = delete;
    Statement &operator=(const Statement &) = delete;
    void blob(int n, const QByteArray &v) {
        check(db_, sqlite3_bind_blob(s_, n, v.constData(), v.size(), SQLITE_TRANSIENT));
    }
    void number(int n, qint64 v) { check(db_, sqlite3_bind_int64(s_, n, v)); }
    void text(int n, const QByteArray &v) {
        check(db_, sqlite3_bind_text(s_, n, v.constData(), v.size(), SQLITE_TRANSIENT));
    }
    qint64 number(int n) const { return sqlite3_column_int64(s_, n); }
    QByteArray bytes(int n) const {
        return QByteArray(static_cast<const char *>(sqlite3_column_blob(s_, n)),
                          sqlite3_column_bytes(s_, n));
    }
    bool next() {
        const int rc = sqlite3_step(s_);
        if (rc == SQLITE_ROW)
            return true;
        if (rc != SQLITE_DONE)
            check(db_, rc);
        return false;
    }
    void reset() { check(db_, sqlite3_reset(s_)); }
    void run() {
        next();
        reset();
    }

  private:
    sqlite3 *db_;
    sqlite3_stmt *s_ = nullptr;
};
void checkpoint(const Cancel &cancel) {
    if (cancel && cancel())
        throw Failure{SQLITE_INTERRUPT, {}};
}
bool privateFile(const QByteArray &path, bool missingOK) {
    struct stat st {};
    if (::lstat(path.constData(), &st))
        return missingOK && errno == ENOENT;
    return S_ISREG(st.st_mode) && st.st_uid == ::geteuid() && st.st_nlink == 1 && !(st.st_mode & 0077);
}
bool privateDirectory(const QByteArray &dir) {
    struct stat st {};
    return !::lstat(dir.constData(), &st) && S_ISDIR(st.st_mode) && st.st_uid == ::geteuid() &&
           !(st.st_mode & 0077) &&
           QFile::encodeName(QDir(QFile::decodeName(dir)).canonicalPath()) == dir;
}
void refuse(const QString &why) { throw Failure{SQLITE_CANTOPEN, why}; }
void createPrivateFile(const QByteArray &file) {
    int fd = ::open(file.constData(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd >= 0)
        ::close(fd);
    else if (errno != EEXIST)
        refuse(QStringLiteral("无法创建索引文件"));
    if (!privateFile(file, false))
        refuse(QStringLiteral("索引文件的属主或权限不适用"));
}
const QList<QByteArray> suffixes{"-journal", "-wal", "-shm", ""};
bool validFiles(const QByteArray &file) {
    for (const auto &suffix : suffixes)
        if (!privateFile(file + suffix, true))
            return false;
    return true;
}
void discard(const QByteArray &file) {
    // Validate the entire set before removing any part of the previous generation.
    if (!validFiles(file))
        refuse(QStringLiteral("缓存目录中存在不适用的索引文件"));
    for (const auto &suffix : suffixes)
        if (::unlink((file + suffix).constData()) && errno != ENOENT)
            refuse(QStringLiteral("无法清理旧索引"));
}
QByteArray parentOf(const QByteArray &path) { return path.left(qMax(1, path.lastIndexOf('/'))); }
QByteArray nameOf(const QByteArray &path) { return path.mid(path.lastIndexOf('/') + 1); }
struct Directory {
    QByteArray path;
    qint64 id;
    quint64 dev, ino;
};
void writeEntry(Statement &put, qint64 dir, const QByteArray &name, const Entry &e) {
    const auto id = e.identity();
    put.number(1, dir);
    put.blob(2, name);
    put.text(3, e.nameKey().toUtf8());
    put.number(4, id.device);
    put.number(5, id.inode);
    put.number(6, id.mode);
    put.number(7, id.changeSec);
    put.number(8, id.changeNs);
    put.number(9, e.size);
    put.number(10, e.modified);
    put.run();
}
bool sameRecord(const Statement &row, const Entry &e) {
    const auto id = e.identity();
    return quint64(row.number(1)) == id.device && quint64(row.number(2)) == id.inode &&
           row.number(3) == id.mode && row.number(4) == id.changeSec && row.number(5) == id.changeNs &&
           row.number(6) == e.size && row.number(7) == e.modified;
}
// A null filter means a complete reconciliation. Paths are BLOBs, so a range on
// the unique path index handles arbitrary bytes and never matches a sibling prefix.
QVector<Directory> storedDirectories(sqlite3 *db, const QSet<QByteArray> *trees, const Cancel &cancel) {
    QVector<Directory> old;
    const auto collect = [&](Statement &list) {
        while (list.next()) {
            checkpoint(cancel);
            old.append({list.bytes(0), list.number(1), quint64(list.number(2)), quint64(list.number(3))});
        }
    };
    if (!trees) {
        Statement list(db, "SELECT path,id,dev,ino FROM dirs ORDER BY id");
        collect(list);
    } else {
        Statement list(db, "SELECT path,id,dev,ino FROM dirs WHERE path=? "
                           "UNION ALL SELECT path,id,dev,ino FROM dirs WHERE path>=? AND path<?");
        for (const auto &root : *trees) {
            checkpoint(cancel);
            if (underChangedTree(parentOf(root), *trees))
                continue;
            list.blob(1, root);
            list.blob(2, root + '/');
            list.blob(3, root + '0'); // '/' + 1 is the exclusive end of the descendant prefix.
            collect(list);
            list.reset();
        }
        std::sort(old.begin(), old.end(), [](const Directory &a, const Directory &b) {
            return a.id < b.id;
        });
    }
    return old;
}
void storeDirectories(sqlite3 *db, const Catalog &c, const QSet<QByteArray> *trees,
                      Statement &put, Statement &remove, const Cancel &cancel) {
    const auto old = storedDirectories(db, trees, cancel);
    QHash<QByteArray, QVector<int>> members;
    if (!trees)
        members.reserve(c.directories.size() + c.rootIds.size());
    const auto include = [&](const QHash<QByteArray, Identity> &dirs) {
        for (auto it = dirs.cbegin(); it != dirs.cend(); ++it) {
            checkpoint(cancel);
            if (!trees || underChangedTree(it.key(), *trees))
                members.insert(it.key(), {}); // Keep empty directories for later file deltas.
        }
    };
    include(c.rootIds);
    include(c.directories);
    if (!c.entries.collectRows(members, cancel))
        throw Failure{SQLITE_INTERRUPT, {}};
    Statement addDir(db, "INSERT INTO dirs(path,dev,ino) VALUES(?,?,?)");
    Statement updateDir(db, "UPDATE dirs SET dev=?,ino=? WHERE id=?");
    Statement entries(db, "SELECT name,dev,ino,mode,ctime,ns,size,mtime FROM entries WHERE parent=?");
    const auto storeDirectory = [&](const Directory &previous, const QVector<int> &rows) {
        checkpoint(cancel);
        const auto &path = previous.path;
        const auto root = c.rootIds.constFind(path);
        const auto id = root != c.rootIds.cend() ? root.value() : c.directories.value(path);
        qint64 dir = previous.id;
        if (!dir) {
            addDir.blob(1, path);
            addDir.number(2, id.device);
            addDir.number(3, id.inode);
            addDir.run();
            dir = sqlite3_last_insert_rowid(db);
        } else if (previous.dev != id.device || previous.ino != id.inode) {
            updateDir.number(1, id.device);
            updateDir.number(2, id.inode);
            updateDir.number(3, dir);
            updateDir.run();
        }
        // Compare a single directory at a time. Unchanged rows cause no SQLite writes.
        if (!previous.id) {
            for (int row : rows) {
                checkpoint(cancel);
                const auto &e = c.entries[row];
                writeEntry(put, dir, e.rawName(), e);
            }
            return;
        }
        QHash<QByteArray, int> remaining;
        remaining.reserve(rows.size());
        for (int row : rows) {
            checkpoint(cancel);
            remaining.insert(c.entries[row].rawName(), row);
        }
        QVector<QByteArray> deleted;
        entries.number(1, dir);
        while (entries.next()) {
            checkpoint(cancel);
            const auto name = entries.bytes(0);
            auto found = remaining.find(name);
            if (found == remaining.end())
                deleted.append(name);
            else if (sameRecord(entries, c.entries[*found]))
                remaining.erase(found);
        }
        entries.reset();
        for (const auto &name : deleted) {
            checkpoint(cancel);
            remove.number(1, dir);
            remove.blob(2, name);
            remove.run();
        }
        for (auto e = remaining.cbegin(); e != remaining.cend(); ++e) {
            checkpoint(cancel);
            writeEntry(put, dir, e.key(), c.entries[*e]);
        }
    };
    // entries is clustered by (parent, name). Visit existing parents in primary
    // key order, then append new ones, regardless of the catalog hash seed.
    Statement removeDir(db, "DELETE FROM dirs WHERE id=?");
    for (const auto &dir : old) {
        checkpoint(cancel);
        auto it = members.find(dir.path);
        if (it == members.end()) {
            removeDir.number(1, dir.id);
            removeDir.run(); // ON DELETE CASCADE removes this directory's entries.
        } else {
            storeDirectory(dir, it.value());
            members.erase(it);
        }
    }
    for (auto it = members.cbegin(); it != members.cend(); ++it)
        storeDirectory({it.key(), 0, 0, 0}, it.value());
}
void storePaths(sqlite3 *db, const Catalog &c, const FileChanges &changes, Statement &put,
                Statement &remove, const Cancel &cancel) {
    Statement lookup(db, "SELECT id FROM dirs WHERE path=?");
    Statement existing(db, "SELECT name,dev,ino,mode,ctime,ns,size,mtime FROM entries "
                           "WHERE parent=? AND name=?");
    QSet<QByteArray> paths;
    for (const auto &path : changes.paths) {
        // Children of reconciled directories are already accounted for. The
        // directory's own entry and its parent's metadata live outside that tree.
        const auto parent = parentOf(path);
        if (!underChangedTree(parent, changes.subtrees)) {
            paths.insert(path);
            paths.insert(parent);
        }
    }
    for (const auto &path : paths) {
        checkpoint(cancel);
        const auto parent = parentOf(path);
        lookup.blob(1, parent);
        const qint64 dir = lookup.next() ? lookup.number(0) : 0;
        lookup.reset();
        if (!dir)
            continue;
        const auto name = nameOf(path);
        if (const auto *entry = c.entries.findPath(path)) {
            existing.number(1, dir);
            existing.blob(2, name);
            const bool same = existing.next() && sameRecord(existing, *entry);
            existing.reset();
            if (!same)
                writeEntry(put, dir, name, *entry);
        } else {
            remove.number(1, dir);
            remove.blob(2, name);
            remove.run();
        }
    }
}
constexpr int version = 1;
void createSchema(sqlite3 *db, const QByteArray &digest) {
    sql(db,
        "BEGIN IMMEDIATE;"
        "CREATE TABLE meta(scope BLOB NOT NULL,generation INTEGER NOT NULL);"
        "CREATE TABLE dirs(id INTEGER PRIMARY KEY,path BLOB NOT NULL UNIQUE,dev INTEGER,ino INTEGER);"
        "CREATE TABLE entries(parent INTEGER REFERENCES dirs(id) ON DELETE CASCADE,name BLOB NOT NULL,"
        "key TEXT NOT NULL,dev INTEGER,ino INTEGER,mode INTEGER,ctime INTEGER,ns INTEGER,size INTEGER,"
        "mtime INTEGER,PRIMARY KEY(parent,name)) WITHOUT ROWID; PRAGMA user_version=1");
    Statement meta(db, "INSERT INTO meta VALUES(?,0)");
    meta.blob(1, digest);
    meta.run();
    sql(db, "COMMIT");
}
} // namespace

QByteArray cacheDirectory() {
    return QFile::encodeName(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
                             "/slothfind");
}
QByteArray scopeDigest(const Scope &scope) {
    const auto effective = effectiveScope(scope);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData("local-inotify/name-nfc-casefold-v1");
    auto paths = effective.paths();
    std::sort(paths.begin(), paths.end());
    for (const auto &path : paths) {
        hash.addData(effective.skipHiddenRoots.contains(path) ? "\0r" : "\0h", 2);
        hash.addData(path);
    }
    for (const auto &path : effective.excludes) {
        hash.addData("\0x", 2);
        hash.addData(path);
    }
    for (const auto &rule : defaultExclusions()) {
        if (effective.disabledDefaultExclusions.contains(rule))
            continue;
        hash.addData("\0d", 2);
        hash.addData(rule == "~/.cache" ? QFile::encodeName(QDir::home().filePath(".cache")) : rule);
    }
    return hash.result();
}
IndexCache::IndexCache(QByteArray directory) : directory_(std::move(directory)) {}
IndexCache::~IndexCache() {
    closeDatabase();
    if (lock_ >= 0)
        ::close(lock_);
}
void IndexCache::closeDatabase() {
    if (db_)
        sqlite3_close(db_);
    db_ = nullptr;
    generation_ = 0;
}
bool IndexCache::open(const Scope &scope) {
    closeDatabase();
    error_.clear();
    needsRebuild_ = false;
    digest_ = scopeDigest(scope);
    const auto file = directory_ + "/index.db";
    try {
        if (scope.paths().isEmpty() && ::access(directory_.constData(), F_OK) && errno == ENOENT)
            return true;
        if (!directory_.startsWith('/') || !QDir().mkpath(QFile::decodeName(parentOf(directory_))) ||
            (::mkdir(directory_.constData(), 0700) && errno != EEXIST) ||
            !privateDirectory(directory_) || !localIndexLocation(directory_))
            refuse(QStringLiteral("缓存位置需要可访问的本机私有目录"));
        if (lock_ < 0) {
            const auto path = directory_ + "/writer.lock";
            createPrivateFile(path);
            int fd = ::open(path.constData(), O_RDWR | O_NOFOLLOW | O_CLOEXEC);
            if (fd < 0 || ::flock(fd, LOCK_EX | LOCK_NB)) {
                if (fd >= 0)
                    ::close(fd);
                refuse(QStringLiteral("索引缓存写入锁不可用"));
            }
            lock_ = fd;
        }
        if (!validFiles(file))
            refuse(QStringLiteral("缓存文件权限或类型不适用"));
        if (scope.paths().isEmpty()) {
            discard(file);
            return true;
        }
        for (int attempt = 0; attempt < 2; ++attempt) {
            createPrivateFile(file);
            check(nullptr, sqlite3_open_v2(file.constData(), &db_, SQLITE_OPEN_READWRITE, nullptr));
            try {
                // A short-lived preview reader can still hold a shared lock at COMMIT.
                // Wait on the writer thread only, never on the search or GUI thread.
                check(db_, sqlite3_busy_timeout(db_, 250));
                sql(db_, "PRAGMA journal_mode=DELETE; PRAGMA synchronous=FULL; PRAGMA foreign_keys=ON");
                Statement v(db_, "PRAGMA user_version");
                v.next();
                const int schema = v.number(0);
                v.reset();
                if (!schema)
                    createSchema(db_, digest_);
                if (schema && schema != version)
                    throw Failure{SQLITE_SCHEMA, QStringLiteral("旧版缓存")};
                Statement meta(db_, "SELECT scope,generation FROM meta");
                if (!meta.next() || meta.bytes(0) != digest_)
                    throw Failure{SQLITE_SCHEMA, QStringLiteral("范围已变化")};
                generation_ = meta.number(1);
                // Prepare a real lookup to detect missing tables/columns before advertising a usable
                // cache.
                Statement verify(
                    db_, "SELECT e.name,e.key,e.dev,e.ino,e.mode,e.ctime,e.ns,e.size,e.mtime,"
                         "d.id,d.path,d.dev,d.ino FROM entries e JOIN dirs d ON e.parent=d.id LIMIT 0");
                return true;
            } catch (const Failure &f) {
                closeDatabase();
                if (attempt || (f.code != SQLITE_SCHEMA && f.code != SQLITE_NOTADB &&
                                f.code != SQLITE_CORRUPT && f.code != SQLITE_ERROR))
                    throw;
                discard(file);
            }
        }
    } catch (const Failure &f) {
        closeDatabase();
        error_ = f.message;
    }
    return false;
}
bool IndexCache::store(const Catalog &c, const FileChanges &changes, const Cancel &cancel) {
    if (!db_ || scopeDigest(c.scope) != digest_ || c.cancelled)
        return false;
    try {
        checkpoint(cancel);
        sql(db_, "BEGIN IMMEDIATE");
        const int before = sqlite3_total_changes(db_);
        Statement put(db_,
                      "INSERT OR REPLACE INTO entries(parent,name,key,dev,ino,mode,ctime,ns,size,mtime)"
                      " VALUES(?,?,?,?,?,?,?,?,?,?)");
        Statement remove(db_, "DELETE FROM entries WHERE parent=? AND name=?");
        const bool full = !generation_ || changes.rebuild || changes.subtrees.contains("/");
        if (full || !changes.subtrees.isEmpty())
            storeDirectories(db_, c, full ? nullptr : &changes.subtrees, put, remove, cancel);
        if (!full)
            storePaths(db_, c, changes, put, remove, cancel);
        const bool changed = !generation_ || sqlite3_total_changes(db_) != before;
        if (changed)
            sql(db_, "UPDATE meta SET generation=generation+1");
        checkpoint(cancel);
        sql(db_, "COMMIT");
        generation_ += changed;
        if (full) {
            // Only trim the writer after a full commit. Live edits can reuse their hot pages.
            sqlite3_db_release_memory(db_);
            releaseIndexScratch(c.entries.size());
        }
        error_.clear();
        return true;
    } catch (const Failure &f) {
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        error_ = f.message;
        if (f.code == SQLITE_CORRUPT || f.code == SQLITE_NOTADB) {
            closeDatabase();
            try {
                discard(directory_ + "/index.db");
                needsRebuild_ = true;
            } catch (const Failure &e) {
                error_ = e.message;
            }
        }
        return false;
    }
}
CacheHints IndexCache::hints(const QByteArray &directory, const Scope &scope, const Search &query,
                             const Cancel &cancel) {
    CacheHints out;
    const auto file = directory + "/index.db";
    if (!privateDirectory(directory) || !validFiles(file) || !privateFile(file, false))
        return {};
    sqlite3 *raw = nullptr;
    const int rc = sqlite3_open_v2(file.constData(), &raw, SQLITE_OPEN_READONLY, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> connection(raw, sqlite3_close);
    if (rc != SQLITE_OK)
        return {};
    if (cancel)
        sqlite3_progress_handler(
            raw, 1024, [](void *ctx) { return (*static_cast<const Cancel *>(ctx))() ? 1 : 0; },
            const_cast<Cancel *>(&cancel));
    try {
        sql(raw, "BEGIN");
        Statement v(raw, "PRAGMA user_version");
        if (!v.next() || v.number(0) != version)
            return {};
        Statement meta(raw, "SELECT scope,generation FROM meta");
        if (!meta.next() || meta.bytes(0) != scopeDigest(scope) || meta.number(1) < 1)
            return {};
        // A literal narrows candidate I/O. The common search engine still decides every visible row.
        const auto parsed = search(Catalog{}, query);
        if (!parsed.error.isEmpty())
            return {};
        QString term;
        for (const auto &part : parsed.literals + parsed.exactLiterals)
            if (!part.contains('/') && part.size() > term.size())
                term = part;
        const bool literal = !term.isEmpty();
        Statement candidates(
            raw, literal ? "SELECT d.path,e.name FROM entries e JOIN dirs d ON d.id=e.parent WHERE "
                           "instr(e.key,?)>0 LIMIT 256"
                         : "SELECT d.path,e.name FROM entries e JOIN dirs d ON d.id=e.parent LIMIT 256");
        if (literal)
            candidates.text(1, folded(term).toUtf8());
        while (candidates.next()) {
            checkpoint(cancel);
            out.names[candidates.bytes(0)].append(candidates.bytes(1));
        }
        Statement dir(raw, "SELECT dev,ino FROM dirs WHERE path=?");
        for (auto it = out.names.cbegin(); it != out.names.cend(); ++it) {
            auto path = it.key();
            while (path.startsWith('/') && !path.contains('\0') && !out.directories.contains(path)) {
                dir.blob(1, path);
                const bool found = dir.next();
                if (found)
                    out.directories.insert(
                        path, {quint64(dir.number(0)), quint64(dir.number(1)), S_IFDIR, 0, 0});
                dir.reset();
                if (!found || path == "/")
                    break;
                path = parentOf(path);
            }
        }
    } catch (const Failure &) {
        return {};
    }
    return out;
}
} // namespace sf
