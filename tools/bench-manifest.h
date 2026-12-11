#pragma once
#include "core/catalog.h"
#include <QFile>

namespace sfbench {
inline bool writeEntry(QFile &file, const sf::Entry &e) {
    const auto id = e.identity();
    const auto record = e.path().toHex() + '\t' + QByteArray::number(id.device) + '\t' +
                        QByteArray::number(id.inode) + '\t' + QByteArray::number(id.mode) + '\t' +
                        QByteArray::number(e.size) + '\t' + QByteArray::number(e.modified) + '\t' +
                        QByteArray::number(id.changeSec) + '\t' + QByteArray::number(qint64(id.changeNs)) + '\n';
    return file.write(record) == record.size();
}
} // namespace sfbench
