#include "core/catalog.h"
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
    return {quint64(s.st_dev), quint64(s.st_ino), quint32(s.st_mode), s.st_ctim.tv_sec,
            s.st_ctim.tv_nsec};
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
int openRoot(const QByteArray &path) {
    // O_PATH permits ancestors with search permission but without directory-list permission.
    Fd parent(::open("/", O_PATH | O_DIRECTORY | O_CLOEXEC));
    const auto parts = path.split('/');
    for (const auto &part : parts) {
        if (part.isEmpty())
            continue;
        if (part == "." || part == ".." || parent.get() < 0)
            return -1;
        parent.replace(
            ::openat(parent.get(), part.constData(), O_PATH | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC));
    }
    return parent.get() < 0 ? -1 : ::openat(parent.get(), ".", directoryFlags);
}
void problem(Catalog &c, const QByteArray &path, const QString &why) {
    ++c.skipped;
    if (c.issues.size() < 8)
        c.issues.append(displayPath(path) + QStringLiteral(" — ") + why);
}
void enumerate(Catalog &c, int owned, const QByteArray &base, const Mounts &mounts,
               const Cancel &cancel) {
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
    const QString parent = displayPath(base);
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
        if (name.startsWith('.'))
            continue;
        const QByteArray path = (base == "/" ? base : base + '/') + name;
        if (excluded(c.scope, path) || mounts.contains(path))
            continue;
        struct stat st {};
        if (::fstatat(fd, name.constData(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno != ENOENT)
                problem(c, path, QStringLiteral("无法读取属性"));
            continue;
        }
        if (quint64(st.st_dev) != c.rootId.device)
            continue;
        QString shown = displayPath(name);
        c.entries.append({path, shown, parent, folded(shown), identity(st),
                          S_ISDIR(st.st_mode) ? -1 : qint64(st.st_size), st.st_mtim.tv_sec});
        if (!S_ISDIR(st.st_mode))
            continue;
        const int child = ::openat(fd, name.constData(), directoryFlags);
        struct stat opened {};
        if (child < 0) {
            problem(c, path, QStringLiteral("无法进入目录"));
            continue;
        }
        if (::fstat(child, &opened) != 0 || st.st_ino != opened.st_ino || st.st_dev != opened.st_dev) {
            ::close(child);
            problem(c, path, QStringLiteral("枚举期间目录已变化"));
            continue;
        }
        c.directories.insert(path, identity(opened));
        enumerate(c, child, path, mounts, cancel);
        if (c.cancelled)
            return;
    }
}
} // namespace

bool within(const QByteArray &p, const QByteArray &root) {
    return !root.isEmpty() &&
           (p == root || (root == "/" ? p.startsWith('/') : p.startsWith(root + '/')));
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
    return out;
}
bool nameBefore(const Entry &a, const Entry &b) {
    if (a.nameKey != b.nameKey)
        return a.nameKey < b.nameKey;
    const int ax = a.path.lastIndexOf('/'), bx = b.path.lastIndexOf('/');
    const auto an = a.path.mid(ax + 1), bn = b.path.mid(bx + 1);
    if (an != bn)
        return an < bn;
    return a.path.left(ax) < b.path.left(bx);
}
Snapshot scan(Scope scope, const Cancel &cancel) {
    auto c = std::make_shared<Catalog>();
    c->scope = std::move(scope);
    auto &s = c->scope;
    // Caller supplies an absolute raw path. Never resolve a symbolic ancestor implicitly.
    while (s.root.size() > 1 && s.root.endsWith('/'))
        s.root.chop(1);
    s.excludes += QVector<QByteArray>{"/proc", "/sys", "/dev", "/run"};
    const QStringList privatePaths = {
        QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/slothfind",
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/Trash",
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/slothfind"};
    for (const auto &p : privatePaths)
        s.excludes.append(QFile::encodeName(p));
    for (const auto &part : s.root.split('/'))
        if (part == ".Trash" || part.startsWith(".Trash-"))
            s.excludes.append(s.root);
    const auto mounts = mountTable();
    if (excluded(s, s.root) || !allowedRoot(s.root, mounts)) {
        problem(*c, s.root, QStringLiteral("请选择可核验的本地文件系统目录"));
        return c;
    }
    const int fd = openRoot(s.root);
    struct stat st {};
    if (fd < 0 || ::fstat(fd, &st) != 0 || ::faccessat(fd, ".", R_OK | X_OK, 0) != 0) {
        if (fd >= 0)
            ::close(fd);
        problem(*c, s.root, QStringLiteral("目录不可访问或经过符号链接"));
        return c;
    }
    c->rootId = identity(st);
    c->available = true;
    enumerate(*c, fd, s.root, mounts, cancel);
    if (!c->cancelled) {
        struct CancelSort {};
        unsigned comparisons = 0;
        try {
            std::sort(c->entries.begin(), c->entries.end(), [&](const Entry &a, const Entry &b) {
                if (!(++comparisons % 1024) && cancel && cancel())
                    throw CancelSort{};
                return nameBefore(a, b);
            });
            c->nameOrdered = true;
        } catch (const CancelSort &) {
            c->cancelled = true;
        }
    }
    return c;
}
namespace {
bool currentWithMounts(const Catalog &c, const Entry &e, const Mounts &mounts) {
    const auto &root = c.scope.root;
    if (!c.available || !within(e.path, root) || excluded(c.scope, e.path))
        return false;
    if (!allowedRoot(root, mounts))
        return false;
    Fd dir(openRoot(root));
    struct stat st {};
    if (dir.get() < 0 || ::fstat(dir.get(), &st) || !sameObject(identity(st), c.rootId))
        return false;
    const auto parts = e.path.mid(root == "/" ? 1 : root.size() + 1).split('/');
    QByteArray path = root;
    for (int i = 0; i < parts.size(); ++i) {
        const auto &part = parts[i];
        if (part.isEmpty() || part.startsWith('.') || ::faccessat(dir.get(), ".", R_OK | X_OK, 0))
            return false;
        path = (path == "/" ? path : path + '/') + part;
        if (mounts.contains(path))
            return false;
        if (i + 1 == parts.size()) {
            if (::fstatat(dir.get(), part.constData(), &st, AT_SYMLINK_NOFOLLOW))
                return false;
            const auto now = identity(st);
            return sameObject(now, e.id) && now.changeSec == e.id.changeSec &&
                   now.changeNs == e.id.changeNs;
        }
        dir.replace(::openat(dir.get(), part.constData(), directoryFlags));
        const auto saved = c.directories.constFind(path);
        if (dir.get() < 0 || ::fstat(dir.get(), &st) || saved == c.directories.cend() ||
            !sameObject(identity(st), saved.value()))
            return false;
    }
    return false;
}
} // namespace

bool currentEntry(const Catalog &c, const Entry &e) {
    return currentWithMounts(c, e, mountTable());
}
bool currentEntries(const Catalog &c, const QVector<int> &indices) {
    const auto mounts = mountTable();
    for (int i : indices) {
        if (i < 0 || i >= c.entries.size() || !currentWithMounts(c, c.entries[i], mounts))
            return false;
    }
    return true;
}
} // namespace sf
