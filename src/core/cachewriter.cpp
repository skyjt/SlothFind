#include "core/cachewriter.h"

namespace sf {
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
    pending_ = std::move(snapshot);
    if (changes.rebuild || !changes.subtrees.isEmpty()) {
        changes_ = {};
        changes_.rebuild = true;
    } else if (!changes_.rebuild) {
        for (const auto &path : changes.paths)
            changes_.add(path, false);
    }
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
            emit opened(epoch, ready && cache.generation() > 0, cache.error());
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
