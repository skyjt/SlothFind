#include "ui/dialogs.h"
#include "ui/icons.h"
#include "ui/resultmodel.h"
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QShortcut>
#include <QStandardPaths>
#include <QTreeWidget>
#include <QWindow>
#include <QVBoxLayout>
#include <unistd.h>

namespace sf {
void fitDesktop(QWidget *window) {
    // All measurements are logical pixels. Leave room for the window manager frame.
    const auto *owner = window->parentWidget() ? window->parentWidget()->window() : window;
    auto *screen = owner->windowHandle() ? owner->windowHandle()->screen() : nullptr;
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (screen && !window->isMaximized() && !window->isFullScreen()) {
        const auto available = screen->availableGeometry().size() - QSize(24, 56);
        window->resize(window->size().boundedTo(available).expandedTo(window->minimumSize()));
    }
}
QLabel *plainLabel(const QString &text, const char *name) {
    auto *label = new QLabel;
    label->setTextFormat(Qt::PlainText);
    label->setText(text);
    if (name)
        label->setObjectName(name);
    label->setWordWrap(true);
    return label;
}
void dialogHeading(QVBoxLayout *layout, const QString &title, const QString &detail) {
    auto *heading = plainLabel(title, "dialogHeading");
    auto font = heading->font();
    font.setBold(true);
    if (font.pointSizeF() > 0)
        font.setPointSizeF(font.pointSizeF() + 2);
    heading->setFont(font);
    layout->addWidget(heading);
    if (!detail.isEmpty())
        layout->addWidget(plainLabel(detail, "secondary"));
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
        if (!isEnabled())
            p.setOpacity(0.45);
        const QRectF track((width() - 32) / 2.0, (height() - 16) / 2.0, 32, 16);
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
// Long paths and lists of inaccessible roots must not push the dialog buttons off screen.
QVBoxLayout *scrollingDetails(QVBoxLayout *outer) {
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    area->setWidget(content);
    outer->addWidget(area, 1);
    return layout;
}
QFormLayout *facts(QVBoxLayout *layout) {
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setVerticalSpacing(10);
    layout->addLayout(form);
    return form;
}
void fact(QFormLayout *form, const QString &label, const QString &value) {
    auto *text = plainLabel(value);
    text->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    form->addRow(plainLabel(label, "secondary"), text);
}
QDialogButtonBox *footer(QDialog &dialog, QVBoxLayout *layout, const QString &ok, bool autoAccept = true) {
    if (dialog.testAttribute(Qt::WA_Resized))
        fitDesktop(&dialog);
    layout->addSpacing(6);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok);
    auto *primary = buttons->button(QDialogButtonBox::Ok);
    primary->setIcon(QIcon());
    primary->setText(ok);
    primary->setObjectName("primaryButton");
    primary->setDefault(true);
    layout->addWidget(buttons);
    if (autoAccept)
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    return buttons;
}
} // namespace
QCheckBox *toggleSwitch(const QString &label, bool enabled, const char *name) {
    auto *box = new Switch;
    box->setObjectName(name);
    box->setAccessibleName(label);
    box->setChecked(enabled);
    return box;
}
RootEditor::RootEditor(const Scope &current, bool firstRun)
    : disabledDefaultExclusions_(current.disabledDefaultExclusions), firstRun_(firstRun) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *row = new QHBoxLayout;
    input_ = new QLineEdit;
    input_->setObjectName("rootPath");
    input_->setAccessibleName("包含目录路径");
    input_->setPlaceholderText("输入目录路径，回车添加");
    auto *add = new QPushButton("添加");
    add->setObjectName("addRoot");
    add->setEnabled(false);
    auto *browse = new QPushButton("浏览…");
    row->addWidget(input_, 1);
    row->addWidget(add);
    row->addWidget(browse);
    layout->addLayout(row);
    error_ = plainLabel({}, "rootFeedback");
    error_->hide();
    layout->addWidget(error_);
    list_ = new QTreeWidget;
    list_->setRootIsDecorated(false);
    list_->setObjectName(firstRun ? "scopeChoices" : "includedRoots");
    list_->setHeaderLabels({"包含目录", "包含隐藏目录"});
    list_->headerItem()->setTextAlignment(1, Qt::AlignCenter);
    list_->header()->setSectionsMovable(false);
    list_->header()->setStretchLastSection(false);
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    list_->setTextElideMode(Qt::ElideMiddle);
    list_->setMinimumHeight(list_->fontMetrics().height() * 3 + 16);
    layout->addWidget(list_, 1);
    auto *rules = new QHBoxLayout;
    rules->addWidget(
        plainLabel("不跟随软链接，不跨挂载点。\n请单独添加实际目录，如 /mnt/data。", "secondary"), 1);
    defaults_ = new QPushButton;
    defaults_->setObjectName("defaultExclusionsButton");
    defaults_->setAutoDefault(false);
    updateDefaultExclusionsButton();
    connect(defaults_, &QPushButton::clicked, this, &RootEditor::editDefaultExclusions);
    rules->addWidget(defaults_);
    layout->addLayout(rules);
    for (const auto &path : current.paths())
        append(path, true, !current.skipHiddenRoots.contains(path));
    if (list_->topLevelItemCount())
        list_->setCurrentItem(list_->topLevelItem(0));
    if (firstRun) {
        list_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
        append(QFile::encodeName(QDir::homePath()), current.root.isEmpty());
        const auto documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        if (!documents.isEmpty() && QDir(documents).exists())
            append(QFile::encodeName(documents), false);
        connect(list_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item) {
            if (auto *box = list_->itemWidget(item, 1))
                box->setEnabled(item->checkState(0) == Qt::Checked);
        });
    } else {
        auto *remove = new QPushButton("移出");
        row->addWidget(remove);
        remove->setEnabled(list_->currentItem());
        connect(list_, &QTreeWidget::currentItemChanged, remove,
                [remove](QTreeWidgetItem *item) { remove->setEnabled(item); });
        connect(remove, &QPushButton::clicked, this, [this] {
            auto *item = list_->currentItem();
            if (item && confirmChange(window(), "移出查找范围",
                                      displayPath(item->data(0, Qt::UserRole).toByteArray()) +
                                          "\n\n保存后停止收录此范围，磁盘文件会保留。", "移出范围"))
                delete item;
        });
    }
    connect(input_, &QLineEdit::textChanged, this, [this, add](const QString &text) {
        add->setEnabled(!text.isEmpty());
        error_->hide();
    });
    // Return adds a row without also triggering the dialog's default button.
    for (auto key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto *shortcut = new QShortcut(QKeySequence(key), input_);
        shortcut->setContext(Qt::WidgetShortcut);
        connect(shortcut, &QShortcut::activated, this, &RootEditor::addPending);
    }
    connect(add, &QPushButton::clicked, this, &RootEditor::addPending);
    connect(browse, &QPushButton::clicked, this, [this] {
        const auto *item = list_->currentItem();
        const auto path = QFileDialog::getExistingDirectory(
            window(), "添加本地目录",
            item ? QFile::decodeName(item->data(0, Qt::UserRole).toByteArray()) : QDir::homePath(),
            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
        if (!path.isEmpty()) {
            input_->setText(path);
            addPending();
        }
    });
}
void RootEditor::updateDefaultExclusionsButton() {
    const auto keys = defaultExclusions();
    int enabled = 0;
    for (const auto &key : keys)
        if (!disabledDefaultExclusions_.contains(key))
            ++enabled;
    defaults_->setText(QString("默认排除（%1/%2）…").arg(enabled).arg(keys.size()));
}
void RootEditor::editDefaultExclusions() {
    QDialog dlg(window());
    dlg.setObjectName("defaultExclusionsDialog");
    dlg.setWindowTitle("默认排除");
    dlg.resize(452, qMax(428, 14 * dlg.fontMetrics().height() + 144));
    auto *outer = new QVBoxLayout(&dlg);
    outer->setContentsMargins(18, 16, 18, 14);
    auto *layout = scrollingDetails(outer);
    dialogHeading(layout, "默认排除",
                  "扫描时跳过勾选的子目录。~/.cache 只匹配当前用户主目录下的缓存，其他名称适用于任意层级。");
    const QHash<QByteArray, QString> descriptions{
        {"~/.cache", "应用缓存"}, {".git", "Git 仓库数据"}, {"node_modules", "Node.js 依赖"},
        {"__pycache__", "Python 字节码缓存"}, {".venv", "Python 虚拟环境"},
        {".npm", "npm 缓存"}, {".snapshots", "文件系统快照"}};
    auto *form = facts(layout);
    form->setVerticalSpacing(5);
    QVector<QCheckBox *> choices;
    for (const auto &key : defaultExclusions()) {
        auto *box = new QCheckBox(QString::fromUtf8(key));
        box->setObjectName("defaultExclusion");
        box->setProperty("ruleKey", key);
        box->setChecked(!disabledDefaultExclusions_.contains(key));
        box->setAccessibleDescription(descriptions.value(key));
        form->addRow(box, plainLabel(descriptions.value(key), "secondary"));
        choices.append(box);
    }
    layout->addStretch();
    layout->addWidget(plainLabel(
        "要单独扫描某个目录，请把它加入「包含目录」。手动排除和隐藏目录开关仍然生效。", "note"));
    auto *buttons = footer(dlg, outer, "确定");
    auto *cancel = buttons->addButton(QDialogButtonBox::Cancel);
    cancel->setIcon(QIcon());
    cancel->setText("取消");
    if (dlg.exec() != QDialog::Accepted)
        return;
    disabledDefaultExclusions_.clear();
    for (auto *box : choices)
        if (!box->isChecked())
            disabledDefaultExclusions_.append(box->property("ruleKey").toByteArray());
    updateDefaultExclusionsButton();
}
void RootEditor::append(const QByteArray &path, bool selected, bool includeHidden) {
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        auto *item = list_->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toByteArray() == path) {
            if (selected) {
                list_->setCurrentItem(item);
                if (firstRun_)
                    item->setCheckState(0, Qt::Checked);
            }
            return;
        }
    }
    auto *item = new QTreeWidgetItem(list_);
    const auto label = displayPath(path);
    item->setData(0, Qt::UserRole, path);
    item->setText(0, firstRun_ ? label : label + "\n保存后校验");
    item->setToolTip(0, label);
    if (firstRun_)
        item->setCheckState(0, selected ? Qt::Checked : Qt::Unchecked);
    auto *box = toggleSwitch(label + " 包含隐藏目录", includeHidden, "includeHiddenDirectories");
    box->setEnabled(selected);
    item->setSizeHint(1, box->sizeHint() + QSize(0, 6));
    list_->setItemWidget(item, 1, box);
    connect(box, &QCheckBox::clicked, list_, [this, item] { list_->setCurrentItem(item); });
    if (selected)
        list_->setCurrentItem(item);
}
bool RootEditor::addPending() {
    QString path = input_->text();
    if (path.isEmpty())
        return true;
    if (path == "~" || path.startsWith("~/"))
        path.replace(0, 1, QDir::homePath());
    const auto raw = QFile::encodeName(QDir::cleanPath(path));
    if (!raw.startsWith('/') || raw.contains('\0')) {
        error_->setText("请输入以 / 或 ~/ 开头的目录路径。");
    } else {
        const int fd = localIndexLocation(raw) ? openWatchPath(raw) : -1;
        const bool accessible = fd >= 0 && !::faccessat(fd, ".", R_OK | X_OK, 0);
        if (fd >= 0)
            ::close(fd);
        if (accessible) {
            append(raw, true);
            input_->clear();
            input_->setFocus();
            return true;
        }
        error_->setText("请选择可读的本地目录。路径中有软链接时，请改用实际路径。");
    }
    error_->show();
    input_->setFocus();
    return false;
}
Scope RootEditor::scope() const {
    Scope result;
    result.disabledDefaultExclusions = disabledDefaultExclusions_;
    QVector<QByteArray> paths;
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        auto *item = list_->topLevelItem(i);
        if (firstRun_ && item->checkState(0) != Qt::Checked)
            continue;
        const auto path = item->data(0, Qt::UserRole).toByteArray();
        paths.append(path);
        const auto *box = qobject_cast<QCheckBox *>(list_->itemWidget(item, 1));
        if (box && !box->isChecked())
            result.skipHiddenRoots.append(path);
    }
    result.setPaths(paths);
    return result;
}
void RootEditor::bindStartButton(QPushButton *button) {
    auto update = [this, button] {
        button->setEnabled(!input_->text().isEmpty() || !scope().root.isEmpty());
    };
    connect(list_, &QTreeWidget::itemChanged, button, update);
    connect(input_, &QLineEdit::textChanged, button, update);
    update();
}
std::optional<Scope> chooseScope(QWidget *parent, const Scope &current) {
    QDialog dlg(parent);
    dlg.setObjectName("scopeDialog");
    dlg.setWindowTitle("选择查找范围");
    dlg.resize(520, qMax(375, 10 * dlg.fontMetrics().height() + 100));
    auto *outer = new QVBoxLayout(&dlg);
    outer->setContentsMargins(18, 16, 18, 14);
    auto *layout = scrollingDetails(outer);
    dialogHeading(layout, "选择查找范围", "仅在本机索引名称和属性。只查子目录时，请取消勾选主目录。");
    auto *editor = new RootEditor(current, true);
    layout->addWidget(editor, 1);
    auto *buttons = footer(dlg, outer, "开始查找", false);
    auto *later = buttons->addButton(QDialogButtonBox::Cancel);
    later->setIcon(QIcon());
    later->setText("稍后设置");
    editor->bindStartButton(buttons->button(QDialogButtonBox::Ok));
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&] {
        if (editor->addPending())
            dlg.accept();
    });
    if (dlg.exec() != QDialog::Accepted)
        return {};
    auto result = editor->scope();
    result.excludes = current.excludes;
    return result;
}
CoverageChoice coverageDialog(QWidget *parent, const Scope &scope, const Snapshot &snap, bool verifying, const QString &cacheError) {
    QDialog dlg(parent);
    dlg.setObjectName("coverageDialog");
    dlg.setWindowTitle("目录覆盖详情");
    dlg.resize(480, 315);
    auto *outer = new QVBoxLayout(&dlg);
    outer->setContentsMargins(18, 16, 18, 14);
    auto *layout = scrollingDetails(outer);
    dialogHeading(layout,
                  verifying          ? "正在校验索引"
                  : !snap            ? "正在读取目录"
                  : !snap->available ? "目录不可用"
                  : snap->skipped    ? "部分目录未覆盖"
                  : !snap->watchError.isEmpty() ? "监听受限"
                                               : "实时监听中",
                  snap && !snap->watchError.isEmpty()
                      ? "未监听的目录可能有变化。按 F5 重新校验，或缩小索引范围。"
                      : "已监听目录的变化会自动更新。也可以手动重新校验。");
    auto *form = facts(layout);
    QStringList roots;
    for (const auto &root : scope.paths())
        roots.append(displayPath(root));
    fact(form, "包含目录", roots.join('\n'));
    if (!cacheError.isEmpty())
        fact(form, "本地缓存", "仅内存运行 · " + cacheError);
    if (snap && verifying)
        fact(form, "校验进度", "已核验的匹配项可立即使用，其余目录仍在读取。");
    if (snap && !verifying) {
        fact(form, "已收录",
             QString("%1 项 · %2 个已读取目录")
                 .arg(snap->entries.size())
                 .arg(snap->directories.size() + snap->rootIds.size()));
        fact(form, "目录监听", QString("%1 个监听点").arg(snap->watchCount));
        if (!snap->watchError.isEmpty())
            fact(form, "监听状态", snap->watchError + " 自动重试间隔从 15 秒逐步延长至 5 分钟。");
        fact(form, "最近校验", snap->checked.toString("yyyy-MM-dd HH:mm:ss"));
        if (snap->skipped)
            fact(form, QString("未覆盖 %1 处").arg(snap->skipped), snap->issues.join('\n'));
    }
    layout->addStretch();
    auto *buttons = footer(dlg, outer, "完成");
    QObject::connect(buttons->addButton("索引范围", QDialogButtonBox::ActionRole),
                     &QPushButton::clicked, &dlg, [&] { dlg.done(2); });
    QObject::connect(buttons->addButton("重新校验", QDialogButtonBox::ActionRole),
                     &QPushButton::clicked, &dlg, [&] { dlg.done(3); });
    const int result = dlg.exec();
    return result == 2   ? CoverageChoice::Settings
           : result == 3 ? CoverageChoice::Refresh
                         : CoverageChoice::Close;
}
PropertyChoice propertiesDialog(QWidget *parent, const Entry &e) {
    QDialog dlg(parent);
    dlg.setObjectName("propertiesDialog");
    dlg.setWindowTitle("文件属性");
    dlg.resize(460, 320);
    auto *outer = new QVBoxLayout(&dlg);
    outer->setContentsMargins(18, 16, 18, 14);
    auto *layout = scrollingDetails(outer);
    auto *head = new QHBoxLayout;
    auto *icon = new QLabel;
    icon->setPixmap(fileIcon(e, dlg.palette().base().color().lightness() < 128).pixmap(36, 36));
    head->addWidget(icon);
    auto *labels = new QVBoxLayout;
    dialogHeading(labels, e.name().toString(), "只读属性快照");
    head->addLayout(labels, 1);
    layout->addLayout(head);
    auto *form = facts(layout);
    fact(form, "类型", e.directory() ? "文件夹" : e.link() ? "符号链接" : "文件");
    fact(form, "所在父目录", e.parent());
    fact(form, "大小",
         e.size < 0 ? displaySize(e.size)
                    : QString("%1（%2 字节）").arg(displaySize(e.size)).arg(e.size));
    fact(form, "修改时间", QDateTime::fromSecsSinceEpoch(e.modified).toString("yyyy-MM-dd HH:mm:ss"));
    const auto id = e.identity();
    fact(form, "对象身份", QString("dev %1 · inode %2").arg(id.device).arg(id.inode));
    fact(form, "权限", QString("0%1").arg(id.mode & 07777, 3, 8, QChar('0')));
    layout->addStretch();
    auto *buttons = footer(dlg, outer, "完成");
    QObject::connect(buttons->addButton("复制绝对路径", QDialogButtonBox::ActionRole),
                     &QPushButton::clicked, &dlg, [&] { dlg.done(2); });
    QObject::connect(buttons->addButton("在父目录中定位", QDialogButtonBox::ActionRole),
                     &QPushButton::clicked, &dlg, [&] { dlg.done(3); });
    const int result = dlg.exec();
    return result == 2   ? PropertyChoice::CopyPath
           : result == 3 ? PropertyChoice::Reveal
                         : PropertyChoice::Close;
}
void aboutDialog(QWidget *parent) {
    QDialog dlg(parent);
    dlg.setWindowTitle("关于");
    auto *layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(24, 18, 24, 16);
    auto *logo = new QLabel;
    logo->setPixmap(parent->windowIcon().pixmap(48, 48));
    layout->addWidget(logo, 0, Qt::AlignLeft);
    dialogHeading(layout, "SlothFind · 树懒查找", "当前运行版本 " SLOTHFIND_VERSION);
    layout->addWidget(plainLabel("按名称查找本地文件和文件夹。按 F1 查看搜索示例。"));
    layout->addWidget(plainLabel("升级前请按 Ctrl+Q 退出后台进程。", "note"));
    footer(dlg, layout, "完成");
    dlg.resize(390, dlg.sizeHint().height());
    dlg.exec();
}
void syntaxDialog(QWidget *parent) {
    QDialog dlg(parent);
    dlg.setWindowTitle("查询语法速查");
    dlg.resize(495, 320);
    auto *layout = new QVBoxLayout(&dlg);
    dialogHeading(layout, "查询语法速查");
    auto *form = facts(layout);
    fact(form, "报告 年度|季度 !草稿", "组合关键词、备选词与排除条件");
    fact(form, "\"年度 报告\"", "匹配包含空格的短语");
    fact(form, "工资?.txt", "匹配工资后带一个字符的文本文件");
    fact(form, "ext:pdf;docx", "按扩展名筛选文件");
    fact(form, "folder:文档", "只找名称含文档的文件夹");
    fact(form, "path:归档 报告", "路径含归档，文件名含报告");
    fact(form, "size:>1mb dm:today", "今天修改且大于 1 MB 的文件");
    footer(dlg, layout, "完成");
    dlg.exec();
}
bool confirmChange(QWidget *parent, const QString &title, const QString &detail,
                   const QString &action) {
    QDialog dlg(parent);
    dlg.setWindowTitle(title);
    dlg.setMinimumWidth(360);
    auto *layout = new QVBoxLayout(&dlg);
    dialogHeading(layout, title, detail);
    auto *buttons = footer(dlg, layout, action);
    auto *cancel = buttons->addButton(QDialogButtonBox::Cancel);
    cancel->setText("取消");
    cancel->setDefault(true);
    cancel->setFocus();
    return dlg.exec() == QDialog::Accepted;
}
} // namespace sf
