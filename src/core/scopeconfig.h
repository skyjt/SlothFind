#pragma once
#include "core/catalog.h"
#include <QSettings>

namespace sf {
inline QVector<QByteArray> readPaths(const QVariant &value) {
    // An INI file with one @ByteArray entry may read back as a scalar.
    if (value.type() == QVariant::ByteArray || value.type() == QVariant::String) {
        const auto path = value.toByteArray();
        if (!path.isEmpty())
            return {path};
    }
    QVector<QByteArray> paths;
    for (const auto &p : value.toList())
        paths.append(p.toByteArray());
    return paths;
}
inline void applySavedExclusions(Scope &scope, const QSettings &settings) {
    for (const auto &path : readPaths(settings.value("excludedPaths")))
        if (!scope.excludes.contains(path))
            scope.excludes.append(path);
    const auto roots = scope.paths();
    for (const auto &path : readPaths(settings.value("skipHiddenRoots")))
        if (roots.contains(path) && !scope.skipHiddenRoots.contains(path))
            scope.skipHiddenRoots.append(path);
    const auto disabled = readPaths(settings.value("disabledDefaultExclusions"));
    for (const auto &rule : defaultExclusions())
        if (disabled.contains(rule) && !scope.disabledDefaultExclusions.contains(rule))
            scope.disabledDefaultExclusions.append(rule);
}
} // namespace sf
