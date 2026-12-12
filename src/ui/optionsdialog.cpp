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
#include <QPainter>
#include <QLabel>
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
class Switch final : public QCheckBox {
  public:
    QSize sizeHint() const override {
        return {40, 24};
    }

  protected:
    bool hitButton(const QPoint &pos) const override {
        return rect().contains(pos);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF track(3, (height() - 16) / 2.0, 32, 16);
        p.setPen(Qt::NoPen);
        p.setBrush(isChecked() ? palette().link() : palette().dark());
        p.drawRoundedRect(track, 8, 8);
        p.setBrush(palette().base().color().lightness() < 128 ? QBrush(QColor("#172552"))
                                                              : QBrush(Qt::white));
        p.drawEllipse(QRectF(track.x() + (isChecked() ? 17 : 3), track.y() + 2, 12, 12));
        if (hasFocus()) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(palette().link(), 1, Qt::DashLine));
            p.drawRoundedRect(track.adjusted(-2, -2, 2, 2), 10, 10);
        }
    }
};
void settingRow(QVBoxLayout *page, const QString &title, const QString &detail, QWidget *control) {
    auto *row = new QHBoxLayout;
    auto *labels = new QVBoxLayout;
    labels->setSpacing(3);
    auto *label = plainLabel(title, "settingTitle");
    label->setBuddy(control);
    labels->addWidget(label);
    labels->addWidget(plainLabel(detail, "secondary"));
    row->addLayout(labels, 1);
    row->addWidget(control, 0, Qt::AlignVCenter);
    page->addLayout(row);
    auto *line = new QFrame;
    line->setObjectName("settingRule");
    line->setFixedHeight(1);
    page->addWidget(line);
}
QCheckBox *check(QVBoxLayout *page, const QString &label, const QString &detail, bool enabled,
                 const char *name) {
    auto *box = new Switch;
    box->setObjectName(name);
    box->setAccessibleName(label);
    box->setFixedSize(box->sizeHint());
    box->setChecked(enabled);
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
    layout->setSpacing(12);
    dialogHeading(layout, title);
    scroll->setWidget(page);
    stack->addWidget(scroll);
    return layout;
}
QListWidget *directoryList(QVBoxLayout *layout, const QString &label, const QVector<QByteArray> &paths,
                           bool included, QWidget *parent) {
    auto *row = new QHBoxLayout;
    auto *caption = plainLabel(label);
    row->addWidget(caption, 1);
    auto *add = new QPushButton(included ? "添加目录…" : "添加排除…");
    auto *remove = new QPushButton("移出");
    row->addWidget(add);
    row->addWidget(remove);
    layout->addLayout(row);
    auto *list = new QListWidget;
    list->setObjectName(included ? "includedRoots" : "excludedPaths");
    list->setSelectionMode(QAbstractItemView::SingleSelection);
    list->setMinimumHeight(40);
    list->setMaximumHeight(72);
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
            parent, label,
            selected ? QFile::decodeName(selected->data(Qt::UserRole).toByteArray()) : QDir::homePath(),
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
        if (!path.isEmpty())
            append(QFile::encodeName(path));
    });
    QObject::connect(remove, &QPushButton::clicked, list, [=] {
        const auto *item = list->currentItem();
        if (!item)
            return;
        if (included &&
            !confirmChange(parent, "移出查找范围",
                           displayPath(item->data(Qt::UserRole).toByteArray()) + "\n\n保存后停止收录此范围，磁盘文件会保留。", "移出范围"))
            return;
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
    setWindowTitle("SlothFind 选项");
    resize(760, 485);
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
    nav_->setFixedWidth(qMax(136, nav_->fontMetrics().horizontalAdvance("快捷键与后台") + 54));
    nav_->addItems({"常规", "索引范围", "搜索", "快捷键与后台"});
    body->addWidget(nav_);
    const bool dark = parent->palette().base().color().lightness() < 128;
    for (int i = 0; i < nav_->count(); ++i)
        nav_->item(i)->setIcon(controlIcon(ControlGlyph(i), dark));
    nav_->setIconSize(QSize(17, 17));
    auto *pages = new QStackedWidget;
    body->addWidget(pages, 1);
    auto *general = addPage(pages, "常规设置");
    theme_ = new QComboBox;
    theme_->setObjectName("appearanceChoice");
    theme_->addItem("跟随系统", "system");
    theme_->addItem("浅色", "light");
    theme_->addItem("深色", "dark");
    theme_->setCurrentIndex(qMax(0, theme_->findData(prefs.appearance)));
    settingRow(general, "外观", "跟随系统明暗，也可固定为浅色或深色。", theme_);
    login_ = check(general, "登录时在后台启动 SlothFind", "登录桌面后在后台等待快捷键唤起。", autostart,
                   "loginStartup");
    hide_ = check(general, "关闭窗口时隐藏到托盘", "后台继续监听，Ctrl+Q 可完全退出。",
                  prefs.hideOnClose, "hideOnClose");
    geometry_ = check(general, "记住窗口大小和位置", "再次启动时在可用屏幕内恢复窗口。", prefs.geometry,
                      "rememberWindow");
    auto *reset = new QPushButton("重置默认列宽");
    general->addWidget(reset, 0, Qt::AlignLeft);
    connect(reset, &QPushButton::clicked, this, [this, reset] {
        resetColumns_ = true;
        reset->setText("保存后恢复默认列宽");
        reset->setEnabled(false);
    });
    general->addStretch();
    auto *index = addPage(pages, "索引范围");
    summary_ = plainLabel("", "note");
    index->addWidget(summary_);
    roots_ = directoryList(index, "包含目录", scope.paths(), true, this);
    const bool compact = height() < 470 || fontMetrics().height() > 17;
    roots_->setMaximumHeight(compact ? 82 : 114);
    setSnapshot(snap);
    excludes_ = directoryList(index, "排除目录", scope.excludes, false, this);
    if (compact)
        excludes_->setMaximumHeight(56);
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
    auto *searchForm = new QFormLayout;
    sort_ = new QComboBox;
    sort_->setObjectName("defaultOrder");
    sort_->addItems({"名称（升序）", "父目录（升序）", "大小（从大到小）", "修改时间（从新到旧）"});
    sort_->setCurrentIndex(prefs.order);
    searchForm->addRow("默认排序", sort_);
    delay_ = new QComboBox;
    for (int ms : {0, 8, 16, 32, 50})
        delay_->addItem(ms ? QString("%1 毫秒").arg(ms) : "立即", ms);
    delay_->setCurrentIndex(qMax(0, delay_->findData(prefs.delay)));
    searchForm->addRow("输入合并延时", delay_);
    search->addLayout(searchForm);
    history_ = check(search, "记住最近使用的查询",
                     "按 Enter 使用的查询可在「编辑 → 最近查询」找回。关闭并保存后清除记录。",
                     prefs.history, "rememberSearches");
    search->addStretch();
    auto *keys = addPage(pages, "快捷键与后台");
    auto *keyRow = new QHBoxLayout;
    key_ = new QKeySequenceEdit(shortcut);
    key_->setObjectName("globalShortcutEdit");
    keyRow->addWidget(key_, 1);
    auto *defaultKey = new QPushButton("恢复默认");
    auto *disable = new QPushButton("禁用");
    keyRow->addWidget(defaultKey);
    keyRow->addWidget(disable);
    keys->addWidget(plainLabel("全局唤起快捷键"));
    keys->addLayout(keyRow);
    connect(defaultKey, &QPushButton::clicked, this,
            [this] { key_->setKeySequence(QKeySequence(Qt::META | Qt::Key_Space)); });
    connect(disable, &QPushButton::clicked, key_, &QKeySequenceEdit::clear);
    keys->addWidget(plainLabel(
        "默认 Win+空格。Wayland 或系统占用时，可在桌面快捷键中绑定 slothfind --show。", "secondary"));
    error_ = plainLabel(error, "shortcutFeedback");
    error_->setVisible(!error.isEmpty());
    keys->addWidget(error_);
    auto *shortcuts = new QFormLayout;
    for (const auto &entry :
         QVector<QPair<QString, QString>>{{"聚焦搜索框", "Ctrl+F / F3"},
                                          {"打开 / 在父目录中定位", "Enter / Ctrl+Enter"},
                                          {"复制文件 / 复制路径", "Ctrl+C / Ctrl+Shift+C"},
                                          {"属性 / 刷新", "Alt+Enter / F5"},
                                          {"返回搜索框 / 隐藏窗口", "Esc"},
                                          {"退出 SlothFind", "Ctrl+Q"}})
        shortcuts->addRow(plainLabel(entry.first), plainLabel(entry.second, "secondary"));
    keys->addLayout(shortcuts);
    keys->addStretch();
    auto *bottom = new QHBoxLayout;
    bottom->setContentsMargins(14, 8, 14, 8);
    outer->addLayout(bottom);
    bottom->addWidget(plainLabel("设置保存在当前用户的电脑上。", "secondary"), 1);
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
    connect(buttons, &QDialogButtonBox::accepted, this, &OptionsDialog::saveRequested);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(nav_, &QListWidget::currentRowChanged, pages, &QStackedWidget::setCurrentIndex);
    nav_->setCurrentRow(start);
}
void OptionsDialog::setSnapshot(const Snapshot &s) {
    for (int i = 0; i < roots_->count(); ++i) {
        auto *item = roots_->item(i);
        const auto root = item->data(Qt::UserRole).toByteArray();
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
        item->setText(text);
        item->setToolTip(text.toHtmlEscaped().replace("\n", "<br>"));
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
    Scope s;
    s.setPaths(pathsFrom(roots_));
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
