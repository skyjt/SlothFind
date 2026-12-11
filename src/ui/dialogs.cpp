#include "ui/dialogs.h"
#include "ui/icons.h"
#include "ui/resultmodel.h"
#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QStandardPaths>
#include <QVBoxLayout>

namespace sf {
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
QDialogButtonBox *footer(QDialog &dialog, QVBoxLayout *layout, const QString &ok) {
    layout->addSpacing(6);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok);
    auto *primary = buttons->button(QDialogButtonBox::Ok);
    primary->setText(ok);
    primary->setObjectName("primaryButton");
    primary->setDefault(true);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    return buttons;
}
} // namespace
std::optional<Scope> chooseScope(QWidget *parent, const Scope &current) {
    QDialog dlg(parent);
    dlg.setObjectName("scopeDialog");
    dlg.setWindowTitle("选择查找范围");
    dlg.resize(480, 330);
    auto *layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(18, 16, 18, 14);
    dialogHeading(layout, "选择查找范围", "勾选允许 SlothFind 在本机收录文件名的目录。");
    auto *list = new QListWidget;
    list->setObjectName("scopeChoices");
    layout->addWidget(list, 1);
    auto add = [list](const QByteArray &path, bool checked) {
        if (path.isEmpty())
            return;
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole).toByteArray() == path) {
                if (checked)
                    list->item(i)->setCheckState(Qt::Checked);
                return;
            }
        auto *item = new QListWidgetItem(displayPath(path), list);
        item->setData(Qt::UserRole, path);
        item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
        item->setToolTip(displayPath(path));
    };
    for (const auto &path : current.paths())
        add(path, true);
    add(QFile::encodeName(QDir::homePath()), current.root.isEmpty());
    const auto documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (QDir(documents).exists())
        add(QFile::encodeName(documents), false);
    auto *browse = new QPushButton("添加其他本地目录…");
    layout->addWidget(browse);
    QObject::connect(browse, &QPushButton::clicked, &dlg, [&] {
        const auto path = QFileDialog::getExistingDirectory(&dlg, "添加本地目录", QDir::homePath(),
                                                            QFileDialog::ShowDirsOnly |
                                                                QFileDialog::DontResolveSymlinks);
        if (!path.isEmpty())
            add(QFile::encodeName(path), true);
    });
    layout->addWidget(plainLabel("仅在本机读取名称和必要属性，跳过隐藏项和未选择的挂载点。", "note"));
    auto *buttons = footer(dlg, layout, "开始查找");
    buttons->addButton(QDialogButtonBox::Cancel)->setText("稍后设置");
    auto selected = [&] {
        QVector<QByteArray> paths;
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->checkState() == Qt::Checked)
                paths.append(list->item(i)->data(Qt::UserRole).toByteArray());
        return paths;
    };
    QObject::connect(list, &QListWidget::itemChanged, &dlg,
                     [&] { buttons->button(QDialogButtonBox::Ok)->setEnabled(!selected().isEmpty()); });
    if (dlg.exec() != QDialog::Accepted)
        return {};
    auto result = current;
    result.setPaths(selected());
    return result;
}
CoverageChoice coverageDialog(QWidget *parent, const Scope &scope, const Snapshot &snap, bool verifying, const QString &cacheError) {
    QDialog dlg(parent);
    dlg.setObjectName("coverageDialog");
    dlg.setWindowTitle("目录覆盖详情");
    dlg.resize(480, 315);
    auto *layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(18, 16, 18, 14);
    dialogHeading(layout,
                  verifying          ? "正在校验索引"
                  : !snap            ? "正在读取目录"
                  : !snap->available ? "目录不可用"
                  : snap->skipped    ? "部分目录未覆盖"
                  : !snap->watchError.isEmpty() ? "正在定期校验"
                                               : "实时监听中",
                  "已选目录的变化自动更新到搜索结果。也可以手动重新校验。");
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
            fact(form, "监听状态", snap->watchError + " 每 15 秒自动重试。");
        fact(form, "最近校验", snap->checked.toString("yyyy-MM-dd HH:mm:ss"));
        if (snap->skipped)
            fact(form, QString("未覆盖 %1 处").arg(snap->skipped), snap->issues.join('\n'));
    }
    layout->addStretch();
    auto *buttons = footer(dlg, layout, "完成");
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
    auto *layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(18, 16, 18, 14);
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
    auto *buttons = footer(dlg, layout, "完成");
    QObject::connect(buttons->addButton("复制绝对路径", QDialogButtonBox::ActionRole),
                     &QPushButton::clicked, &dlg, [&] { dlg.done(2); });
    QObject::connect(buttons->addButton("在父目录中定位", QDialogButtonBox::ActionRole),
                     &QPushButton::clicked, &dlg, [&] { dlg.done(3); });
    const int result = dlg.exec();
    return result == 2   ? PropertyChoice::CopyPath
           : result == 3 ? PropertyChoice::Reveal
                         : PropertyChoice::Close;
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
    fact(form, "*.pdf　工资?.txt", "通配符匹配完整名称");
    fact(form, "ext:pdf;docx", "按扩展名筛选文件");
    fact(form, "folder:文档　file:", "限定文件夹或文件");
    fact(form, "path:归档　报告", "同时匹配路径和关键词");
    fact(form, "size:>1mb　dm:today", "按大小或修改日期筛选");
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
