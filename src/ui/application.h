#pragma once

#include <QApplication>

namespace sf {
// Our QWidget views only use raster painting. Let xcb skip GLX/EGL discovery
// (and the software GL driver) unless the desktop explicitly requests a backend.
class WidgetApplication : public QApplication {
  public:
    WidgetApplication(int &argc, char **argv) : WidgetApplication(argc, argv, preferRaster()) {}

  private:
    static bool preferRaster() {
        if (qEnvironmentVariableIsSet("QT_XCB_GL_INTEGRATION") || qEnvironmentVariableIsSet("QT_OPENGL"))
            return false;
        return qputenv("QT_XCB_GL_INTEGRATION", "none");
    }
    WidgetApplication(int &argc, char **argv, bool restore) : QApplication(argc, argv) {
        // Keep the startup default local to Qt. Applications we launch inherit the original environment.
        if (restore)
            qunsetenv("QT_XCB_GL_INTEGRATION");
    }
};
} // namespace sf
