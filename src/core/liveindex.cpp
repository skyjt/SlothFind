#include "core/liveindex.h"
#include <QElapsedTimer>
#include <cerrno>
#include <sys/inotify.h>
#include <unistd.h>

namespace sf {
namespace {
constexpr uint32_t events = IN_CREATE | IN_CLOSE_WRITE | IN_MODIFY | IN_ATTRIB | IN_DELETE |
                            IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT;
constexpr int maxChangedPaths = 4096;
QByteArray parentOf(const QByteArray &path) {
    return path.left(qMax(1, path.lastIndexOf('/')));
}
// Internal backpressure still has complete path information. Keep a bounded
// set of affected parents, without broadening an event to a whole watched root.
// An actual kernel overflow bypasses this and requires a full refresh.
constexpr int maxRecoveryPaths = 64;
void collapseBranches(FileChanges &batch, const QVector<QByteArray> &roots = {}) {
    FileChanges compact;
    compact.retry = batch.retry;
    for (const auto &path : qAsConst(batch.paths)) {
        const auto parent = parentOf(path);
        if (path != "/" && underChangedTree(parent, batch.subtrees))
            continue;
        // Preserve existing branch boundaries, explicit root entries and guards.
        // A single changed file directly in a root can stay a precise update.
        if (batch.subtrees.contains(path) || parent == "/" || roots.contains(parent)) {
            compact.add(path, batch.subtrees.contains(path), batch.changedNames.contains(path));
        } else if (!compact.subtrees.contains(parent)) {
            compact.add(parent, true, true);
        }
        if (compact.paths.size() > maxRecoveryPaths)
            return; // add() will fall back to its normal overflow handling.
    }
    // Both sides are represented. Discard cookies and ambiguous move hints.
    batch = std::move(compact);
}
} // namespace
void FileChanges::add(const QByteArray &path, bool subtree, bool changedName) {
    if (rebuild)
        return;
    directoryAttributes.remove(path);
    paths.insert(path);
    if (subtree)
        subtrees.insert(path);
    if (changedName) {
        if (changedNames.contains(path))
            ambiguous.insert(path);
        changedNames.insert(path);
    }
    if (paths.size() > maxChangedPaths) {
        paths.clear();
        subtrees.clear();
        directoryAttributes.clear();
        changedNames.clear();
        departures.clear();
        moves.clear();
        ambiguous.clear();
        rebuild = true;
    }
}
void FileChanges::addDirectoryAttributes(const QByteArray &path) {
    // Parent and self watches can report the same chmod. Any other event for
    // this path, before or after it, requires regular reconciliation.
    if (rebuild)
        return;
    if (paths.contains(path)) {
        subtrees.insert(path);
        return;
    }
    add(path, true);
    if (!rebuild)
        directoryAttributes.insert(path);
}
void FileChanges::move(const QByteArray &path, quint32 cookie, bool from) {
    if (!cookie || rebuild)
        return;
    if (from) {
        if (departures.size() < maxChangedPaths)
            departures.insert(cookie, path);
    } else {
        const auto old = departures.take(cookie);
        if (!old.isEmpty())
            moves.insert(old, path);
    }
}
void FileChanges::merge(const FileChanges &next) {
    if (next.rebuild)
        rebuild = true;
    if (!rebuild)
        for (const auto &path : next.paths) {
            if (next.directoryAttributes.contains(path) && next.subtrees.contains(path))
                addDirectoryAttributes(path);
            else
                add(path, next.subtrees.contains(path), next.changedNames.contains(path));
        }
    if (!rebuild) {
        ambiguous.unite(next.ambiguous);
        for (auto it = next.moves.cbegin(); it != next.moves.cend(); ++it)
            moves.insert(it.key(), it.value());
    }
}
void FileChanges::mergeForCache(const FileChanges &next) {
    // Persistence needs the union of changed paths and the newest snapshot.
    // Never retain move cookies, selection state or earlier snapshots.
    if (rebuild)
        return;
    if (next.rebuild || next.retry) {
        *this = {};
        rebuild = true;
        return;
    }
    if (paths.isEmpty()) {
        paths = next.paths;
        subtrees = next.subtrees;
        return;
    }
    for (const auto &path : next.paths) {
        if (paths.size() == maxChangedPaths && !paths.contains(path))
            collapseBranches(*this);
        add(path, next.subtrees.contains(path));
        if (rebuild)
            return;
    }
}
IndexWatcher::IndexWatcher() : fd_(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) {
    if (fd_ < 0)
        error_ = QStringLiteral("系统未能创建目录监听。");
}
IndexWatcher::~IndexWatcher() {
    if (fd_ >= 0)
        ::close(fd_);
}
void IndexWatcher::observe(int directoryFd, const QByteArray &base, const QByteArray &child) {
    QMutexLocker lock(&watchMutex_);
    if (fd_ < 0 || !quotaPath_.isEmpty()) {
        failedWatches_.insert(base);
        return;
    }
    // Resolve the already-open, verified directory, even if another process renames its pathname.
    const auto viaFd = QByteArray("/proc/self/fd/") + QByteArray::number(directoryFd);
    const auto mask = child.isEmpty() ? events : events & ~(IN_MODIFY | IN_CLOSE_WRITE);
    const int wd =
        ::inotify_add_watch(fd_, viaFd.constData(), mask | IN_MASK_ADD | IN_ONLYDIR | IN_EXCL_UNLINK);
    if (wd < 0) {
        if (errno == ENOSPC || errno == ENOMEM) {
            quotaPath_ = base;
            error_ = QStringLiteral("系统目录监听配额不足。");
        } else if (error_.isEmpty())
            error_ = QStringLiteral("部分目录无法建立监听。");
        failedWatches_.insert(base);
        return;
    }
    auto &watch = watches_[wd];
    if (watch.base.isEmpty())
        watch.base = base;
    if (watch.base != base) {
        failedWatches_.insert(base);
        error_ = QStringLiteral("目录在多个挂载路径出现，需要重新校验。");
        return;
    }
    if (child.isEmpty())
        watch.contents = true;
    else
        watch.edges.insert(child);
}
void IndexWatcher::drain(FileChanges &changes) {
    QMutexLocker lock(&watchMutex_);
    if (fd_ < 0)
        return;
    alignas(inotify_event) char buffer[32768];
    // Yield after a bounded read. A level-triggered notifier will wake us again if needed.
    for (int pass = 0; pass < 8 && !changes.rebuild; ++pass) {
        const ssize_t length = ::read(fd_, buffer, sizeof(buffer));
        if (length <= 0) {
            if (length < 0 && errno == EINTR)
                continue;
            if (length == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
                changes.rebuild = true;
            return;
        }
        for (ssize_t offset = 0; offset < length && !changes.rebuild;) {
            const auto &event = *reinterpret_cast<const inotify_event *>(buffer + offset);
            offset += sizeof(inotify_event) + event.len;
            if (event.mask & (IN_Q_OVERFLOW | IN_UNMOUNT)) {
                changes.rebuild = true;
                break;
            }
            if (retired_.contains(event.wd)) {
                if (event.mask & IN_IGNORED)
                    retired_.remove(event.wd);
                continue;
            }
            auto it = watches_.find(event.wd);
            if (it == watches_.end())
                continue;
            const QByteArray name(event.len ? event.name : "");
            // Setting just mtime (touch -m) reports IN_MODIFY on Linux.
            // Only a directory can take the metadata-only verification path.
            const auto change = event.mask & ~IN_ISDIR;
            const bool attributesOnly = change == IN_ATTRIB || ((event.mask & IN_ISDIR) && change == IN_MODIFY);
            if (name.isEmpty()) {
                if (attributesOnly)
                    changes.addDirectoryAttributes(it->base);
                else
                    changes.add(it->base, true);
                if (event.mask & IN_IGNORED)
                    watches_.erase(it);
                continue;
            }
            const auto path = (it->base == "/" ? it->base : it->base + '/') + name;
            if (it->edges.contains(name)) {
                if (attributesOnly && (event.mask & IN_ISDIR))
                    changes.addDirectoryAttributes(path);
                else
                    changes.add(path, true, true);
                continue;
            }
            const bool hidden = name.startsWith('.');
            if (!it->contents || (hidden && !(event.mask & IN_ISDIR)))
                continue;
            const bool changedName = event.mask & (IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO);
            if ((event.mask & IN_ISDIR) && !scope_.allowsDirectory(it->base, name)) {
                // Creating/removing a skipped directory changes its visible parent's identity.
                // Reconcile just the parent row, without visiting or watching the skipped tree.
                if (changedName && it->base != "/" && !scope_.rootFor(parentOf(it->base)).isEmpty())
                    changes.add(path, false);
                continue;
            }
            bool ignored = false;
            for (const auto &excluded : qAsConst(scope_.excludes))
                if (within(path, excluded)) {
                    ignored = true;
                    break;
                }
            if (!ignored) {
                if (changes.paths.size() == maxChangedPaths && !changes.paths.contains(path))
                    collapseBranches(changes, scope_.paths());
                if (attributesOnly && (event.mask & IN_ISDIR))
                    changes.addDirectoryAttributes(path);
                else
                    changes.add(path, event.mask & IN_ISDIR, changedName);
                if (event.mask & (IN_MOVED_FROM | IN_MOVED_TO))
                    changes.move(path, event.cookie, event.mask & IN_MOVED_FROM);
            }
        }
    }
}
void IndexWatcher::recordCoverage(Catalog &view, const FileChanges *batch) const {
    const auto previous = view.status;
    view.status.clear();
    for (const auto &root : view.scope.paths()) {
        auto &status = view.status[root];
        status.checked = previous.value(root).checked;
        if (!status.checked.isValid() || !batch || underChangedTree(root, batch->subtrees))
            status.checked = view.checked;
        else
            for (const auto &path : batch->paths)
                if (within(path, root)) {
                    status.checked = view.checked;
                    break;
                }
        for (const auto &watch : watches_)
            if (watch.contents && within(watch.base, root))
                ++status.watches;
        for (const auto &path : failedWatches_)
            if (within(path, root) || within(root, path)) {
                status.watchError = error_;
                break;
            }
    }
}
void IndexWatcher::retryWatches(const Scope &scope, FileChanges &batch, const Cancel &cancel) {
    if (failedWatches_.isEmpty())
        return;
    if (fd_ < 0) {
        fd_ = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (fd_ < 0)
            return;
    }
    if (!quotaPath_.isEmpty()) {
        // Probe the actual gap with O_PATH. No enumeration, no second inotify instance,
        // and no changes to the masks of existing watches on a shared ancestor.
        const int dir = openWatchPath(quotaPath_);
        if (dir >= 0) {
            const auto path = QByteArray("/proc/self/fd/") + QByteArray::number(dir);
            const int wd = ::inotify_add_watch(fd_, path.constData(), IN_ATTRIB | IN_ONLYDIR | IN_MASK_ADD);
            const int reason = errno;
            ::close(dir);
            if (wd < 0 && (reason == ENOSPC || reason == ENOMEM))
                return;
            if (wd >= 0 && !watches_.contains(wd)) {
                ::inotify_rm_watch(fd_, wd);
                retired_.insert(wd);
            }
        }
    }
    // Reconcile the shallowest unobserved subtrees, including changes missed before
    // recovery. A missing ancestor guard only invalidates roots below that guard.
    const auto roots = scope.paths();
    for (const auto &gap : failedWatches_) {
        if (batch.rebuild || (cancel && cancel()))
            return;
        if (gap != "/" && underChangedTree(parentOf(gap), failedWatches_))
            continue;
        for (const auto &root : roots) {
            if (within(gap, root))
                batch.add(gap, true);
            else if (within(root, gap))
                batch.add(root, true);
        }
    }
    failedWatches_.clear();
    quotaPath_.clear();
    error_.clear();
}
void IndexWatcher::forget(const QSet<QByteArray> &subtrees, const Scope *newScope) {
    if (subtrees.isEmpty() && !newScope)
        return;
    if (!failedWatches_.isEmpty()) {
        for (auto it = failedWatches_.begin(); it != failedWatches_.end();) {
            if (underChangedTree(*it, subtrees))
                it = failedWatches_.erase(it);
            else
                ++it;
        }
        if (failedWatches_.isEmpty()) {
            quotaPath_.clear();
            error_.clear();
        } else if (!quotaPath_.isEmpty() && !failedWatches_.contains(quotaPath_))
            quotaPath_ = *failedWatches_.cbegin();
    }
    for (auto it = watches_.begin(); it != watches_.end();) {
        auto path = it->base;
        bool remove = subtrees.contains(path);
        while (!remove && path.size() > 1) {
            path.truncate(qMax(1, path.lastIndexOf('/')));
            remove = subtrees.contains(path);
        }
        if (!remove && newScope) {
            const auto roots = newScope->paths();
            for (const auto &edge : it->edges.values()) {
                const auto child = (it->base == "/" ? it->base : it->base + '/') + edge;
                bool needed = false;
                for (const auto &root : roots)
                    needed |= within(root, child);
                if (!needed)
                    it->edges.remove(edge);
            }
            remove = !it->contents && it->edges.isEmpty();
        }
        if (!remove) {
            ++it;
            continue;
        }
        // The old descriptor can still deliver queued events up to and including IN_IGNORED.
        const int wd = it.key();
        ::inotify_rm_watch(fd_, wd);
        retired_.insert(wd);
        it = watches_.erase(it);
    }
}
Snapshot LiveIndex::refresh(const Cancel &cancel, const ScanProgress &progress) {
    lastFull_ = true;
    reusedDirectories_.clear();
    watcher_.reset();
    watcher_ = std::make_unique<IndexWatcher>();
    duringScan_ = {};
    // The GUI notifier is disconnected while the worker owns the watch set.
    // Drain at scan, sort and packing checkpoints so repeated writes to a few
    // files coalesce before the kernel queue fills. Never reconcile mid-scan.
    QElapsedTimer elapsed;
    elapsed.start();
    unsigned checkpoints = 0;
    const auto checkpoint = [&] {
        if (cancel && cancel())
            return true;
        if (!duringScan_.rebuild && !(++checkpoints % 16) && elapsed.elapsed() >= 5) {
            watcher_->drain(duringScan_);
            elapsed.restart();
        }
        return false;
    };
    snapshot_ = scan(scope_, checkpoint, watcher_.get(), progress);
    return snapshot_;
}
void LiveIndex::drain(FileChanges &changes) {
    if (!duringScan_.empty()) {
        if (changes.empty()) {
            duringScan_.retry |= changes.retry;
            changes = std::move(duringScan_);
        } else {
            changes.merge(duringScan_);
            // MOVED_TO may still be queued after the last worker read.
            for (auto it = duringScan_.departures.cbegin(); it != duringScan_.departures.cend(); ++it)
                changes.move(it.value(), it.key(), true);
        }
        duringScan_ = {};
    }
    if (watcher_)
        watcher_->drain(changes);
}
Snapshot LiveIndex::update(const FileChanges &changes, const Cancel &cancel) {
    if (!snapshot_ || changes.rebuild)
        return refresh(cancel);
    lastFull_ = false;
    reusedDirectories_.clear();
    FileChanges batch = changes;
    if (changes.retry) {
        watcher_->retryWatches(snapshot_->scope, batch, cancel);
        retryFailedPaths(*snapshot_, batch, cancel);
    }
    if (batch.rebuild)
        return refresh(cancel);
    if (batch.empty())
        return snapshot_;
    auto next = reconcile(*snapshot_, batch, *watcher_, reusedDirectories_, cancel);
    if (!next)
        return refresh(cancel);
    snapshot_ = std::move(next);
    return snapshot_;
}
Snapshot LiveIndex::changeScope(const Scope &scope, FileChanges batch, const Cancel &cancel) {
    scope_ = scope;
    if (!snapshot_ || batch.rebuild || !watcher_->error().isEmpty())
        return refresh(cancel);
    const auto next = effectiveScope(scope);
    // Names can match at any depth. Skipped directories have no index rows
    // or watches to enumerate when the user enables them again.
    if (snapshot_->scope.disabledDefaultExclusions != next.disabledDefaultExclusions)
        return refresh(cancel);
    const auto diff = [&](const QVector<QByteArray> &a, const QVector<QByteArray> &b) {
        for (const auto &path : a)
            if (!b.contains(path))
                batch.add(path, true);
        for (const auto &path : b)
            if (!a.contains(path))
                batch.add(path, true);
    };
    diff(snapshot_->scope.paths(), next.paths());
    diff(snapshot_->scope.excludes, next.excludes);
    diff(snapshot_->scope.skipHiddenRoots, next.skipHiddenRoots);
    if (batch.rebuild)
        return refresh(cancel);
    lastFull_ = false;
    reusedDirectories_.clear();
    watcher_->setScope(next);
    auto updated = reconcile(*snapshot_, batch, *watcher_, reusedDirectories_, cancel, &next);
    if (!updated)
        return refresh(cancel);
    snapshot_ = std::move(updated);
    return snapshot_;
}
} // namespace sf
