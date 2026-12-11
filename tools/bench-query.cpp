#include "core/query.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <algorithm>
#include <cstdio>

// Synthetic in-memory kernel benchmark. Build explicitly with --target slothfind-query-bench.
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const int count = app.arguments().value(1).toInt();
    if (count < 1 || count > 1000000) {
        std::fprintf(stderr, "Usage: slothfind-query-bench ENTRY_COUNT (1..1000000)\n");
        return 2;
    }
    sf::Catalog catalog;
    catalog.entries.building().reserve(count);
    const QString parent = "/home/qa/文档/基准";
    for (int i = 0; i < count; ++i) {
        sf::Entry e;
        e.name =
            QString("%1-%2.txt").arg(i, 7, 10, QChar('0')).arg(i % 100 == 0 ? "年度报告" : "工作记录");
        e.nameKey = sf::folded(e.name);
        e.parent = parent;
        e.path = (parent + '/' + e.name).toUtf8();
        e.size = i % 10000;
        e.id.mode = (i % 20 == 19 ? S_IFDIR : S_IFREG) | 0644;
        catalog.entries.building().append(std::move(e));
    }
    catalog.nameOrdered = true;
    for (const QString &term : QStringList{"报告", "未收录", ""}) {
        sf::Search q;
        q.text = term;
        const int expected = term.isEmpty() ? count : term == "报告" ? (count + 99) / 100 : 0;
        QVector<double> samples;
        for (int i = 0; i < 24; ++i) {
            QElapsedTimer timer;
            timer.start();
            const auto result = sf::search(catalog, q);
            const auto elapsed = timer.nsecsElapsed();
            if (!result.error.isEmpty() || result.rows.size() != expected)
                return 1;
            if (i >= 4)
                samples.append(double(elapsed) / 1e6);
        }
        std::sort(samples.begin(), samples.end());
        std::printf("%d %s hits=%d p95_ms=%.2f\n", count, term.isEmpty() ? "(all)" : qPrintable(term),
                    expected, samples[18]);
    }
    QFile memory("/proc/self/smaps_rollup");
    if (memory.open(QIODevice::ReadOnly))
        for (const auto &line : memory.readAll().split('\n'))
            if (line.startsWith("Pss:"))
                std::puts(line.constData());
}
