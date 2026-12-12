#include "core/cachewriter.h"
#include <QFile>
#include <QFileInfo>
#include <sys/sysmacros.h>

namespace sf {
namespace {
// Probe only the already-open cache volume, once per open, off the GUI thread.
// A partition normally exposes the queue through its parent block device.
bool rotationalCache() {
    struct stat st {};
    if (::stat(cacheDirectory().constData(), &st) || !major(st.st_dev))
        return false;
    const auto link = QStringLiteral("/sys/dev/block/%1:%2").arg(major(st.st_dev)).arg(minor(st.st_dev));
    auto device = QFileInfo(link).canonicalFilePath();
    if (device.isEmpty())
        return false;
    if (QFileInfo::exists(device + "/partition"))
        device = QFileInfo(device).path();
    QFile flag(device + "/queue/rotational");
    return flag.open(QIODevice::ReadOnly) && flag.readLine(8).trimmed() == "1";
}
} // namespace
CacheWriter::~CacheWriter() {
    {
        QMutexLocker lock(&mutex_);
        closing_ = true;
        work_.wakeOne();
    }
    wait();
}
void CacheWriter::setScope(quint64 epoch, const Scope &scope) {
    QMutexLocker lock(&mutex_);
    epoch_.store(epoch);
    scope_ = scope;
    configure_ = true;
    pending_.reset();
    changes_ = {};
    if (!isRunning())
        start(QThread::LowPriority);
    work_.wakeOne();
}
void CacheWriter::submit(Snapshot snapshot, const FileChanges &changes) {
    QMutexLocker lock(&mutex_);
    if (!pending_)
        firstPending_.start();
    lastPending_.start();
    pending_ = std::move(snapshot);
    changes_.mergeForCache(changes);
    work_.wakeOne();
}
void CacheWriter::run() {
    IndexCache cache;
    bool ready = false, needsFull = true;
    for (;;) {
        Scope scope;
        Snapshot snapshot;
        FileChanges batch;
        bool configure;
        quint64 epoch;
        {
            QMutexLocker lock(&mutex_);
            while (!configure_ && !pending_ && !closing_)
                work_.wait(&mutex_);
            if (!configure_ && !pending_ && closing_)
                return;
            // Only delay incremental persistence. The first snapshot, recovery,
            // scope changes and a normal shutdown must not wait for a quiet gap.
            if (!configure_ && !closing_ && ready && !needsFull && !changes_.rebuild) {
                const auto remaining = qMin(400 - lastPending_.elapsed(), 1500 - firstPending_.elapsed());
                if (remaining > 0) {
                    work_.wait(&mutex_, static_cast<unsigned long>(remaining));
                    continue;
                }
            }
            configure = configure_;
            configure_ = false;
            epoch = epoch_.load();
            scope = scope_;
            snapshot.swap(pending_);
            std::swap(batch, changes_);
        }
        if (configure || (!ready && snapshot)) {
            ready = cache.open(scope);
            needsFull = true;
            const bool usable = ready && cache.generation() > 0;
            emit opened(epoch, usable, usable && rotationalCache(), cache.error());
        }
        if (!snapshot || !ready || epoch_.load() != epoch)
            continue;
        batch.rebuild |= needsFull;
        const auto obsolete = [this, epoch] { return epoch_.load() != epoch; };
        ready = cache.store(*snapshot, batch, obsolete);
        if (!ready && cache.needsRebuild() && !obsolete() && cache.open(scope)) {
            batch.rebuild = true;
            ready = cache.store(*snapshot, batch, obsolete);
        }
        needsFull = !ready;
        if (epoch_.load() == epoch)
            emit saved(epoch, cache.error());
    }
}
} // namespace sf
