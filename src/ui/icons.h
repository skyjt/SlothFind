#pragma once
#include "core/catalog.h"
#include <QIcon>
namespace sf {
QIcon searchIcon(bool dark);
QIcon clearIcon(bool dark);
QIcon fileIcon(const Entry &entry, bool dark);
} // namespace sf
