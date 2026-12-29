#pragma once

class QHBoxLayout;
class QMainWindow;
class QMenuBar;
class QToolButton;

namespace sf {
// Install before restoreGeometry(), while the main window is still hidden.
void installWindowBar(QMainWindow *window, QHBoxLayout *searchRow,
                      QMenuBar *menus, QToolButton *settings);
} // namespace sf
