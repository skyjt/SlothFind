#include "core/catalog.h"
#include "core/liveindex.h"
#include <QDir>
#include <QFile>
#include <QHash>
#include <QStandardPaths>
#include <glib.h>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

namespace sf {
namespace {
class Fd {
  public:
    explicit Fd(int fd = -1) : value(fd) {}
    ~Fd() {
        if (value >= 0)
            ::close(value);
    }
    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;
    int get() const {
        return value;
    }
    int release() { int fd = value; value = -1; return fd; }
    void replace(int fd) {
        if (value >= 0)
            ::close(value);
        value = fd;
    }

  private:
    int value;
};
const int directoryFlags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
Identity identity(const struct stat &s) {
    return {quint64(s.st_dev), quint64(s.st_ino), quint32(s.st_mode), qint32(s.st_ctim.tv_nsec),
            s.st_ctim.tv_sec};
}
bool sameObject(const Identity &a, const Identity &b) {
    return a.device == b.device && a.inode == b.inode && (a.mode & S_IFMT) == (b.mode & S_IFMT);
}
QByteArray unescapeMount(const QByteArray &field) {
    QByteArray result;
    for (int i = 0; i < field.size(); ++i) {
        if (field[i] == '\\' && i + 3 < field.size()) {
            bool ok = false;
            int value = field.mid(i + 1, 3).toInt(&ok, 8);
            if (ok) {
                result.append(char(value));
                i += 3;
                continue;
            }
        }
        result.append(field[i]);
    }
    return result;
}
using Mounts = QHash<QByteArray, QByteArray>;
Mounts mountTable() {
    Mounts mounts;
    QFile file("/proc/self/mountinfo");
    if (!file.open(QIODevice::ReadOnly))
        return mounts;
    for (const auto &line : file.readAll().split('\n')) {
        const int sep = line.indexOf(" - ");
        if (sep < 0)
            continue;
        const auto fields = line.left(sep).split(' ');
        if (fields.size() >= 5)
            mounts.insert(unescapeMount(fields[4]), line.mid(sep + 3).split(' ').first());
    }
    return mounts;
}
bool allowedRoot(const QByteArray &root, const Mounts &mounts) {
    if (mounts.isEmpty() || !root.startsWith('/'))
        return false;
    int best = -1;
    QByteArray type;
    for (auto it = mounts.cbegin(); it != mounts.cend(); ++it)
        if (within(root, it.key()) && it.key().size() > best) {
            best = it.key().size();
            type = it.value();
        }
    const QList<QByteArray> blocked = {
        "proc",       "sysfs",          "devtmpfs",    "devpts", "cgroup",    "cgroup2", "nfs",
        "nfs4",       "cifs",           "smb3",        "9p",     "ceph",      "afs",     "autofs",
        "fuse.sshfs", "fuse.glusterfs", "fuse.rclone", "davfs",  "fuse.davfs"};
    return best >= 0 && !blocked.contains(type);
}
bool excluded(const Scope &s, const QByteArray &p) {
    for (const auto &x : s.excludes)
        if (within(p, x))
            return true;
    return false;
}
bool trashDirectory(const QByteArray &name) {
    return name == ".Trash" || name.startsWith(".Trash-");
}
int walkPath(const QByteArray &path, IndexWatcher *watcher, bool *readableAncestors) {
    // O_PATH permits ancestors with search permission but without directory-list permission.
    Fd parent(::open("/", O_PATH | O_DIRECTORY | O_CLOEXEC));
    QByteArray base = "/";
    const auto parts = path.split('/');
    for (const auto &part : parts) {
        if (part.isEmpty())
            continue;
        if (part == "." || part == ".." || parent.get() < 0)
            return -1;
        // An explicit root may be searchable through a parent we cannot list or watch.
        // Keep this gap local to the root. Preview verification still requires every guard.
        const bool denied = readableAncestors && ::faccessat(parent.get(), ".", R_OK, 0) &&
                            (errno == EACCES || errno == EPERM);
        if (denied)
            *readableAncestors = false;
        if (watcher) {
            if (!denied)
                watcher->observe(parent.get(), base, part);
            base = (base == "/" ? base : base + '/') + part;
        }
        parent.replace(
            ::openat(parent.get(), part.constData(), O_PATH | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC));
    }
    return parent.release();
}
int openRoot(const QByteArray &path, IndexWatcher *watcher = nullptr, bool *readableAncestors = nullptr) {
    Fd dir(walkPath(path, watcher, readableAncestors));
    return dir.get() < 0 ? -1 : ::openat(dir.get(), ".", directoryFlags);
}
void problem(Catalog &c, const QByteArray &path, const QString &why) {
    c.failures.insert(path, why);
}
void summarize(Catalog &c) {
    c.skipped = c.failures.size();
    c.issues.clear();
    for (auto it = c.failures.cbegin(); it != c.failures.cend() && c.issues.size() < 8; ++it)
        c.issues.append(displayPath(it.key()) + QStringLiteral(" — ") + it.value());
}
void enumerate(Catalog &c, int owned, const QByteArray &base, quint64 device, const Mounts &mounts,
               const Cancel &cancel, IndexWatcher *watcher, ScanText *scanText, const ScanProgress &progress);
void readChild(Catalog &c, int fd, DirectoryEntries &siblings, const QByteArray &name, quint64 device,
               const Mounts &mounts, const Cancel &cancel, IndexWatcher *watcher, bool descend,
               const ScanProgress &progress = {}) {
    const auto &base = siblings.parentPath();
    const bool hidden = name.startsWith('.');
    if (hidden && !c.scope.allowsHiddenDirectory(base, name))
        return;
    const QByteArray path = (base == "/" ? base : base + '/') + name;
    if (excluded(c.scope, path) || mounts.contains(path))
        return;
    struct stat st {};
    if (::fstatat(fd, name.constData(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno != ENOENT)
            problem(c, path, QStringLiteral("无法读取属性"));
        return;
    }
    if (quint64(st.st_dev) != device || (hidden && !S_ISDIR(st.st_mode)))
        return;
    if (!S_ISDIR(st.st_mode) && st.st_nlink > 1)
        c.hardLinks.insert(path);
    c.entries.building().append(siblings.make(
        name, identity(st), S_ISDIR(st.st_mode) ? -1 : qint64(st.st_size), st.st_mtim.tv_sec));
    if (progress && !(c.entries.size() % 2048))
        progress(c);
    if (!descend || !S_ISDIR(st.st_mode) || path == c.scope.root || c.scope.extraRoots.contains(path))
        return;
    const int child = ::openat(fd, name.constData(), directoryFlags);
    struct stat opened {};
    if (child < 0) {
        problem(c, path, QStringLiteral("无法进入目录"));
        return;
    }
    if (::fstat(child, &opened) != 0 || st.st_ino != opened.st_ino || st.st_dev != opened.st_dev) {
        ::close(child);
        problem(c, path, QStringLiteral("枚举期间目录已变化"));
        return;
    }
    c.directories.insert(path, identity(opened));
    enumerate(c, child, path, device, mounts, cancel, watcher, siblings.scanText(), progress);
}
void enumerate(Catalog &c, int owned, const QByteArray &base, quint64 device, const Mounts &mounts,
               const Cancel &cancel, IndexWatcher *watcher, ScanText *scanText,
               const ScanProgress &progress) {
    DIR *dir = ::fdopendir(owned);
    if (!dir) {
        ::close(owned);
        problem(c, base, QStringLiteral("无法列举目录"));
        return;
    }
    auto closeDir = [](DIR *d) { ::closedir(d); };
    std::unique_ptr<DIR, decltype(closeDir)> guard(dir, closeDir);
    const int fd = ::dirfd(dir);
    if (::faccessat(fd, ".", R_OK | X_OK, 0) != 0) {
        problem(c, base, QStringLiteral("缺少列举或进入权限"));
        return;
    }
    if (watcher)
        watcher->observe(fd, base);
    DirectoryEntries siblings(base, scanText);
    for (;;) {
        if (cancel && cancel()) {
            c.cancelled = true;
            return;
        }
        errno = 0;
        const dirent *d = ::readdir(dir);
        if (!d) {
            if (errno)
                problem(c, base, QStringLiteral("目录读取中断"));
            return;
        }
        const QByteArray name(d->d_name);
        readChild(c, fd, siblings, name, device, mounts, cancel, watcher, true, progress);
        if (c.cancelled)
            return;
    }
}
} // namespace

int openWatchPath(const QByteArray &path) {
    return walkPath(path, nullptr, nullptr);
}
QVector<QByteArray> Scope::paths() const {
    auto out = extraRoots;
    if (!root.isEmpty())
        out.prepend(root);
    return out;
}
void Scope::setPaths(QVector<QByteArray> paths) {
    root.clear();
    extraRoots.clear();
    auto trim = [](QByteArray &path) {
        while (path.size() > 1 && path.endsWith('/'))
            path.chop(1);
    };
    auto skipped = std::move(skipHiddenRoots);
    for (auto &p : skipped)
        trim(p);
    skipHiddenRoots.clear();
    for (auto &p : paths) {
        trim(p);
        if (p.isEmpty() || p == root || extraRoots.contains(p))
            continue;
        if (skipped.contains(p))
            skipHiddenRoots.append(p);
        if (root.isEmpty())
            root = p;
        else
            extraRoots.append(p);
    }
}
QByteArray Scope::rootFor(const QByteArray &path) const {
    // A nested explicit root owns its contents independently of the outer root.
    QByteArray best;
    if (within(path, root))
        best = root;
    for (const auto &other : extraRoots)
        if (other.size() > best.size() && within(path, other))
            best = other;
    return best;
}
bool Scope::allowsHiddenDirectory(const QByteArray &parent, const QByteArray &name) const {
    return name != "." && name != ".." && !trashDirectory(name) &&
           (skipHiddenRoots.isEmpty() || !skipHiddenRoots.contains(rootFor(parent)));
}
bool within(const QByteArray &p, const QByteArray &root) {
    return !root.isEmpty() && p.startsWith(root) &&
           (p.size() == root.size() || root == "/" || p.at(root.size()) == '/');
}
QString displayPath(const QByteArray &raw) {
    QString out;
    int start = 0;
    for (int i = 0; i < raw.size();) {
        const char *s = raw.constData() + i;
        const gunichar cp = g_utf8_get_char_validated(s, raw.size() - i);
        const bool invalid = cp == gunichar(-1) || cp == gunichar(-2);
        if (!invalid && cp >= 32 && cp != 127) {
            i += int(g_utf8_next_char(s) - s);
            continue;
        }
        out += QString::fromUtf8(raw.constData() + start, i - start);
        out += QStringLiteral("\\x") + QString::fromLatin1(raw.mid(i, 1).toHex().toUpper());
        start = ++i;
    }
    return out + QString::fromUtf8(raw.constData() + start, raw.size() - start);
}
QString folded(const QString &text) {
    QByteArray nfc = text.normalized(QString::NormalizationForm_C).toUtf8();
    gchar *p = g_utf8_casefold(nfc.constData(), nfc.size());
    QString out = QString::fromUtf8(p).normalized(QString::NormalizationForm_C);
    g_free(p);
    // Most lowercase and Chinese names can share their display string with the lookup key.
    return out == text ? text : out;
}
namespace {
enum class NameStorage { Pack, FreshScan, Delta };
void sortEntries(Catalog &c, const Cancel &cancel, NameStorage storage = NameStorage::Pack) {
    if (!c.cancelled) {
        struct CancelSort {};
        unsigned comparisons = 0;
        try {
            std::sort(c.entries.building().begin(), c.entries.building().end(), [&](const Entry &a, const Entry &b) {
                if (!(++comparisons % 1024) && cancel && cancel())
                    throw CancelSort{};
                return nameBefore(a, b);
            });
            c.nameOrdered = true;
            c.cancelled = storage != NameStorage::Delta &&
                          !c.entries.packNames(cancel, storage == NameStorage::FreshScan);
        } catch (const CancelSort &) {
            c.cancelled = true;
        }
    }
}
} // namespace
void releaseIndexScratch(int entries) {
#if defined(__GLIBC__)
    if (entries >= 65536)
        ::malloc_trim(0);
#else
    Q_UNUSED(entries)
#endif
}
bool localIndexLocation(const QByteArray &path) { return allowedRoot(path, mountTable()); }
Scope effectiveScope(Scope s) {
    // Caller supplies an absolute raw path. Never resolve a symbolic ancestor implicitly.
    s.setPaths(s.paths());
    s.excludes += QVector<QByteArray>{"/proc", "/sys", "/dev", "/run"};
    const QStringList privatePaths = {
        QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/slothfind",
        QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/slothfind",
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/Trash",
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/slothfind"};
    for (const auto &p : privatePaths)
        s.excludes.append(QFile::encodeName(p));
    for (const auto &root : s.paths())
        for (const auto &part : root.split('/'))
            if (trashDirectory(part))
                s.excludes.append(root);
    std::sort(s.excludes.begin(), s.excludes.end());
    s.excludes.erase(std::unique(s.excludes.begin(), s.excludes.end()), s.excludes.end());
    return s;
}
namespace {
void scanRoot(Catalog &c, const QByteArray &root, const Mounts &mounts,
              const Cancel &cancel, IndexWatcher *watcher, ScanText *scanText,
               const ScanProgress &progress) {
    const auto &s = c.scope;
    if (excluded(s, root) || !allowedRoot(root, mounts)) {
        problem(c, root, QStringLiteral("请选择可核验的本地文件系统目录"));
        return;
    }
    bool readableAncestors = true;
    const int fd = openRoot(root, watcher, &readableAncestors);
    struct stat st {};
    if (fd < 0 || ::fstat(fd, &st) != 0 || ::faccessat(fd, ".", R_OK | X_OK, 0) != 0) {
        if (fd >= 0)
            ::close(fd);
        problem(c, root, QStringLiteral("目录不可访问或经过符号链接"));
        return;
    }
    if (!readableAncestors)
        problem(c, root, QStringLiteral("上级目录缺少读取权限，无法完整监听路径变化"));
    c.rootIds.insert(root, identity(st));
    c.available = true;
    enumerate(c, fd, root, quint64(st.st_dev), mounts, cancel, watcher, scanText, progress);
}
} // namespace
Snapshot scan(Scope scope, const Cancel &cancel, IndexWatcher *watcher, const ScanProgress &progress) {
    auto c = std::make_shared<Catalog>();
    ScanText scanText;
    c->scope = effectiveScope(std::move(scope));
    const auto &s = c->scope;
    const auto mounts = mountTable();
    if (watcher)
        watcher->setScope(s);
    for (const auto &root : s.paths()) {
        scanRoot(*c, root, mounts, cancel, watcher, &scanText, progress);
        if (c->cancelled)
            return c;
    }
    if (watcher) {
        c->watchCount = watcher->count();
        c->watchError = watcher->error();
    }
    if (progress && c->entries.size() >= 2048)
        progress(*c);
    summarize(*c);
    c->checked = QDateTime::currentDateTime();
    if (watcher)
        watcher->recordCoverage(*c);
    sortEntries(*c, cancel, NameStorage::FreshScan);
    c->parentsIndexed = !c->cancelled;
    releaseIndexScratch(c->entries.size());
    return c;
}
namespace {
QByteArray parentOf(const QByteArray &path) {
    return path.left(qMax(1, path.lastIndexOf('/')));
}
} // namespace
bool underChangedTree(QByteArray path, const QSet<QByteArray> &trees) {
    if (trees.isEmpty())
        return false;
    if (trees.size() == 1)
        return within(path, *trees.cbegin());
    for (;;) {
        if (trees.contains(path))
            return true;
        if (path.size() <= 1)
            return false;
        path = parentOf(path);
    }
}
namespace {
// Open a known directory from its recorded root. Recheck each ancestor, mount and permission.
int openCatalogDirectory(const Catalog &c, const QByteArray &parent, const Mounts &mounts,
                         quint64 &device, IndexWatcher *guard = nullptr) {
    const auto root = c.scope.rootFor(parent);
    if (!c.rootIds.contains(root) || parent.contains('\0') || excluded(c.scope, parent) ||
        !allowedRoot(root, mounts))
        return -1;
    Fd dir(openRoot(root, guard));
    struct stat st {};
    if (dir.get() < 0 || ::fstat(dir.get(), &st) || !sameObject(identity(st), c.rootIds.value(root)))
        return -1;
    device = st.st_dev;
    if (parent != root) {
        const auto parts = parent.mid(root == "/" ? 1 : root.size() + 1).split('/');
        auto path = root;
        for (const auto &part : parts) {
            if (part.isEmpty() || (part.startsWith('.') && !c.scope.allowsHiddenDirectory(path, part)) ||
                ::faccessat(dir.get(), ".", R_OK | X_OK, 0))
                return -1;
            if (guard)
                guard->observe(dir.get(), path, part);
            path = (path == "/" ? path : path + '/') + part;
            const auto saved = c.directories.constFind(path);
            if (mounts.contains(path) || saved == c.directories.cend())
                return -1;
            dir.replace(::openat(dir.get(), part.constData(), directoryFlags));
            if (dir.get() < 0 || ::fstat(dir.get(), &st) || !sameObject(identity(st), saved.value()))
                return -1;
        }
    }
    if (::faccessat(dir.get(), ".", R_OK | X_OK, 0))
        return -1;
    if (guard)
        guard->observe(dir.get(), parent);
    return dir.release();
}
bool currentWithMounts(const Catalog &c, const Entry &e, const Mounts &mounts) {
    const auto path = e.path();
    const char *name = path.constData() + path.lastIndexOf('/') + 1;
    if (!*name || (*name == '.' && (!e.directory() || !c.scope.allowsHiddenDirectory(e.rawParent(), name))) ||
        excluded(c.scope, path) || mounts.contains(path))
        return false;
    quint64 device;
    Fd dir(openCatalogDirectory(c, e.rawParent(), mounts, device));
    struct stat st {};
    if (dir.get() < 0 || ::fstatat(dir.get(), name, &st, AT_SYMLINK_NOFOLLOW))
        return false;
    const auto now = identity(st);
    const auto recorded = e.identity();
    return sameObject(now, recorded) && now.changeSec == recorded.changeSec &&
           now.changeNs == recorded.changeNs;
}
} // namespace

Snapshot verifyHints(const Scope &scope, const CacheHints &hints, IndexWatcher &guard, const Cancel &cancel, int siblingBudget) {
    auto c = std::make_shared<Catalog>();
    c->scope = effectiveScope(scope);
    c->partial = true;
    const auto mounts = mountTable();
    guard.setScope(c->scope);
    // Only configured roots may start a chain, even if a damaged cache points elsewhere.
    for (const auto &root : c->scope.paths())
        if (hints.directories.contains(root) && !excluded(c->scope, root))
            c->rootIds.insert(root, hints.directories.value(root));
    c->directories = hints.directories;
    for (auto it = hints.names.cbegin(); it != hints.names.cend(); ++it) {
        if (cancel && cancel())
            return {};
        quint64 device;
        Fd parent(openCatalogDirectory(*c, it.key(), mounts, device, &guard));
        if (parent.get() < 0)
            continue;
        DirectoryEntries siblings(it.key());
        for (const auto &name : it.value()) {
            if (name.isEmpty() || name.contains('/') || name.contains('\0'))
                continue;
            readChild(*c, parent.get(), siblings, name, device, mounts, cancel, nullptr, false);
        }
        // Searching a previously promising directory also picks up offline additions and renames.
        if (siblingBudget <= 0)
            continue;
        Fd copy(::openat(parent.get(), ".", directoryFlags));
        DIR *stream = copy.get() >= 0 ? ::fdopendir(copy.get()) : nullptr;
        if (!stream)
            continue;
        copy.release();
        while (siblingBudget > 0) {
            const auto *item = ::readdir(stream);
            if (!item || (cancel && cancel()))
                break;
            --siblingBudget;
            const QByteArray name(item->d_name);
            if (!it.value().contains(name))
                readChild(*c, parent.get(), siblings, name, device, mounts, cancel, nullptr, false);
        }
        ::closedir(stream);
    }
    FileChanges changed;
    guard.drain(changed);
    if (!changed.empty() || !guard.error().isEmpty() || c->entries.isEmpty())
        return {};
    c->available = true;
    summarize(*c);
    c->checked = QDateTime::currentDateTime();
    sortEntries(*c, cancel);
    return c->cancelled ? Snapshot{} : c;
}

void retryFailedPaths(const Catalog &view, FileChanges &batch, const Cancel &cancel) {
    for (auto it = view.failures.cbegin(); it != view.failures.cend(); ++it) {
        if (cancel && cancel())
            return;
        const auto &path = it.key();
        if (excluded(view.scope, path))
            continue;
        // A still-denied directory needs neither a new snapshot nor an index/cache merge.
        bool readableAncestors = true;
        Fd dir(openRoot(path, nullptr, &readableAncestors));
        const auto known = view.rootIds.constFind(path);
        if (known != view.rootIds.cend()) {
            // A missing ancestor watch can hide an intervening rename or revocation.
            struct stat st {};
            if (!readableAncestors && dir.get() >= 0 && !::fstat(dir.get(), &st) &&
                sameObject(identity(st), known.value()) && !::faccessat(dir.get(), ".", R_OK | X_OK, 0))
                continue;
            batch.add(path, true);
            continue;
        }
        if (dir.get() < 0 && (errno == EACCES || errno == EPERM))
            continue;
        if (dir.get() >= 0 && ::faccessat(dir.get(), ".", R_OK | X_OK, 0))
            continue;
        if (dir.get() < 0 && view.scope.paths().contains(path))
            continue;
        batch.add(path, true);
    }
}
Snapshot reconcile(const Catalog &old, const Scope &scope, const FileChanges &changes, IndexWatcher &watcher,
                   const Cancel &cancel) {
    // A null result asks the caller to rebuild both the catalog and its watch set.
    QSet<QByteArray> replaced, branches = changes.subtrees;
    for (const auto &path : changes.paths) {
        if (old.hardLinks.contains(path))
            return {};
        if (old.directories.contains(path))
            branches.insert(path);
    }
    QSet<QByteArray> metadata;
    for (const auto &path : changes.paths) {
        const auto parent = parentOf(path);
        if (underChangedTree(parent, branches))
            continue;
        // A root or guarded ancestor outside the indexed tree has no row of its own.
        if (!old.rootIds.contains(parent) && !old.directories.contains(parent))
            continue;
        replaced.insert(path);
        if (old.directories.contains(parent))
            metadata.insert(parent);
    }
    // A nested explicit root can also have an entry in its containing root's listing.
    for (const auto &root : old.scope.paths()) {
        if (underChangedTree(root, branches))
            continue;
        if (!old.rootIds.contains(root) || root == "/")
            continue;
        const auto containingDir = parentOf(root);
        if (old.rootIds.contains(containingDir) || old.directories.contains(containingDir))
            for (const auto &path : changes.paths)
                if (parentOf(path) == root) {
                    metadata.insert(root);
                    break;
                }
    }
    metadata.subtract(replaced);
    QHash<QByteArray, QVector<QByteArray>> byParent;
    for (const auto &path : replaced)
        byParent[parentOf(path)].append(path);
    for (const auto &path : metadata)
        byParent[parentOf(path)].append(path);
    Catalog delta;
    delta.scope = scope;
    const auto mounts = mountTable();
    for (const auto &root : scope.paths()) {
        if (underChangedTree(root, branches))
            scanRoot(delta, root, mounts, cancel, &watcher, nullptr, {});
        if (delta.cancelled)
            return std::make_shared<Catalog>(std::move(delta));
    }
    for (auto group = byParent.cbegin(); group != byParent.cend(); ++group) {
        quint64 device;
        Fd dir(openCatalogDirectory(old, group.key(), mounts, device));
        if (dir.get() < 0)
            return {};
        DirectoryEntries siblings(group.key());
        for (const auto &path : group.value()) {
            if (cancel && cancel()) {
                delta.cancelled = true;
                return std::make_shared<Catalog>(std::move(delta));
            }
            const auto name = path.mid(path.lastIndexOf('/') + 1);
            readChild(delta, dir.get(), siblings, name, device, mounts, cancel, &watcher,
                      !metadata.contains(path));
            if (delta.cancelled)
                return std::make_shared<Catalog>(std::move(delta));
        }
    }
    if (!delta.hardLinks.isEmpty())
        return {};
    auto next = std::make_shared<Catalog>(old);
    next->scope = scope;
    for (const auto &root : old.scope.paths())
        if (underChangedTree(root, branches))
            next->rootIds.remove(root);
    for (auto it = delta.rootIds.cbegin(); it != delta.rootIds.cend(); ++it)
        next->rootIds.insert(it.key(), it.value());
    next->available = !next->rootIds.isEmpty();
    if (!next->failures.isEmpty() || !delta.failures.isEmpty()) {
        for (auto it = next->failures.begin(); it != next->failures.end();) {
            if (replaced.contains(it.key()) || underChangedTree(it.key(), branches))
                it = next->failures.erase(it);
            else
                ++it;
        }
        for (auto it = delta.failures.cbegin(); it != delta.failures.cend(); ++it)
            next->failures.insert(it.key(), it.value());
        summarize(*next);
    }
    QVector<int> removedRows;
    if (!branches.isEmpty()) {
        QHash<QByteArray, QVector<int>> affected;
        for (auto it = old.rootIds.cbegin(); it != old.rootIds.cend(); ++it)
            if (underChangedTree(it.key(), branches))
                affected.insert(it.key(), {});
        for (auto it = next->directories.begin(); it != next->directories.end();) {
            if (underChangedTree(it.key(), branches)) {
                affected.insert(it.key(), {});
                it = next->directories.erase(it);
            } else {
                ++it;
            }
        }
        if (!old.entries.collectRows(affected, cancel)) {
            next->cancelled = true;
            return next;
        }
        for (const auto &rows : qAsConst(affected))
            removedRows += rows;
        // A removed subtree might contain one name of a hard-linked object elsewhere.
        for (const auto &path : old.hardLinks)
            if (underChangedTree(path, branches))
                return {};
    }
    for (auto it = delta.directories.cbegin(); it != delta.directories.cend(); ++it)
        next->directories.insert(it.key(), it.value());
    // Keep the old name order and merge only the newly read entries. Unaffected files need no I/O.
    sortEntries(delta, cancel, NameStorage::Delta);
    if (delta.cancelled)
        return std::make_shared<Catalog>(std::move(delta));
    next->checked = QDateTime::currentDateTime();
    next->watchCount = watcher.count();
    next->watchError = watcher.error();
    if (!branches.isEmpty() || old.scope.paths() != scope.paths())
        watcher.recordCoverage(*next, &changes);
    else
        for (auto it = next->status.begin(); it != next->status.end(); ++it)
            for (const auto &path : changes.paths)
                if (within(path, it.key())) {
                    it->checked = next->checked;
                    break;
                }
    replaced.unite(metadata);
    next->entries = old.entries.updated(replaced, std::move(delta.entries.building()), cancel,
                                         next->cancelled, std::move(removedRows));
    return next;
}

bool currentEntry(const Catalog &c, const Entry &e) {
    return currentWithMounts(c, e, mountTable());
}
QVector<int> currentEntries(const Catalog &c, const QVector<int> &indices) {
    const auto mounts = mountTable();
    QVector<int> valid;
    valid.reserve(indices.size());
    for (int i : indices)
        if (i >= 0 && i < c.entries.size() && currentWithMounts(c, c.entries[i], mounts))
            valid.append(i);
    return valid;
}
} // namespace sf
