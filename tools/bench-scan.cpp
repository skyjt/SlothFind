// Use separate processes with isolated, identical caches for each scenario.
#include "ui/application.h"
#include "ui/mainwindow.h"
#include <QElapsedTimer>
#include <QLineEdit>
#include <QThread>
#include <cstdio>
#include <time.h>

int main(int argc, char **argv) {
    sf::WidgetApplication app(argc, argv);
    if (argc != 4) {
        std::fprintf(stderr, "Usage: slothfind-scan-bench ROOT EXPECTED_ENTRIES visible|hidden|typing\n");
        return 2;
    }
    const QByteArray mode(argv[3]);
    const int expected = QByteArray(argv[2]).toInt();
    if (expected <= 0 || (mode != "visible" && mode != "hidden" && mode != "typing"))
        return 2;
    QElapsedTimer elapsed;
    elapsed.start();
    const auto start = ::clock();
    sf::MainWindow window({argv[1], {}});
    if (mode != "hidden")
        window.show();
    auto *edit = window.findChild<QLineEdit *>("searchEdit");
    int inputs = 0;
    qint64 maxLate = 0, next = 0;
    while (elapsed.elapsed() < 300000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        if (!window.scanning() && window.snapshot() && window.coverageStatus() == "实时监听") {
            const auto wall = elapsed.elapsed();
            const double cpu = 1000.0 * double(::clock() - start) / CLOCKS_PER_SEC;
            std::printf("mode=%s entries=%d wall_ms=%lld process_cpu_ms=%.1f inputs=%d max_late_ms=%lld\n",
                        mode.constData(), window.snapshot()->entries.size(), wall, cpu, inputs, maxLate);
            return window.snapshot()->entries.size() == expected ? 0 : 1;
        }
        const auto now = elapsed.elapsed();
        if (mode == "typing" && now >= next) {
            if (inputs)
                maxLate = qMax(maxLate, now - next);
            // Continuous editing, faster than cache preview debounce.
            edit->setText(QStringLiteral("无此项目%1").arg(++inputs));
            next = now + 75;
        }
        QThread::msleep(1);
    }
    return 1;
}
