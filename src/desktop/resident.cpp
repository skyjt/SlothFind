#include "desktop/resident.h"
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>

namespace sf {
namespace {
QKeySequence defaultKey() {
    return QKeySequence(Qt::META | Qt::Key_Space);
}
QString keyLabel(const QKeySequence &key) {
    return key.toString(QKeySequence::PortableText).replace("Meta", "Win").replace("Space", "空格");
}
QString autostartFile() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
        .filePath("autostart/slothfind-background.desktop");
}
bool autostartEnabled() {
    const auto file = autostartFile();
    return QFileInfo::exists(file) &&
           !QSettings(file, QSettings::IniFormat).value("Desktop Entry/Hidden", false).toBool();
}
QString setAutostart(bool enabled) {
    if (autostartEnabled() == enabled)
        return {};
    const auto file = autostartFile();
    if (QFileInfo::exists(file) && !QSettings(file, QSettings::IniFormat)
                                        .value("Desktop Entry/X-SlothFind-Managed", false)
                                        .toBool())
        return "该登录启动项已由其他工具管理，请在桌面启动应用设置中修改。";
    if (!enabled)
        return QFile::remove(file) ? QString() : QStringLiteral("无法移除登录启动项。");
    if (!QDir().mkpath(QFileInfo(file).absolutePath()))
        return "无法创建用户启动项目录。";
    const QByteArray entry = "[Desktop Entry]\nType=Application\nName=SlothFind\nTryExec=slothfind\n"
                             "Exec=slothfind --background\nTerminal=false\nX-SlothFind-Managed=true\n";
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly) || out.write(entry) != entry.size() || !out.commit())
        return "无法保存用户登录启动项。";
    return {};
}
} // namespace
Resident::Resident(MainWindow &window)
    : window_(window), settings_(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind"),
      trayMenu_(&window), tray_(window.windowIcon()) {
    qApp->setQuitOnLastWindowClosed(false);
    window_.installEventFilter(this);
    connect(&window_, &MainWindow::quitRequested, this, &Resident::quit);
    connect(&window_, &MainWindow::shortcutSettingsRequested, this, [this] { settingsDialog(); });
    connect(&window_, &MainWindow::optionsRequested, this, &Resident::settingsDialog);
    auto *state = trayMenu_.addAction("SlothFind");
    state->setEnabled(false);
    connect(&trayMenu_, &QMenu::aboutToShow, this,
            [this, state] { state->setText("SlothFind · " + window_.coverageStatus()); });
    trayMenu_.addSeparator();
    trayMenu_.addAction("显示查找窗口", &window_, &MainWindow::presentSearch);
    trayMenu_.addAction("快捷键与后台…", this, [this] {
        window_.presentSearch();
        if (!QApplication::activeModalWidget())
            settingsDialog();
    });
    trayMenu_.addAction("重新校验目录", &window_, &MainWindow::beginScan);
    auto *pause = trayMenu_.addAction("暂停本次扫描", &window_, &MainWindow::toggleScanPause);
    connect(&trayMenu_, &QMenu::aboutToShow, this, [this, pause] {
        pause->setEnabled(window_.scanning());
        pause->setText(window_.scanPaused() ? "继续扫描" : "暂停本次扫描");
    });
    trayMenu_.addAction("选项…", this, [this] {
        window_.presentSearch();
        if (!QApplication::activeModalWidget())
            settingsDialog(OptionsDialog::General);
    });
    trayMenu_.addSeparator();
    trayMenu_.addAction("退出 SlothFind", this, &Resident::quit);
    tray_.setContextMenu(&trayMenu_);
    connect(&tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger || r == QSystemTrayIcon::DoubleClick)
            window_.presentSearch();
    });
    connect(&hotkey_, &GlobalShortcut::activated, this, [this](quint32 when) {
        window_.presentSearch();
        auto *modal = QApplication::activeModalWidget();
        hotkey_.requestFocus((modal ? modal : &window_)->winId(), when);
    });
    connect(&hotkey_, &GlobalShortcut::mappingChanged, this, &Resident::bindConfigured);
    configured_ = QKeySequence::fromString(
        settings_.value("globalShortcut", defaultKey().toString(QKeySequence::PortableText)).toString(),
        QKeySequence::PortableText);
    bindConfigured();
    const auto platform = QGuiApplication::platformName();
    if (platform == "xcb" ||
        (platform.startsWith("wayland") && QSystemTrayIcon::isSystemTrayAvailable()))
        tray_.show();
}
void Resident::bindConfigured() {
    bindError_ = hotkey_.bind(configured_);
    window_.setShortcutNotice(bindError_);
    tray_.setToolTip(!configured_.isEmpty() && bindError_.isEmpty()
                         ? QStringLiteral("SlothFind · %1").arg(keyLabel(configured_))
                         : QStringLiteral("SlothFind"));
}
void Resident::quit() {
    quitting_ = true;
    qApp->quit();
}
bool Resident::eventFilter(QObject *obj, QEvent *event) {
    if (obj == &window_ && event->type() == QEvent::Close && !quitting_ && !qApp->isSavingSession()) {
        if (!settings_.value("hideOnClose", true).toBool()) {
            quit();
            return false;
        }
        static_cast<QCloseEvent *>(event)->ignore();
        window_.hide();
        return true;
    }
    return QObject::eventFilter(obj, event);
}
void Resident::launch(const QString &mode, const QString &root, const QStringList &excludes) {
    if (mode == "background")
        return;
    Scope scope;
    if (!root.isEmpty())
        scope.root = QFile::encodeName(root);
    for (const auto &e : excludes)
        scope.excludes.append(QFile::encodeName(e));
    window_.useScope(std::move(scope));
    // On X11 Qt can restore keyboard focus before updating the active QWidget.
    const bool focused = window_.isVisible() && !window_.isMinimized() &&
                         window_.windowHandle() && QApplication::focusWindow() == window_.windowHandle();
    if (mode == "toggle" && (window_.isActiveWindow() || focused) && !QApplication::activeModalWidget())
        window_.hide();
    else
        window_.presentSearch();
}
void Resident::settingsDialog(OptionsDialog::Page page) {
    OptionsDialog dlg(Preferences::read(settings_), window_.scope(), window_.snapshot(), configured_,
                      autostartEnabled(), bindError_, page, &window_);
    connect(&dlg, &OptionsDialog::refreshRequested, &window_, &MainWindow::beginScan);
    connect(&dlg, &OptionsDialog::pauseRequested, &window_, &MainWindow::toggleScanPause);
    dlg.setScanState(window_.scanning(), window_.scanPaused());
    connect(&window_, &MainWindow::snapshotChanged, &dlg, [&] {
        dlg.setSnapshot(window_.snapshot());
        dlg.setScanState(window_.scanning(), window_.scanPaused());
    });
    connect(&dlg, &OptionsDialog::saveRequested, this, [&] {
        const auto proposed = dlg.shortcut();
        if (proposed != configured_) {
            const auto error = hotkey_.bind(proposed);
            if (!error.isEmpty()) {
                dlg.showShortcutError(error);
                return;
            }
        }
        const auto error = setAutostart(dlg.autostart());
        if (!error.isEmpty()) {
            if (proposed != configured_)
                hotkey_.bind({});
            bindConfigured();
            dlg.showShortcutError(error);
            return;
        }
        configured_ = proposed;
        settings_.setValue("globalShortcut", proposed.toString(QKeySequence::PortableText));
        window_.applyOptions(dlg.preferences(), dlg.scope(), dlg.resetColumns());
        bindConfigured();
        dlg.accept();
    });
    dlg.exec();
}
} // namespace sf
