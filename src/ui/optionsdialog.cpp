#include "ui/optionsdialog.h"
#include "ui/dialogs.h"
#include "ui/icons.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QKeySequenceEdit>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTreeWidget>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStyle>
#include <QVBoxLayout>

namespace sf {
namespace {
QString historyFile(const QSettings &s) {
    return QFileInfo(s.fileName()).dir().filePath("recent-queries.json");
}
} // namespace
QStringList recentQueries(const QSettings &s) {
    QFile f(historyFile(s));
    if (!f.open(QIODevice::ReadOnly) || f.size() > 1024 * 1024)
        return {};
    QStringList result;
    for (const auto &value : QJsonDocument::fromJson(f.readAll()).array()) {
        if (value.isString())
            result.append(value.toString());
        if (result.size() == 12)
            break;
    }
    return result;
}
bool storeQuery(const QSettings &s, const QString &text) {
    if (text.trimmed().isEmpty() || text.size() > 4096)
        return true;
    auto items = recentQueries(s);
    items.removeAll(text);
    items.prepend(text);
    const auto bytes =
        QJsonDocument(QJsonArray::fromStringList(items.mid(0, 12))).toJson(QJsonDocument::Compact);
    QSaveFile file(historyFile(s));
    file.setDirectWriteFallback(false);
    return file.open(QIODevice::WriteOnly) &&
           file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) &&
           file.write(bytes) == bytes.size() && file.commit();
}
Preferences Preferences::read(QSettings &s) {
    Preferences p;
    p.appearance = s.value("appearance", "system").toString();
    p.hideOnClose = s.value("hideOnClose", true).toBool();
    p.geometry = s.value("rememberWindow", true).toBool();
    p.matchCase = s.value("defaultCase", false).toBool();
    p.matchPath = s.value("defaultPath", false).toBool();
    p.order = qBound(0, s.value("defaultOrder", 0).toInt(), 3);
    p.delay = qBound(0, s.value("queryDelay", 0).toInt(), 50);
    p.history = s.value("rememberSearches", false).toBool();
    return p;
}
void Preferences::save(QSettings &s) const {
    s.setValue("appearance", appearance);
    s.setValue("hideOnClose", hideOnClose);
    s.setValue("rememberWindow", geometry);
    s.setValue("defaultCase", matchCase);
    s.setValue("defaultPath", matchPath);
    s.setValue("defaultOrder", order);
    s.setValue("queryDelay", delay);
    s.setValue("rememberSearches", history);
    if (!geometry)
        s.remove("windowGeometry");
    if (!history)
        QFile::remove(historyFile(s));
}
namespace {
void separator(QVBoxLayout *page) {
    auto *line = new QFrame;
    line->setObjectName("settingRule");
    line->setFixedHeight(1);
    page->addWidget(line);
}
void settingRow(QVBoxLayout *page, const QString &title, const QString &detail, QWidget *control) {
    auto *row = new QHBoxLayout;
    auto *labels = new QVBoxLayout;
    labels->setSpacing(4);
    auto *label = plainLabel(title, "settingTitle");
    label->setBuddy(control);
    labels->addWidget(label);
    if (!detail.isEmpty())
        labels->addWidget(plainLabel(detail, "secondary"));
    row->addLayout(labels, 1);
    row->addWidget(control, 0, Qt::AlignVCenter);
    page->addLayout(row);
    if (auto *choice = qobject_cast<QComboBox *>(control)) {
        choice->setAccessibleName(title);
        choice->setMinimumHeight(qMax(30, choice->fontMetrics().height() + 12));
    }
}
QCheckBox *check(QVBoxLayout *page, const QString &label, const QString &detail, bool enabled,
                 const char *name) {
    auto *box = toggleSwitch(label, enabled, name);
    box->setFixedSize(box->sizeHint());
    settingRow(page, label, detail, box);
    return box;
}
QVBoxLayout *addPage(QStackedWidget *stack, const QString &title) {
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *page = new QWidget;
    page->setObjectName("optionsPage");
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(20, 16, 20, 14);
    layout->setSpacing(18);
    dialogHeading(layout, title);
    scroll->setWidget(page);
    stack->addWidget(scroll);
    return layout;
}
QListWidget *exclusionList(QVBoxLayout *layout, const QVector<QByteArray> &paths, QWidget *parent) {
    auto *row = new QHBoxLayout;
    auto *caption = plainLabel("排除目录", "settingTitle");
    row->addWidget(caption, 1);
    auto *add = new QPushButton("添加排除…");
    auto *remove = new QPushButton("移出");
    row->addWidget(add);
    row->addWidget(remove);
    layout->addLayout(row);
    auto *list = new QListWidget;
    list->setObjectName("excludedPaths");
    list->setAccessibleName(caption->text());
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setTextElideMode(Qt::ElideMiddle);
    list->setSelectionMode(QAbstractItemView::SingleSelection);
    list->setMinimumHeight(2 * (list->fontMetrics().height() + 8) + 2);
    list->setMaximumHeight(qMax(72, list->minimumHeight()));
    auto append = [list](const QByteArray &p) {
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole).toByteArray() == p) {
                list->setCurrentRow(i);
                return;
            }
        auto *item = new QListWidgetItem(displayPath(p), list);
        item->setToolTip(item->text());
        item->setData(Qt::UserRole, p);
        list->setCurrentItem(item);
    };
    for (const auto &path : paths)
        append(path);
    layout->addWidget(list);
    remove->setEnabled(list->currentItem());
    QObject::connect(list, &QListWidget::currentRowChanged, remove,
                     [remove](int i) { remove->setEnabled(i >= 0); });
    QObject::connect(add, &QPushButton::clicked, list, [=] {
        const auto selected = list->currentItem();
        const auto path = QFileDialog::getExistingDirectory(
            parent, "排除目录",
            selected ? QFile::decodeName(selected->data(Qt::UserRole).toByteArray()) : QDir::homePath(),
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
        if (!path.isEmpty())
            append(QFile::encodeName(path));
    });
    QObject::connect(remove, &QPushButton::clicked, list, [list] {
        delete list->takeItem(list->currentRow());
    });
    return list;
}
QVector<QByteArray> pathsFrom(QListWidget *list) {
    QVector<QByteArray> paths;
    for (int i = 0; i < list->count(); ++i)
        paths.append(list->item(i)->data(Qt::UserRole).toByteArray());
    return paths;
}
} // namespace
OptionsDialog::OptionsDialog(const Preferences &prefs, const Scope &scope, const Snapshot &snap,
                             const QKeySequence &shortcut, bool autostart, const QString &error,
                             Page start, QWidget *parent)
    : QDialog(parent) {
    setObjectName("optionsDialog");
    setWindowTitle("选项");
    // The index page includes multiline paths and two lists. Allow for larger
    // desktop fonts before falling back to a scrollable page on small screens.
    resize(760, qMax(556, 376 + 12 * fontMetrics().height()));
    fitDesktop(this);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto *body = new QHBoxLayout;
    body->setSpacing(0);
    outer->addLayout(body, 1);
    nav_ = new QListWidget;
    nav_->setObjectName("optionsNav");
    nav_->setAccessibleName("设置分类");
    nav_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    nav_->addItems({"常规", "索引范围", "搜索", "快捷键与后台"});
    body->addWidget(nav_);
    const bool dark = parent->palette().base().color().lightness() < 128;
    for (int i = 0; i < nav_->count(); ++i)
        nav_->item(i)->setIcon(controlIcon(ControlGlyph(i), dark));
    nav_->setIconSize(QSize(17, 17));
    // Account for the actual style's icon spacing and list margins.
    nav_->ensurePolished();
    nav_->setFixedWidth(qMax(148, nav_->sizeHintForColumn(0) + 20));
    auto *pages = new QStackedWidget;
    body->addWidget(pages, 1);
    auto *general = addPage(pages, "常规设置");
    theme_ = new QComboBox;
    theme_->setObjectName("appearanceChoice");
    theme_->addItem("跟随系统", "system");
    theme_->addItem("浅色", "light");
    theme_->addItem("深色", "dark");
    theme_->setCurrentIndex(qMax(0, theme_->findData(prefs.appearance)));
    settingRow(general, "外观", "跟随系统或固定使用浅色、深色。", theme_);
    separator(general);
    login_ = check(general, "登录时自动启动", "在后台运行，按快捷键唤起窗口。", autostart,
                   "loginStartup");
    hide_ = check(general, "关闭窗口时隐藏到托盘", "后台继续监听，Ctrl+Q 可完全退出。",
                  prefs.hideOnClose, "hideOnClose");
    geometry_ = check(general, "记住窗口大小和位置", "再次启动时在可用屏幕内恢复窗口。", prefs.geometry,
                      "rememberWindow");
    separator(general);
    auto *reset = new QPushButton("恢复默认列宽");
    settingRow(general, "结果列表", "恢复列宽时保留当前列顺序。", reset);
    connect(reset, &QPushButton::clicked, this, [this, reset] {
        resetColumns_ = true;
        reset->setText("保存后恢复列宽");
        reset->setEnabled(false);
    });
    general->addStretch();
    auto *index = addPage(pages, "索引范围");
    index->setSpacing(8);
    summary_ = plainLabel("", "note");
    index->addWidget(summary_);
    roots_ = new RootEditor(scope, false);
    index->addWidget(roots_);
    // Leave room for the header and at least two rows of coverage details.
    roots_->list()->setMaximumHeight(qMax(140, 5 * fontMetrics().height() + 32));
    setSnapshot(snap);
    excludes_ = exclusionList(index, scope.excludes, this);
    auto *scanButtons = new QHBoxLayout;
    index->addLayout(scanButtons);
    auto *refresh = new QPushButton("重新校验当前范围");
    scanButtons->addWidget(refresh);
    connect(refresh, &QPushButton::clicked, this, &OptionsDialog::refreshRequested);
    pause_ = new QPushButton;
    scanButtons->addWidget(pause_);
    scanButtons->addStretch();
    connect(pause_, &QPushButton::clicked, this, &OptionsDialog::pauseRequested);
    setScanState(false, false);
    index->addStretch();
    auto *search = addPage(pages, "搜索设置");
    case_ = check(search, "默认区分大小写", "也可在搜索框通过 Aa 临时切换。", prefs.matchCase,
                  "defaultCase");
    path_ = check(search, "默认匹配完整路径", "关闭时，普通关键词匹配文件名。", prefs.matchPath,
                  "defaultPath");
    separator(search);
    history_ = check(search, "记住最近使用的查询",
                     "按 Enter 后记录到「编辑 → 最近查询」。关闭并保存后清除记录。",
                     prefs.history, "rememberSearches");
    separator(search);
    sort_ = new QComboBox;
    sort_->setObjectName("defaultOrder");
    sort_->addItems({"名称升序", "父目录升序", "大小从大到小", "修改时间从新到旧"});
    sort_->setCurrentIndex(prefs.order);
    settingRow(search, "默认排序", {}, sort_);
    delay_ = new QComboBox;
    delay_->setObjectName("queryDelay");
    for (int ms : {0, 8, 16, 32, 50})
        delay_->addItem(ms ? QString("%1 毫秒").arg(ms) : "立即", ms);
    delay_->setCurrentIndex(qMax(0, delay_->findData(prefs.delay)));
    settingRow(search, "搜索延时", "停止输入后等待多久再搜索。", delay_);
    sort_->ensurePolished();
    delay_->setMinimumWidth(sort_->sizeHint().width());
    search->addStretch();
    auto *keys = addPage(pages, "快捷键与后台");
    auto *keyRow = new QHBoxLayout;
    key_ = new QKeySequenceEdit(shortcut);
    key_->setObjectName("globalShortcutEdit");
    key_->setAccessibleName("全局唤起快捷键");
    if (auto *edit = key_->findChild<QLineEdit *>()) {
        edit->setObjectName("shortcutInput");
        // Qt 5 restores its default placeholder each time the sequence is cleared.
        auto prompt = [edit] { edit->setPlaceholderText("按组合键设置"); };
        prompt();
        connect(key_, &QKeySequenceEdit::keySequenceChanged, edit, prompt);
    }
    keyRow->addWidget(key_, 1);
    auto *defaultKey = new QPushButton("恢复默认");
    auto *disable = new QPushButton("禁用");
    keyRow->addWidget(defaultKey);
    keyRow->addWidget(disable);
    keys->addWidget(plainLabel(key_->accessibleName(), "settingTitle"));
    keys->addLayout(keyRow);
    connect(defaultKey, &QPushButton::clicked, this,
            [this] { key_->setKeySequence(QKeySequence(Qt::META | Qt::Key_Space)); });
    connect(disable, &QPushButton::clicked, key_, &QKeySequenceEdit::clear);
    keys->addWidget(plainLabel(
        "默认 Win+空格。使用 Wayland 或快捷键被占用时，可在系统快捷键中绑定以下命令。", "secondary"));
    auto *command = plainLabel("slothfind --show", "note");
    command->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    keys->addWidget(command);
    error_ = plainLabel(error, "shortcutFeedback");
    error_->setMargin(6);
    error_->setVisible(!error.isEmpty());
    keys->addWidget(error_);
    separator(keys);
    keys->addWidget(plainLabel("常用快捷键", "settingTitle"));
    auto *shortcuts = new QFormLayout;
    shortcuts->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    shortcuts->setVerticalSpacing(8);
    for (const auto &entry :
         QVector<QPair<QString, QString>>{{"聚焦搜索框", "Ctrl+F / F3"},
                                          {"打开 / 在父目录中定位", "Enter / Ctrl+Enter"},
                                          {"复制文件 / 复制路径", "Ctrl+C / Ctrl+Shift+C"},
                                          {"属性 / 刷新", "Alt+Enter / F5"},
                                          {"返回搜索框 / 隐藏窗口", "Esc / Ctrl+W"},
                                          {"退出 SlothFind", "Ctrl+Q"}}) {
        auto *label = plainLabel(entry.first);
        label->setWordWrap(false);
        auto *value = plainLabel(entry.second, "secondary");
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        shortcuts->addRow(label, value);
    }
    keys->addLayout(shortcuts);
    keys->addStretch();
    separator(outer);
    auto *bottom = new QHBoxLayout;
    bottom->setContentsMargins(16, 10, 16, 10);
    outer->addLayout(bottom);
    bottom->addWidget(plainLabel("设置仅对当前用户生效。", "secondary"), 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    bottom->addWidget(buttons);
    buttons->button(QDialogButtonBox::Save)->setText("保存");
    buttons->button(QDialogButtonBox::Save)->setObjectName("primaryButton");
    buttons->button(QDialogButtonBox::Cancel)->setText("取消");
    for (auto *button : buttons->buttons()) {
        button->setIcon(QIcon());
        button->setMinimumWidth(60);
        button->style()->unpolish(button);
        button->style()->polish(button);
    }
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (roots_->addPending())
            emit saveRequested();
        else
            nav_->setCurrentRow(Index);
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(nav_, &QListWidget::currentRowChanged, pages, &QStackedWidget::setCurrentIndex);
    nav_->setCurrentRow(start);
}
void OptionsDialog::setSnapshot(const Snapshot &s) {
    auto *list = roots_->list();
    for (int i = 0; i < list->topLevelItemCount(); ++i) {
        auto *item = list->topLevelItem(i);
        const auto root = item->data(0, Qt::UserRole).toByteArray();
        QString details;
        if (s && s->status.contains(root)) {
            const auto info = s->status.value(root);
            QString why = info.watchError;
            for (auto it = s->failures.cbegin(); it != s->failures.cend(); ++it)
                if (within(it.key(), root)) {
                    why = displayPath(it.key()) + " — " + it.value();
                    break;
                }
            const QString state = !s->rootIds.contains(root) ? "不可访问"
                                : !why.isEmpty() ? "部分覆盖" : "实时监听";
            details = QString("%1 · %2 个目录监听 · 校验于 %3")
                          .arg(state).arg(info.watches).arg(info.checked.toString("MM-dd HH:mm:ss"));
            if (!why.isEmpty())
                details += " · " + why;
        } else
            details = s && !s->partial ? "保存后校验" : "等待校验";
        const auto text = displayPath(root) + '\n' + details;
        item->setText(0, text);
        item->setToolTip(0, text.toHtmlEscaped().replace("\n", "<br>"));
    }
    summary_->setText(s && s->partial ? QString("正在校验索引 · %1 项已核验").arg(s->entries.size())
                        : s ? QString("已收录 %1 项　·　未覆盖 %2 处　·　最近校验 %3")
                              .arg(s->entries.size())
                              .arg(s->skipped)
                              .arg(s->checked.toString("HH:mm:ss"))
                        : "等待索引就绪");
}
void OptionsDialog::setScanState(bool scanning, bool paused) {
    pause_->setText(paused ? "继续扫描" : "暂停本次扫描");
    pause_->setEnabled(scanning);
}
Preferences OptionsDialog::preferences() const {
    Preferences p;
    p.appearance = theme_->currentData().toString();
    p.hideOnClose = hide_->isChecked();
    p.geometry = geometry_->isChecked();
    p.matchCase = case_->isChecked();
    p.matchPath = path_->isChecked();
    p.order = sort_->currentIndex();
    p.delay = delay_->currentData().toInt();
    p.history = history_->isChecked();
    return p;
}
Scope OptionsDialog::scope() const {
    auto s = roots_->scope();
    s.excludes = pathsFrom(excludes_);
    return s;
}
QKeySequence OptionsDialog::shortcut() const {
    return key_->keySequence();
}
bool OptionsDialog::autostart() const {
    return login_->isChecked();
}
void OptionsDialog::showShortcutError(const QString &text) {
    nav_->setCurrentRow(Shortcuts);
    error_->setText(text);
    error_->show();
}
} // namespace sf
