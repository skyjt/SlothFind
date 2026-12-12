#include "core/query.h"
#include "core/scanpacer.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <fcntl.h>
#include <limits>
#include <unistd.h>

class CoreTest : public QObject {
    Q_OBJECT
    QTemporaryDir temp;
    QByteArray root;
    sf::Snapshot snap;
    QByteArray raw = QByteArray("raw_\xff", 5) + QStringLiteral("报告").toUtf8();
    void put(const QByteArray &rel, const QByteArray &data = "x") {
        int fd = ::open((root + '/' + rel).constData(), O_CREAT | O_WRONLY | O_TRUNC, 0644);
        QVERIFY(fd >= 0);
        QCOMPARE(::write(fd, data.data(), data.size()), ssize_t(data.size()));
        ::close(fd);
    }
    QSet<QByteArray> paths(const QString &q) {
        sf::Search s;
        s.text = q;
        auto result = sf::search(*snap, s);
        QSet<QByteArray> found;
        for (int i : result.rows)
            found.insert(snap->entries[i].path().mid(root.size() + 1));
        return found;
    }
  private slots:
    void initTestCase() {
        QVERIFY(temp.isValid());
        root = QFile::encodeName(temp.path());
        QDir d(temp.path());
        for (auto name : {"A", "B", "C", "D", "skip", ".hidden", "资料.pdf"})
            QVERIFY(d.mkdir(name));
        for (auto name : {"A/年度报告.pdf", "B/年度报告.pdf", "季度报告草稿.docx", "Straße", "ß.txt",
                          "é.txt", "A|B!.txt", "star*.txt", "two words", "skip/报告", ".hidden/报告"})
            put(name);
        put(raw);
        put("big.bin", QByteArray(1025, 'x'));
        QVERIFY(::symlink("A", (root + "/link").constData()) == 0);
        put("A/accessible");
        put("C/shared");
        QVERIFY(!::link((root + "/C/shared").constData(), (root + "/D/shared").constData()));
        snap = sf::scan({root, {root + "/skip"}});
        QVERIFY(snap->available);
        QCOMPARE(snap->skipped, 0);
    }
    void denseListOrders() {
        sf::Catalog catalog;
        auto &entries = catalog.entries.building();
        for (int dir = 0; dir < 41; ++dir) {
            sf::DirectoryEntries parent("/p" + QByteArray::number(dir));
            for (int i = 0; i < 150; ++i) {
                const auto spelling = i % 2 ? "Straße" : "STRASSE";
                const qint64 size = i % 7 ? (qint64(i % 3) << 54) : -1;
                const qint64 time = i % 2 ? -34359738368LL : 34359738368LL;
                entries.append(parent.make(QByteArray(spelling) + QByteArray::number(i / 2),
                                           {}, size, time + dir % 8));
            }
        }
        std::sort(entries.begin(), entries.end(), sf::nameBefore);
        catalog.nameOrdered = true;
        QVector<int> input;
        for (int i = entries.size()-1; i >= 0; --i)
            if (i % 6)
                input.append(i);
        for (auto field : {sf::Order::Name, sf::Order::Parent, sf::Order::Size, sf::Order::Modified}) {
            for (bool desc : {false, true}) {
                sf::Search order;
                order.order = field;
                order.descending = desc;
                auto expected = input, actual = input;
                std::sort(expected.begin(), expected.end(), [&](int a, int b) {
                    return sf::resultBefore(entries[a], entries[b], order);
                });
                QVERIFY(sf::sortRows(catalog, field, desc, actual));
                QCOMPARE(actual, expected);
                QVERIFY(sf::reverseRows(catalog, field, actual));
                order.descending = !desc;
                std::sort(expected.begin(), expected.end(), [&](int a, int b) {
                    return sf::resultBefore(entries[a], entries[b], order);
                });
                QCOMPARE(actual, expected);
            }
        }
        int checks = 0;
        QVERIFY(!sf::sortRows(catalog, sf::Order::Size, true, input, [&] { return ++checks > 4; }));
        QVERIFY(input.isEmpty());
    }
    void grammar() {
        const QSet<QByteArray> pdf = {"A/年度报告.pdf", "B/年度报告.pdf"};
        QCOMPARE(paths("报告 年度 | 季度 !草稿"), pdf);
        QCOMPARE(paths("ext:pdf"), pdf);
        QCOMPARE(paths("file:*.pdf"), pdf);
        QVERIFY(paths("*.pdf").contains("资料.pdf"));
        QVERIFY(paths("folder:资料").contains("资料.pdf"));
        QCOMPARE(paths("path:/A/ 报告"), QSet<QByteArray>{"A/年度报告.pdf"});
        QCOMPARE(paths("strasse"), QSet<QByteArray>{"Straße"});
        QVERIFY(paths("case:STRASSE").isEmpty());
        QVERIFY(paths("?.txt").contains("ß.txt"));
        QVERIFY(!paths("??.txt").contains("ß.txt"));
        QVERIFY(paths("s*.txt").contains("star*.txt"));
        QVERIFY(paths(QStringLiteral("e\u0301.txt")).contains("é.txt"));
        QCOMPARE(paths("\"A|B!\""), QSet<QByteArray>{"A|B!.txt"});
        QCOMPARE(paths("\"star*\""), QSet<QByteArray>{"star*.txt"});
        QCOMPARE(paths("\"two words\""), QSet<QByteArray>{"two words"});
        QCOMPARE(paths("size:>1kb"), QSet<QByteArray>{"big.bin"});
        QVERIFY(paths("报").contains(raw));
        QVERIFY(!paths("").contains("link/年度报告.pdf"));
        QVERIFY(!paths("").contains(".hidden/报告"));
        QVERIFY(!paths("").contains("skip/报告"));
    }
    void overlappingRootsAndHighlights() {
        QTemporaryDir first, second;
        QVERIFY(QDir(first.path()).mkdir("nested"));
        QVERIFY(QDir(first.path()).mkdir("skip"));
        for (const auto &path : {first.filePath("nested/Straße.txt"), first.filePath("skip/hidden.txt"),
                                 second.filePath("Report.txt")}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        sf::Scope scope;
        scope.setPaths({QFile::encodeName(first.path()), QFile::encodeName(first.filePath("nested")),
                        QFile::encodeName(second.path()),
                        QFile::encodeName(second.filePath("missing"))});
        scope.excludes = {QFile::encodeName(first.filePath("skip"))};
        const auto data = sf::scan(scope);
        QVERIFY(data->available);
        QCOMPARE(data->skipped, 1);
        QCOMPARE(data->rootIds.size(), 3);
        QCOMPARE(data->entries.size(), 3);
        for (const auto &e : data->entries)
            QVERIFY(sf::currentEntry(*data, e));
        sf::Search query;
        query.text = "strasse|case:Report !draft ext:txt";
        const auto result = sf::search(*data, query);
        QCOMPARE(result.rows.size(), 2);
        QCOMPARE(result.literals, QStringList{"strasse"});
        QCOMPARE(result.exactLiterals, QStringList{"Report"});
    }
    void packedNamesAcrossBlocks() {
        const QByteArray parent("/dir-\xff", 6);
        const QVector<QByteArray> variants = {"Straße", "STRASSE", "e\xcc\x81", "é",   "名字",
                                              "𠀀",     "a\xff",   "a\\xFF",    "x\ny"};
        sf::EntryList entries;
        QVector<QByteArray> paths;
        {
            sf::DirectoryEntries siblings(parent);
            for (int i = 0; i < 4352; ++i) {
                const auto name =
                    QByteArray::number(i / variants.size()) + '-' + variants[i % variants.size()];
                entries.building().append(siblings.make(name));
                paths.append(parent + '/' + name);
            }
        }
        sf::DirectoryEntries root("/");
        for (const auto &name :
             QVector<QByteArray>{"0-Straße", "bom", QByteArray::fromHex("efbbbf626f6d")}) {
            entries.building().append(root.make(name));
            paths.append('/' + name);
        }
        auto rawOrder = [](const QByteArray &a, const QByteArray &b) {
            const auto ax = a.lastIndexOf('/'), bx = b.lastIndexOf('/');
            const auto an = a.mid(ax + 1), bn = b.mid(bx + 1);
            const auto ak = sf::folded(sf::displayPath(an)), bk = sf::folded(sf::displayPath(bn));
            if (ak != bk)
                return ak < bk;
            return an == bn ? a.left(ax) < b.left(bx) : an < bn;
        };
        std::sort(paths.begin(), paths.end(), rawOrder);
        std::sort(entries.building().begin(), entries.building().end(), sf::nameBefore);
        const auto beforePacking = entries;
        QVERIFY(entries.packNames());
        for (int i = 0; i < paths.size(); ++i) {
            QCOMPARE(beforePacking[i].path(), paths.at(i));
            const auto &path = paths.at(i);
            const auto &e = entries[i];
            const auto name = path.mid(path.lastIndexOf('/') + 1);
            QCOMPARE(e.path(), path);
            QCOMPARE(e.rawName(), name);
            QCOMPARE(e.name().toString(), sf::displayPath(name));
            QCOMPARE(e.nameKey().toString(), sf::folded(sf::displayPath(name)));
            QCOMPARE(entries.findPath(path), &e);
        }
        auto retained = entries[450];
        const auto expected = paths.at(450);
        entries = {};
        QCOMPARE(retained.path(), expected);
    }
    void scanPacingBudget() {
        // Four milliseconds of CPU with no I/O wait. Interactions get priority over indexing.
        QCOMPARE(sf::ScanPacer::delayMs(4000, 4000, false, false), 4);
        QCOMPARE(sf::ScanPacer::delayMs(4000, 4000, true, false), 8);
        QCOMPARE(sf::ScanPacer::delayMs(6000, 4000, false, false), 2);
        QCOMPARE(sf::ScanPacer::delayMs(35000, 4000, true, false), 0);
        QCOMPARE(sf::ScanPacer::delayMs(35000, 4000, true, true), 1);
        QCOMPARE(sf::ScanPacer::delayMs(25000, 25000, true, true), 10);
        QVERIFY(!sf::rotationalDevice(0));
    }
    void directoryRowsAfterEdits() {
        const QByteArray parent = "/dir-\xff";
        // Force different raw parents into the same lookup bucket.
        QByteArray collision;
        for (int i = 0; i < 100000; ++i) {
            const auto path = "/a" + QByteArray::number(i);
            if (qHash(path) % 512 == qHash(parent) % 512) {
                collision = path;
                break;
            }
        }
        QVERIFY(!collision.isEmpty());
        sf::DirectoryEntries left(parent), right(collision), extra("/新增");
        sf::EntryList base;
        QVector<sf::Entry> added;
        for (int i = 0; i < 4096; ++i) {
            const auto suffix = QByteArray::number(i).rightJustified(4, '0');
            base.building().append(left.make("a" + suffix));
            base.building().append(right.make("a" + suffix));
            added.append(extra.make("c" + suffix));
        }
        std::sort(base.building().begin(), base.building().end(), sf::nameBefore);
        QVERIFY(base.packNames());
        bool cancelled = false;
        const auto combined = base.updated({}, std::move(added), {}, cancelled);
        QVERIFY(!cancelled);
        const auto next = combined.updated({parent + "/a0005", "/新增/c0040", "/新增/c2047"},
                                           {extra.make("b\xff"), extra.make("c0040", {}, 42)}, {}, cancelled);
        QVERIFY(!cancelled);
        QCOMPARE(next.size(), 12287);
        QCOMPARE(combined.findPath("/新增/c0040")->size, qint64(-1));
        QCOMPARE(next.findPath("/新增/c0040")->size, qint64(42));
        QVERIFY(next.findPath("/新增/b\xff"));
        QVERIFY(!next.findPath(parent + "/a0005") && next.findPath(collision + "/a0005"));
        QHash<QByteArray, QVector<int>> hits;
        for (const auto &path : QVector<QByteArray>{parent, collision, "/新增", "/missing"})
            hits.insert(path, {});
        auto expected = hits;
        QVector<int> matches, truth;
        for (int i = 0; i < next.size(); ++i) {
            if (i)
                QVERIFY(sf::nameBefore(next[i - 1], next[i]));
            expected[next[i].rawParent()].append(i);
            if (next[i].nameKey().contains("40"))
                truth.append(i);
        }
        QVERIFY(next.matchingNames("40", matches, {}));
        QCOMPARE(matches, truth);
        QVERIFY(next.collectRows(hits, {}));
        for (auto &rows : hits)
            std::sort(rows.begin(), rows.end());
        QCOMPARE(hits, expected);
        QVERIFY(!next.collectRows(expected, [] { return true; }));
        // Drop interleaved old rows, including one duplicate request, forcing compaction.
        auto drops = hits.value(parent);
        drops.append(drops.first());
        std::reverse(drops.begin(), drops.end());
        const auto compact = next.updated({parent + "/a0000"}, {}, {}, cancelled, drops);
        QVERIFY(!cancelled);
        QCOMPARE(compact.size(), 8192);
        for (int i = 0, j = 0; i < next.size(); ++i)
            if (next[i].rawParent() != parent)
                QCOMPARE(compact[j++].path(), next[i].path());
        QVERIFY(base.findPath(parent + "/a0005"));
    }
    void foldedColumnBoundaries() {
        sf::NameColumn keys;
        QVector<QString> names;
        for (int i = 0; i < 520; ++i) {
            names.append(i % 7 == 0 ? QString() : i % 5 == 0 ? QString("abcabc") : QString("def𠀀"));
            keys.append(i, QStringRef(&names.last()));
        }
        for (const auto &term :
             QStringList{"a", "abc", "abcdef", "cdef", "𠀀", "𠀀def", "bcab", QString(150, 'z')}) {
            for (const int offset : {0, 3, 254, 256, 511}) {
                const int count = names.size() - offset - 2;
                QVector<int> found, expected;
                for (int i = 0; i < count; ++i)
                    if (names.at(i + offset).contains(term))
                        expected.append(17 + i);
                QVERIFY(keys.matches(offset, count, 17, term, found, {}));
                QCOMPARE(found, expected);
            }
        }
        QVector<int> found;
        QVERIFY(!keys.matches(0, names.size(), 0, "abc", found, [] { return true; }));
    }
    void perVolumeIdentity() {
        sf::DirectoryEntries dir("/volume");
        const sf::Identity first{quint64(1) << 40, quint64(1) << 52, S_IFREG | 0600, 999999999,
                                 4300000000LL};
        auto other = first;
        ++other.device;
        const auto a = dir.make("A", first, 5000000000LL, -17);
        const auto b = dir.make("B", other);
        const auto c = dir.make("C", first);
        QVERIFY(a.identity() == first && b.identity() == other && c.identity() == first);
        QCOMPARE(a.size, qint64(5000000000LL));
        QCOMPARE(a.modified, qint64(-17));
    }
    void compactEntryRoundTrip() {
        const QVector<qint64> seconds = {
            std::numeric_limits<qint64>::min(), -4294967297LL, -1, 0, 2147483648LL,
            4294967295LL, 4294967296LL, std::numeric_limits<qint64>::max()};
        sf::EntryList entries;
        QVector<sf::Identity> ids;
        QVector<QByteArray> names;
        {
            sf::ScanText text;
            sf::DirectoryEntries dir("/test", &text);
            for (int i = 0; i < 4096; ++i) {
                const quint32 mode = (i % 3 ? S_IFREG : S_IFLNK) | 0777;
                const sf::Identity id{1ULL << 45, (1ULL << 59) + i,
                                      mode | (i % 513 == 0 ? 0x80000000U : 0U),
                                      i % 2 ? 999999999 : 0, seconds.at((i / 514) % seconds.size())};
                // Stress both the short-length boundary and a full block of alternate spellings.
                auto name = i < 2 ? QByteArray(32767 + i, 'a') : "Straße-" + QByteArray::number(i);
                ids.append(id);
                names.append(name);
                entries.building().append(dir.make(name, id, (1LL << 50) + i, -1LL - i));
            }
        }
        const auto verify = [&](const sf::EntryList &list) {
            for (int i = 0; i < list.size(); ++i) {
                const auto &entry = list[i];
                QVERIFY(entry.identity() == ids.at(i));
                QCOMPARE(entry.link(), i % 3 == 0);
                QCOMPARE(entry.size, qint64((1LL << 50) + i));
                QCOMPARE(entry.modified, qint64(-1LL - i));
                QCOMPARE(entry.rawName(), names.at(i));
                QCOMPARE(entry.nameKey().toString(), sf::folded(sf::displayPath(names.at(i))));
            }
        };
        verify(entries);
        QVERIFY(entries.packNames({}, true));
        verify(entries);
        const auto saved = entries;
        QVERIFY(entries.packNames());
        verify(entries);
        verify(saved);
        QVERIFY2(sizeof(sf::Entry) <= 48, "Entry exceeds the per-row memory budget");
    }
    void errorsAndDates() {
        for (auto t : QList<QPair<QString, QString>>{{"\"报", "E_QUOTE"},
                                                     {"a |", "E_OPERAND"},
                                                     {"<报", "E_GROUP"},
                                                     {"size:>xx", "E_SIZE"},
                                                     {"dm:2025-02-30", "E_DATE"}}) {
            sf::Search q;
            q.text = t.first;
            auto r = sf::search(*snap, q);
            QCOMPARE(r.error, t.second);
            QVERIFY(r.position > 0);
            QVERIFY(r.rows.isEmpty());
        }
        sf::Search q;
        q.text = "dm:today";
        q.today = QDateTime::fromSecsSinceEpoch(snap->entries.first().modified).date();
        QCOMPARE(sf::search(*snap, q).rows.size(), snap->entries.size());
        q.text = "";
        q.order = sf::Order::Size;
        q.descending = true;
        const auto sorted = sf::search(*snap, q);
        QVERIFY(snap->entries[sorted.rows.last()].directory());
        QVERIFY(sf::search(*snap, q, [] { return true; }).cancelled);
    }
    void identityAndCoverage() {
        auto item = [&](const QByteArray &rel) {
            for (auto &e : snap->entries)
                if (e.path() == root + '/' + rel)
                    return e;
            return sf::Entry{};
        };
        const auto old = item("A/年度报告.pdf");
        QVERIFY(sf::currentEntry(*snap, old));
        QVERIFY(!::rename(old.path().constData(), (old.path() + ".old").constData()));
        put("A/年度报告.pdf");
        QVERIFY(!sf::currentEntry(*snap, old));
        const auto b = item("B/年度报告.pdf");
        QVERIFY(!::rename((root + "/B").constData(), (root + "/B0").constData()));
        QVERIFY(!::symlink("B0", (root + "/B").constData()));
        QVERIFY(!sf::currentEntry(*snap, b));
        QVERIFY(!sf::scan({root + "/B", {}})->available);
        QVERIFY(!sf::scan({"/proc", {}})->available);
        const auto shared = item("C/shared");
        QVERIFY(!::rename((root + "/C").constData(), (root + "/C0").constData()));
        QVERIFY(!::rename((root + "/D").constData(), (root + "/C").constData()));
        QVERIFY(!sf::currentEntry(*snap, shared));
        if (::geteuid() != 0) {
            const auto readable = item("A/accessible");
            QVERIFY(sf::currentEntry(*snap, readable));
            QVERIFY(!::chmod((root + "/A").constData(), 0000));
            auto partial = sf::scan({root, {root + "/skip"}});
            QVERIFY(partial->skipped > 0);
            QVERIFY(!sf::currentEntry(*snap, readable));
            QVERIFY(!::chmod((root + "/A").constData(), 0700));
        }
    }
    void cleanupTestCase() {
        // Qt 5's directory cleanup cannot address a name containing invalid UTF-8.
        QVERIFY(::unlink((root + '/' + raw).constData()) == 0);
    }
};
QTEST_GUILESS_MAIN(CoreTest)
#include "core_test.moc"
