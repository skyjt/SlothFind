#include "core/liveindex.h"
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <fcntl.h>
#include <unistd.h>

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
        result.append(entry.path);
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
        QVERIFY(sf::currentEntry(*view, e));
    }
}
} // namespace
class LiveIndexTest : public QObject {
    Q_OBJECT
  private slots:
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
