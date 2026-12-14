#include "core/query.h"
#include "core/scanpacer.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <array>
#include <fcntl.h>
#include <future>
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
        for (auto name : {"A", "B", "C", "D", "skip", ".hidden", ".Trash", ".Trash-1000", "资料.pdf"})
            QVERIFY(d.mkdir(name));
        for (auto name : {"A/年度报告.pdf", "B/年度报告.pdf", "季度报告草稿.docx", "Straße", "ß.txt",
                          "é.txt", "A|B!.txt", "star*.txt", "two words", "skip/报告", ".hidden/报告",
                          ".hidden/.dotfile", ".Trash/报告", ".Trash-1000/报告"})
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
            // Different raw directory blocks with the same display spelling share sort ties.
            const QByteArray path = dir == 0 ? "/p/\xFF" : dir == 1 ? "/p/\\xFF" : "/p" + QByteArray::number(dir);
            sf::DirectoryEntries parent(path);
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
    void packedSortGroups() {
        sf::Catalog catalog;
        auto &entries = catalog.entries.building();
        for (int d = 0; d < 34; ++d) {
            // Two distinct raw paths can display the same label. More than 256
            // children also split one directory into multiple storage blocks.
            const auto path = d == 0 ? QByteArray("/\\xFF") :
                              d == 1 ? QByteArray("/\xff") : "/dir" + QByteArray::number(d);
            sf::DirectoryEntries parent(path);
            for (int i = 0; i < 288; ++i) {
                const auto size = i % 7 ? qint64((i + d) % 97) * 4096 + 13 : -1;
                entries.append(parent.make(QByteArray::number(10000 + i), {}, size, (i + d) % 73 - 25));
            }
        }
        std::sort(entries.begin(), entries.end(), sf::nameBefore);
        catalog.nameOrdered = true;
        QVERIFY(catalog.entries.packNames());
        QCOMPARE(catalog.entries.packedParentCount(), 33);
        sf::SortGroups groups;
        const auto check = [&] {
            QVector<int> input;
            for (int i = catalog.entries.size() - 1; i >= 0; --i)
                if (i % 5)
                    input.append(i);
            for (auto field : {sf::Order::Parent, sf::Order::Size, sf::Order::Modified, sf::Order::Name}) {
                sf::Search spec;
                spec.order = field;
                for (bool desc : {false, true}) {
                    spec.descending = desc;
                    auto expected = input, actual = input;
                    const auto less = [&](int a, int b) {
                        return sf::resultBefore(catalog.entries[a], catalog.entries[b], spec);
                    };
                    std::sort(expected.begin(), expected.end(), less);
                    QVERIFY(sf::sortRows(catalog, field, desc, actual, {}, &groups));
                    QCOMPARE(actual, expected);
                    QCOMPARE(groups.ends.isEmpty(), field == sf::Order::Name);
                    if (!groups.ends.isEmpty()) {
                        auto cancelled = actual;
                        QVERIFY(!sf::reverseRows(catalog, field, cancelled, [] { return true; }, groups));
                        QVERIFY(cancelled.isEmpty());
                    }
                    QVERIFY(sf::reverseRows(catalog, field, actual, {}, groups));
                    spec.descending = !desc;
                    std::sort(expected.begin(), expected.end(), less);
                    QCOMPARE(actual, expected);
                    // Stale boundaries from the other direction must be ignored.
                    actual.removeLast();
                    expected.removeLast();
                    spec.descending = desc;
                    std::sort(expected.begin(), expected.end(), less);
                    QVERIFY(sf::reverseRows(catalog, field, actual, {}, groups));
                    QCOMPARE(actual, expected);
                }
            }
        };
        check();
        bool cancelled = false;
        sf::DirectoryEntries added("/new");
        catalog.entries = catalog.entries.updated({"/dir2/10001"}, {added.make("10003", {}, 13, -7)},
                                                  {}, cancelled);
        QVERIFY(!cancelled);
        QCOMPARE(catalog.entries.packedParentCount(), 0);
        check();
    }

    void wideAndConstantSortKeys() {
        sf::Catalog catalog;
        auto &entries = catalog.entries.building();
        sf::DirectoryEntries parent("/times");
        const auto high = std::numeric_limits<qint64>::max();
        const auto low = std::numeric_limits<qint64>::min();
        const qint64 sizes[] = {-1, high, 0, 1, 65536, 65537, high - 1};
        const qint64 times[] = {low, high, 0, -1, 1, high - 1, low + 1};
        QVector<int> input;
        for (int i = 0; i < 8192; ++i) {
            entries.append(parent.make(QByteArray::number(i + 10000), {}, sizes[i % 7], times[i % 7]));
            input.append(8191 - i);
        }
        catalog.nameOrdered = true;
        sf::SortGroups groups;
        for (auto field : {sf::Order::Size, sf::Order::Modified}) {
            for (bool desc : {true, false}) {
                auto actual = input, expected = input;
                std::sort(expected.begin(), expected.end(), [&](int i, int j) {
                    const auto a = field == sf::Order::Size ? entries.at(i).size : entries.at(i).modified;
                    const auto b = field == sf::Order::Size ? entries.at(j).size : entries.at(j).modified;
                    if (field == sf::Order::Size && (a < 0) != (b < 0))
                        return a >= 0;
                    return a == b ? i < j : desc ? a > b : a < b;
                });
                QVERIFY(sf::sortRows(catalog, field, desc, actual, {}, &groups));
                QVERIFY(groups.ends.isEmpty());
                QCOMPARE(actual, expected);
            }
        }
        for (auto &e : entries) {
            e.size = -1;
            e.modified = high;
        }
        for (auto field : {sf::Order::Size, sf::Order::Modified}) {
            auto actual = input;
            QVERIFY(sf::sortRows(catalog, field, true, actual, {}, &groups));
            QVERIFY(sf::reverseRows(catalog, field, actual, {}, groups));
            QVERIFY(std::is_sorted(actual.cbegin(), actual.cend()));
        }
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
        QVERIFY(!paths("").contains("skip/报告"));
    }
    void hiddenDirectories() {
        QCOMPARE(paths("folder:.hidden"), QSet<QByteArray>{".hidden"});
        QCOMPARE(paths("path:.hidden 报告"), QSet<QByteArray>{".hidden/报告"});
        QVERIFY(paths("dotfile|path:.Trash").isEmpty());
        const auto hidden = root + "/.hidden";
        const sf::Scope skip{root, {}, {}, {root}};
        const auto skipped = sf::scan(skip);
        QVERIFY(!skipped->directories.contains(hidden));
        QVERIFY(!skipped->entries.findPath(hidden));
        QVERIFY(!skipped->entries.findPath(hidden + "/报告"));
        QVERIFY(skipped->entries.findPath(root + "/A/年度报告.pdf"));
        const auto explicitRoot = sf::scan({hidden, {}, {}, {hidden}});
        QCOMPARE(explicitRoot->entries.size(), 1);
        QCOMPARE(explicitRoot->entries.first().path(), hidden + "/报告");
        QVERIFY(sf::currentEntry(*explicitRoot, explicitRoot->entries.first()));
        const auto excluded = sf::scan({root, {hidden}, {hidden}});
        QVERIFY(!excluded->rootIds.contains(hidden));
        QVERIFY(!excluded->entries.findPath(hidden + "/报告"));
        QVERIFY(!sf::scan({root + "/.Trash-1000", {}})->available);
    }
    void defaultExclusionsOnlyMatchDirectoriesAndCanBeOverridden() {
        QTemporaryDir dir;
        const auto base = QFile::encodeName(dir.path());
        const auto project = base + "/project";
        QVERIFY(!::mkdir(project, 0700));
        const QVector<QByteArray> names{".git", "node_modules", "__pycache__", ".venv", ".npm", ".snapshots"};
        QCOMPARE(sf::defaultExclusions(), QVector<QByteArray>{"~/.cache"} + names);
        for (const auto &name : names) {
            const auto path = project + '/' + name;
            QVERIFY(!::mkdir(path, 0700));
            QFile marker(QFile::decodeName(path + "/marker"));
            QVERIFY(marker.open(QIODevice::WriteOnly));
        }
        QVERIFY(!::mkdir(project + "/.cache", 0700));
        QVERIFY(!::mkdir(project + "/node_modules-old", 0700));
        QFile regular(dir.filePath("node_modules"));
        QVERIFY(regular.open(QIODevice::WriteOnly));
        regular.close();
        sf::Scope scope{base, {}};
        const auto initial = sf::scan(scope);
        QCOMPARE(initial->skipped, 0);
        QVERIFY(initial->entries.findPath(base + "/node_modules"));
        QVERIFY(initial->entries.findPath(project + "/node_modules-old"));
        QVERIFY(initial->entries.findPath(project + "/.cache"));
        for (const auto &name : names) {
            const auto path = project + '/' + name;
            QVERIFY(!initial->entries.findPath(path));
            QVERIFY(!initial->directories.contains(path));
            QVERIFY(!initial->entries.findPath(path + "/marker"));
        }
        const auto git = project + "/.git", modules = project + "/node_modules";
        scope.disabledDefaultExclusions = {".git"};
        const auto enabled = sf::scan(scope);
        QVERIFY(enabled->entries.findPath(git + "/marker"));
        QVERIFY(!enabled->entries.findPath(modules + "/marker"));
        scope.skipHiddenRoots = {base};
        scope.extraRoots = {modules};
        const auto explicitRoot = sf::scan(scope);
        QVERIFY(!explicitRoot->entries.findPath(git));
        QVERIFY(explicitRoot->entries.findPath(modules + "/marker"));
        for (const auto &entry : explicitRoot->entries)
            QVERIFY(sf::currentEntry(*explicitRoot, entry));
        scope.excludes = {modules};
        QVERIFY(!sf::scan(scope)->rootIds.contains(modules));
    }
    void cacheExclusionOnlyMatchesTheHomeDirectory() {
        const auto home = QFile::encodeName(QDir::homePath());
        sf::Scope scope{home, {}};
        QVERIFY(!scope.allowsDirectory(home, ".cache"));
        QVERIFY(scope.allowsDirectory(home + "/project", ".cache"));
        scope.disabledDefaultExclusions = {"~/.cache"};
        QVERIFY(scope.allowsDirectory(home, ".cache"));
        scope.skipHiddenRoots = {home};
        QVERIFY(!scope.allowsDirectory(home, ".cache"));
    }
    void startupPrioritizesUserFoldersWithoutChangingResults() {
        QTemporaryDir home, config;
        const auto base = QFile::encodeName(home.path());
        const QVector<QByteArray> priority{"Downloads", "桌面", "Documents", "图片", "音乐", "Videos", "工作台"};
        const auto folders = QVector<QByteArray>{".cache", ".app", "work", "skip"} + priority;
        for (const auto &folder : folders) {
            QVERIFY(!::mkdir(base + '/' + folder, 0700));
            QFile marker(QFile::decodeName(base + '/' + folder + "/marker"));
            QVERIFY(marker.open(QIODevice::WriteOnly));
        }
        QFile xdg(config.filePath("user-dirs.dirs"));
        QVERIFY(xdg.open(QIODevice::WriteOnly));
        xdg.write("XDG_DESKTOP_DIR=\"" + base + "/工作台\"\n");
        xdg.close();
        const auto previous = qgetenv("XDG_CONFIG_HOME");
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(config.path()));
        const sf::Scope scope{base, {base + "/skip"}, {base + "/Downloads"}};
        const auto plain = sf::scan(scope);
        QVector<QByteArray> seen;
        QSet<QByteArray> early;
        int offset = 0;
        const auto startup = sf::scan(scope, {}, nullptr, [&](const sf::Catalog &scan, sf::ScanPhase) {
            while (offset < scan.entries.size()) {
                const auto &entry = scan.entries[offset++];
                if (entry.rawName() == "marker")
                    seen.append(entry.rawParent().mid(base.size() + 1));
            }
            if (!seen.isEmpty() && !seen.contains("work"))
                early.insert(seen.last());
        });
        if (previous.isNull())
            qunsetenv("XDG_CONFIG_HOME");
        else
            qputenv("XDG_CONFIG_HOME", previous);
        QCOMPARE(early.size(), priority.size());
        for (const auto &folder : priority)
            QVERIFY(early.contains(folder));
        QCOMPARE(seen.first(), QByteArray("Downloads")); // Explicit nested user root.
        QCOMPARE(seen.mid(priority.size()), (QVector<QByteArray>{"work", ".app", ".cache"}));
        QCOMPARE(startup->scope.paths(), scope.paths());
        QCOMPARE(startup->skipped, 0);
        QCOMPARE(startup->entries.size(), plain->entries.size());
        for (int i = 0; i < plain->entries.size(); ++i)
            QCOMPARE(startup->entries[i].path(), plain->entries[i].path());
    }
    void compoundSearch() {
        QCOMPARE(paths("*报告*.pdf"), paths("报告 ext:pdf"));
        QCOMPARE(paths("报告 <季度|年度> !<草稿|folder:资料>"), paths("报告 ext:pdf"));
        QCOMPARE(paths("!<报告|季度>"), paths("") - paths("报告") - paths("季度"));
        QCOMPARE(paths("!<年度 !草稿>|*草稿*"), paths("") - paths("年度"));
        QCOMPARE(paths("!!报告 !季度"), paths("报告") - paths("季度"));
        QCOMPARE(paths("case:Stra*|*报告*.PDF"), paths("strasse") + paths("报告 ext:pdf"));
        QCOMPARE(paths("ext:pdf;DOCX"), paths("报告 ext:pdf") + paths("草稿"));
        QCOMPARE(paths("wfn:STRASSE"), QSet<QByteArray>{"Straße"});
        QVERIFY(!paths("s*.txt").contains("ß.txt"));
        QVERIFY(paths("ss*.txt").contains("ß.txt"));
        QVERIFY(paths("star\"*\".*").contains("star*.txt"));
        QVERIFY(!paths("**季?报*草稿.???").contains("季度报告草稿.docx"));
        QVERIFY(paths("**季?报*草稿.????").contains("季度报告草稿.docx"));
        QVERIFY(paths("path:*报告*").isEmpty()); // * cannot swallow an absolute path separator.
        QVERIFY(paths("case:STRASSE|case:年度报告.PDF").isEmpty());
        QVERIFY(paths("file:*.pdf|folder:*.pdf").contains("资料.pdf"));
    }

    void pathBoundaries() {
        sf::Catalog data;
        const QVector<QByteArray> bases{"/", "/A/季度", "/z/STRASSE", "/B/\xff", "/C/\xef\xbb\xbf" "bom"};
        const QVector<QByteArray> names{"报告.TXT", "Straße", "e\xcc\x81.txt", "a\xff", "A\nx",
                                        "\xef\xbb\xbf" "bom", "甲\xef\xbb\xbf" "乙"};
        for (const auto &base : bases) {
            sf::DirectoryEntries parent(base);
            for (const auto &name : names)
                data.entries.building().append(parent.make(name));
        }
        auto &entries = data.entries.building();
        std::sort(entries.begin(), entries.end(), sf::nameBefore);
        data.nameOrdered = true;
        for (bool exact : {false, true}) {
            for (const QString &term : QStringList{"/", "//", "/a/", "季度/报", "/报告", "Strasse",
                                                 "STRASSE/S", "季度/", "/B/\\xFF", "\\x0A", "/bom",
                                                 QStringLiteral("/\ufeffbom"), "é.txt", "/z/strasse/é"}) {
                sf::Search q;
                q.caseSensitive = exact;
                q.text = "path:" + term;
                const auto key = [exact](const QString &s) {
                    return exact ? s.normalized(QString::NormalizationForm_C) : sf::folded(s);
                };
                QVector<int> expected;
                for (int i = 0; i < data.entries.size(); ++i)
                    if (key(sf::displayPath(data.entries[i].path())).contains(key(term)))
                        expected.append(i);
                QCOMPARE(sf::search(data, q).rows, expected);
                q.text = term;
                q.matchPath = true;
                QCOMPARE(sf::search(data, q).rows, expected);
            }
        }
    }

    void searchProgress() {
        sf::Catalog data;
        sf::DirectoryEntries parent("/reports");
        for (int i = 0; i < 5000; ++i) {
            auto name = QByteArray::number(10000 + i);
            name += i % 2 ? "-other.txt" : i % 4 ? "-report.log" : "-report.txt";
            data.entries.building().append(parent.make(name, {}, 5000 - i));
        }
        data.nameOrdered = true;
        QVERIFY(data.entries.packNames());
        using Counts = QVector<QPair<int, int>>;
        Counts matching, sorting;
        const auto progress = [&](sf::SearchPhase phase, int done, int total) {
            (phase == sf::SearchPhase::Matching ? matching : sorting).append(qMakePair(done, total));
        };
        sf::Search spec;
        spec.type = sf::Type::Document;
        QCOMPARE(sf::search(data, spec, {}, progress).rows, sf::search(data, spec).rows);
        QCOMPARE(matching, (Counts{{0, 5000}, {2048, 5000}, {4096, 5000}}));
        QVERIFY(sorting.isEmpty());

        matching.clear();
        spec.text = "report";
        spec.order = sf::Order::Size;
        const auto result = sf::search(data, spec, {}, progress);
        QCOMPARE(result.rows, sf::search(data, spec).rows);
        QCOMPARE(result.rows.size(), 1250);
        QCOMPARE(matching, (Counts{{0, 2500}, {2048, 2500}}));
        QCOMPARE(sorting, (Counts{{0, 1250}}));

        matching.clear();
        sorting.clear();
        spec.type = sf::Type::All;
        spec.order = sf::Order::Name;
        QCOMPARE(sf::search(data, spec, {}, progress).rows, sf::search(data, spec).rows);
        QVERIFY(matching.isEmpty() && sorting.isEmpty());

        spec.text.clear();
        spec.order = sf::Order::Size;
        QVERIFY(sf::search(data, spec, [&] { return !matching.isEmpty(); }, progress).cancelled);
        QCOMPARE(matching, (Counts{{0, 5000}}));
        QVERIFY(sorting.isEmpty());
    }

    void parallelNameRanges() {
        for (int available : {-1, 0, 1, 2, 3})
            QCOMPARE(sf::nameScanLanes(available, 1000000), 1);
        QCOMPARE(sf::nameScanLanes(4, 1000000), 2);
        QCOMPARE(sf::nameScanLanes(6, 1000000), 3);
        QCOMPARE(sf::nameScanLanes(8, 1000000), 4);
        QCOMPARE(sf::nameScanLanes(32, 1000000), 4);
        QCOMPARE(sf::nameScanLanes(8, 100000), 1);
        QCOMPARE(sf::nameScanLanes(8, 300000), 2);

        sf::Catalog data;
        constexpr int size = 524301; // Partition boundaries cut across slabs, blocks and 64-bit words.
        auto &entries = data.entries.building();
        entries.reserve(size);
        sf::DirectoryEntries parent("/部门");
        for (int i = 0; i < size; ++i) {
            const auto stem = QByteArray::number(i).rightJustified(6, '0');
            const auto suffix = i % 23 == 0 ? "-ß.pdf" : i % 7 == 0 ? "-报告.PDF" : "-年度.txt";
            entries.append(parent.make(stem + suffix));
        }
        data.nameOrdered = true;
        QVERIFY(data.entries.packNames());
        data.parentsIndexed = true;
        data.rootIds.insert("/部门", {});
        const auto check = [&] {
            QVector<int> expected, bypass, reports, both;
            for (int i = 0; i < data.entries.size(); ++i) {
                const auto &e = data.entries[i];
                const auto name = e.name().toString();
                if (name.contains("报告")) {
                    reports.append(i);
                    if (name.endsWith(".PDF", Qt::CaseInsensitive))
                        both.append(i);
                }
                if (name.contains("ß"))
                    expected.append(i);
                if (name.contains("ß") || name.contains("报告"))
                    bypass.append(i);
            }
            QVector<int> hits;
            QVERIFY(data.entries.matchingNames("报告", hits, {}, true));
            QCOMPARE(hits, bypass);
            sf::Search spec;
            spec.text = "报告";
            QCOMPARE(sf::search(data, spec).rows, reports);
            spec.text = "*报告*.pdf";
            QCOMPARE(sf::search(data, spec).rows, both);
            spec.text = "path:报告";
            QCOMPARE(sf::search(data, spec).rows, reports);
            spec.text = "path:部门/0000";
            QVector<int> prefixed;
            for (int i = 0; i < data.entries.size(); ++i)
                if (data.entries[i].name().startsWith("0000"))
                    prefixed.append(i);
            QCOMPARE(sf::search(data, spec).rows, prefixed);
            spec.text = "path:部门 报告 ext:pdf";
            QCOMPARE(sf::search(data, spec).rows, both);
            spec.text = "*ss.pdf";
            QCOMPARE(sf::search(data, spec).rows, expected);
            spec.text = "报告|*ss.pdf";
            QCOMPARE(sf::search(data, spec).rows, bypass);
            spec.text = "报告 !ext:pdf";
            QCOMPARE(sf::search(data, spec).rows.size(), reports.size() - both.size());
        };
        check();
        bool cancelled = false;
        data.entries = data.entries.updated({"/部门/000000-ß.pdf", "/部门/000007-报告.PDF"},
                                            {parent.make("000001-报告.txt"), parent.make("999999-ß.pdf")},
                                            {}, cancelled);
        QVERIFY(!cancelled);
        check();
        sf::Search q;
        q.text = "报告 *.pdf";
        const auto owner = QThread::currentThreadId();
        bool foreign = false;
        int calls = 0;
        const auto result = sf::search(data, q, [&] {
            foreign |= QThread::currentThreadId() != owner;
            return ++calls == 8;
        });
        QVERIFY(result.cancelled);
        QVERIFY(!foreign);
        check();

        // More simultaneous queries than helpers. Cancel some while the others must
        // still cover every slice in order, even when no helper can start.
        QVector<int> expected;
        for (int i = 0; i < data.entries.size(); ++i) {
            const auto name = data.entries[i].name();
            if (name.contains("报告") && name.endsWith(".pdf", Qt::CaseInsensitive))
                expected.append(i);
        }
        std::array<std::future<sf::QueryResult>, 8> jobs;
        std::promise<void> start;
        const auto ready = start.get_future().share();
        for (size_t i = 0; i < jobs.size(); ++i) {
            jobs[i] = std::async(std::launch::async, [&data, q, ready, i] {
                ready.wait();
                int polls = 0;
                return sf::search(data, q, [&] { return i % 3 == 0 && ++polls == 16; });
            });
        }
        start.set_value();
        for (size_t i = 0; i < jobs.size(); ++i) {
            const auto answer = jobs[i].get();
            QVERIFY(answer.error.isEmpty());
            QCOMPARE(answer.cancelled, i % 3 == 0);
            if (!answer.cancelled)
                QCOMPARE(answer.rows, expected);
        }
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
            const auto blocked = root + "/A";
            for (mode_t mode : {0000, 0100, 0400}) {
                QVERIFY(!::chmod(blocked, mode));
                const auto view = sf::scan({root, {root + "/skip"}}, {}, nullptr,
                    [&](const sf::Catalog &partial, sf::ScanPhase) {
                        for (const auto &entry : partial.entries)
                            QVERIFY(!sf::within(entry.path(), blocked));
                    });
                QCOMPARE(view->skipped, 0);
                QVERIFY(view->available && view->failures.isEmpty() && view->issues.isEmpty());
                QVERIFY(!view->directories.contains(blocked) && !view->entries.findPath(blocked));
                QVERIFY(!view->entries.findPath(readable.path()));
                QVERIFY(!sf::currentEntry(*snap, readable));
                const auto explicitRoot = sf::scan({blocked, {}});
                QVERIFY(!explicitRoot->available && explicitRoot->failures.contains(blocked));
            }
            QVERIFY(!::chmod(blocked, 0700));
        }
    }
    void cleanupTestCase() {
        // Qt 5's directory cleanup cannot address a name containing invalid UTF-8.
        QVERIFY(::unlink((root + '/' + raw).constData()) == 0);
    }
};
QTEST_GUILESS_MAIN(CoreTest)
#include "core_test.moc"
