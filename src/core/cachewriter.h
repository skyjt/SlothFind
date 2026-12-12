#pragma once
#include "core/indexcache.h"
#include <QElapsedTimer>
#include <QMutex>
#include <QThread>
#include <QWaitCondition>
#include <atomic>

namespace sf {
// At most one active transaction and one coalesced pending snapshot, regardless of event rate.
class CacheWriter : public QThread {
    Q_OBJECT
  public:
    ~CacheWriter() override;
    void setScope(quint64 epoch, const Scope &scope);
    void submit(Snapshot snapshot, const FileChanges &changes);
  signals:
    void opened(quint64 epoch, bool hasIndex, bool rotational, const QString &error);
    void saved(quint64 epoch, const QString &error);

  private:
    void run() override;
    QMutex mutex_;
    QWaitCondition work_;
    Scope scope_;
    Snapshot pending_;
    FileChanges changes_;
    QElapsedTimer firstPending_, lastPending_;
    std::atomic<quint64> epoch_{0};
    bool configure_ = false, closing_ = false;
};
} // namespace sf
