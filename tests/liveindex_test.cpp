#include "core/liveindex.h"
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <fcntl.h>
#include <unistd.h>
#include <sys/inotify.h>
#include <poll.h>

namespace {
bool put(const QByteArray &path, const QByteArray &contents = "x") {
    const int fd = ::open(path.constData(), O_CREAT | O_TRUNC | O_WRONLY, 0600);
    if (fd < 0)
        return false;
    const bool ok = ::write(fd, contents.constData(), contents.size()) == contents.size();
    return ::close(fd) == 0 && ok;
}
QVector<QByteArray> paths(const sf::Snapshot &view) {
    QVector<QByteArray> result;
    for (const auto &entry : view->entries)
        result.append(entry.path());
    return result;
}
void compareToDisk(const sf::Snapshot &view, const sf::Scope &scope) {
    const auto truth = sf::scan(scope);
    QCOMPARE(paths(view), paths(truth));
    QCOMPARE(view->skipped, truth->skipped);
    for (int i = 0; i < truth->entries.size(); ++i) {
        const auto &e = view->entries[i], &expected = truth->entries[i];
        QCOMPARE(e.size, expected.size);
        QCOMPARE(e.modified, expected.modified);
        QVERIFY2(sf::currentEntry(*view, e), e.path().constData());
    }
}
} // namespace
class LiveIndexTest : public QObject {
    Q_OBJECT
  private slots:
    void hiddenDirectoriesFollowTheirOwningRoot() {
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path()), nested = root + "/nested";
        const auto outer = root + "/.outer", inner = nested + "/.inner";
        QVERIFY(!::mkdir(nested, 0700) && !::mkdir(outer, 0700) && !::mkdir(inner, 0700));
        QVERIFY(put(outer + "/a") && put(inner + "/b"));
        sf::Scope scope{root, {}, {nested}, {root}};
        sf::LiveIndex index(scope);
        auto view = index.refresh();
        QVERIFY(!view->entries.findPath(outer) && view->entries.findPath(inner + "/b"));
        compareToDisk(view, scope);
        sf::FileChanges ignored;
        QVERIFY(!::mkdir(root + "/.ignored", 0700));
        index.drain(ignored);
        QVERIFY(ignored.empty());
        auto update = [&] {
            sf::FileChanges changes;
            index.drain(changes);
            QVERIFY(!changes.empty());
            view = index.update(changes);
            QVERIFY(!index.lastWasFull());
            compareToDisk(view, scope);
        };
        auto changeScope = [&] {
            view = index.changeScope(scope);
            QVERIFY(!index.lastWasFull());
            compareToDisk(view, scope);
        };
        QVERIFY(put(inner + "/c"));
        update();
        scope.skipHiddenRoots = {nested};
        changeScope();
        QVERIFY(view->entries.findPath(outer + "/a") && !view->entries.findPath(inner));
        QVERIFY(put(inner + "/ignored"));
        index.drain(ignored);
        QVERIFY(ignored.empty());
        QVERIFY(!::mkdir(nested + "/.new", 0700));
        update(); // Only the visible nested directory's metadata changed.
        QVERIFY(!view->entries.findPath(nested + "/.new"));
        QVERIFY(!::mkdir(root + "/.new", 0700) && put(root + "/.new/incoming"));
        update();
        QVERIFY(view->entries.findPath(root + "/.new/incoming"));
        QVERIFY(!::rename(root + "/.new", root + "/renamed"));
        update();
        QVERIFY(view->entries.findPath(root + "/renamed/incoming"));

        // Selecting a hidden root directly makes its contents available under a disabled parent.
        scope.extraRoots.append(inner);
        changeScope();
        QVERIFY(view->entries.findPath(inner + "/ignored"));
        QVERIFY(put(inner + "/new"));
        update();
        scope.extraRoots.removeLast();
        changeScope();
        QVERIFY(!view->entries.findPath(inner + "/new"));
        scope.skipHiddenRoots.clear();
        changeScope();
        QVERIFY(view->entries.findPath(inner + "/new"));
    }
    void defaultExclusionsTrackRenamesAndScopeChanges() {
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path()), project = root + "/project";
        const auto modules = project + "/node_modules", visible = project + "/public";
        QVERIFY(!::mkdir(project, 0700));
        sf::Scope scope{root, {}};
        sf::LiveIndex index(scope);
        auto view = index.refresh();
        auto update = [&] {
            sf::FileChanges changes;
            index.drain(changes);
            QVERIFY(!changes.empty());
            view = index.update(changes);
            QVERIFY(!index.lastWasFull());
            compareToDisk(view, scope);
        };
        QVERIFY(!::mkdir(modules, 0700) && put(modules + "/first"));
        update(); // Only the enclosing project's metadata changes.
        QVERIFY(!view->entries.findPath(modules));
        sf::FileChanges ignored;
        QVERIFY(put(modules + "/second"));
        index.drain(ignored);
        QVERIFY(ignored.empty());
        QVERIFY(!::rename(modules, visible));
        update();
        QVERIFY(view->entries.findPath(visible + "/first"));
        QVERIFY(!::rename(visible, modules));
        update();
        QVERIFY(!view->entries.findPath(modules + "/first"));
        scope.disabledDefaultExclusions = {"node_modules"};
        view = index.changeScope(scope);
        QVERIFY(view->entries.findPath(modules + "/second"));
        QVERIFY(put(modules + "/third"));
        update();
        scope.disabledDefaultExclusions.clear();
        view = index.changeScope(scope);
        QVERIFY(!view->entries.findPath(modules + "/third"));
        QVERIFY(put(modules + "/fourth"));
        index.drain(ignored);
        QVERIFY(ignored.empty());
        scope.extraRoots = {modules};
        view = index.changeScope(scope);
        QVERIFY(view->entries.findPath(modules + "/fourth"));
        QVERIFY(put(modules + "/fifth"));
        update();
        scope.extraRoots.clear();
        view = index.changeScope(scope);
        QVERIFY(!view->entries.findPath(modules + "/fifth"));
        compareToDisk(view, scope);
    }
    void scopedChangesLeaveOtherRootsAlone() {
        QTemporaryDir tmp;
        const auto home = QFile::encodeName(tmp.path());
        const auto a = home + "/a", b = home + "/b", sub = b + "/sub";
        QVERIFY(!::mkdir(a, 0700) && !::mkdir(b, 0700) && !::mkdir(sub, 0700));
        QVERIFY(put(a + "/a-file") && put(b + "/b-file") && put(sub + "/inside"));
        sf::Scope scope{a, {}};
        sf::LiveIndex index(scope);
        auto initial = index.refresh();
        QFile observations;
        QVERIFY(observations.open(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC), QIODevice::ReadOnly,
                                  QFileDevice::AutoCloseHandle));
        QVERIFY(::inotify_add_watch(observations.handle(), a, IN_OPEN) >= 0);
        auto check = [&](int total, int watches) {
            const auto view = index.changeScope(scope);
            QVERIFY(!index.lastWasFull());
            QCOMPARE(view->entries.size(), total);
            QCOMPARE(view->status.value(a).checked, initial->status.value(a).checked);
            QCOMPARE(view->status.value(a).watches, 1);
            QCOMPARE(view->status.value(b).watches, watches);
        };
        scope.extraRoots.append(b);
        check(4, 2);
        scope.skipHiddenRoots.append(b);
        check(4, 2);
        scope.skipHiddenRoots.clear();
        check(4, 2);
        scope.excludes.append(sub);
        check(2, 1);
        QVERIFY(put(sub + "/additional"));
        sf::FileChanges batch;
        index.drain(batch);
        QVERIFY(batch.empty());
        scope.excludes.clear();
        check(5, 2);
        scope.extraRoots.append(sub);
        check(5, 2);
        scope.extraRoots.removeLast();
        check(5, 2);
        if (::geteuid()) {
            QVERIFY(!::chmod(b, 0000));
            index.drain(batch);
            QVERIFY(!batch.empty());
            auto partial = index.update(batch);
            QCOMPARE(partial->skipped, 1);
            QCOMPARE(partial->entries.size(), 1);
            QVERIFY(!::chmod(b, 0700));
            batch = {};
            index.drain(batch);
            QCOMPARE(index.update(batch)->entries.size(), 5);
        }
        scope.extraRoots.clear();
        check(1, 0);
        QVERIFY(put(b + "/removed"));
        batch = {};
        index.drain(batch);
        QVERIFY(batch.empty());
        char event[1024];
        QCOMPARE(::read(observations.handle(), event, sizeof(event)), ssize_t(-1));
        QCOMPARE(errno, EAGAIN);
        compareToDisk(index.update(batch), scope);
    }
    void filesAndSubtrees() {
        QTemporaryDir tmp;
        const auto base = QFile::encodeName(tmp.path());
        const auto root = base + "/root", outside = base + "/outside";
        QVERIFY(::mkdir(root, 0700) == 0 && ::mkdir(outside, 0700) == 0);
        const auto excluded = root + "/skip";
        QVERIFY(::mkdir(excluded, 0700) == 0);
        sf::Scope scope{root, {excluded}};
        sf::LiveIndex index(scope);
        auto view = index.refresh();
        QVERIFY2(view->watchError.isEmpty(), qPrintable(view->watchError));
        auto update = [&] {
            sf::FileChanges changes;
            index.drain(changes);
            QVERIFY(!changes.empty());
            QVERIFY(!changes.rebuild);
            view = index.update(changes);
            compareToDisk(view, scope);
            // Intentional watch removals may queue IN_IGNORED, but no extra pending change.
            sf::FileChanges after;
            index.drain(after);
            QVERIFY(after.empty());
        };
        const auto raw = root + "/年度报告-" + QByteArray(1, char(0xff));
        QVERIFY(put(raw));
        update();
        QCOMPARE(paths(view), QVector<QByteArray>{raw});
        const auto renamed = root + "/季度报告";
        QVERIFY(::rename(raw, renamed) == 0);
        update();
        QCOMPARE(paths(view), QVector<QByteArray>{renamed});
        QVERIFY(put(renamed, "more bytes"));
        update();
        const auto old = view->entries.first();
        QVERIFY(put(root + "/.tmp"));
        QVERIFY(::rename(root + "/.tmp", renamed) == 0);
        update();
        QVERIFY(!sf::currentEntry(*view, old));
        QVERIFY(::unlink(renamed) == 0);
        update();
        QVERIFY(put(excluded + "/排除") && put(root + "/.hidden"));
        sf::FileChanges ignored;
        index.drain(ignored);
        QVERIFY(ignored.empty());
        QVERIFY(QDir().mkpath(QString::fromUtf8(outside + "/tree/deep")));
        QVERIFY(put(outside + "/tree/deep/报告"));
        QVERIFY(::rename(outside + "/tree", root + "/incoming") == 0);
        update();
        QVERIFY(put(root + "/incoming/deep/新建"));
        update();
        QVERIFY(::rename(root + "/incoming", root + "/新位置") == 0);
        update();
        QVERIFY(put(root + "/新位置/deep/继续"));
        update();
        QVERIFY(::rename(root + "/新位置", outside + "/gone") == 0);
        update();
        QVERIFY(put(outside + "/gone/deep/范围外"));
        index.drain(ignored);
        QVERIFY(ignored.empty());
    }
    void rootsAndRecovery() {
        QTemporaryDir tmp;
        const auto base = QFile::encodeName(tmp.path());
        const auto parent = base + "/parent", root = parent + "/root", nested = root + "/nested";
        QVERIFY(QDir().mkpath(QString::fromUtf8(nested)));
        sf::Scope scope{root, {}, {nested}};
        sf::LiveIndex index(scope);
        auto view = index.refresh();
        auto apply = [&] {
            sf::FileChanges changes;
            index.drain(changes);
            QVERIFY(!changes.empty());
            view = index.update(changes);
            compareToDisk(view, scope);
        };
        QVERIFY(put(nested + "/一"));
        apply();
        QVERIFY(::rename(parent, base + "/away") == 0);
        apply();
        QVERIFY(!view->available && view->entries.isEmpty());
        QVERIFY(QDir().mkpath(QString::fromUtf8(nested)));
        QVERIFY(put(nested + "/替换"));
        apply();
        QCOMPARE(paths(view).size(), 2);
        if (::getuid() != 0) {
            QVERIFY(::chmod(root, 0000) == 0);
            apply();
            QVERIFY(!view->available && view->entries.isEmpty());
            QVERIFY(::chmod(root, 0700) == 0);
            apply();
        }
        // The bounded backlog and an inotify queue overflow take the same full recovery path.
        sf::FileChanges flood;
        for (int i = 0; i < 4100; ++i)
            flood.add(root + '/' + QByteArray::number(i), false);
        QVERIFY(flood.rebuild);
        QVERIFY(put(root + "/最后一项"));
        view = index.update(flood);
        compareToDisk(view, scope);
        QVERIFY(put(root + "/继续监听"));
        apply();
    }
    void localBurstOnlyRechecksItsBranch() {
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path()), busy = root + "/unpack", quiet = root + "/other";
        QVERIFY(!::mkdir(busy, 0700) && !::mkdir(quiet, 0700) && put(quiet + "/保留"));
        sf::Scope scope{root, {}};
        sf::LiveIndex index(scope);
        index.refresh();
        QFile observations;
        QVERIFY(observations.open(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC), QIODevice::ReadOnly,
                                  QFileDevice::AutoCloseHandle));
        QVERIFY(::inotify_add_watch(observations.handle(), quiet, IN_OPEN) >= 0);

        // Drain along the way so this tests the application budget, not IN_Q_OVERFLOW.
        sf::FileChanges batch, pending;
        for (int i = 0; i < 4200; ++i) {
            const auto name = busy + '/' + QByteArray::number(i);
            QVERIFY(put(name));
            if (i % 128 == 127)
                index.drain(batch);
            sf::FileChanges one;
            one.add(name, false);
            pending.mergeForCache(one);
        }
        index.drain(batch);
        QVERIFY(!batch.rebuild && batch.subtrees.contains(busy));
        QVERIFY(!pending.rebuild && pending.subtrees.contains(busy));
        const auto view = index.update(batch);
        QVERIFY(!index.lastWasFull());
        QCOMPARE(view->entries.size(), 4203);
        char event[1024];
        QCOMPARE(::read(observations.handle(), event, sizeof(event)), ssize_t(-1));
        QCOMPARE(errno, EAGAIN);
        compareToDisk(view, scope);
    }
    void multipleBusyDirectoriesKeepTheRestClosed() {
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path());
        const auto a = root + "/part", b = root + "/part2", quiet = root + "/part20";
        QVERIFY(!::mkdir(a, 0700) && !::mkdir(b, 0700) && !::mkdir(quiet, 0700));
        QVERIFY(put(quiet + "/stable") && put(a + "/old"));
        sf::Scope scope{root, {}};
        sf::LiveIndex index(scope);
        const auto before = index.refresh();
        QFile observations;
        QVERIFY(observations.open(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC), QIODevice::ReadOnly,
                                  QFileDevice::AutoCloseHandle));
        QVERIFY(::inotify_add_watch(observations.handle(), quiet, IN_OPEN) >= 0);
        sf::FileChanges batch, pending;
        QVERIFY(!::rename(a + "/old", b + "/new"));
        for (int i = 0; i < 4300; ++i) {
            const auto path = (i % 2 ? a : b) + '/' + QByteArray::number(i);
            QVERIFY(put(path));
            sf::FileChanges one;
            one.add(path, false);
            pending.mergeForCache(one);
            if (i % 128 == 127)
                index.drain(batch);
        }
        index.drain(batch);
        QVERIFY(!batch.rebuild && batch.moves.isEmpty() && batch.departures.isEmpty());
        QCOMPARE(batch.subtrees, (QSet<QByteArray>{a, b}));
        QCOMPARE(pending.subtrees, batch.subtrees);
        const auto after = index.update(batch);
        QVERIFY(!index.lastWasFull() && before->entries.findPath(a + "/old"));
        QVERIFY(!after->entries.findPath(a + "/old") && after->entries.findPath(b + "/new"));
        char event[1024];
        QCOMPARE(::read(observations.handle(), event, sizeof(event)), ssize_t(-1));
        QCOMPARE(errno, EAGAIN);
        compareToDisk(after, scope);
        sf::FileChanges scattered;
        for (int i = 0; i < 4096; ++i)
            scattered.add(root + '/' + QByteArray::number(i) + "/doc", false);
        QVERIFY(put(a + "/last"));
        index.drain(scattered);
        QVERIFY(scattered.rebuild);
        compareToDisk(index.update(scattered), scope);
        QVERIFY(index.lastWasFull());
    }
    void directoryAttributesKeepVerifiedDescendantsClosed() {
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path()), cache = root + "/.cache";
        const auto child = cache + "/child";
        QVERIFY(!::mkdir(cache, 0700) && !::mkdir(child, 0700) && put(child + "/first"));
        const sf::Scope scope{root, {}};
        sf::LiveIndex index(scope);
        const auto before = index.refresh();
        QFile observations;
        QVERIFY(observations.open(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC), QIODevice::ReadOnly,
                                  QFileDevice::AutoCloseHandle));
        QVERIFY(::inotify_add_watch(observations.handle(), child, IN_OPEN) >= 0);
        for (int i = 0; i < 3; ++i) {
            // Changing mtime alone produces IN_MODIFY rather than IN_ATTRIB.
            const timespec stamp[2] = {{1000 + i, i == 1 ? UTIME_OMIT : 0}, {1000 + i, 0}};
            QVERIFY(!::chmod(root, 0700) && !::utimensat(AT_FDCWD, cache, stamp, 0));
            sf::FileChanges batch;
            index.drain(batch);
            QCOMPARE(batch.subtrees, (QSet<QByteArray>{root, cache}));
            QCOMPARE(batch.directoryAttributes, batch.subtrees);
            const auto view = index.update(batch);
            QCOMPARE(index.reusedDirectories(), batch.subtrees);
            QCOMPARE(view->watchCount, before->watchCount);
            const auto *entry = view->entries.findPath(cache);
            QVERIFY(entry && entry->modified == 1000 + i);
            char event[1024];
            QCOMPARE(::read(observations.handle(), event, sizeof(event)), ssize_t(-1));
            QCOMPARE(errno, EAGAIN);
        }
        // The original watch still delivers edits inside the untouched directory.
        QVERIFY(put(child + "/second"));
        sf::FileChanges changed;
        index.drain(changed);
        QVERIFY(changed.paths.contains(child + "/second"));
        compareToDisk(index.update(changed), scope);
        QVERIFY(index.reusedDirectories().isEmpty());
    }
    void directoryAttributesNeverOverrideMovesOrPermissionChanges() {
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path()), branch = root + "/cache";
        QVERIFY(!::mkdir(branch, 0700) && put(branch + "/old"));
        const sf::Scope scope{root, {}};
        sf::LiveIndex index(scope);
        index.refresh();
        sf::FileChanges attributes, moved;
        QVERIFY(!::chmod(branch, 0700));
        index.drain(attributes);
        QVERIFY(!::rename(branch, root + "/archive"));
        QVERIFY(!::mkdir(branch, 0700) && put(branch + "/new") && !::chmod(branch, 0700));
        index.drain(moved);
        attributes.merge(moved);
        QVERIFY(attributes.subtrees.contains(branch) && attributes.directoryAttributes.isEmpty());
        compareToDisk(index.update(attributes), scope);
        QVERIFY(index.reusedDirectories().isEmpty());
        if (::geteuid()) {
            for (mode_t mode : {0400, 0700}) {
                QVERIFY(!::chmod(branch, mode));
                sf::FileChanges changed;
                index.drain(changed);
                QVERIFY(changed.subtrees.contains(branch));
                const auto view = index.update(changed);
                QVERIFY(index.reusedDirectories().isEmpty());
                QCOMPARE(bool(view->entries.findPath(branch + "/new")), mode == 0700);
                compareToDisk(view, scope);
            }
        }
    }
    void unrelatedDirectoryStaysClosed() {
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path()), untouched = root + "/unchanged";
        QVERIFY(::mkdir(untouched, 0700) == 0 && put(untouched + "/保留"));
        sf::LiveIndex index({root, {}});
        index.refresh();
        QFile observations;
        QVERIFY(observations.open(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC), QIODevice::ReadOnly,
                                  QFileDevice::AutoCloseHandle));
        QVERIFY(::inotify_add_watch(observations.handle(), untouched.constData(), IN_OPEN) >= 0);
        QVERIFY(put(root + "/新增"));
        sf::FileChanges changed;
        index.drain(changed);
        QCOMPARE(changed.paths, QSet<QByteArray>{root + "/新增"});
        const auto view = index.update(changed);
        QCOMPARE(view->entries.size(), 3);
        char event[1024];
        QCOMPARE(::read(observations.handle(), event, sizeof(event)), ssize_t(-1));
        QCOMPARE(errno, EAGAIN);
    }
    void unwatchableAncestorStaysLocal() {
        if (!::geteuid())
            QSKIP("Requires an unprivileged process");
        QTemporaryDir tmp;
        const auto base = QFile::encodeName(tmp.path());
        const auto good = base + "/healthy", parent = base + "/private", root = parent + "/root";
        QVERIFY(!::mkdir(good, 0700) && put(good + "/doc"));
        QVERIFY(!::mkdir(parent, 0700) && !::mkdir(root, 0700) && put(root + "/report"));
        sf::Scope scope{good, {}, {root}};
        sf::LiveIndex index(scope);
        QVERIFY(!::chmod(parent, 0100));
        auto view = index.refresh();
        QVERIFY(view->watchError.isEmpty());
        QCOMPARE(view->skipped, 1);
        QCOMPARE(view->entries.size(), 2);
        QFile observations;
        QVERIFY(observations.open(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC), QIODevice::ReadOnly,
                                  QFileDevice::AutoCloseHandle));
        QVERIFY(::inotify_add_watch(observations.handle(), good, IN_OPEN) >= 0);
        sf::FileChanges retry;
        retry.retry = true;
        QCOMPARE(index.update(retry).get(), view.get());
        auto change = [&](mode_t mode, int errors, int entries) {
            QVERIFY(!::chmod(parent, mode));
            sf::FileChanges changes;
            index.drain(changes);
            QVERIFY(!changes.empty());
            view = index.update(changes);
            QVERIFY(!index.lastWasFull());
            QVERIFY(view->watchError.isEmpty());
            QCOMPARE(view->skipped, errors);
            QCOMPARE(view->entries.size(), entries);
            QCOMPARE(index.update(retry).get(), view.get());
        };
        change(0000, 1, 1);
        change(0100, 1, 2);
        change(0700, 0, 2);
        char event[1024];
        QCOMPARE(::read(observations.handle(), event, sizeof(event)), ssize_t(-1));
        QCOMPARE(errno, EAGAIN);
        compareToDisk(view, scope);
    }
    void deniedChildrenAreSkippedUntilParentReportsRecovery() {
        if (!::geteuid())
            QSKIP("Requires an unprivileged process");
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path());
        const auto stable = root + "/healthy", denied = root + "/blocked";
        QVERIFY(!::mkdir(stable, 0700) && put(stable + "/doc"));
        QVERIFY(!::mkdir(denied, 0700) && put(denied + "/report"));
        QVERIFY(!::chmod(denied, 0000));
        sf::Scope scope{root, {}};
        sf::LiveIndex index(scope);
        const auto initial = index.refresh();
        QCOMPARE(initial->skipped, 0);
        QCOMPARE(initial->entries.size(), 2);
        QCOMPARE(initial->status.value(root).watches, 2);
        QVERIFY(initial->watchError.isEmpty() && initial->failures.isEmpty());
        QFile observations;
        QVERIFY(observations.open(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC), QIODevice::ReadOnly,
                                  QFileDevice::AutoCloseHandle));
        QVERIFY(::inotify_add_watch(observations.handle(), stable, IN_OPEN) >= 0);
        auto update = [&](bool visible) {
            sf::FileChanges changes;
            index.drain(changes);
            QVERIFY(!changes.empty());
            auto view = index.update(changes);
            QCOMPARE(view->skipped, 0);
            QVERIFY(view->watchError.isEmpty() && view->failures.isEmpty());
            QCOMPARE(view->entries.size(), visible ? 5 : 3);
            QCOMPARE(view->status.value(root).watches, visible ? 3 : 2);
            QCOMPARE(bool(view->entries.findPath(denied)), visible);
            QCOMPARE(bool(view->entries.findPath(denied + "/report")), visible);
            QCOMPARE(view->directories.contains(denied), visible);
            char event[1024];
            QCOMPARE(::read(observations.handle(), event, sizeof(event)), ssize_t(-1));
            QCOMPARE(errno, EAGAIN);
            QVERIFY(!index.lastWasFull());
        };
        sf::FileChanges retry;
        retry.retry = true;
        QCOMPARE(index.update(retry).get(), initial.get());
        QVERIFY(put(root + "/new"));
        update(false);
        for (mode_t mode : {0700, 0000, 0700, 0100, 0400, 0700}) {
            QVERIFY(!::chmod(denied, mode));
            update(mode == 0700);
        }
        sf::FileChanges changes;
        index.drain(changes);
        compareToDisk(index.update(changes), scope);
    }
    void burstAgainstExpectedPaths() {
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path());
        sf::LiveIndex index({root, {}});
        index.refresh();
        QSet<QByteArray> expected;
        for (int i = 0; i < 10000; ++i) {
            const auto path = root + '/' + QByteArray::number(i);
            QVERIFY(put(path));
            expected.insert(path);
        }
        auto catchUp = [&](bool rebuild) {
            sf::FileChanges changes;
            pollfd ready{index.descriptor(), POLLIN, 0};
            while (!changes.rebuild && ::poll(&ready, 1, 0) > 0)
                index.drain(changes);
            QVERIFY(!changes.empty());
            QCOMPARE(changes.rebuild, rebuild);
            const auto found = paths(index.update(changes));
            QCOMPARE(found.size(), expected.size());
            QCOMPARE(found.toList().toSet(), expected);
        };
        catchUp(true);
        for (const auto &path : expected)
            QVERIFY(::unlink(path) == 0);
        expected.clear();
        catchUp(true);
        QVERIFY(put(root + "/恢复后"));
        expected.insert(root + "/恢复后");
        catchUp(false);
    }
    void sharedSnapshotEdits() {
        auto makeEntry = [](int n, qint64 size, const QByteArray &prefix) {
            sf::DirectoryEntries siblings(prefix);
            const auto suffix = QByteArray::number(n).rightJustified(6, '0');
            auto e = siblings.make(suffix, {}, size);
            return e;
        };
        sf::EntryList base;
        for (int i = 0; i < 4096; ++i)
            base.building().append(makeEntry(i, 10, "/A"));
        QVector<sf::Entry> expected = base.building();
        QVERIFY(base.packNames());
        auto current = base;
        auto apply = [&](const QSet<QByteArray> &removed, QVector<sf::Entry> added) {
            bool cancelled = false;
            std::sort(added.begin(), added.end(), sf::nameBefore);
            current = current.updated(removed, added, {}, cancelled);
            QVERIFY(!cancelled);
            expected.erase(
                std::remove_if(expected.begin(), expected.end(),
                               [&](const sf::Entry &e) { return removed.contains(e.path()); }),
                expected.end());
            expected += added;
            std::sort(expected.begin(), expected.end(), sf::nameBefore);
            QCOMPARE(current.size(), expected.size());
            int i = 0;
            for (const auto &e : current) {
                QCOMPARE(current[i].path(), expected[i].path());
                QCOMPARE(current[i].size, expected[i].size);
                QCOMPARE(e.path(), current[i].path());
                ++i;
            }
            QCOMPARE(i, expected.size());
            QVector<int> wanted, actual;
            for (int row = 0; row < expected.size(); ++row)
                if (expected.at(row).rawName().contains("02"))
                    wanted.append(row);
            QVERIFY(current.matchingNames("02", actual, {}));
            QCOMPARE(actual, wanted);
        };
        apply({base[100].path(), base[3050].path()},
              {makeEntry(100, 22, "/A"), makeEntry(99, 12, "/B")});
        const auto saved = current;
        apply({base[0].path(), base[4095].path()}, {makeEntry(0, 1, "/0"), makeEntry(4096, 4000, "/Z")});
        QSet<QByteArray> removed;
        QVector<sf::Entry> inserted;
        for (int i = 1; i < 4095; i += 2) {
            removed.insert(base[i].path());
            inserted.append(makeEntry(i, 345, "/B"));
        }
        removed.insert(makeEntry(99, 12, "/B").path());
        apply(removed, inserted);
        removed.clear();
        for (int i = 0; i < expected.size() - 20; ++i)
            removed.insert(expected[i].path());
        apply(removed, {});
        QCOMPARE(base.size(), 4096);
        QCOMPARE(base[100].size, qint64(10));
        QCOMPARE(saved.size(), 4096);
        QCOMPARE(saved[101].path(), base[100].path());
        QCOMPARE(saved[101].size, qint64(22));
    }
    void movePairAcrossDrainCalls() {
        QFile limit("/proc/sys/fs/inotify/max_queued_events");
        QVERIFY(limit.open(QIODevice::ReadOnly));
        // Eight 32 KiB reads, with 32 bytes per short-name event. Force MOVED_FROM
        // to be the final event in the first drain and MOVED_TO the first in the next.
        constexpr int perDrain = 8 * 32768 / 32;
        if (limit.readAll().trimmed().toInt() <= perDrain)
            QSKIP("Kernel queue too small to split a move without overflowing");
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path());
        const auto a = root + "/a", b = root + "/b";
        const auto source = root + "/report", dest = root + "/renamed";
        QVERIFY(put(a) && put(b) && put(source));
        sf::IndexWatcher watcher;
        const int fd = ::open(root, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
        QVERIFY(fd >= 0);
        watcher.observe(fd, root);
        ::close(fd);
        QVERIFY(watcher.error().isEmpty());
        // Alternate names so the kernel cannot coalesce consecutive ATTRIB events.
        for (int i = 0; i < perDrain - 1; ++i)
            QVERIFY(!::chmod(i % 2 ? a : b, (i / 2) % 2 ? 0600 : 0640));
        QVERIFY(!::rename(source, dest));
        sf::FileChanges pending;
        watcher.drain(pending);
        QVERIFY(!pending.rebuild && pending.moves.isEmpty());
        QCOMPARE(pending.departures.size(), 1);
        QCOMPARE(pending.departures.cbegin().value(), source);
        watcher.drain(pending);
        QVERIFY(!pending.rebuild && pending.departures.isEmpty());
        QCOMPARE(pending.moves.value(source), dest);
        QCOMPARE(pending.changedNames, (QSet<QByteArray>{source, dest}));
        QVERIFY(pending.ambiguous.isEmpty());
    }
    void kernelQueueOverflow() {
        QFile limit("/proc/sys/fs/inotify/max_queued_events");
        QVERIFY(limit.open(QIODevice::ReadOnly));
        const int capacity = limit.readAll().trimmed().toInt();
        if (capacity < 1 || capacity > 65536)
            QSKIP("Kernel queue size is outside this bounded stress fixture");
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path()), a = root + "/a", b = root + "/b";
        QVERIFY(put(a));
        sf::Scope scope{root, {}};
        sf::LiveIndex index(scope);
        index.refresh();
        // Two names ensure the application batch limit cannot trigger this recovery.
        for (int i = 0; i < capacity / 4 + 2; ++i)
            QVERIFY(::rename(a, b) == 0 && ::rename(b, a) == 0);
        sf::FileChanges events;
        for (int i = 0; i < capacity && !events.rebuild; i += 64)
            index.drain(events);
        QVERIFY(events.rebuild);
        QVERIFY(put(root + "/溢出后"));
        compareToDisk(index.update(events), scope);
        QVERIFY(::unlink(a) == 0);
        sf::FileChanges next;
        index.drain(next);
        QCOMPARE(next.paths, QSet<QByteArray>{a});
        compareToDisk(index.update(next), scope);
    }
    void symlinksAndHardLinks() {
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.filePath("scope"));
        const auto outside = QFile::encodeName(tmp.filePath("outside"));
        QVERIFY(::mkdir(root, 0700) == 0 && ::mkdir(outside, 0700) == 0);
        QVERIFY(put(outside + "/私有") && put(root + "/original"));
        sf::Scope scope{root, {}};
        sf::LiveIndex index(scope);
        index.refresh();
        auto update = [&] {
            sf::FileChanges events;
            index.drain(events);
            QVERIFY(!events.empty());
            compareToDisk(index.update(events), scope);
        };
        QVERIFY(::link(root + "/original", root + "/second") == 0);
        update();
        QVERIFY(put(root + "/second", "new contents"));
        update();
        QVERIFY(::unlink(root + "/second") == 0);
        update();
        QVERIFY(::mkdir(root + "/dir", 0700) == 0 && put(root + "/dir/内部"));
        update();
        QVERIFY(::rename(root + "/dir", outside + "/old") == 0);
        QVERIFY(::symlink(outside, root + "/dir") == 0);
        update();
        QVERIFY(put(outside + "/外部"));
        sf::FileChanges events;
        index.drain(events);
        QVERIFY(events.empty());
    }
    void sustainedWritesDuringFullScan() {
        QFile limit("/proc/sys/fs/inotify/max_queued_events");
        QVERIFY(limit.open(QIODevice::ReadOnly));
        const int capacity = limit.readAll().trimmed().toInt();
        if (capacity < 64 || capacity > 65536)
            QSKIP("Kernel queue size is outside this bounded stress fixture");
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path()), cache = root + "/.cache";
        const auto a = cache + "/a", b = cache + "/b", late = cache + "/late";
        QVERIFY(!::mkdir(cache, 0700) && put(a) && put(b));
        for (int i = 0; i < 4094; ++i)
            QVERIFY(put(cache + '/' + QByteArray::number(i)));

        // Exceed the kernel queue capacity in total, never in a single burst.
        // Alternating names prevents inotify from merging consecutive writes.
        sf::LiveIndex index({root, {}});
        const int burst = qMin(4096, capacity / 2);
        int remaining = capacity / burst + 1, ticks = 0;
        bool created = false;
        const auto view = index.refresh([&] {
            if (remaining && !(++ticks % 64)) {
                --remaining;
                for (int i = 0; i < burst; ++i)
                    if (::chmod(i % 2 ? a : b, i % 4 < 2 ? 0600 : 0640))
                        return true;
                QTest::qSleep(10);
            }
            return false;
        }, [&](const sf::Catalog &scan, sf::ScanPhase phase) {
            if (phase == sf::ScanPhase::Organizing && scan.entries.size() == 4097) {
                // The final progress callback precedes sorting and packing.
                created = put(late) && !::chmod(cache, 0750);
                QTest::qSleep(10);
            }
        });
        QVERIFY(!view->cancelled && created);
        QCOMPARE(remaining, 0);
        const auto after = cache + "/after";
        QVERIFY(put(after));
        sf::FileChanges batch;
        batch.add(cache + "/0", false);
        batch.retry = true;
        // A full kernel queue spans several bounded reads. Check even the tail
        // for IN_Q_OVERFLOW, not only the first batch returned by drain().
        pollfd ready{index.descriptor(), POLLIN, 0};
        do {
            index.drain(batch);
        } while (!batch.rebuild && ::poll(&ready, 1, 0) > 0);
        QVERIFY(!batch.rebuild && batch.retry);
        QCOMPARE(batch.paths, (QSet<QByteArray>{cache + "/0", cache, a, b, late, after}));
        QCOMPARE(batch.directoryAttributes, QSet<QByteArray>{cache});
        const auto updated = index.update(batch);
        QVERIFY(!index.lastWasFull());
        QCOMPARE(updated->entries.size(), 4099);
        for (const auto &path : batch.paths) {
            const auto *entry = updated->entries.findPath(path);
            QVERIFY(entry && sf::currentEntry(*updated, *entry));
        }
        sf::FileChanges empty;
        index.drain(empty);
        QVERIFY(empty.empty());
    }
    void cancellationDiscardsPriorScanEvents() {
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path());
        for (int i = 0; i < 64; ++i)
            QVERIFY(put(root + '/' + QByteArray::number(i)));
        sf::LiveIndex index({root, {}});
        const auto run = [&](const QByteArray &name, bool cancel) {
            int ticks = 0;
            bool written = false;
            auto view = index.refresh([&] {
                if (++ticks == 1) {
                    written = put(root + '/' + name);
                    QTest::qSleep(10);
                }
                return cancel && ticks == 32;
            });
            QVERIFY(written);
            QCOMPARE(view->cancelled, cancel);
        };
        run("first", true);
        run("second", false);
        sf::FileChanges batch;
        index.drain(batch);
        QCOMPARE(batch.paths, QSet<QByteArray>{root + "/second"});
    }
    void duringFirstEnumeration() {
        QTemporaryDir tmp;
        const auto root = QFile::encodeName(tmp.path());
        QVERIFY(put(root + "/first"));
        sf::Scope scope{root, {}};
        sf::LiveIndex index(scope);
        bool created = false;
        index.refresh([&] {
            if (!created) {
                created = true;
                put(root + "/扫描时创建");
            }
            return false;
        });
        sf::FileChanges queued;
        index.drain(queued);
        QVERIFY(queued.paths.contains(root + "/扫描时创建"));
        compareToDisk(index.update(queued), scope);
    }
};
QTEST_GUILESS_MAIN(LiveIndexTest)
#include "liveindex_test.moc"
