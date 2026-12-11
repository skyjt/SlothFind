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
      tray_(window.windowIcon()) {
    qApp->setQuitOnLastWindowClosed(false);
    window_.installEventFilter(this);
    connect(&window_, &MainWindow::quitRequested, this, &Resident::quit);
    connect(&window_, &MainWindow::shortcutSettingsRequested, this, &Resident::settingsDialog);
    trayMenu_.addAction("显示查找窗口", &window_, &MainWindow::presentSearch);
    trayMenu_.addAction("快捷键与后台…", this, [this] {
        window_.presentSearch();
        if (!QApplication::activeModalWidget())
            settingsDialog();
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
    if (mode == "toggle" && window_.isActiveWindow() && !QApplication::activeModalWidget())
        window_.hide();
    else
        window_.presentSearch();
}
void Resident::settingsDialog() {
    QDialog dlg(&window_);
    dlg.setWindowTitle("快捷键与后台");
    auto *form = new QFormLayout(&dlg);
    auto *key = new QKeySequenceEdit(configured_, &dlg);
    key->setObjectName("globalShortcutEdit");
    auto *row = new QHBoxLayout;
    row->addWidget(key, 1);
    auto *reset = new QPushButton("恢复默认");
    auto *off = new QPushButton("禁用");
    row->addWidget(reset);
    row->addWidget(off);
    form->addRow("唤起快捷键", row);
    connect(reset, &QPushButton::clicked, &dlg, [key] { key->setKeySequence(defaultKey()); });
    connect(off, &QPushButton::clicked, key, &QKeySequenceEdit::clear);
    auto *hint = new QLabel("Win 键在输入框中显示为 Meta。默认组合为 Win+空格。");
    hint->setWordWrap(true);
    form->addRow(hint);
    auto *login = new QCheckBox("登录时在后台启动 SlothFind");
    login->setObjectName("loginStartup");
    login->setChecked(autostartEnabled());
    form->addRow(login);
    auto *notice = new QLabel(bindError_);
    notice->setObjectName("shortcutFeedback");
    notice->setWordWrap(true);
    notice->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(notice);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Save)->setText("保存");
    buttons->button(QDialogButtonBox::Cancel)->setText("取消");
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
        const auto proposed = key->keySequence();
        if (proposed != configured_) {
            auto error = hotkey_.bind(proposed);
            if (!error.isEmpty()) {
                notice->setText(error);
                return;
            }
        }
        auto error = setAutostart(login->isChecked());
        if (!error.isEmpty()) {
            if (proposed != configured_)
                hotkey_.bind({});
            bindConfigured();
            notice->setText(error);
            return;
        }
        configured_ = proposed;
        settings_.setValue("globalShortcut", configured_.toString(QKeySequence::PortableText));
        bindConfigured();
        dlg.accept();
    });
    dlg.exec();
}
} // namespace sf
