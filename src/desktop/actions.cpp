#include "desktop/actions.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QTimer>
#include <algorithm>
#include <fcntl.h>
#include <unistd.h>

namespace sf {
namespace {
QString blockedOpen(const Entry &e, const QByteArray &raw) {
    if (e.link())
        return QStringLiteral("可定位到此链接。请在文件管理器中确认链接目标后打开。");
    if (e.directory())
        return ::access(raw.constData(), R_OK | X_OK) == 0 ? QString()
                                                           : QStringLiteral("缺少目录读取权限。");
    static const QStringList programs = {"desktop", "sh",  "bash",     "zsh", "ksh", "py",  "pl",
                                         "rb",      "run", "appimage", "exe", "com", "bat", "cmd"};
    const bool program = programs.contains(QFileInfo(e.name().toString()).suffix().toLower());
    const auto id = e.identity();
    if (!S_ISREG(id.mode) || (id.mode & 0111) || program)
        return QStringLiteral("此项可执行或类型特殊。请在文件管理器中确认后打开。");
    const int fd = ::open(raw.constData(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return QStringLiteral("文件不可读取。");
    char bytes[4]{};
    struct stat st {};
    const bool same =
        ::fstat(fd, &st) == 0 && quint64(st.st_dev) == id.device && quint64(st.st_ino) == id.inode;
    const ssize_t n = same ? ::read(fd, bytes, sizeof bytes) : -1;
    ::close(fd);
    const QByteArray first(bytes, n > 0 ? int(n) : 0);
    if (n < 0)
        return QStringLiteral("文件已变化或不可读取。");
    if (first.startsWith("#!") || first == QByteArray("\x7f"
                                                      "ELF",
                                                      4))
        return QStringLiteral("请在文件管理器中确认脚本或程序后打开。");
    return {};
}
Transfer checkedBatch(const Snapshot &snap, const QVector<int> &items, Action action, bool partial) {
    Transfer transfer;
    const auto valid = snap ? currentEntries(*snap, items) : QVector<int>{};
    if (valid.size() != items.size()) {
        transfer.error = QStringLiteral("所选文件或目录权限已变化。请刷新后重新选择。");
        if (!partial)
            return transfer;
    }
    for (int i : valid) {
        const Entry &e = snap->entries[i];
        const QByteArray raw = e.path();
        const QString path = QFile::decodeName(raw);
        const QUrl url = QUrl::fromLocalFile(path);
        if (!url.isLocalFile() || QFile::encodeName(url.toLocalFile()) != raw || path.toUtf8() != raw) {
            transfer.error = QStringLiteral("名称无法无损交给桌面，可用命令行 --null 获取原始路径。");
            if (partial)
                continue;
            break;
        }
        if (action == Action::Open) {
            transfer.error = blockedOpen(e, raw);
            if (!transfer.error.isEmpty())
                break;
        }
        if ((action == Action::Copy || action == Action::Drag) &&
            ::access(raw.constData(), e.directory() ? R_OK | X_OK : R_OK) != 0) {
            transfer.error = QStringLiteral("所选项无法读取或链接已失效。");
            if (partial)
                continue;
            break;
        }
        if (partial)
            transfer.validIds.append(i);
        transfer.urls.append(url);
        QString value = path;
        if (action == Action::CopyName)
            value = QFileInfo(path).fileName();
        if (action == Action::CopyParent)
            value = QFileInfo(path).absolutePath();
        transfer.ambiguous |= value.contains('\n') || value.contains('\r');
        transfer.text.append(value);
    }
    return transfer;
}
} // namespace
Transfer prepare(const Snapshot &snap, const QVector<int> &items, Action action) {
    return checkedBatch(snap, items, action, false);
}
Transfer prepareSelection(const Snapshot &snap, const SelectedRows &selection, Action action,
                          const Cancel &cancel, bool sizeConfirmed) {
    Transfer result;
    const bool files = action == Action::Copy || action == Action::Drag;
    const bool text = action == Action::CopyPath || action == Action::CopyParent || action == Action::CopyName;
    if (files)
        result.desktopCopy = "copy";
    QVector<int> items;
    const bool partial = action == Action::Copy || text;
    QString failure;
    constexpr int batchSize = 128;
    constexpr qint64 limit = 8 * 1024 * 1024;
    qint64 bytes = 0;
    for (const auto &range : selection.ranges) {
        for (int row = range.first; row <= range.second;) {
            if (cancel && cancel())
                return {};
            const int count = qMin(batchSize, range.second - row + 1);
            items.resize(count);
            std::copy_n(selection.order.constBegin() + row, count, items.begin());
            row += count;
            if (!selection.withheld.isEmpty())
                for (int id : items)
                    if (underChangedTree(snap->entries[id].path(), selection.withheld)) {
                        result.error = QStringLiteral("所选目录正在校验，请重新选择。");
                        return result;
                    }
            auto part = checkedBatch(snap, items, action, partial);
            if (!part.error.isEmpty()) {
                if (!partial)
                    return part;
                failure = part.error;
                result.skipped += items.size() - part.validIds.size();
            }
            if (partial)
                result.validIds += part.validIds;
            if (result.oversized || part.urls.isEmpty())
                continue;
            if (files) {
                for (const auto &url : part.urls) {
                    const auto encoded = url.toEncoded(QUrl::FullyEncoded);
                    result.uriList.append(encoded).append("\r\n");
                    result.desktopCopy.append('\n').append(encoded);
                }
            } else if (text) {
                if (!result.clipboardText.isEmpty())
                    result.clipboardText.append('\n');
                result.clipboardText.append(part.text.join('\n'));
                result.ambiguous |= part.ambiguous;
                if (!sizeConfirmed)
                    bytes += part.text.join('\n').toUtf8().size() + (bytes ? 1 : 0);
            } else {
                result.urls.append(part.urls);
            }
            if (files)
                bytes = qint64(result.uriList.size()) + result.desktopCopy.size();
            if (!sizeConfirmed && bytes > limit) {
                // Never publish a truncated payload. Confirm, then rebuild from frozen IDs.
                result.oversized = true;
                result.uriList.clear();
                result.desktopCopy.clear();
                result.clipboardText.clear();
            }
        }
    }
    // Drag is all-or-nothing. Only an oversized transfer needs a second
    // pass, and it must use exactly the IDs we just verified.
    if (action == Action::Drag && result.oversized)
        for (const auto &range : selection.ranges)
            for (int row = range.first; row <= range.second; ++row)
                result.validIds.append(selection.order.at(row));
    if (result.skipped && result.validIds.isEmpty())
        result.error = failure;
    return result;
}
QMimeData *fileMime(const Transfer &transfer) {
    auto *data = new QMimeData;
    data->setData("text/uri-list", transfer.uriList);
    data->setData("x-special/gnome-copied-files", transfer.desktopCopy);
    return data;
}
void reveal(const QList<QUrl> &targets, QObject *owner, const Notice &notice,
            const std::function<void(QUrl)> &openParent) {
    QMap<QString, QStringList> groups;
    for (const auto &u : targets)
        groups[QFileInfo(u.toLocalFile()).absolutePath()].append(QString::fromLatin1(u.toEncoded()));
    for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
        const QUrl parent = QUrl::fromLocalFile(it.key());
        auto request = QDBusMessage::createMethodCall("org.freedesktop.FileManager1",
                                                      "/org/freedesktop/FileManager1",
                                                      "org.freedesktop.FileManager1", "ShowItems");
        request << it.value() << QString();
        auto *watch =
            new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(request, 15000), owner);
        QTimer::singleShot(2000, watch, [watch, notice] {
            if (!watch->isFinished())
                notice(QStringLiteral("正在等待文件管理器回应。"));
        });
        QObject::connect(
            watch, &QDBusPendingCallWatcher::finished, owner, [watch, parent, notice, openParent] {
                QDBusPendingReply<> reply = *watch;
                watch->deleteLater();
                if (!reply.isError()) {
                    notice(QStringLiteral("已向文件管理器提交定位请求。"));
                    return;
                }
                const auto name = reply.error().name();
                static const QStringList absent = {"org.freedesktop.DBus.Error.UnknownMethod",
                                                   "org.freedesktop.DBus.Error.ServiceUnknown",
                                                   "org.freedesktop.DBus.Error.UnknownObject",
                                                   "org.freedesktop.DBus.Error.UnknownInterface",
                                                   "org.freedesktop.DBus.Error.Disconnected"};
                if (absent.contains(name))
                    openParent(parent);
                else
                    notice(QStringLiteral("文件管理器未确认定位请求 (%1)。").arg(name));
            });
    }
}
} // namespace sf
