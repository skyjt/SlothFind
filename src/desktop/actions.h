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
    QVector<int> validIds;
    int skipped = 0;
    bool oversized = false;
    bool ambiguous = false;
    QByteArray uriList, desktopCopy;
    QString clipboardText;
};
struct SelectedRows {
    QVector<int> order;
    QVector<QPair<int, int>> ranges; // Inclusive row spans in visual order.
    QSet<QByteArray> withheld{};
};
Transfer prepare(const Snapshot &snapshot, const QVector<int> &items, Action action);
Transfer prepareSelection(const Snapshot &snapshot, const SelectedRows &selection, Action action,
                          const Cancel &cancel, bool sizeConfirmed = false);
QMimeData *fileMime(const Transfer &transfer);
using Notice = std::function<void(const QString &)>;
void reveal(const QList<QUrl> &targets, QObject *owner, const Notice &notice,
            const std::function<void(QUrl)> &openParent);
} // namespace sf
