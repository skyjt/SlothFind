#include "ui/mainwindow.h"
#include "ui/icons.h"
#include "ui/resultheader.h"
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QStatusBar>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>

namespace sf {
namespace {
class RowDelegate : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override {
        QStyleOptionViewItem o(option);
        const bool selected = o.state & QStyle::State_Selected;
        if (selected) {
            p->fillRect(option.rect, o.palette.highlight());
            o.palette.setColor(QPalette::Text, o.palette.color(QPalette::HighlightedText));
            o.state &= ~QStyle::State_Selected;
            if (index.column() == 0)
                o.font.setBold(true);
        }
        o.state &= ~QStyle::State_HasFocus;
        o.rect.adjust(index.column() == 0 ? 6 : 3, 0, -4, 0);
        o.textElideMode = index.column() == 1 ? Qt::ElideMiddle : Qt::ElideRight;
        QStyledItemDelegate::paint(p, o, index);
        if (selected && index.column() == 0)
            p->fillRect(QRect(option.rect.left(), option.rect.top() + 3, 3, option.rect.height() - 6),
                        o.palette.color(QPalette::Link));
    }
};
QString shownRoot(const Scope &s) {
    return displayPath(s.root);
}
} // namespace
MainWindow::MainWindow(Scope initial, QWidget *parent)
    : QMainWindow(parent),
      settings_(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind"),
      scope_(std::move(initial)), systemPalette_(qApp->palette()) {
    setWindowTitle(QStringLiteral("SlothFind · 树懒查找"));
    setWindowIcon(QIcon(":/slothfind.png"));
    resize(960, 485);
    setMinimumSize(600, 300);
    auto *body = new QWidget(this);
    auto *v = new QVBoxLayout(body);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(8, 4, 8, 5);
    bar->setSpacing(5);
    edit_ = new QLineEdit;
    edit_->setObjectName("searchEdit");
    edit_->setPlaceholderText(QStringLiteral("搜索文件或文件夹"));
    edit_->setAccessibleName("搜索文件或文件夹");
    edit_->setMinimumHeight(28);
    searchGlyph_ = edit_->addAction(searchIcon(false), QLineEdit::LeadingPosition);
    connect(searchGlyph_, &QAction::triggered, this, &MainWindow::focusSearch);
    clearGlyph_ = edit_->addAction(clearIcon(false), QLineEdit::TrailingPosition);
    clearGlyph_->setText("清空查询");
    clearGlyph_->setVisible(false);
    connect(clearGlyph_, &QAction::triggered, edit_, &QLineEdit::clear);
    type_ = new QComboBox;
    type_->setObjectName("typeCombo");
    type_->setAccessibleName("文件类型");
    type_->setMinimumSize(105, 28);
    type_->addItems({"全部类型", "文件", "文件夹", "文档", "图片", "音频", "视频", "压缩包"});
    bar->addWidget(edit_, 1);
    bar->addWidget(type_);
    v->addLayout(bar);
    table_ = new QTableView;
    table_->setObjectName("resultView");
    table_->setAccessibleName("搜索结果");
    model_ = new ResultModel(this);
    table_->setModel(model_);
    table_->setItemDelegate(new RowDelegate(table_));
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setIconSize(QSize(16, 16));
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table_->verticalHeader()->setMinimumSectionSize(18);
    table_->verticalHeader()->setDefaultSectionSize(qMax(22, table_->fontMetrics().height() + 1));
    table_->verticalHeader()->hide();
    auto *head = new ResultHeader(settings_.value("resultColumnWidths").toMap(), table_);
    table_->setHorizontalHeader(head);
    table_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    connect(head, &ResultHeader::widthsEdited, &settings_, [this](const QVariantMap &widths) {
        settings_.setValue("resultColumnWidths", widths);
        settings_.sync();
        if (settings_.status() != QSettings::NoError)
            statusBar()->showMessage("无法保存列宽，请检查用户配置目录的写入权限。", 8000);
    });
    head->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    head->setSectionsClickable(true);
    head->setHighlightSections(false);
    // The model labels direction explicitly across Qt 5 platform styles.
    head->setSortIndicatorShown(false);
    head->setSortIndicator(0, Qt::AscendingOrder);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    v->addWidget(table_);
    setCentralWidget(body);
    count_ = new QLabel;
    count_->setObjectName("resultCount");
    message_ = new QLabel;
    message_->setObjectName("feedback");
    message_->setAlignment(Qt::AlignCenter);
    message_->setTextFormat(Qt::PlainText);
    message_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    coverage_ = new QToolButton;
    coverage_->setObjectName("scopeStatus");
    coverage_->setAutoRaise(true);
    statusBar()->setSizeGripEnabled(false);
    shortcutNotice_ = new QToolButton;
    shortcutNotice_->setText("快捷键未启用");
    shortcutNotice_->setAutoRaise(true);
    shortcutNotice_->hide();
    connect(shortcutNotice_, &QToolButton::clicked, this, &MainWindow::shortcutSettingsRequested);
    statusBar()->setMinimumHeight(22);
    statusBar()->setContentsMargins(5, 0, 5, 0);
    statusBar()->addWidget(count_);
    statusBar()->addWidget(message_, 1);
    statusBar()->addPermanentWidget(shortcutNotice_);
    shortcutNotice_->hide();
    statusBar()->addPermanentWidget(coverage_);
    connect(coverage_, &QToolButton::clicked, this, [this] { showCoverage(); });
    connect(edit_, &QLineEdit::textChanged, this, [this](const QString &text) {
        clearGlyph_->setVisible(!text.isEmpty());
        spec_.text = text;
        requestQuery();
    });
    connect(type_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
        spec_.type = Type(i);
        requestQuery();
    });
    connect(head, &QHeaderView::sectionClicked, this, [this, head](int i) {
        spec_.descending = spec_.order == Order(i) ? !spec_.descending : (i >= int(Order::Size));
        spec_.order = Order(i);
        head->setSortIndicator(i, spec_.descending ? Qt::DescendingOrder : Qt::AscendingOrder);
        model_->showSort(i, spec_.descending);
        requestQuery(true);
    });
    connect(table_, &QTableView::doubleClicked, this, [this] { execute(Action::Open); });
    connect(table_, &QWidget::customContextMenuRequested, this, &MainWindow::contextMenu);
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        ++actionSeq_;
        status();
    });
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] { ++clipboardSeq_; });
    connect(&scanWorker_, &QFutureWatcher<Snapshot>::finished, this, &MainWindow::scanFinished);
    connect(&queryWorker_, &QFutureWatcher<QueryResult>::finished, this, &MainWindow::queryFinished);
    queryTimer_.setInterval(0);
    queryTimer_.setSingleShot(true);
    connect(&queryTimer_, &QTimer::timeout, this, &MainWindow::launchQuery);
    edit_->installEventFilter(this);
    table_->installEventFilter(this);
    makeMenus();
    connect(qApp, &QGuiApplication::paletteChanged, this, [this](const QPalette &palette) {
        if (palette != appliedPalette_) {
            systemPalette_ = palette;
            setAppearance(settings_.value("appearance", "system").toString());
        }
    });
    setAppearance(settings_.value("appearance", "system").toString());
    status();
    if (scope_.root.isEmpty())
        scope_.root = settings_.value("root").toByteArray();
    if (!scope_.root.isEmpty())
        QTimer::singleShot(0, this, &MainWindow::beginScan);
}
MainWindow::~MainWindow() {
    if (scanStop_)
        scanStop_->store(true);
    if (queryStop_)
        queryStop_->store(true);
    scanWorker_.waitForFinished();
    queryWorker_.waitForFinished();
}
void MainWindow::makeMenus() {
    auto *menus = menuBar();
    menus->setNativeMenuBar(false);
    menus->setMinimumHeight(27);
    auto *brand = new QWidget(menus);
    auto *brandRow = new QHBoxLayout(brand);
    brandRow->setContentsMargins(8, 0, 9, 0);
    brandRow->setSpacing(5);
    auto *mark = new QLabel(brand);
    mark->setPixmap(windowIcon().pixmap(18, 18));
    auto *name = new QLabel("SlothFind", brand);
    auto font = name->font();
    font.setBold(true);
    name->setFont(font);
    brandRow->addWidget(mark);
    brandRow->addWidget(name);
    menus->setCornerWidget(brand, Qt::TopLeftCorner);
    auto *file = menuBar()->addMenu("文件");
    file->addAction("选择查找目录…", this, &MainWindow::chooseRoot, QKeySequence("Ctrl+O"));
    file->addAction("打开", this, [this] { execute(Action::Open); });
    file->addAction("在父目录中定位", this, [this] { execute(Action::Reveal); });
    file->addSeparator();
    file->addAction("隐藏窗口", this, &QWidget::close, QKeySequence("Ctrl+W"));
    file->addAction("退出 SlothFind", this, &MainWindow::quitRequested, QKeySequence::Quit);
    auto *edit = menuBar()->addMenu("编辑");
    edit->addAction("复制文件", this, [this] { execute(Action::Copy); });
    edit->addAction("复制绝对路径", this, [this] { execute(Action::CopyPath); });
    edit->addAction("全选结果", table_, &QTableView::selectAll);
    auto *view = menuBar()->addMenu("查看");
    view->addAction("聚焦搜索框", this, &MainWindow::focusSearch, QKeySequence::Find);
    auto *matchCase = view->addAction("区分大小写");
    matchCase->setCheckable(true);
    matchCase->setShortcut(QKeySequence("Ctrl+I"));
    connect(matchCase, &QAction::toggled, this, [this](bool b) {
        spec_.caseSensitive = b;
        requestQuery();
    });
    auto *matchPath = view->addAction("匹配完整路径");
    matchPath->setCheckable(true);
    matchPath->setShortcut(QKeySequence("Ctrl+U"));
    connect(matchPath, &QAction::toggled, this, [this](bool b) {
        spec_.matchPath = b;
        requestQuery();
    });
    auto *appearance = view->addMenu("外观");
    auto *group = new QActionGroup(appearance);
    const QStringList modes = {"system", "light", "dark"}, labels = {"跟随系统", "浅色", "深色"};
    for (int i = 0; i < modes.size(); ++i) {
        auto *a = appearance->addAction(labels[i]);
        a->setCheckable(true);
        group->addAction(a);
        auto mode = modes[i];
        a->setChecked(settings_.value("appearance", "system").toString() == mode);
        connect(a, &QAction::triggered, this, [this, mode] {
            settings_.setValue("appearance", mode);
            setAppearance(mode);
        });
    }
    auto *tools = menuBar()->addMenu("工具");
    tools->addAction("快捷键与后台…", this, &MainWindow::shortcutSettingsRequested);
    tools->addAction("刷新目录快照", this, &MainWindow::beginScan, QKeySequence(Qt::Key_F5));
    tools->addAction("查看覆盖范围", this, &MainWindow::showCoverage);
    menuBar()->addMenu("帮助")->addAction("查找语法", this, [this] {
        QMessageBox::information(
            this, "查找语法",
            "报告 年度|季度 !草稿\n*.pdf  ·  ext:pdf;docx  ·  folder:文档\npath:归档  ·  size:>1mb  ·  "
            "dm:today\n用双引号匹配含空格的词。");
    });
}
void MainWindow::focusSearch() {
    edit_->setFocus();
    edit_->selectAll();
}
void MainWindow::presentSearch() {
    enterWhenReady_ = false;
    if (isMinimized())
        setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    QWidget *top = QApplication::activeModalWidget();
    if (!top) {
        top = this;
        focusSearch();
    }
    top->raise();
    top->activateWindow();
}
void MainWindow::useScope(Scope scope) {
    if (scope.root.isEmpty() && scope.excludes.isEmpty())
        return;
    if (scope.root.isEmpty())
        scope.root = scope_.root;
    if (scope.root == scope_.root && scope.excludes == scope_.excludes)
        return;
    scope_ = std::move(scope);
    rememberScope_ = false;
    beginScan();
}
void MainWindow::setShortcutNotice(const QString &reason) {
    shortcutNotice_->setToolTip(reason);
    shortcutNotice_->setVisible(!reason.isEmpty());
}
void MainWindow::showEvent(QShowEvent *event) {
    QMainWindow::showEvent(event);
    if (!askedRoot_ && scope_.root.isEmpty()) {
        askedRoot_ = true;
        QTimer::singleShot(0, this, [this] {
            if (!isVisible())
                askedRoot_ = false;
            else if (scope_.root.isEmpty())
                chooseRoot();
        });
    }
    if (pending_ && snapshot_)
        queryTimer_.start();
    edit_->setFocus();
}
void MainWindow::hideEvent(QHideEvent *event) {
    QMainWindow::hideEvent(event);
    if (queryRunning_ || queryTimer_.isActive()) {
        ++querySeq_;
        if (queryStop_)
            queryStop_->store(true);
        queryTimer_.stop();
    }
}
void MainWindow::chooseRoot() {
    QDialog dlg(this);
    dlg.setWindowTitle("选择查找范围");
    auto *layout = new QVBoxLayout(&dlg);
    layout->addWidget(new QLabel("选择允许 SlothFind 读取文件名的本地目录。"));
    auto *line =
        new QLineEdit(scope_.root.isEmpty() ? QDir::homePath() : QFile::decodeName(scope_.root));
    line->setReadOnly(true);
    auto *row = new QHBoxLayout;
    row->addWidget(line);
    auto *browse = new QToolButton;
    browse->setText("浏览…");
    row->addWidget(browse);
    layout->addLayout(row);
    connect(browse, &QToolButton::clicked, &dlg, [&] {
        auto path = QFileDialog::getExistingDirectory(&dlg, "选择本地目录", line->text(),
                                                      QFileDialog::ShowDirsOnly |
                                                          QFileDialog::DontResolveSymlinks);
        if (!path.isEmpty())
            line->setText(path);
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("开始查找");
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() == QDialog::Accepted) {
        scope_.root = QFile::encodeName(QDir::cleanPath(line->text()));
        rememberScope_ = true;
        beginScan();
    }
}
void MainWindow::beginScan() {
    if (scope_.root.isEmpty()) {
        status();
        return;
    }
    ++scanSeq_;
    ++querySeq_;
    ++actionSeq_;
    if (scanStop_)
        scanStop_->store(true);
    if (queryStop_)
        queryStop_->store(true);
    snapshot_.reset();
    previousOrder_.reset();
    sortOnly_ = false;
    enterWhenReady_ = false;
    error_.clear();
    message_->clear();
    model_->replace({}, {});
    if (!scanRunning_)
        launchScan();
    status();
}
void MainWindow::launchScan() {
    scanRunning_ = true;
    scanning_ = scanSeq_;
    auto scope = scope_;
    scanStop_ = std::make_shared<std::atomic_bool>(false);
    auto stop = scanStop_;
    scanWorker_.setFuture(
        QtConcurrent::run([scope, stop] { return scan(scope, [stop] { return stop->load(); }); }));
}
void MainWindow::scanFinished() {
    scanRunning_ = false;
    auto view = scanWorker_.result();
    if (scanning_ != scanSeq_) {
        launchScan();
        return;
    }
    if (view->cancelled)
        return;
    snapshot_ = std::move(view);
    if (rememberScope_ && snapshot_->available) {
        settings_.setValue("root", scope_.root);
        rememberScope_ = false;
    }
    const bool enter = enterWhenReady_;
    requestQuery();
    enterWhenReady_ = enter;
}
void MainWindow::requestQuery(bool sortOnly) {
    sortOnly_ = sortOnly && error_.isEmpty() && model_->shows(snapshot_);
    ++querySeq_;
    ++actionSeq_;
    enterWhenReady_ = false;
    pending_ = scanRunning_ || bool(snapshot_);
    if (queryStop_)
        queryStop_->store(true);
    if (!sortOnly_) {
        previousOrder_.reset();
        model_->replace({}, {});
    }
    error_.clear();
    message_->clear();
    status();
    if (snapshot_ && isVisible())
        queryTimer_.start();
}
void MainWindow::launchQuery() {
    if (!snapshot_ || queryRunning_)
        return;
    if (sortOnly_ && spec_.order == visibleField_ && spec_.descending == visibleDescending_) {
        pending_ = false;
        status();
        if (enterWhenReady_)
            activateFirst();
        enterWhenReady_ = false;
        return;
    }
    if (sortOnly_ && previousOrder_ && previousOrder_->field == spec_.order &&
        previousOrder_->descending == spec_.descending) {
        QueryResult cached;
        cached.rows = previousOrder_->rows;
        displayQuery(std::move(cached));
        return;
    }
    queryRunning_ = true;
    querying_ = querySeq_;
    auto data = snapshot_;
    auto spec = spec_;
    spec.today = QDate::currentDate();
    queryStop_ = std::make_shared<std::atomic_bool>(false);
    auto stop = queryStop_;
    const bool reorder = sortOnly_;
    auto rows = reorder ? model_->rows() : QVector<int>{};
    queryWorker_.setFuture(QtConcurrent::run([data, spec, stop, reorder, rows]() mutable {
        const auto cancelled = [stop] { return stop->load(); };
        if (!reorder)
            return search(*data, spec, cancelled);
        QueryResult result;
        result.rows.swap(rows);
        result.cancelled = !sortRows(*data, spec.order, spec.descending, result.rows, cancelled);
        return result;
    }));
}
void MainWindow::queryFinished() {
    queryRunning_ = false;
    auto result = queryWorker_.result();
    if (querying_ != querySeq_) {
        if (snapshot_ && isVisible())
            queryTimer_.start();
        return;
    }
    if (!snapshot_ || result.cancelled)
        return;
    displayQuery(std::move(result));
}
void MainWindow::displayQuery(QueryResult result) {
    pending_ = false;
    error_ = result.error.isEmpty() ? QString() : errorMessage(result);
    if (sortOnly_) {
        previousOrder_ = SortedRows{visibleField_, visibleDescending_, model_->rows()};
        QPersistentModelIndex anchor(table_->indexAt(QPoint(1, 1)));
        const bool atTop = table_->verticalScrollBar()->value() == 0;
        model_->reorder(std::move(result.rows));
        if (atTop)
            table_->scrollToTop();
        else if (anchor.isValid())
            table_->scrollTo(anchor, QAbstractItemView::PositionAtTop);
    } else
        model_->replace(snapshot_, std::move(result.rows));
    visibleField_ = spec_.order;
    visibleDescending_ = spec_.descending;
    message_->setText(error_);
    status();
    if (enterWhenReady_)
        activateFirst();
    enterWhenReady_ = false;
}
void MainWindow::activateFirst() {
    if (pending_ || scanRunning_) {
        enterWhenReady_ = true;
        return;
    }
    if (model_->rowCount()) {
        table_->setCurrentIndex(model_->index(0, 0));
        table_->selectRow(0);
        table_->setFocus();
    }
}
void MainWindow::status() {
    if (!count_)
        return;
    QString count = QStringLiteral("%1 项结果").arg(model_->rowCount());
    if (scanRunning_)
        count = "正在读取目录…";
    else if (pending_)
        count = sortOnly_ ? "正在排序…" : "正在查询…";
    else if (snapshot_ && snapshot_->skipped && !model_->rowCount() && error_.isEmpty())
        count = "已收录范围内无匹配";
    int selected = 0;
    for (const auto &range : table_->selectionModel()->selection())
        if (range.left() == 0)
            selected += range.height();
    if (selected)
        count += QStringLiteral(" · 已选 %1 项").arg(selected);
    count_->setText(count);
    const auto keys = QStringLiteral("Enter  打开       Ctrl+Enter  定位       Ctrl+C  复制");
    if (message_->text().isEmpty() || message_->text() == keys)
        message_->setText(selected && width() >= 850 ? keys : QString());
    coverage_->setToolTip(shownRoot(scope_));
    coverage_->setText(scanRunning_            ? "读取中"
                       : !snapshot_            ? "选择查找范围"
                       : !snapshot_->available ? "目录不可用"
                       : snapshot_->skipped    ? "部分覆盖 · 详情"
                                               : "目录快照 · F5 刷新");
}
void MainWindow::showCoverage() {
    if (scope_.root.isEmpty()) {
        chooseRoot();
        return;
    }
    QString info =
        shownRoot(scope_) +
        "\n\n本版按所选目录建立内存快照，F5 重新读取。跳过隐藏子树、其他挂载点和已排除目录。";
    if (snapshot_) {
        info += QStringLiteral("\n已收录 %1 项，%2 处无法覆盖。")
                    .arg(snapshot_->entries.size())
                    .arg(snapshot_->skipped);
        if (snapshot_->skipped)
            info += '\n' + snapshot_->issues.join('\n');
    }
    QMessageBox::information(this, "查找范围", info);
}
void MainWindow::execute(Action action) {
    if (!snapshot_)
        return;
    auto indexes = table_->selectionModel()->selectedRows();
    if (indexes.isEmpty())
        return;
    if ((action == Action::Open && indexes.size() > 5) || indexes.size() > 10000)
        if (QMessageBox::question(this, "确认操作",
                                  QStringLiteral("继续处理选中的 %1 项？").arg(indexes.size())) !=
            QMessageBox::Yes)
            return;
    std::sort(indexes.begin(), indexes.end(),
              [](const auto &a, const auto &b) { return a.row() < b.row(); });
    QVector<int> ids;
    for (const auto &idx : indexes)
        ids.append(model_->entryIndex(idx.row()));
    if (action == Action::Properties)
        ids.resize(1);
    const auto seq = ++actionSeq_, clipSeq = clipboardSeq_;
    const auto data = snapshot_;
    auto *job = new QFutureWatcher<Transfer>(this);
    connect(
        job, &QFutureWatcher<Transfer>::finished, this, [this, job, data, ids, action, seq, clipSeq] {
            const auto result = job->result();
            job->deleteLater();
            if (seq != actionSeq_ || data != snapshot_)
                return;
            if (!result.error.isEmpty()) {
                message_->setText(result.error);
                table_->clearSelection();
                return;
            }
            auto say = [this, seq](const QString &s) {
                if (seq == actionSeq_)
                    message_->setText(s);
            };
            if (action == Action::Open) {
                for (const auto &u : result.urls)
                    if (!QDesktopServices::openUrl(u)) {
                        say("系统未能打开所选项。");
                        return;
                    }
                say("已提交打开请求。");
            } else if (action == Action::Reveal) {
                reveal(result.urls, this, say, [this, data, ids, seq, say](QUrl parent) {
                    if (seq != actionSeq_)
                        return;
                    // A delayed fallback must verify the selection again before opening its parent.
                    auto *check = new QFutureWatcher<Transfer>(this);
                    connect(check, &QFutureWatcher<Transfer>::finished, this,
                            [this, check, parent, seq, say] {
                                auto t = check->result();
                                check->deleteLater();
                                if (seq != actionSeq_)
                                    return;
                                if (!t.error.isEmpty()) {
                                    say(t.error);
                                    return;
                                }
                                say(QDesktopServices::openUrl(parent)
                                        ? "已打开父目录，未能自动选中文件。"
                                        : "文件管理器未能打开父目录。");
                            });
                    check->setFuture(
                        QtConcurrent::run([data, ids] { return prepare(data, ids, Action::Reveal); }));
                });
            } else if (action == Action::Properties) {
                const auto &e = data->entries[ids.first()];
                QMessageBox::information(
                    this, "文件属性",
                    QStringLiteral("%1\n\n父目录　%2\n类型　%3\n大小　%4\n修改时间　%5")
                        .arg(e.name, e.parent,
                             e.directory() ? "文件夹"
                             : e.link()    ? "符号链接"
                                           : "文件",
                             e.size < 0 ? "—" : QString::number(e.size) + " B",
                             QDateTime::fromSecsSinceEpoch(e.modified).toString(Qt::ISODate)));
            } else if (clipSeq == clipboardSeq_) {
                auto *clipboard = QApplication::clipboard();
                if (action == Action::Copy) {
                    clipboard->setMimeData(fileMime(result.urls));
                    say(QStringLiteral("已复制 %1 个文件引用。").arg(result.urls.size()));
                } else {
                    clipboard->setText(result.text.join('\n'));
                    say(result.ambiguous ? "已复制文本，名称内含换行。" : "已复制文本。");
                }
            }
        });
    job->setFuture(QtConcurrent::run([data, ids, action] { return prepare(data, ids, action); }));
}
void MainWindow::contextMenu(const QPoint &p) {
    const auto idx = table_->indexAt(p);
    if (idx.isValid() && !table_->selectionModel()->isRowSelected(idx.row(), {}))
        table_->selectRow(idx.row());
    if (!idx.isValid() || !table_->selectionModel()->hasSelection())
        return;
    QMenu menu(this);
    const QList<QPair<QString, Action>> items = {
        {"打开", Action::Open},         {"在父目录中定位", Action::Reveal},
        {"复制文件", Action::Copy},     {"复制绝对路径", Action::CopyPath},
        {"复制名称", Action::CopyName}, {"复制所在目录路径", Action::CopyParent},
        {"属性", Action::Properties}};
    for (const auto &item : items)
        menu.addAction(item.first, this, [this, item] { execute(item.second); });
    menu.exec(table_->viewport()->mapToGlobal(p));
}
bool MainWindow::eventFilter(QObject *obj, QEvent *event) {
    if (obj == edit_ && event->type() == QEvent::InputMethod)
        composing_ = !static_cast<QInputMethodEvent *>(event)->preeditString().isEmpty();
    if (obj == edit_ && composing_)
        return QMainWindow::eventFilter(obj, event);
    if (event->type() != QEvent::KeyPress)
        return QMainWindow::eventFilter(obj, event);
    auto *key = static_cast<QKeyEvent *>(event);
    const int k = key->key();
    const auto mods = key->modifiers();
    if (!mods && k == Qt::Key_Escape) {
        if (obj == table_)
            focusSearch();
        else
            close();
        return true;
    }
    if ((k == Qt::Key_F3 && !mods) || (k == Qt::Key_D && mods == Qt::AltModifier)) {
        focusSearch();
        return true;
    }
    if (obj == edit_) {
        if (!mods && (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Down)) {
            activateFirst();
            return true;
        }
        if (!mods && k == Qt::Key_Escape) {
            showMinimized();
            return true;
        }
    } else if (obj == table_) {
        if (k == Qt::Key_Escape) {
            edit_->setFocus();
            return true;
        }
        if (k == Qt::Key_Return || k == Qt::Key_Enter) {
            execute(mods == Qt::ControlModifier ? Action::Reveal
                    : mods == Qt::AltModifier   ? Action::Properties
                                                : Action::Open);
            return true;
        }
        if (k == Qt::Key_C &&
            (mods == Qt::ControlModifier || mods == (Qt::ControlModifier | Qt::ShiftModifier))) {
            execute(mods == Qt::ControlModifier ? Action::Copy : Action::CopyPath);
            return true;
        }
        if (k == Qt::Key_Menu || (k == Qt::Key_F10 && mods == Qt::ShiftModifier)) {
            contextMenu(table_->visualRect(table_->currentIndex()).center());
            return true;
        }
    }
    return QMainWindow::eventFilter(obj, event);
}
void MainWindow::setAppearance(const QString &mode) {
    const bool dark = mode == "dark" ||
                      (mode == "system" && systemPalette_.color(QPalette::Window).lightness() < 128);
    // Qt 5.11 restores the previous stylesheet's saved palettes during unpolish.
    // Complete that step before installing the next palette.
    if (!styleSheet().isEmpty())
        setStyleSheet({});
    searchGlyph_->setIcon(searchIcon(dark));
    clearGlyph_->setIcon(clearIcon(dark));
    model_->setDark(dark);
    auto p = systemPalette_;
    const QColor paper(dark ? "#222329" : "#ffffff"), bar(dark ? "#292a30" : "#f6f7f9"),
        ink(dark ? "#f1f2f7" : "#1d2230"), accent(dark ? "#9cb1ff" : "#3153c9");
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(role, ink);
    p.setColor(QPalette::Window, bar);
    p.setColor(QPalette::Button, bar);
    p.setColor(QPalette::Base, paper);
    p.setColor(QPalette::AlternateBase, bar);
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::Midlight, dark ? QColor("#383a43") : QColor("#e8eaf0"));
    p.setColor(QPalette::Highlight, dark ? QColor("#2e3755") : QColor("#eaf0ff"));
    p.setColor(QPalette::HighlightedText, dark ? QColor("#c7d1ff") : QColor("#233e9e"));
    appliedPalette_ = p;
    if (qApp->palette() != p)
        qApp->setPalette(p);
    setPalette(p);
    table_->setPalette(p);
    setStyleSheet(
        QStringLiteral(
            "QLabel,QMenuBar,QMenu,QToolButton#scopeStatus,QComboBox,QLineEdit {color:%6;} "
            "QMenu,QComboBox QAbstractItemView{background:%2;color:%6;selection-background-color:%7;"
            "selection-color:%8;} QMenu::item:selected{background:%7;color:%8;} "
            "QLineEdit#searchEdit {color:%6;border:1px solid %1;border-radius:6px;padding:2px "
            "7px;background:%2;} QLineEdit#searchEdit:focus {border:2px solid %3;padding:1px 6px;} "
            "QMenuBar{background:%4;border-bottom:1px solid %1;} "
            "QMenuBar::item{padding:2px 7px;background:transparent;} "
            "QMenuBar::item:selected{background:%2;} "
            "QComboBox{background:%4;border:1px solid %1;border-radius:6px;padding-left:9px;} "
            "QComboBox:focus{border:1px solid %3;} QTableView{border:0;} "
            "QHeaderView::section{background:%4;color:%5;border:0;border-bottom:1px solid %1;"
            "border-right:1px solid %1;padding:3px 5px;} "
            "QStatusBar{border-top:1px solid %1;} QStatusBar::item{border:0;} "
            "QLabel#feedback{color:%5;}")
            .arg(dark ? "#484a57" : "#d5d9e1", paper.name(), accent.name(), bar.name(),
                 dark ? "#c1c6d6" : "#48556f", ink.name(), p.color(QPalette::Highlight).name(),
                 p.color(QPalette::HighlightedText).name()));
}
void MainWindow::resizeEvent(QResizeEvent *e) {
    QMainWindow::resizeEvent(e);
    status();
}
} // namespace sf
