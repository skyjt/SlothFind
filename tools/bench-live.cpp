#include "ui/mainwindow.h"
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLineEdit>
#include <QTableView>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <cstdio>

namespace {
bool create(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write("x") == 1;
}
bool waitFor(const std::function<bool()> &ready, int timeoutMs = 30000) {
    QElapsedTimer timeout;
    timeout.start();
    while (!ready() && timeout.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(1);
    }
    return ready();
}
} // namespace
int main(int argc, char **argv) {
    QTemporaryDir config;
    if (!config.isValid())
        return 1;
    qputenv("XDG_CACHE_HOME", QFile::encodeName(config.filePath("cache")));
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(config.path()));
    QApplication app(argc, argv);
    const int count = app.arguments().value(1).toInt();
    if (count < 1 || count > 1000000) {
        std::fprintf(stderr, "Usage: slothfind-live-bench FILE_COUNT (1..1000000)\n");
        return 2;
    }
    QTemporaryDir dir;
    if (!dir.isValid())
        return 1;
    const int folders = std::min(count, 100);
    for (int i = 0; i < folders; ++i)
        if (!QDir(dir.path()).mkdir(QString::number(i)))
            return 1;
    for (int i = 0; i < count; ++i)
        if (!create(dir.filePath(QString("%1/办公记录-%2").arg(i % folders).arg(i))))
            return 1;
    sf::MainWindow window({QFile::encodeName(dir.path()), {}});
    window.show();
    auto *model = window.findChild<QTableView *>("resultView")->model();
    auto *edit = window.findChild<QLineEdit *>("searchEdit");
    if (!waitFor([&] { return model->rowCount() == count + folders; }, 300000))
        return 1;
    edit->setText("实时报告");
    if (!waitFor([&] { return model->rowCount() == 0 && window.coverageStatus() == "实时监听"; }))
        return 1;
    QVector<double> samples[3];
    for (int i = 0; i < 100; ++i) {
        const auto parent = dir.filePath(QString::number(i % folders)) + '/';
        const auto name = QString("实时报告-%1").arg(i), renamed = name + "-归档";
        for (int op = 0; op < 3; ++op) {
            const bool ok = op == 0   ? create(parent + name)
                            : op == 1 ? QFile::rename(parent + name, parent + renamed)
                                      : QFile::remove(parent + renamed);
            QElapsedTimer timer;
            timer.start();
            if (!ok || !waitFor([&] {
                    if (op == 2)
                        return model->rowCount() == 0;
                    return model->rowCount() == 1 &&
                           model->index(0, 0).data().toString() == (op ? renamed : name);
                }))
                return 1;
            samples[op].append(timer.nsecsElapsed() / 1e6);
        }
    }
    const char *actions[] = {"create", "rename", "delete"};
    for (int i = 0; i < 3; ++i) {
        auto &v = samples[i];
        std::sort(v.begin(), v.end());
        std::printf("%s files=%d n=%d p50_ms=%.2f p95_ms=%.2f p99_ms=%.2f max_ms=%.2f\n", actions[i],
                    count, v.size(), v[49], v[94], v[98], v.last());
    }
}
