#include "ui/mainwindow.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QTableView>
#include <QThread>
#include <cstdio>

// Use one new process per sample. The caller provides an existing tree, a unique query and an
// isolated XDG_CACHE_HOME shared across restarts. Optional manifest is produced after timing.
int main(int argc, char **argv) {
    QElapsedTimer clock;
    clock.start();
    QApplication app(argc, argv);
    if (argc < 5) {
        std::fprintf(stderr,
                     "Usage: slothfind-restart-bench ROOT QUERY EXPECTED_NAME first|full [MANIFEST]\n");
        return 2;
    }
    const auto expected = QString::fromUtf8(argv[3]);
    const bool firstOnly = QByteArray(argv[4]) == "first";
    sf::MainWindow window({argv[1], {}});
    window.show();
    auto *model = window.findChild<QTableView *>("resultView")->model();
    auto *count = window.findChild<QLabel *>("resultCount");
    window.findChild<QLineEdit *>("searchEdit")->setText(QString::fromUtf8(argv[2]));
    bool first = false;
    while (clock.elapsed() < 300000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        if (model->rowCount() != 1 || model->index(0, 0).data().toString() != expected) {
            QThread::msleep(1);
            continue;
        }
        if (!first) {
            std::printf("first_ms=%lld partial=%d\n", clock.elapsed(), int(window.scanning()));
            std::fflush(stdout);
            first = true;
            if (firstOnly)
                return 0;
        }
        if (!window.scanning() && window.snapshot() && window.coverageStatus() == "实时监听" &&
            count->text().startsWith("1 项结果")) {
            const auto view = window.snapshot();
            std::printf("full_ms=%lld entries=%d\n", clock.elapsed(), view->entries.size());
            std::fflush(stdout);
            if (argc > 5) {
                QFile file(QString::fromLocal8Bit(argv[5]));
                if (!file.open(QIODevice::WriteOnly))
                    return 1;
                for (const auto &e : view->entries) {
                    const auto id = e.identity();
                    const auto record = e.path().toHex() + '\t' + QByteArray::number(id.device) + '\t' +
                                        QByteArray::number(id.inode) + '\t' +
                                        QByteArray::number(id.mode) + '\t' + QByteArray::number(e.size) +
                                        '\t' + QByteArray::number(e.modified) + '\t' +
                                        QByteArray::number(id.changeSec) + '\t' +
                                        QByteArray::number(qint64(id.changeNs)) + '\n';
                    if (file.write(record) != record.size())
                        return 1;
                }
                if (!file.flush())
                    return 1;
            }
            return 0;
        }
        QThread::msleep(1);
    }
    return 1;
}
