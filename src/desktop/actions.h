#pragma once
#include "core/catalog.h"
#include <QMimeData>
#include <QUrl>
#include <QObject>

namespace sf {
enum class Action { Open, Reveal, Copy, CopyPath, CopyName, CopyParent, Properties, Drag };
struct Transfer {
    QList<QUrl> urls;
    QStringList text;
    QString error;
    bool ambiguous = false;
};
Transfer prepare(const Snapshot &snapshot, const QVector<int> &items, Action action);
QMimeData *fileMime(const QList<QUrl> &urls);
using Notice = std::function<void(const QString &)>;
void reveal(const QList<QUrl> &targets, QObject *owner, const Notice &notice,
            const std::function<void(QUrl)> &openParent);
} // namespace sf
