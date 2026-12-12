// Rename only temporary children of an existing synthetic tree. Hold the old
// snapshot while updating, just as the resident client does during publication.
#include "core/indexcache.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <algorithm>
#include <cstdio>
#include <sys/resource.h>

namespace {
long peakRss() {
    struct rusage usage {};
    return getrusage(RUSAGE_SELF, &usage) ? -1 : usage.ru_maxrss;
}
QByteArray name(int i, bool mixed) {
    if (mixed) {
        static const char *topics[] = {"年度报告", "季度报告", "采购合同", "预算决算", "项目计划"};
        return QByteArray(topics[i % 5]) + "-批" + QByteArray::number((i / 5) % 500).rightJustified(3, '0') +
               '-' + QByteArray::number((i * 7919) % 1000000).rightJustified(6, '0') + ".pdf";
    }
    return QByteArray("归档验证-") + QByteArray::number(i).rightJustified(7, '0');
}
} // namespace
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const bool mixed = argc == 6 && QByteArray(argv[5]) == "--mixed";
    if ((argc != 5 && !mixed) || !QDir::isAbsolutePath(app.arguments().at(1))) {
        std::fprintf(stderr, "Usage: slothfind-directory-bench ROOT EXPECTED_ENTRIES FILES ROUNDS [--mixed]\n");
        return 2;
    }
    const int expected = QByteArray(argv[2]).toInt(), count = QByteArray(argv[3]).toInt();
    const int rounds = QByteArray(argv[4]).toInt();
    if (expected < 1 || count < 1 || count > 100000 || rounds < 1 || rounds > 100)
        return 2;
    QTemporaryDir fixture(QDir(app.arguments().at(1)).filePath("SlothFind-rename-XXXXXX"));
    QTemporaryDir cacheDir;
    if (!fixture.isValid() || !cacheDir.isValid())
        return 1;
    auto old = QFile::encodeName(fixture.filePath("from"));
    auto next = QFile::encodeName(fixture.filePath("to"));
    if (::mkdir(old, 0700))
        return 1;
    for (int i = 0; i < count; ++i) {
        QFile file(QFile::decodeName(old + '/' + name(i, mixed)));
        if (!file.open(QIODevice::WriteOnly))
            return 1;
    }
    sf::Scope scope{argv[1], {}};
    sf::LiveIndex index(scope);
    auto view = index.refresh();
    sf::IndexCache cache(QFile::encodeName(cacheDir.filePath("store")));
    if (!view || view->entries.size() != expected + count + 2 || view->skipped ||
        !view->watchError.isEmpty() || !cache.open(scope) || !cache.store(*view, {}))
        return 1;
    std::printf("start items=%d files=%d peak_rss_kib=%ld\n", expected, count, peakRss());
    std::fflush(stdout);
    for (int i = 0; i < rounds; ++i) {
        if (::rename(old, next))
            return 1;
        sf::FileChanges changes;
        index.drain(changes);
        QElapsedTimer timer;
        timer.start();
        auto updated = index.update(changes);
        const auto micros = timer.nsecsElapsed() / 1000;
        if (!updated || index.lastWasFull() || updated->entries.size() != view->entries.size() ||
            !cache.store(*updated, changes) || cache.generation() != i + 2)
            return 1;
        const auto total = timer.nsecsElapsed() / 1000;
        for (int n = 0; n < count; ++n) {
            const auto suffix = '/' + name(n, mixed);
            if (updated->entries.findPath(old + suffix) || !updated->entries.findPath(next + suffix) ||
                !view->entries.findPath(old + suffix))
                return 1;
        }
        std::printf("round=%d update_us=%lld with_cache_us=%lld peak_rss_kib=%ld\n",
                    i + 1, micros, total, peakRss());
        std::fflush(stdout);
        std::swap(old, next);
        view = std::move(updated);
    }
    sf::FileChanges all;
    all.rebuild = true;
    if (!cache.store(*view, all) || cache.generation() != rounds + 1)
        return 1;
    std::puts("full_recheck=unchanged");
}
