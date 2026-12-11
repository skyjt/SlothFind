#pragma once
#include "desktop/globalshortcut.h"
#include "ui/mainwindow.h"
#include <QMenu>
#include <QSystemTrayIcon>

namespace sf {
class Resident : public QObject {
  public:
    explicit Resident(MainWindow &window);
    void launch(const QString &mode, const QString &root, const QStringList &excludes);

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    void settingsDialog(OptionsDialog::Page page = OptionsDialog::Shortcuts);
    void bindConfigured();
    void quit();
    MainWindow &window_;
    QSettings settings_;
    GlobalShortcut hotkey_;
    QMenu trayMenu_;
    QSystemTrayIcon tray_;
    QKeySequence configured_;
    QString bindError_;
    bool quitting_ = false;
};
} // namespace sf
