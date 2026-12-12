#pragma once

#include <QElapsedTimer>
#include <atomic>

namespace sf {
bool rotationalDevice(quint64 device);

// Lives on the full-scan worker, including restoration of its per-thread I/O priority.
class ScanPacer {
  public:
    ScanPacer();
    ~ScanPacer();
    void setDevice(quint64 device);
    void checkpoint(const std::atomic_bool &hidden, std::atomic_bool &interaction);
    static int delayMs(qint64 wallUs, qint64 cpuUs, bool interacting, bool rotational);

  private:
    Q_DISABLE_COPY(ScanPacer)
    QElapsedTimer clock_;
    qint64 nextCheck_ = 0, activeUntil_ = 0, previousCpu_ = 0, previousWall_ = 0;
    unsigned ticks_ = 0;
    quint64 device_ = 0;
    bool rotational_ = false, lowered_ = false;
};
} // namespace sf
