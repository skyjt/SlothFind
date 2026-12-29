#pragma once

class QHBoxLayout;
class QMainWindow;
class QMenuBar;

namespace sf {
// Install before restoreGeometry(), while the main window is still hidden.
void installWindowBar(QMainWindow *window, QHBoxLayout *searchRow, QMenuBar *menus);
} // namespace sf
