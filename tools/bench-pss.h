#pragma once
#include <QEventLoop>
#include <QFile>
#include <QTimer>

namespace sfbench {
inline qint64 idlePssKiB(int seconds) {
    QEventLoop idle;
    QTimer::singleShot(seconds * 1000, &idle, &QEventLoop::quit);
    idle.exec();
    QFile rollup("/proc/self/smaps_rollup");
    if (!rollup.open(QIODevice::ReadOnly))
        qFatal("Cannot read process PSS");
    for (const auto &line : rollup.readAll().split('\n'))
        if (line.startsWith("Pss:"))
            return line.simplified().split(' ').at(1).toLongLong();
    qFatal("Missing Pss in smaps_rollup");
}
} // namespace sfbench
