#include "desktop/resident.h"
#include "ui/mainwindow.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QTableView>
#include <QThread>
#include <QTimer>
#include <QtTest/QTest>
#include <cstdio>

namespace {
bool waitFor(const std::function<bool()> &ready) {
    QElapsedTimer clock;
    clock.start();
    while (!ready() && clock.elapsed() < 180000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(2);
    }
    return ready();
}
void idleSample(const char *state, int seconds) {
    QEventLoop idle;
    QTimer::singleShot(seconds * 1000, &idle, &QEventLoop::quit);
    idle.exec();
    QFile rollup("/proc/self/smaps_rollup");
    if (!rollup.open(QIODevice::ReadOnly))
        qFatal("Cannot read process PSS");
    for (const auto &line : rollup.readAll().split('\n'))
        if (line.startsWith("Pss:"))
            std::printf("%s seconds=%d pss_kib=%lld\n", state, seconds,
                        line.simplified().split(' ')[1].toLongLong());
    std::fflush(stdout);
}
} // namespace
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    const bool recheck = argc == 5 && QByteArray(argv[4]) == "--recheck";
    if ((argc != 4 && !recheck) || QByteArray(argv[1]).isEmpty()) {
        std::fprintf(stderr, "Usage: slothfind-memory-bench ROOT EXPECTED_ENTRIES IDLE_SECONDS [--recheck]\n");
        return 2;
    }
    const int expected = QByteArray(argv[2]).toInt(), seconds = QByteArray(argv[3]).toInt();
    if (expected < 1 || seconds < 1 || seconds > 3600)
        return 2;
    sf::MainWindow window({argv[1], {}});
    sf::Resident resident(window);
    window.presentSearch();
    auto *table = window.findChild<QTableView *>("resultView");
    auto *edit = window.findChild<QLineEdit *>("searchEdit");
    auto *count = window.findChild<QLabel *>("resultCount");
    const auto all = [&] {
        return !window.scanning() && window.coverageStatus() == "实时监听" &&
               table->model()->rowCount() == expected &&
               count->text().startsWith(QString::number(expected) + " 项结果");
    };
    if (!waitFor(all))
        return 1;
    edit->setText("独有验收");
    if (!waitFor(
            [&] { return table->model()->rowCount() == 1 && count->text().startsWith("1 项结果"); }))
        return 1;
    edit->clear();
    if (!waitFor(all))
        return 1;
    auto *header = table->horizontalHeader();
    const int column = int(sf::Order::Size);
    QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(header->sectionViewportPosition(column) + 8, header->height() / 2));
    if (!waitFor([&] { return header->sortIndicatorSection() == column && all(); }))
        return 1;
    table->scrollToBottom();
    std::printf("ready entries=%d directories=%d watches=%d\n", expected,
                window.snapshot()->directories.size() + window.snapshot()->rootIds.size(),
                window.snapshot()->watchCount);
    std::fflush(stdout);
    idleSample("visible", seconds);
    window.hide();
    idleSample("resident", seconds);
    if (recheck) {
        window.presentSearch();
        if (!waitFor([&] { return window.isActiveWindow(); }))
            return 1;
        QTest::keyClick(edit, Qt::Key_F5);
        if (!waitFor([&] { return window.scanning(); }) || !waitFor(all))
            return 1;
        std::printf("rechecked entries=%d\n", table->model()->rowCount());
    }
}
