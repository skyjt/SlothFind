#include "core/indexcache.h"
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <fcntl.h>
#include <signal.h>
#include <sqlite3.h>
#include <thread>
#include <sys/wait.h>
#include <unistd.h>

namespace {
bool put(const QByteArray &path, QByteArray data = "x") {
    int fd = ::open(path.constData(), O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (fd < 0)
        return false;
    bool ok = ::write(fd, data.constData(), data.size()) == data.size();
    return ::close(fd) == 0 && ok;
}
sf::FileChanges all() {
    sf::FileChanges c;
    c.rebuild = true;
    return c;
}
struct Tree {
    QTemporaryDir temp;
    QByteArray base = QFile::encodeName(temp.path()), root = base + "/tree", dir = base + "/cache";
    sf::Scope scope{root, {}};
    Tree() { ::mkdir(root, 0700); }
    sf::CacheHints hints(const QString &text = {}) const {
        sf::Search query;
        query.text = text;
        return sf::IndexCache::hints(dir, scope, query);
    }
};
} // namespace
class CacheTest : public QObject {
    Q_OBJECT
  private slots:
    void hiddenDirectoryPreviewsRespectScope() {
        Tree tree;
        const auto hidden = tree.root + "/.资料";
        QVERIFY(!::mkdir(hidden, 0700) && put(hidden + "/报告"));
        sf::IndexCache cache(tree.dir);
        QVERIFY(cache.open(tree.scope) && cache.store(*sf::scan(tree.scope), all()));
        auto hints = tree.hints();
        hints.names[tree.root] += QVector<QByteArray>{".", ".."};
        sf::IndexWatcher guard;
        const auto preview = sf::verifyHints(tree.scope, hints, guard);
        QVERIFY(preview);
        QCOMPARE(preview->entries.size(), 2);
        for (const auto &entry : preview->entries)
            QVERIFY(sf::currentEntry(*preview, entry));

        tree.scope.skipHiddenRoots = {tree.root};
        QVERIFY(tree.hints().names.isEmpty());
        sf::IndexWatcher next;
        QVERIFY(!sf::verifyHints(tree.scope, hints, next));
        QVERIFY(cache.open(tree.scope));
        QCOMPARE(cache.generation(), qint64(0));
    }
    void reenabledExclusionsInvalidateCacheAndOldHints() {
        Tree tree;
        const auto modules = tree.root + "/node_modules", sub = modules + "/pkg";
        QVERIFY(!::mkdir(modules, 0700) && !::mkdir(sub, 0700) && put(sub + "/report"));
        tree.scope.disabledDefaultExclusions = {"node_modules", ".git"};
        sf::IndexCache cache(tree.dir);
        QVERIFY(cache.open(tree.scope) && cache.store(*sf::scan(tree.scope), all()));
        const auto hints = tree.hints();
        QCOMPARE(hints.names.value(sub), QVector<QByteArray>{"report"});
        tree.scope.disabledDefaultExclusions = {".git", "node_modules"};
        QCOMPARE(tree.hints().names, hints.names);
        tree.scope.disabledDefaultExclusions = {".git"};
        QVERIFY(tree.hints().names.isEmpty());
        sf::IndexWatcher guard;
        QVERIFY(!sf::verifyHints(tree.scope, hints, guard));
        QVERIFY(cache.open(tree.scope));
        QCOMPARE(cache.generation(), qint64(0));
    }
    void fullStoreKeepsRootsAndEmptyDirectories() {
        Tree tree;
        const auto other = tree.base + "/other";
        const auto nested = tree.root + "/nested";
        const auto empty = other + "/empty";
        tree.scope.extraRoots = {other, nested};
        QVERIFY(!::mkdir(other, 0700) && !::mkdir(nested, 0700) && !::mkdir(empty, 0700));
        for (const auto &root : tree.scope.paths())
            QVERIFY(put(root + "/report"));

        sf::IndexCache cache(tree.dir);
        QVERIFY(cache.open(tree.scope));
        const auto view = sf::scan(tree.scope);
        QVERIFY(cache.store(*view, all()));
        QVERIFY(cache.store(*view, all()));
        QCOMPARE(cache.generation(), qint64(1));
        const auto names = tree.hints("report").names;
        for (const auto &root : tree.scope.paths())
            QCOMPARE(names.value(root), QVector<QByteArray>{"report"});

        // An empty directory still needs an ID for its first incremental insert.
        const auto file = empty + "/report";
        QVERIFY(put(file));
        sf::FileChanges delta;
        delta.add(file, false);
        QVERIFY(cache.store(*sf::scan(tree.scope), delta));
        QCOMPARE(tree.hints("report").names.value(empty), QVector<QByteArray>{"report"});
        QVERIFY(!::unlink(file));
        QVERIFY(cache.store(*sf::scan(tree.scope), all()));
        QCOMPARE(tree.hints("report").names, names);
    }
    void subtreeDeltaMovesDeletesAndKeepsSiblingPrefixes() {
        Tree tree;
        const auto src = tree.root + "/班组", dst = tree.root + "/新";
        const auto old = src + "/a", neighbor = old + "0", next = dst + "/\xff";
        QVERIFY(!::mkdir(src, 0700) && !::mkdir(dst, 0700));
        QVERIFY(!::mkdir(old, 0700) && !::mkdir(neighbor, 0700));
        QVERIFY(!::mkdir(old + "/deep", 0700) && !::mkdir(old + "/empty", 0700));
        QVERIFY(put(old + "/deep/报告") && put(neighbor + "/原名"));
        sf::IndexCache cache(tree.dir);
        QVERIFY(cache.open(tree.scope) && cache.store(*sf::scan(tree.scope), all()));
        QVERIFY(!::rename(old, next));
        // An unreported sibling change must not leak through an over-broad prefix query.
        QVERIFY(!::rename(neighbor + "/原名", neighbor + "/新名"));
        sf::FileChanges move;
        move.add(old, true);
        move.add(next, true);
        move.add(next + "/deep", true);
        move.add(next + "/deep/报告", false);
        const auto view = sf::scan(tree.scope);
        QVERIFY(cache.store(*view, move));
        QCOMPARE(tree.hints("报告").names.keys(), QList<QByteArray>{next + "/deep"});
        QCOMPARE(tree.hints("原名").names.keys(), QList<QByteArray>{neighbor});
        QVERIFY(tree.hints("新名").names.isEmpty());
        QCOMPARE(cache.generation(), qint64(2));
        QVERIFY(cache.store(*view, move));
        QCOMPARE(cache.generation(), qint64(2));

        sf::FileChanges sibling;
        sibling.add(neighbor + "/原名", false);
        sibling.add(neighbor + "/新名", false);
        QVERIFY(cache.store(*view, sibling));
        QCOMPARE(tree.hints("新名").names.keys(), QList<QByteArray>{neighbor});
        QVERIFY(cache.store(*view, all()));
        QCOMPARE(cache.generation(), qint64(3)); // No metadata left to repair.

        const auto first = next + "/empty/first";
        QVERIFY(put(first));
        sf::FileChanges file;
        file.add(first, false);
        QVERIFY(cache.store(*sf::scan(tree.scope), file));
        QCOMPARE(tree.hints("first").names.keys(), QList<QByteArray>{next + "/empty"});
        QVERIFY(!::rename(next, tree.base + "/gone") && put(next));
        sf::FileChanges removed;
        removed.add(next, true);
        const auto final = sf::scan(tree.scope);
        QVERIFY(cache.store(*final, removed));
        QVERIFY(tree.hints("first").names.isEmpty() && tree.hints("报告").names.isEmpty());
        QCOMPARE(tree.hints("新名").names.keys(), QList<QByteArray>{neighbor});
        const auto generation = cache.generation();
        QVERIFY(cache.store(*final, all()));
        QCOMPARE(cache.generation(), generation);
    }
    void subtreePermissionAndRootRecovery() {
        if (!::getuid())
            QSKIP("Run as an ordinary user for permission checks");
        Tree tree;
        const auto parent = tree.root + "/a", nested = parent + "/sub";
        tree.scope.extraRoots = {nested};
        QVERIFY(!::mkdir(parent, 0700) && !::mkdir(nested, 0700));
        QVERIFY(put(nested + "/secret"));
        sf::IndexCache cache(tree.dir);
        QVERIFY(cache.open(tree.scope) && cache.store(*sf::scan(tree.scope), all()));
        sf::FileChanges delta;
        delta.add(parent, true);
        const auto saved = tree.hints();
        QVERIFY(saved.names.value(tree.root).contains("a"));
        QVERIFY(!::chmod(parent, 0000));
        sf::IndexWatcher guard;
        QVERIFY(!sf::verifyHints(tree.scope, saved, guard));
        const auto denied = sf::scan(tree.scope);
        QCOMPARE(denied->skipped, 1);
        QVERIFY(denied->failures.contains(nested));
        QVERIFY(!::chmod(parent, 0700));
        QVERIFY(cache.store(*denied, delta));
        QVERIFY(tree.hints().names.isEmpty());
        const auto recovered = sf::scan(tree.scope);
        QVERIFY(cache.store(*recovered, delta));
        QCOMPARE(tree.hints("secret").names.keys(), QList<QByteArray>{nested});
        QVERIFY(cache.store(*recovered, all()));
        QCOMPARE(cache.generation(), qint64(3));
    }
    void rawNamesDeltasAndScope() {
        Tree tree;
        const auto sub = tree.root + "/子目录";
        const QByteArray bad("票据-\xff", 8);
        QVERIFY(!::mkdir(sub, 0700));
        QVERIFY(put(sub + '/' + bad));
        sf::IndexCache cache(tree.dir);
        QVERIFY2(cache.open(tree.scope), qPrintable(cache.error()));
        sf::IndexCache second(tree.dir);
        QVERIFY(!second.open(tree.scope));
        auto view = sf::scan(tree.scope);
        QVERIFY(cache.store(*view, all()));
        QCOMPARE(cache.generation(), qint64(1));
        QVERIFY(cache.store(*view, all()));
        QCOMPARE(cache.generation(), qint64(1));
        QCOMPARE(tree.hints("票据").names.value(sub), QVector<QByteArray>{bad});
        struct stat st {};
        QVERIFY(!::stat((tree.dir + "/index.db").constData(), &st));
        QCOMPARE(int(st.st_mode & 0777), 0600);
        QVERIFY(!::stat(tree.dir.constData(), &st));
        QCOMPARE(int(st.st_mode & 0777), 0700);
        const auto old = sub + '/' + bad, next = sub + "/票据-新";
        QVERIFY(!::rename(old, next));
        sf::FileChanges delta;
        delta.add(old, false);
        delta.add(next, false);
        view = sf::scan(tree.scope);
        QVERIFY(cache.store(*view, delta));
        QCOMPARE(cache.generation(), qint64(2));
        QCOMPARE(tree.hints("票据").names.value(sub), QVector<QByteArray>{"票据-新"});
        QVERIFY(put(next, "new size"));
        sf::IndexWatcher guard;
        auto partial = sf::verifyHints(tree.scope, tree.hints("票据"), guard);
        QVERIFY(partial && partial->entries.size() == 1);
        QCOMPARE(partial->entries.first().size, qint64(8));
        QVERIFY(!::unlink(next));
        sf::FileChanges notice;
        guard.drain(notice);
        QVERIFY(!notice.empty());
        sf::IndexWatcher after;
        QVERIFY(!sf::verifyHints(tree.scope, tree.hints("票据"), after));
        tree.scope.excludes.append(sub);
        QVERIFY(tree.hints().names.isEmpty());
        QVERIFY(cache.open(tree.scope));
        QCOMPARE(cache.generation(), qint64(0));
        QVERIFY(cache.store(*sf::scan(tree.scope), all()));
        QFile raw(QString::fromUtf8(tree.dir + "/index.db"));
        QVERIFY(raw.open(QIODevice::ReadOnly));
        QVERIFY(!raw.readAll().contains("票据"));
        QVERIFY(cache.open({}));
        QVERIFY(!QFile::exists(raw.fileName()));
    }
    void revokedOrReplacedAncestors() {
        if (!::getuid())
            QSKIP("Run as an ordinary user for permission checks");
        Tree tree;
        const auto p = tree.root + "/父", deep = p + "/内", name = deep + "/报告";
        QVERIFY(!::mkdir(p, 0700) && !::mkdir(deep, 0700) && put(name));
        sf::IndexCache cache(tree.dir);
        QVERIFY(cache.open(tree.scope) && cache.store(*sf::scan(tree.scope), all()));
        const auto hint = tree.hints("报告");
        QVERIFY(!hint.names.isEmpty());
        QVERIFY(!::chmod(p, 0111));
        sf::IndexWatcher a;
        QVERIFY(!sf::verifyHints(tree.scope, hint, a));
        QVERIFY(!::chmod(p, 0700));
        QVERIFY(!::rename(p, tree.base + "/saved"));
        QVERIFY(!::symlink(tree.base + "/saved", p));
        sf::IndexWatcher b;
        QVERIFY(!sf::verifyHints(tree.scope, hint, b));
        QVERIFY(!::unlink(p));
        QVERIFY(!::mkdir(p, 0700) && !::mkdir(deep, 0700) && put(name));
        sf::IndexWatcher replacement;
        QVERIFY(!sf::verifyHints(tree.scope, hint, replacement));
    }
    void interruptedTransactionAndDamage() {
        Tree tree;
        QVERIFY(put(tree.root + "/原件"));
        {
            sf::IndexCache cache(tree.dir);
            QVERIFY(cache.open(tree.scope) && cache.store(*sf::scan(tree.scope), all()));
        }
        QVERIFY(!::unlink(tree.root + "/原件"));
        for (int i = 0; i < 1500; ++i)
            QVERIFY(put(tree.root + "/新件" + QByteArray::number(i)));
        auto next = sf::scan(tree.scope);
        auto child = ::fork();
        QVERIFY(child >= 0);
        if (!child) {
            sf::IndexCache writer(tree.dir);
            if (writer.open(tree.scope)) {
                int steps = 0;
                writer.store(*next, all(), [&] {
                    if (++steps == 2700)
                        ::kill(::getpid(), SIGKILL);
                    return false;
                });
            }
            ::_exit(42);
        }
        int status = 0;
        QCOMPARE(::waitpid(child, &status, 0), child);
        QVERIFY(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
        {
            sf::IndexCache recovered(tree.dir);
            QVERIFY2(recovered.open(tree.scope), qPrintable(recovered.error()));
            QCOMPARE(recovered.generation(), qint64(1));
            QVERIFY(tree.hints("原件").names.contains(tree.root));
            QVERIFY(tree.hints("新件").names.isEmpty());
            QVERIFY(recovered.store(*next, all()));
            QCOMPARE(recovered.generation(), qint64(2));
        }
        QVERIFY(put(tree.dir + "/index.db", "damaged test SQLite cache"));
        sf::IndexCache rebuilt(tree.dir);
        QVERIFY2(rebuilt.open(tree.scope), qPrintable(rebuilt.error()));
        QCOMPARE(rebuilt.generation(), qint64(0));
        QVERIFY(rebuilt.store(*next, all()));
        QVERIFY(tree.hints("新件").names.contains(tree.root));
    }
    void shortReaderAtCommitDoesNotLoseLastUpdate() {
        Tree tree;
        sf::IndexCache cache(tree.dir);
        QVERIFY(cache.open(tree.scope) && cache.store(*sf::scan(tree.scope), all()));
        const auto added = tree.root + "/last";
        QVERIFY(put(added));
        sf::FileChanges delta;
        delta.add(added, false);
        const auto view = sf::scan(tree.scope);
        sqlite3 *reader = nullptr;
        QCOMPARE(sqlite3_open_v2(tree.dir + "/index.db", &reader, SQLITE_OPEN_READONLY, nullptr), SQLITE_OK);
        std::unique_ptr<sqlite3, decltype(&sqlite3_close)> close(reader, sqlite3_close);
        QCOMPARE(sqlite3_exec(reader, "BEGIN; SELECT generation FROM meta", nullptr, nullptr, nullptr), SQLITE_OK);
        std::thread release([reader] {
            QThread::msleep(60);
            sqlite3_exec(reader, "ROLLBACK", nullptr, nullptr, nullptr);
        });
        const bool saved = cache.store(*view, delta);
        release.join();
        QVERIFY2(saved, qPrintable(cache.error()));
        QCOMPARE(cache.generation(), qint64(2));
        QCOMPARE(tree.hints("last").names.value(tree.root), QVector<QByteArray>{"last"});
    }
    void failedWriteKeepsCommittedGeneration() {
        if (!::getuid())
            QSKIP("Run as an ordinary user for read-only journal checks");
        Tree tree;
        QVERIFY(put(tree.root + "/基准"));
        sf::IndexCache cache(tree.dir);
        QVERIFY(cache.open(tree.scope) && cache.store(*sf::scan(tree.scope), all()));
        QVERIFY(put(tree.root + "/新件"));
        const auto next = sf::scan(tree.scope);
        QVERIFY(!::chmod(tree.dir, 0500));
        const bool saved = cache.store(*next, all());
        QVERIFY(!::chmod(tree.dir, 0700));
        QVERIFY(!saved);
        QVERIFY(!cache.error().isEmpty());
        QCOMPARE(cache.generation(), qint64(1));
        QVERIFY(tree.hints("新件").names.isEmpty());
        QVERIFY(cache.open(tree.scope) && cache.store(*next, all()));
        QCOMPARE(cache.generation(), qint64(2));
        QVERIFY(!tree.hints("新件").names.isEmpty());
    }
    void unusablePrivateDirectory() {
        Tree tree;
        QVERIFY(!::symlink(tree.root, tree.dir));
        sf::IndexCache cache(tree.dir);
        QVERIFY(!cache.open(tree.scope));
        QVERIFY(!cache.error().isEmpty());
        QVERIFY(!QFile::exists(QString::fromUtf8(tree.root + "/index.db")));
    }
};
QTEST_GUILESS_MAIN(CacheTest)
#include "indexcache_test.moc"
