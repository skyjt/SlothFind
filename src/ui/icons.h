#pragma once
#include "core/catalog.h"
#include <QIcon>
namespace sf {
enum class ControlGlyph { Settings, Drive, Search, Keyboard, Error };
QIcon controlIcon(ControlGlyph glyph, bool dark);
enum class Type;
QIcon filterIcon(Type type, bool dark);
enum class QuickSearch { Today, Pdf, All };
QIcon quickSearchIcon(QuickSearch search, bool dark);
QIcon searchIcon(bool dark);
QIcon clearIcon(bool dark);
QIcon pathIcon(bool dark);
QPixmap emptySearchIcon(bool dark);
QIcon fileIcon(const Entry &entry, bool dark);
} // namespace sf
