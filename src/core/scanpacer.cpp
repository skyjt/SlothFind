#include "core/scanpacer.h"
#include <QFile>
#include <QFileInfo>
#include <QThread>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

namespace sf {
namespace {
qint64 threadCpuUs() {
    timespec time{};
    if (::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) != 0)
        return 0;
    return qint64(time.tv_sec) * 1000000 + time.tv_nsec / 1000;
}
} // namespace
bool rotationalDevice(quint64 device) {
    if (!major(device))
        return false;
    const auto link = QStringLiteral("/sys/dev/block/%1:%2").arg(major(device)).arg(minor(device));
    auto path = QFileInfo(link).canonicalFilePath();
    if (path.isEmpty())
        return false;
    if (QFileInfo::exists(path + "/partition"))
        path = QFileInfo(path).path();
    QFile flag(path + "/queue/rotational");
    return flag.open(QIODevice::ReadOnly) && flag.readLine(8).trimmed() == "1";
}
ScanPacer::ScanPacer() {
#if defined(SYS_ioprio_get) && defined(SYS_ioprio_set)
    // Linux IOPRIO_WHO_PROCESS with id 0 addresses just this thread. Respect
    // explicit user settings. Older systems may lack linux/ioprio.h.
    constexpr int bestEffort6 = (2 << 13) | 6;
    if (::syscall(SYS_ioprio_get, 1, 0) == 0)
        lowered_ = ::syscall(SYS_ioprio_set, 1, 0, bestEffort6) == 0;
#endif
    clock_.start();
}
ScanPacer::~ScanPacer() {
#if defined(SYS_ioprio_get) && defined(SYS_ioprio_set)
    if (lowered_)
        ::syscall(SYS_ioprio_set, 1, 0, 0);
#endif
}
void ScanPacer::setDevice(quint64 device) {
    if (device_ != device) {
        device_ = device;
        rotational_ = rotationalDevice(device);
    }
}
int ScanPacer::delayMs(qint64 wallUs, qint64 cpuUs, bool interacting, bool rotational) {
    // Include time already spent waiting for disk or the scheduler in the budget.
    // On a rotating disk leave a brief gap even when enumeration is I/O-bound.
    const qint64 remaining = (interacting ? 3 : 2) * cpuUs - wallUs;
    return int(qBound<qint64>(rotational ? 1 : 0, (remaining + 500) / 1000, 10));
}
void ScanPacer::checkpoint(const std::atomic_bool &hidden, std::atomic_bool &interaction) {
    if (++ticks_ % 16)
        return;
    const qint64 now = clock_.nsecsElapsed() / 1000;
    if (now < nextCheck_)
        return;
    nextCheck_ = now + 4000;
    if (interaction.exchange(false))
        activeUntil_ = now + 350000;
    const bool interacting = now < activeUntil_;
    if (!interacting && !hidden.load()) {
        previousWall_ = 0;
        return;
    }
    const auto cpu = threadCpuUs();
    const int delay = previousWall_ ? delayMs(now - previousWall_, cpu - previousCpu_, interacting, rotational_) : 0;
    if (delay)
        QThread::msleep(delay);
    previousCpu_ = cpu;
    previousWall_ = delay ? clock_.nsecsElapsed() / 1000 : now;
    nextCheck_ = previousWall_ + 4000;
}
} // namespace sf
