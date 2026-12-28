#include "ui/mainwindow.h"
#include "ui/icons.h"
#include "core/scopeconfig.h"
#include "core/scanpacer.h"
#include "ui/resultheader.h"
#include "ui/resultview.h"
#include "ui/dialogs.h"
#include <QDrag>
#include <QElapsedTimer>
#include <QSocketNotifier>
#include <QFrame>
#include <QProgressBar>
#include <QProgressDialog>
#include <QMutex>
#include <QWaitCondition>
#include <QStyle>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDBusConnection>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QHeaderView>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QScopedValueRollback>
#include <QStatusBar>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <numeric>

namespace sf {
// The status bar samples the current task, so a cancelled worker can't queue
// updates that would overwrite a newer search.
struct QueryProgress {
    QElapsedTimer started;
    QMutex mutex;
    std::optional<SearchPhase> phase;
    int processed = 0, total = 0;
};
struct ScanGate {
    std::atomic_bool stop{false}, paused{false}, hidden{false}, interaction{false};
    QMutex mutex;
    QWaitCondition resume;
    ScanPhase phase = ScanPhase::Reading;
    int scanned = 0;
    QString directory;
    // Only owned path bytes and parent identities cross the worker boundary. The
    // append-only spelling buffers are not safe to share until the scan finishes.
    std::atomic<quint64> wanted{0};
    Search query;
    quint64 sampling = 0;
    int offset = 0;
    QElapsedTimer lastBatch;
    void request(const Search &spec, quint64 seq) {
        QMutexLocker lock(&mutex);
        query = spec;
        wanted.store(seq);
    }
    CacheHints sample(const Catalog &scan, quint64 seq) {
        if (sampling != seq) {
            sampling = seq;
            offset = 0;
            lastBatch.invalidate();
        }
        // One initial page promptly, then coalesce progress between paints.
        if (offset == scan.entries.size() || (lastBatch.isValid() && lastBatch.elapsed() < 150))
            return {};
        Search spec;
        {
            QMutexLocker lock(&mutex);
            spec = query;
        }
        const auto cancelled = [&] { return stop.load() || wanted.load() != seq; };
        CacheHints hints;
        // Bound work per checkpoint even for a late query on a large tree.
        const int begin = offset;
        const int end = qMin(scan.entries.size(), offset + (lastBatch.isValid() ? 32768 : 8192));
        Catalog chunk;
        chunk.entries.building().reserve(end - offset);
        while (offset < end)
            chunk.entries.building().append(scan.entries[offset++]);
        const auto result = search(chunk, spec, cancelled);
        if (cancelled() || !result.error.isEmpty())
            return {};
        if (result.rows.isEmpty())
            return {};
        const bool firstPage = !lastBatch.isValid() && result.rows.size() > 256;
        int count = 0;
        for (int row : result.rows) {
            const auto &entry = chunk.entries[row];
            auto path = entry.rawParent();
            hints.names[path].append(entry.rawName());
            while (!hints.directories.contains(path)) {
                if (scan.rootIds.contains(path)) {
                    hints.directories.insert(path, scan.rootIds.value(path));
                    break;
                }
                if (!scan.directories.contains(path) || path == "/")
                    break;
                hints.directories.insert(path, scan.directories.value(path));
                path.truncate(qMax(1, path.lastIndexOf('/')));
            }
            if (firstPage && ++count == 256)
                break;
        }
        // The first page is in query order, not traversal order. Revisit this
        // chunk once so no matches outside that page are lost.
        if (firstPage)
            offset = begin;
        lastBatch.start();
        return hints;
    }
    bool checkpoint() {
        if (paused.load()) {
            QMutexLocker lock(&mutex);
            while (paused.load() && !stop.load())
                resume.wait(&mutex);
        }
        return stop.load();
    }
    void setPaused(bool value) {
        QMutexLocker lock(&mutex);
        paused.store(value);
        if (!value)
            resume.wakeAll();
    }
    void cancel() {
        stop.store(true);
        setPaused(false);
    }
};
namespace {
QString shownRoot(const Scope &s) {
    QStringList names;
    for (const auto &path : s.paths())
        names.append(displayPath(path));
    return names.join('\n');
}
QVariantList storedPaths(const QVector<QByteArray> &paths) {
    QVariantList list;
    for (const auto &p : paths)
        list.append(p);
    return list;
}
bool changedDirectory(const FileChanges &changes, const Snapshot &snapshot) {
    if (!snapshot)
        return false;
    for (const auto &root : snapshot->rootIds.keys())
        if (underChangedTree(root, changes.subtrees))
            return true;
    for (const auto &path : changes.subtrees)
        if (snapshot->directories.contains(path) || snapshot->rootIds.contains(path))
            return true;
    return false;
}
bool affectsPreview(const FileChanges &changes, const Snapshot &view, const QVector<int> &rows,
                    const Search &order) {
    if (changes.rebuild || changedDirectory(changes, view))
        return true;
    // Cache verification also checks siblings. Only matching files belong
    // to the visible result. Directories and ancestors are checked above.
    for (const auto &path : changes.paths) {
        const int id = view->entries.indexOfPath(path);
        if (id < 0)
            continue;
        const auto before = [&](int a, int b) {
            return resultBefore(view->entries[a], view->entries[b], order);
        };
        if (rows.size() == view->entries.size() || std::binary_search(rows.begin(), rows.end(), id, before))
            return true;
    }
    return false;
}
QIcon statusDot(const QColor &color) {
    QPixmap pix(20, 20);
    pix.setDevicePixelRatio(2);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(QRectF(1.5, 1.5, 7, 7));
    p.end();
    return QIcon(pix);
}
} // namespace
MainWindow::MainWindow(Scope initial, QWidget *parent, std::function<QDateTime()> clock)
    : QMainWindow(parent),
      settings_(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind"),
      prefs_(Preferences::read(settings_)), scope_(std::move(initial)), clock_(std::move(clock)),
      systemPalette_(qApp->palette()) {
    setWindowTitle(QStringLiteral("SlothFind · 树懒查找"));
    QIcon logo(":/slothfind.png");
    for (int size : {16, 20, 24, 32, 48})
        logo.addFile(QString(":/slothfind-%1.png").arg(size));
    setWindowIcon(logo);
    resize(960, 485);
    setMinimumSize(480, 300);
    spec_.caseSensitive = prefs_.matchCase;
    spec_.matchPath = prefs_.matchPath;
    spec_.order = Order(prefs_.order);
    spec_.descending = prefs_.order >= int(Order::Size);
    visibleField_ = spec_.order;
    visibleDescending_ = spec_.descending;
    if (prefs_.geometry)
        restoreGeometry(settings_.value("windowGeometry").toByteArray());
    auto *body = new QWidget(this);
    body->setObjectName("searchBody");
    auto *v = new QVBoxLayout(body);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(12, 2, 12, 7);
    bar->setSpacing(8);
    searchFrame_ = new QFrame;
    searchFrame_->setObjectName("searchFrame");
    auto *field = new QHBoxLayout(searchFrame_);
    field->setSpacing(2);
    field->setContentsMargins(4, 0, 5, 0);
    edit_ = new QLineEdit;
    edit_->setObjectName("searchEdit");
    edit_->setPlaceholderText(QStringLiteral("搜索文件或文件夹"));
    edit_->setAccessibleName("搜索文件或文件夹");
    auto queryFont = edit_->font();
    if (queryFont.pointSizeF() > 0)
        queryFont.setPointSizeF(queryFont.pointSizeF() + 1);
    else if (queryFont.pixelSize() > 0)
        queryFont.setPixelSize(queryFont.pixelSize() + 1);
    edit_->setFont(queryFont);
    edit_->setMinimumHeight(24);
    field->addWidget(edit_, 1);
    caseButton_ = new QToolButton;
    pathButton_ = new QToolButton;
    for (auto *button : {caseButton_, pathButton_}) {
        button->setFixedSize(qMax(30, button->fontMetrics().horizontalAdvance("Aa") + 10),
                             qMax(24, button->fontMetrics().height() + 4));
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::NoFocus);
        field->addWidget(button);
    }
    searchGlyph_ = edit_->addAction(searchIcon(false), QLineEdit::LeadingPosition);
    connect(searchGlyph_, &QAction::triggered, this, &MainWindow::focusSearch);
    clearButton_ = new QToolButton;
    clearButton_->setObjectName("clearSearch");
    clearButton_->setAutoRaise(true);
    clearButton_->setFocusPolicy(Qt::NoFocus);
    clearButton_->setAccessibleName("清空查询");
    clearButton_->setToolTip("清空查询");
    clearButton_->setIconSize(QSize(17, 17));
    clearButton_->setFixedSize(24, 24);
    clearButton_->hide();
    field->insertWidget(1, clearButton_);
    auto *separator = new QFrame;
    separator->setObjectName("searchDivider");
    separator->setFixedSize(1, 14);
    field->insertWidget(2, separator, 0, Qt::AlignVCenter);
    connect(clearButton_, &QToolButton::clicked, this, [this] {
        edit_->clear();
        focusSearch();
    });
    type_ = new QComboBox;
    type_->setObjectName("typeCombo");
    type_->setAccessibleName("文件类型");
    type_->setIconSize(QSize(16, 16));
    type_->setMinimumWidth(qMax(124, type_->fontMetrics().horizontalAdvance("全部类型") + 64));
    type_->addItems({"全部类型", "文件", "文件夹", "文档", "图片", "音频", "视频", "压缩包"});
    const int fieldHeight = qMax(36, edit_->fontMetrics().height() + 11);
    searchFrame_->setFixedHeight(fieldHeight);
    type_->setFixedHeight(fieldHeight);
    bar->addWidget(searchFrame_, 1);
    bar->addWidget(type_);
    v->addLayout(bar);
    table_ = new ResultView;
    table_->setObjectName("resultView");
    table_->setAccessibleName("搜索结果");
    model_ = new ResultModel(table_);
    table_->setModel(model_);
    connect(table_, &ResultView::dragFilesRequested, this, [this](int row, bool includeSelection) {
        const int id = model_->entryIndex(row);
        if (id < 0)
            return;
        if (includeSelection)
            execute(Action::Drag);
        else
            execute(Action::Drag, {id});
    });
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setIconSize(QSize(16, 16));
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table_->verticalHeader()->setMinimumSectionSize(18);
    table_->verticalHeader()->setDefaultSectionSize(qMax(23, table_->fontMetrics().height() + 2));
    table_->verticalHeader()->hide();
    auto *head = new ResultHeader(settings_.value("resultColumnWidths").toMap(), table_);
    table_->setHorizontalHeader(head);
    head->restoreOrder(settings_.value("resultColumnOrder").toStringList());
    table_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    const auto saveColumns = [this](const QString &key, const auto &value) {
        if (value.isEmpty())
            settings_.remove(key);
        else
            settings_.setValue(key, value);
        settings_.sync();
        if (settings_.status() != QSettings::NoError)
            statusBar()->showMessage("无法保存列设置，请检查用户配置目录的写入权限。", 8000);
    };
    connect(head, &ResultHeader::widthsEdited, this, [saveColumns](const QVariantMap &widths) {
        saveColumns("resultColumnWidths", widths);
    });
    connect(head, &ResultHeader::orderEdited, this, [saveColumns](const QStringList &order) {
        saveColumns("resultColumnOrder", order);
    });
    head->setFixedHeight(qMax(26, head->fontMetrics().height() + 6));
    head->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    head->setSectionsClickable(true);
    head->setHighlightSections(false);
    // The model labels direction explicitly across Qt 5 platform styles.
    head->setSortIndicatorShown(false);
    head->setSortIndicator(prefs_.order, spec_.descending ? Qt::DescendingOrder : Qt::AscendingOrder);
    model_->showSort(prefs_.order, spec_.descending);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    v->addWidget(table_);
    auto *overlay = new QVBoxLayout(table_->viewport());
    overlay->setContentsMargins(6, 2, 6, 2);
    overlay->addStretch();
    emptyState_ = new QFrame;
    emptyState_->setObjectName("emptyState");
    auto *state = new QVBoxLayout(emptyState_);
    state->setContentsMargins(0, 0, 0, 0);
    state->setSpacing(9);
    stateIcon_ = new QLabel;
    stateIcon_->setObjectName("stateIcon");
    state->addWidget(stateIcon_, 0, Qt::AlignHCenter);
    stateTitle_ = plainLabel("", "stateTitle");
    auto titleFont = stateTitle_->font();
    if (titleFont.pointSizeF() > 0)
        titleFont.setPointSizeF(titleFont.pointSizeF() + 3);
    titleFont.setWeight(QFont::Medium);
    stateTitle_->setFont(titleFont);
    stateTitle_->setAlignment(Qt::AlignCenter);
    state->addWidget(stateTitle_);
    stateDetail_ = plainLabel("", "secondary");
    stateDetail_->setAlignment(Qt::AlignCenter);
    state->addWidget(stateDetail_);
    quickSearches_ = new QWidget;
    quickSearches_->setObjectName("quickSearches");
    auto *examples = new QHBoxLayout(quickSearches_);
    examples->setContentsMargins(0, 4, 0, 0);
    examples->setSpacing(8);
    const auto example = [this, examples](const char *name, const QString &label, const QString &query) {
        auto *button = new QPushButton(label);
        button->setObjectName(name);
        button->setAutoDefault(false);
        button->setIconSize(QSize(16, 16));
        button->setToolTip(query);
        examples->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, button, query] {
            // Use the same parser and live results as a typed query.
            edit_->setText(button == findAll_ && spec_.matchPath ? QStringLiteral("wfn:*") : query);
            focusSearch();
        });
        return button;
    };
    findToday_ = example("findToday", "今天修改", "dm:today");
    findPdf_ = example("findPdf", "PDF 文档", "ext:pdf");
    findAll_ = example("findAll", "查看全部", "*");
    findAll_->setToolTip(spec_.matchPath ? "wfn:*" : "*");
    state->addWidget(quickSearches_, 0, Qt::AlignHCenter);
    stateAction_ = new QPushButton;
    stateAction_->setObjectName("stateAction");
    state->addWidget(stateAction_, 0, Qt::AlignHCenter);
    overlay->addWidget(emptyState_);
    overlay->addStretch();
    emptyState_->hide();
    connect(stateAction_, &QPushButton::clicked, this, [this] {
        if (paused_)
            toggleScanPause();
        else if (scope_.root.isEmpty())
            chooseRoot();
        else if (!error_.isEmpty()) {
            edit_->setFocus();
            edit_->setCursorPosition(edit_->text().size());
        } else if (!snapshot_ || !snapshot_->available || snapshot_->skipped || !snapshot_->watchError.isEmpty())
            showCoverage();
        else {
            edit_->clear();
            type_->setCurrentIndex(0);
            focusSearch();
        }
    });
    banner_ = new QFrame;
    banner_->setObjectName("feedbackBar");
    auto *bannerRow = new QHBoxLayout(banner_);
    bannerRow->setContentsMargins(10, 4, 8, 4);
    bannerRow->setSpacing(8);
    setCentralWidget(body);
    count_ = new QLabel;
    count_->setObjectName("resultCount");
    message_ = new QLabel;
    message_->setObjectName("feedback");
    message_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    message_->setTextFormat(Qt::PlainText);
    message_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    bannerRow->addWidget(message_, 1);
    retryReveal_ = new QPushButton("重试定位");
    retryReveal_->setFocusPolicy(Qt::NoFocus);
    retryReveal_->hide();
    bannerRow->addWidget(retryReveal_);
    connect(retryReveal_, &QPushButton::clicked, this, [this] {
        if (retrySeq_ == actionSeq_)
            execute(Action::Reveal);
    });
    auto *dismiss = new QToolButton;
    dismiss->setText("×");
    dismiss->setAccessibleName("关闭操作提示");
    dismiss->setAutoRaise(true);
    dismiss->setFocusPolicy(Qt::NoFocus);
    bannerRow->addWidget(dismiss);
    v->addWidget(banner_);
    banner_->hide();
    feedbackTimer_.setSingleShot(true);
    connect(dismiss, &QToolButton::clicked, banner_, &QWidget::hide);
    connect(&feedbackTimer_, &QTimer::timeout, banner_, &QWidget::hide);
    keyHints_ = new QWidget;
    keyHints_->setObjectName("keyHints");
    auto *hints = new QHBoxLayout(keyHints_);
    hints->setAlignment(Qt::AlignCenter);
    hints->setContentsMargins(0, 0, 0, 0);
    hints->setSpacing(16);
    for (const auto &entry : QVector<QPair<QString, QString>>{
             {"Enter", "打开"}, {"Ctrl+Enter", "定位"}, {"Ctrl+C", "复制"}}) {
        auto *group = new QWidget;
        auto *pair = new QHBoxLayout(group);
        pair->setContentsMargins(0, 0, 0, 0);
        pair->setSpacing(6);
        auto *key = plainLabel(entry.first, "keycap");
        key->setWordWrap(false);
        pair->addWidget(key);
        auto *caption = plainLabel(entry.second, "secondary");
        caption->setWordWrap(false);
        pair->addWidget(caption);
        hints->addWidget(group);
        if (entry.first == "Ctrl+C")
            copyHint_ = group;
    }
    coverage_ = new QToolButton;
    coverage_->setObjectName("scopeStatus");
    coverage_->setAutoRaise(true);
    coverage_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    statusBar()->setSizeGripEnabled(false);
    shortcutNotice_ = new QToolButton;
    shortcutNotice_->setText("快捷键未启用");
    shortcutNotice_->setAutoRaise(true);
    shortcutNotice_->hide();
    connect(shortcutNotice_, &QToolButton::clicked, this, &MainWindow::shortcutSettingsRequested);
    statusBar()->setMinimumHeight(28);
    statusBar()->setContentsMargins(9, 0, 7, 0);
    statusBar()->addWidget(count_);
    scanLine_ = new QProgressBar;
    scanLine_->setObjectName("scanLine");
    scanLine_->setRange(0, 0);
    scanLine_->setTextVisible(false);
    scanLine_->setFixedSize(104, 6);
    scanLine_->hide();
    statusBar()->addWidget(scanLine_);
    progressText_ = new QLabel;
    progressText_->setObjectName("progressText");
    progressText_->setTextFormat(Qt::PlainText);
    progressText_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    progressText_->hide();
    statusBar()->addWidget(progressText_, 1);
    progressTimer_.setTimerType(Qt::PreciseTimer);
    progressTimer_.setInterval(200);
    connect(&progressTimer_, &QTimer::timeout, this, &MainWindow::updateProgress);
    statusBar()->addWidget(keyHints_, 1);
    statusBar()->addPermanentWidget(shortcutNotice_);
    shortcutNotice_->hide();
    statusBar()->addPermanentWidget(coverage_);
    connect(coverage_, &QToolButton::clicked, this, [this] { showCoverage(); });
    connect(edit_, &QLineEdit::textChanged, this, [this](const QString &text) {
        clearButton_->setVisible(!text.isEmpty());
        spec_.text = text;
        relativeDate_ = false;
        if (text.contains("today", Qt::CaseInsensitive)) {
            const auto parsed = search(Catalog{}, spec_);
            relativeDate_ = parsed.relativeDate && parsed.error.isEmpty();
        }
        spec_.today = clock_().date();
        checkDay();
        requestQuery();
    });
    connect(type_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
        spec_.type = Type(i);
        updateStyleFlag(type_, "filtered", spec_.type != Type::All);
        requestQuery();
    });
    const auto sortColumn = [this, head](int i) {
        spec_.descending = spec_.order == Order(i) ? !spec_.descending : (i >= int(Order::Size));
        spec_.order = Order(i);
        head->setSortIndicator(i, spec_.descending ? Qt::DescendingOrder : Qt::AscendingOrder);
        model_->showSort(i, spec_.descending);
        requestQuery(true);
    };
    connect(head, &QHeaderView::sectionClicked, this, sortColumn);
    // Qt delivers a fast second click on a label as sectionDoubleClicked. Divider gestures are separate.
    connect(head, &QHeaderView::sectionDoubleClicked, this, sortColumn);
    connect(table_, &QTableView::doubleClicked, this, [this] { execute(Action::Open); });
    connect(table_, &QWidget::customContextMenuRequested, this, &MainWindow::contextMenu);
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        approvedDrag_.reset();
        if (!restoringSelection_)
            invalidateAction();
        status();
    });
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] { ++clipboardSeq_; });
    connect(&scanWorker_, &QFutureWatcher<Snapshot>::finished, this, &MainWindow::scanFinished);
    connect(&queryWorker_, &QFutureWatcherBase::finished, this, &MainWindow::queryFinished);
    previewTimer_.setSingleShot(true);
    previewTimer_.setInterval(35);
    connect(&previewTimer_, &QTimer::timeout, this, [this] { launchPreview(); });
    // A partial catalog cannot prove a miss. Keep its guarded rows only for
    // the first lookup, never for the entire duration of a slow disk scan.
    previewExpiry_.setSingleShot(true);
    previewExpiry_.setInterval(220);
    connect(&previewExpiry_, &QTimer::timeout, this, [this] {
        if (inputPending_ && previewGuard_) {
            releasePreviewGuard();
            snapshot_.reset();
            model_->replace({}, {});
            status();
        }
    });
    connect(&previewWorker_, &QFutureWatcher<std::shared_ptr<StartupPreview>>::finished, this, &MainWindow::previewFinished);
    connect(&cacheWriter_, &CacheWriter::opened, this,
            [this](quint64 epoch, bool usable, bool rotational, const QString &error) {
        if (epoch != scanSeq_)
            return;
        const bool changed = hasCache_ != usable || (!error.isEmpty() && cacheError_ != error);
        hasCache_ = usable;
        rotationalCache_ = rotational;
        // Reopening a failed cache doesn't prove writes work yet. Wait for saved().
        if (!error.isEmpty())
            cacheError_ = error;
        if (usable && scanning() && isVisible() && hasSearch() && !previewGuard_ && !previewRunning_) {
            // The cache takes over the first lookup. A miss must restart from
            // the beginning, even if the scanner already queued some hits.
            cancelPreviewRequest();
            previewTimer_.start(35);
        }
        if (changed)
            status();
    });
    connect(&cacheWriter_, &CacheWriter::saved, this, [this](quint64 epoch, const QString &error) {
        if (epoch != scanSeq_ || cacheError_ == error)
            return;
        cacheError_ = error;
        status();
    });
    changeTimer_.setSingleShot(true);
    changeTimer_.setInterval(35);
    connect(&changeTimer_, &QTimer::timeout, this, [this] {
        if (!changes_.empty() && index_ && !scanRunning_)
            launchScan(true);
    });
    retryTimer_.setParent(this);
    retryTimer_.setObjectName("coverageRetry");
    retryTimer_.setSingleShot(true);
    connect(&retryTimer_, &QTimer::timeout, this, [this] {
        if (scanRunning_ || !snapshot_ || !index_)
            return; // listenForChanges will re-arm after the outstanding batch.
        if (!snapshot_->watchError.isEmpty() || snapshot_->skipped) {
            retryDelay_ = qMin(300000, retryDelay_ * 2);
            changes_.retry = true;
            launchScan(true);
        }
    });
    midnight_.setSingleShot(true);
    midnight_.setTimerType(Qt::PreciseTimer);
    connect(&midnight_, &QTimer::timeout, this, &MainWindow::checkDay);
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive)
            checkDay();
    });
    QDBusConnection::systemBus().connect("org.freedesktop.login1", "/org/freedesktop/login1",
        "org.freedesktop.login1.Manager", "PrepareForSleep", this, SLOT(sleepChanged(bool)));
    queryTimer_.setInterval(prefs_.delay);
    queryTimer_.setSingleShot(true);
    connect(&queryTimer_, &QTimer::timeout, this, &MainWindow::launchQuery);
    edit_->installEventFilter(this);
    table_->installEventFilter(this);
    table_->viewport()->installEventFilter(this);
    makeMenus();
    connect(qApp, &QGuiApplication::paletteChanged, this, [this](const QPalette &palette) {
        if (palette != appliedPalette_) {
            systemPalette_ = palette;
            setAppearance(settings_.value("appearance", "system").toString());
        }
    });
    setAppearance(settings_.value("appearance", "system").toString());
    status();
    if (scope_.root.isEmpty()) {
        scope_.root = settings_.value("root").toByteArray();
        scope_.extraRoots = readPaths(settings_.value("extraRoots"));
    }
    applySavedExclusions(scope_, settings_);
    if (!scope_.root.isEmpty())
        QTimer::singleShot(0, this, &MainWindow::beginScan);
    else
        cacheWriter_.setScope(scanSeq_, scope_);
}
MainWindow::~MainWindow() {
    invalidateAction();
    stopPreview();
    disconnectWatcher();
    saveGeometryIfEnabled();
    if (scanGate_)
        scanGate_->cancel();
    if (queryStop_)
        queryStop_->store(true);
    scanWorker_.waitForFinished();
    queryWorker_.waitForFinished();
    previewWorker_.waitForFinished();
}
void MainWindow::makeMenus() {
    // A platform menu style may offset the native corner widgets relative to
    // its actions. Give all three parts the same layout centre instead.
    auto *strip = new QFrame;
    strip->setObjectName("menuStrip");
    auto *row = new QHBoxLayout(strip);
    row->setContentsMargins(12, 3, 9, 3);
    row->setSpacing(6);
    auto *mark = new QLabel;
    mark->setObjectName("brandIcon");
    mark->setPixmap(windowIcon().pixmap(20, 20));
    auto *name = new QLabel("SlothFind");
    name->setObjectName("brandName");
    auto font = name->font();
    font.setBold(true);
    name->setFont(font);
    row->addWidget(mark, 0, Qt::AlignVCenter);
    row->addWidget(name, 0, Qt::AlignVCenter);
    row->addSpacing(6);
    auto *divider = new QFrame;
    divider->setObjectName("menuDivider");
    divider->setFixedSize(1, 14);
    row->addWidget(divider, 0, Qt::AlignVCenter);
    auto *menus = new QMenuBar;
    menus->setNativeMenuBar(false);
    row->addWidget(menus, 1, Qt::AlignVCenter);
    settingsButton_ = new QToolButton;
    settingsButton_->setObjectName("settingsButton");
    settingsButton_->setToolTip("选项（Ctrl+P）");
    settingsButton_->setAccessibleName("选项");
    settingsButton_->setAutoRaise(true);
    settingsButton_->setFixedSize(28, 26);
    settingsButton_->setIconSize(QSize(18, 18));
    row->addWidget(settingsButton_, 0, Qt::AlignVCenter);
    setMenuWidget(strip);
    connect(settingsButton_, &QToolButton::clicked, this,
            [this] { emit optionsRequested(OptionsDialog::General); });
    auto *file = menus->addMenu("文件");
    file->addAction("选择查找目录…", this, &MainWindow::chooseRoot, QKeySequence("Ctrl+O"));
    auto *open = file->addAction("打开\tEnter", this, [this] { execute(Action::Open); });
    auto *reveal = file->addAction("在父目录中定位\tCtrl+Enter", this, [this] { execute(Action::Reveal); });
    file->addSeparator();
    file->addAction("隐藏窗口", this, &QWidget::hide, QKeySequence("Ctrl+W"));
    file->addAction("退出 SlothFind", this, &MainWindow::quitRequested, QKeySequence::Quit);
    auto *edit = menus->addMenu("编辑");
    auto *copy = edit->addAction("复制文件\tCtrl+C", this, [this] { execute(Action::Copy); });
    auto *paths = edit->addAction("复制绝对路径\tCtrl+Shift+C", this, [this] { execute(Action::CopyPath); });
    auto *all = edit->addAction("全选结果\tCtrl+A", table_, &QTableView::selectAll);
    // These are shortcut hints only. The search field keeps its own copy
    // and select-all bindings when it has focus.
    const auto updateActions = [this, open, reveal, copy, paths, all] {
        const bool ready = !inputPending_ && model_->rowCount() &&
                           (model_->shows(snapshot_) || refreshRows_);
        const bool selected = ready && table_->selectionModel()->hasSelection();
        for (auto *action : {open, reveal, copy, paths})
            action->setEnabled(selected);
        all->setEnabled(ready);
    };
    connect(file, &QMenu::aboutToShow, this, updateActions);
    connect(edit, &QMenu::aboutToShow, this, updateActions);
    historyMenu_ = edit->addMenu("最近查询");
    historyMenu_->menuAction()->setVisible(prefs_.history);
    connect(historyMenu_, &QMenu::aboutToShow, this, [this] {
        historyMenu_->clear();
        for (const auto &text : recentQueries(settings_)) {
            // QMenu treats tabs as shortcut separators and '&' as a mnemonic.
            // Only shorten the label; choosing it restores the original text.
            const auto label = historyMenu_->fontMetrics().elidedText(text.simplified(), Qt::ElideMiddle, 420);
            auto *a = historyMenu_->addAction(QString(label).replace('&', "&&"));
            connect(a, &QAction::triggered, this, [this, text] {
                edit_->setText(text);
                focusSearch();
            });
        }
        if (historyMenu_->isEmpty())
            historyMenu_->addAction("暂无记录")->setEnabled(false);
    });
    auto *view = menus->addMenu("查看");
    view->addAction("聚焦搜索框", this, &MainWindow::focusSearch, QKeySequence::Find);
    auto *matchCase = caseAction_ = view->addAction("区分大小写");
    matchCase->setCheckable(true);
    matchCase->setShortcut(QKeySequence("Ctrl+I"));
    connect(matchCase, &QAction::toggled, this, [this](bool b) {
        spec_.caseSensitive = b;
        requestQuery();
    });
    auto *matchPath = pathAction_ = view->addAction("匹配完整路径");
    matchPath->setCheckable(true);
    matchPath->setShortcut(QKeySequence("Ctrl+U"));
    connect(matchPath, &QAction::toggled, this, [this](bool b) {
        spec_.matchPath = b;
        findAll_->setToolTip(b ? "wfn:*" : "*");
        requestQuery();
    });
    matchCase->setIconText("Aa");
    matchPath->setIconText("/");
    caseButton_->setDefaultAction(matchCase);
    caseButton_->setText("Aa");
    caseButton_->setAccessibleName("区分大小写");
    caseButton_->setToolTip("区分大小写（Ctrl+I）");
    pathButton_->setDefaultAction(matchPath);
    pathButton_->setIconSize(QSize(17, 17));
    matchPath->setIconVisibleInMenu(false);
    pathButton_->setAccessibleName("匹配完整路径");
    pathButton_->setToolTip("匹配完整路径（Ctrl+U）");
    caseButton_->setObjectName("caseButton");
    pathButton_->setObjectName("pathButton");
    matchCase->setChecked(prefs_.matchCase);
    matchPath->setChecked(prefs_.matchPath);
    auto *appearance = view->addMenu("外观");
    auto *group = new QActionGroup(appearance);
    const QStringList modes = {"system", "light", "dark"}, labels = {"跟随系统", "浅色", "深色"};
    for (int i = 0; i < modes.size(); ++i) {
        auto *a = appearance->addAction(labels[i]);
        a->setCheckable(true);
        a->setData(modes[i]);
        a->setObjectName("themeAction");
        group->addAction(a);
        auto mode = modes[i];
        a->setChecked(settings_.value("appearance", "system").toString() == mode);
        connect(a, &QAction::triggered, this, [this, mode] {
            prefs_.appearance = mode;
            settings_.setValue("appearance", mode);
            setAppearance(mode);
        });
    }
    auto *tools = menus->addMenu("工具");
    tools->addAction(
        "选项…", this, [this] { emit optionsRequested(OptionsDialog::General); },
        QKeySequence("Ctrl+P"));
    tools->addAction("快捷键与后台…", this, &MainWindow::shortcutSettingsRequested);
    tools->addAction("重新校验目录", this, &MainWindow::beginScan, QKeySequence(Qt::Key_F5));
    tools->addAction("查看覆盖范围", this, &MainWindow::showCoverage);
    auto *help = menus->addMenu("帮助");
    help->addAction(
        "查询语法速查", this, [this] { syntaxDialog(this); }, QKeySequence(Qt::Key_F1));
    help->addAction("关于 SlothFind", this, [this] { aboutDialog(this); });
}
void MainWindow::focusSearch() {
    edit_->setFocus();
    edit_->selectAll();
}
void MainWindow::presentSearch() {
    firstAction_ = FirstAction::None;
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
    if (scope.root.isEmpty()) {
        scope.root = scope_.root;
        scope.extraRoots = scope_.extraRoots;
    }
    applySavedExclusions(scope, settings_);
    if (scope.paths() == scope_.paths() && scope.excludes == scope_.excludes &&
        scope.skipHiddenRoots == scope_.skipHiddenRoots &&
        scope.disabledDefaultExclusions == scope_.disabledDefaultExclusions)
        return;
    scope_ = std::move(scope);
    rescope();
}
void MainWindow::setShortcutNotice(const QString &reason) {
    shortcutNotice_->setToolTip(reason);
    shortcutNotice_->setAccessibleName("快捷键未启用");
    shortcutNotice_->setVisible(!reason.isEmpty());
    status();
}
void MainWindow::sleepChanged(bool sleeping) {
    if (!sleeping)
        checkDay();
}
void MainWindow::checkDay() {
    midnight_.stop();
    if (!relativeDate_ || !isVisible())
        return;
    const auto now = clock_();
    const QDateTime tomorrow(now.date().addDays(1), QTime(0, 0), Qt::LocalTime);
    // Some local calendars skip midnight at the DST transition.
    midnight_.start(tomorrow.isValid() ? qMax(1, int(now.msecsTo(tomorrow))) : 60000);
    if (spec_.today != now.date()) {
        spec_.today = now.date();
        requestQuery();
    }
}
void MainWindow::showEvent(QShowEvent *event) {
    fitDesktop(this);
    QMainWindow::showEvent(event);
    if (scanGate_)
        scanGate_->hidden.store(isMinimized());
    shown_ = true;
    checkDay();
    status();
    if (!askedRoot_ && scope_.root.isEmpty()) {
        askedRoot_ = true;
        QTimer::singleShot(0, this, [this] {
            if (!isVisible())
                askedRoot_ = false;
            else if (scope_.root.isEmpty())
                chooseRoot();
        });
    }
    if (scanning() && hasSearch())
        previewTimer_.start();
    else if (pending_ && snapshot_)
        queryTimer_.start();
    edit_->setFocus();
}
void MainWindow::hideEvent(QHideEvent *event) {
    approvedDrag_.reset();
    if (scanGate_)
        scanGate_->hidden.store(true);
    midnight_.stop();
    firstAction_ = FirstAction::None;
    // Keep the displayed order and selection, drop the spare permutation while in the tray.
    previousOrder_.reset();
    visibleGroups_ = {};
    if (scanning()) {
        if (previewGuard_)
            clearIndexView();
        stopPreview();
    }
    saveGeometryIfEnabled();
    QMainWindow::hideEvent(event);
    feedbackTimer_.stop();
    banner_->hide();
    progressTimer_.stop();
    progressText_->hide();
    scanLine_->hide();
    if (queryRunning_ || queryTimer_.isActive()) {
        ++querySeq_;
        if (queryStop_)
            queryStop_->store(true);
        queryTimer_.stop();
    }
}
void MainWindow::chooseRoot() {
    if (const auto chosen = chooseScope(this, scope_)) {
        setPersistentScope(*chosen);
    }
}
void MainWindow::disconnectWatcher() {
    if (notifier_) {
        notifier_->setEnabled(false);
        notifier_->deleteLater();
        notifier_ = nullptr;
    }
}
bool MainWindow::hasSearch() const {
    return spec_.type != Type::All || !spec_.text.trimmed().isEmpty();
}
void MainWindow::clearResults() {
    table_->restoreScrollWidths();
    ++querySeq_;
    invalidateAction();
    if (queryStop_)
        queryStop_->store(true);
    selectionChanges_ = {};
    previousOrder_.reset();
    visibleGroups_ = {};
    refreshRows_ = sortOnly_ = inputPending_ = false;
    firstAction_ = FirstAction::None;
    error_.clear();
    message_->clear();
    if (model_->snapshot())
        model_->replace({}, {});
    pending_ = false;
    queryTimer_.stop();
    banner_->hide();
}
void MainWindow::clearIndexView() {
    snapshot_.reset();
    withheld_.clear();
    clearResults();
}
void MainWindow::beginScan() {
    startFullScan(false, true);
}
void MainWindow::startFullScan(bool lostEvents, bool manual) {
    // F5 on a healthy, unchanged scope can keep its current results under
    // continuous observation. Never carry them across a scope change or lost events.
    std::unique_ptr<IndexWatcher> guard;
    if (manual && !scanRunning_ && !pending_ && index_ && notifier_ && isVisible() &&
        model_->rowCount() && model_->shows(snapshot_) && !snapshot_->partial &&
        !snapshot_->skipped && snapshot_->watchError.isEmpty() && withheld_.isEmpty()) {
        index_->drain(changes_);
        if (changes_.empty())
            guard = index_->takeWatcher();
    }
    lostEvents_ = lostEvents;
    ++scanSeq_;
    stopPreview();
    hasCache_ = false;
    cacheError_.clear();
    cacheChanges_ = {};
    cacheWriter_.setScope(scanSeq_, scope_);
    paused_ = false;
    if (scanGate_)
        scanGate_->cancel();
    disconnectWatcher();
    changeTimer_.stop();
    retryTimer_.stop();
    retryDelay_ = 15000;
    changes_ = {};
    index_.reset();
    if (guard) {
        invalidateAction();
        watchPreview(std::move(guard));
    } else {
        clearIndexView();
    }
    if (!scope_.root.isEmpty() && !scanRunning_)
        launchScan();
    emit snapshotChanged();
    status();
}
void MainWindow::launchScan(bool live, bool changeScope) {
    disconnectWatcher();
    scanRunning_ = true;
    scanning_ = scanSeq_;
    liveUpdate_ = live && !changeScope;
    if (!live)
        index_ = std::make_shared<LiveIndex>(scope_);
    auto index = index_;
    FileChanges batch;
    std::swap(changes_, batch);
    scanBatch_ = batch;
    scanGate_ = std::make_shared<ScanGate>();
    auto gate = scanGate_;
    gate->hidden.store(!isVisible() || isMinimized());
    const auto scope = scope_;
    if (!live && !previewGuard_)
        requestScanPreview();
    scanWorker_.setFuture(QtConcurrent::run([this, index, gate, batch, live, changeScope, scope] {
        const auto cancel = [gate] { return gate->checkpoint(); };
        if (changeScope)
            return index->changeScope(scope, batch, cancel);
        if (live)
            return index->update(batch, cancel);
        ScanPacer pacer;
        const auto paced = [&] {
            if (gate->checkpoint())
                return true;
            pacer.checkpoint(gate->hidden, gate->interaction);
            return gate->stop.load();
        };
        QElapsedTimer progress;
        progress.start();
        return index->refresh(paced, [this, gate, &pacer, &progress](const Catalog &scan, ScanPhase phase) {
            if (!scan.entries.isEmpty())
                pacer.setDevice(scan.entries[scan.entries.size() - 1].identity().device);
            if (phase == ScanPhase::Organizing || progress.elapsed() >= 150) {
                progress.restart();
                QString directory;
                if (phase == ScanPhase::Reading && !scan.entries.isEmpty()) {
                    const auto parent = scan.entries[scan.entries.size() - 1].rawParent();
                    const auto root = scan.scope.rootFor(parent);
                    // Keep paths relative to the selected directory.
                    if (parent != root)
                        directory = displayPath(parent.mid(root == "/" ? 1 : root.size() + 1));
                }
                QMutexLocker lock(&gate->mutex);
                gate->scanned = scan.entries.size();
                gate->phase = phase;
                gate->directory = std::move(directory);
            }
            auto seq = gate->wanted.load();
            if (!seq)
                return;
            const auto hints = gate->sample(scan, seq);
            if (hints.names.isEmpty() || !gate->wanted.compare_exchange_strong(seq, 0))
                return;
            QMetaObject::invokeMethod(this, [this, seq, hints] {
                if (previewSeq_ == seq && scanning())
                    launchPreview(hints);
            }, Qt::QueuedConnection);
        });
    }));
}
void MainWindow::listenForChanges() {
    const int fd = index_->descriptor();
    if (fd >= 0) {
        notifier_ = new QSocketNotifier(fd, QSocketNotifier::Read, this);
        connect(notifier_, &QSocketNotifier::activated, this, &MainWindow::readChanges);
    }
    if (!snapshot_->watchError.isEmpty() || snapshot_->skipped) {
        if (!retryTimer_.isActive() || retryTimer_.remainingTime() > retryDelay_)
            retryTimer_.start(retryDelay_);
    } else {
        retryDelay_ = 15000;
        retryTimer_.stop();
    }
}
void MainWindow::readChanges() {
    if (!index_ || !notifier_ || scanRunning_)
        return;
    index_->drain(changes_);
    if (changes_.rebuild) {
        startFullScan(true);
        return;
    }
    if (changes_.empty())
        return;
    invalidateChangedAction(changes_);
    withholdDirectories(changes_);
    if (model_->checkingAttributes()) {
        // Don't spend the usual coalescing delay with visible rows blocked.
        changeTimer_.stop();
        launchScan(true);
    } else if (!changeTimer_.isActive())
        changeTimer_.start(changes_.departures.isEmpty() ? 35 : 100);
}
void MainWindow::withholdDirectories(const FileChanges &changes) {
    QSet<QByteArray> affected;
    const auto displayed = model_->snapshot();
    for (const auto &root : scope_.paths())
        if (underChangedTree(root, changes.subtrees))
            affected.insert(root);
    for (const auto &path : changes.subtrees) {
        if ((snapshot_ && snapshot_->directories.contains(path)) ||
            (displayed && displayed->directories.contains(path)))
            affected.insert(path);
    }
    if (affected.isEmpty())
        return;
    if (displayed && model_->rowCount())
        model_->withhold(affected, changes.directoryAttributes);
    if (withheld_.contains(affected))
        return;
    withheld_.unite(affected);
    // Revoke affected data and actions immediately, but keep the row mapping until
    // reconciliation. Only an outstanding query can still publish the old paths.
    if (pending_)
        requestQuery(false, true);
    emit snapshotChanged();
}
void MainWindow::toggleScanPause() {
    if (!scanning() || !scanGate_)
        return;
    paused_ = !paused_;
    scanGate_->setPaused(paused_);
    if (paused_) {
        // Discard in-flight work, keeping the guarded rows on screen. Sampling
        // starts in a new generation on resume so a queued batch can't be lost.
        cancelPreviewRequest();
        if (inputPending_ && previewGuard_) {
            releasePreviewGuard();
            clearIndexView();
        }
    } else if (isVisible() && hasSearch()) {
        if (previewGuard_)
            requestScanPreview();
        else
            previewTimer_.start();
    }
    status();
    emit snapshotChanged();
}
void MainWindow::scanFinished() {
    scanRunning_ = false;
    paused_ = false;
    auto view = scanWorker_.result();
    if (scanning_ != scanSeq_) {
        if (!scope_.root.isEmpty())
            launchScan();
        status();
        emit snapshotChanged();
        return;
    }
    if (scanBatch_.retry && view == snapshot_) {
        listenForChanges();
        readChanges();
        return;
    }
    if (view->cancelled)
        return;
    const bool hadPreview = bool(previewGuard_);
    const bool idleUpdate = liveUpdate_ && !hadPreview && !lostEvents_ && !hasSearch() &&
                            snapshot_ && snapshot_->available;
    // Events queued during a scan can already invalidate the scope we were about to publish.
    index_->drain(changes_);
    if (changes_.rebuild) {
        startFullScan(true);
        return;
    }
    if (index_->lastWasFull() || !view->available)
        invalidateAction();
    else if (!changes_.empty())
        invalidateChangedAction(changes_);
    // A queued directory change can force another pass before publication.
    // Keep both batches for the eventual commit without persisting the stale view.
    cacheChanges_.rebuild |= index_->lastWasFull();
    // The worker verified these directory identities and kept their live watches.
    // Only their own metadata needs persisting, not every cached descendant.
    scanBatch_.subtrees.subtract(index_->reusedDirectories());
    cacheChanges_.mergeForCache(scanBatch_);
    // Settle this batch before guarding the next one. A follow-up scan
    // replaces reusedDirectories(), including proofs for unrelated parents.
    model_->finishAttributeCheck(index_->reusedDirectories());
    if ((!liveUpdate_ && !changes_.empty()) || changedDirectory(changes_, view)) {
        if (model_->snapshot())
            selectionChanges_.merge(scanBatch_);
        // The preview has its own watches. Keep verified hits available while
        // the full catalog catches up with unrelated writes.
        if (hadPreview)
            invalidatePreview();
        else if (snapshot_)
            withholdDirectories(changes_);
        launchScan(true);
        if (scanning() && !previewGuard_ && hasCache_ && hasSearch() && isVisible())
            previewTimer_.start(35);
        emit snapshotChanged();
        if (!idleUpdate)
            status();
        return;
    }
    stopPreview();
    if (!changes_.empty())
        changeTimer_.start(changes_.departures.isEmpty() ? 35 : 100);
    const bool keepRows = (liveUpdate_ || hadPreview) && model_->snapshot() && view->available;
    if (keepRows) {
        selectionChanges_.merge(scanBatch_);
        for (const auto &path : changes_.changedNames)
            selectionChanges_.add(path, false, true);
        selectionChanges_.rebuild |= index_->lastWasFull();
    }
    cacheWriter_.submit(view, cacheChanges_);
    cacheChanges_ = {};
    const bool keepIdlePrompt = idleUpdate && view->available &&
                                bool(snapshot_->skipped) == bool(view->skipped) &&
                                snapshot_->watchError == view->watchError;
    snapshot_ = std::move(view);
    withheld_.clear();
    lostEvents_ = false;
    listenForChanges();
    // Closing the preview can free enough inotify watches for the full index.
    if (hadPreview && !snapshot_->watchError.isEmpty())
        retryTimer_.start(250);
    emit snapshotChanged();
    if (!hasSearch() || !snapshot_->available) {
        if (!snapshot_->available)
            clearResults();
        if (!keepIdlePrompt)
            status();
        return;
    }
    const auto first = firstAction_;
    requestQuery(false, keepRows);
    firstAction_ = first;
}
void MainWindow::cancelPreviewRequest() {
    if (scanGate_)
        scanGate_->wanted.store(0);
    ++previewSeq_;
    if (previewStop_)
        previewStop_->store(true);
    previewTimer_.stop();
}
void MainWindow::stopPreview() {
    cancelPreviewRequest();
    releasePreviewGuard();
}
void MainWindow::watchPreview(std::shared_ptr<IndexWatcher> guard) {
    releasePreviewGuard();
    previewGuard_ = std::move(guard);
    previewNotifier_ = new QSocketNotifier(previewGuard_->descriptor(), QSocketNotifier::Read, this);
    connect(previewNotifier_, &QSocketNotifier::activated, this, &MainWindow::invalidatePreview);
}
void MainWindow::releasePreviewGuard() {
    previewExpiry_.stop();
    previewChanges_ = {};
    if (previewNotifier_) {
        previewNotifier_->setEnabled(false);
        previewNotifier_->deleteLater();
        previewNotifier_ = nullptr;
    }
    previewGuard_.reset();
}
void MainWindow::requestScanPreview() {
    if (previewGuard_ && !snapshot_->partial && !inputPending_)
        return;
    if (scanGate_ && scanning() && isVisible() && !paused_ && !previewRunning_ && hasSearch()) {
        auto spec = spec_;
        spec.today = clock_().date();
        scanGate_->request(spec, previewSeq_);
    }
}
void MainWindow::launchPreview(CacheHints hints) {
    if (previewRunning_ || !scanning() || !isVisible() || paused_ || !hasSearch())
        return;
    if (hints.names.isEmpty() && (!hasCache_ || (previewGuard_ && !inputPending_))) {
        requestScanPreview();
        return;
    }
    previewRunning_ = true;
    previewRunningSeq_ = previewSeq_;
    previewStop_ = std::make_shared<std::atomic_bool>(false);
    auto stop = previewStop_;
    const auto scope = scope_;
    auto spec = spec_;
    spec.today = clock_().date();
    // A different query starts its own watches. Until it is ready the old
    // guard still revokes inaccessible rows, but cannot seed the new query.
    previewChanges_ = {};
    const auto guard = inputPending_ ? std::shared_ptr<IndexWatcher>() : previewGuard_;
    const auto previous = model_->snapshot();
    const auto rows = model_->rows();
    previewWorker_.setFuture(QtConcurrent::run([scope, spec, stop, hints, guard, previous, rows]() mutable {
        const auto cancel = [stop] { return stop->load(); };
        auto out = std::make_shared<StartupPreview>();
        const bool cached = hints.names.isEmpty();
        if (cached)
            hints = IndexCache::hints(cacheDirectory(), scope, spec, cancel);
        if (hints.names.isEmpty() || cancel())
            return out;
        out->guard = guard ? guard : std::make_shared<IndexWatcher>();
        out->view = verifyHints(scope, hints, *out->guard, cancel,
                                cached && !spec.text.isEmpty() ? 512 : 0, guard ? previous : Snapshot{});
        if (out->view) {
            out->result = search(*out->view, spec, cancel);
            if (previous && !cancel()) {
                out->unchanged = ResultView::unchangedRows(*previous, rows, *out->view,
                                                           out->result.rows, {}, cancel);
                if (guard && !out->unchanged && !cancel())
                    out->previousRows = ResultView::previousRows(*previous, rows, *out->view,
                                                                  out->result.rows, {}, cancel);
            }
        }
        return out;
    }));
}
void MainWindow::previewFinished() {
    previewRunning_ = false;
    auto preview = std::move(*previewWorker_.result());
    if (!scanning() || !isVisible() || paused_ || !hasSearch())
        return;
    if (previewRunningSeq_ != previewSeq_) {
        if (!previewTimer_.isActive())
            previewTimer_.start();
        return;
    }
    if (!preview.view || preview.result.rows.isEmpty() || preview.result.cancelled) {
        // A valid cache can miss offline additions, renames and type-only
        // searches. Let the scanner supply fresh candidates for the same query.
        requestScanPreview();
        return;
    }
    if (preview.guard == previewGuard_) {
        invalidatePreview();
        if (!previewGuard_)
            return;
        if (affectsPreview(previewChanges_, preview.view, preview.result.rows, spec_)) {
            requestScanPreview();
            return;
        }
        refreshRows_ = true;
    } else {
        FileChanges dirty;
        preview.guard->drain(dirty);
        if (!dirty.empty()) {
            requestScanPreview();
            return;
        }
        watchPreview(std::move(preview.guard));
        refreshRows_ = false;
    }
    snapshot_ = std::move(preview.view);
    sortOnly_ = false;
    displayQuery(std::move(preview.result), preview.previousRows, {}, preview.unchanged && model_->snapshot());
    requestScanPreview();
    emit snapshotChanged();
}
void MainWindow::invalidatePreview() {
    FileChanges dirty;
    if (!previewGuard_)
        return;
    previewGuard_->drain(dirty);
    if (dirty.empty())
        return;
    // A sibling may change while a worker is adding new guarded hits.
    // Check its batch too, without tearing down unaffected visible results.
    previewChanges_.merge(dirty);
    auto order = spec_;
    order.order = visibleField_;
    order.descending = visibleDescending_;
    if (!affectsPreview(dirty, snapshot_, model_->rows(), order))
        return;
    stopPreview();
    clearIndexView();
    emit snapshotChanged();
    status();
    if (scanning() && isVisible() && !paused_)
        previewTimer_.start();
}
void MainWindow::requestQuery(bool sortOnly, bool indexChanged) {
    if (!hasSearch()) {
        // A startup preview is only a partial catalog. Keep a complete live index
        // available for the next query, never the rows from a cancelled preview.
        if (previewGuard_)
            snapshot_.reset();
        stopPreview();
        clearResults();
        status();
        return;
    }
    if (scanning()) {
        if (scanGate_ && isVisible() && !indexChanged)
            scanGate_->interaction.store(true);
        cancelPreviewRequest();
        if (previewGuard_ && paused_) {
            releasePreviewGuard();
            clearIndexView();
        } else if (previewGuard_ && !previewExpiry_.isActive()) {
            previewExpiry_.start();
        }
        inputPending_ = true;
        if (isVisible()) {
            // A rare or absent term can read the whole on-disk candidate table.
            // Coalesce typing during startup only. Ready searches use queryTimer_.
            if (hasCache_)
                previewTimer_.start(spec_.text.isEmpty() ? 35 : (rotationalCache_ ? 180 : 100));
            else
                requestScanPreview();
        }
    }
    if (!indexChanged && !sortOnly)
        inputPending_ = true;
    sortOnly_ = sortOnly && !inputPending_ && !scanning() && withheld_.isEmpty() &&
                error_.isEmpty() && model_->shows(snapshot_);
    refreshRows_ = !inputPending_ && (indexChanged || (sortOnly && !sortOnly_)) &&
                   isVisible() && bool(model_->snapshot());
    ++querySeq_;
    if (!indexChanged)
        invalidateAction();
    firstAction_ = FirstAction::None;
    pending_ = !scope_.root.isEmpty() && (scanRunning_ || bool(snapshot_));
    if (queryStop_)
        queryStop_->store(true);
    if (!sortOnly_) {
        previousOrder_.reset();
        visibleGroups_ = {};
    }
    if (!refreshRows_) {
        error_.clear();
        message_->clear();
        banner_->hide();
        feedbackTimer_.stop();
    } else {
        retryReveal_->hide();
    }
    status();
    if (snapshot_ && !scanning() && isVisible())
        queryTimer_.start();
}
void MainWindow::launchQuery() {
    if (!snapshot_ || scanning() || queryRunning_ || !pending_)
        return;
    // The next scan completion schedules a fresh query. Publishing an interim
    // filtered copy of the old snapshot can briefly show zero results.
    if (!withheld_.isEmpty() && (!inputPending_ || model_->checkingAttributes()))
        return;
    if (sortOnly_ && spec_.order == visibleField_ && spec_.descending == visibleDescending_) {
        pending_ = false;
        status();
        if (firstAction_ != FirstAction::None)
            activateFirst(firstAction_);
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
    spec.today = clock_().date();
    queryStop_ = std::make_shared<std::atomic_bool>(false);
    auto stop = queryStop_;
    const bool reorder = sortOnly_;
    const bool reverse = reorder && visibleField_ == spec.order;
    const auto groups = reverse ? visibleGroups_ : SortGroups{};
    const auto previousView = reorder ? Snapshot{} : model_->snapshot();
    const bool preserveSelection = refreshRows_;
    const auto changes = selectionChanges_;
    const auto withheld = withheld_;
    auto rows = reorder || previousView ? model_->rows() : QVector<int>{};
    // Ordinary file notifications must not bring back the startup activity bar.
    SearchProgress report;
    if (!preserveSelection || !previousView || previousView->partial) {
        queryProgress_ = std::make_shared<QueryProgress>();
        auto task = queryProgress_;
        task->started.start();
        task->total = reorder ? rows.size() : data->entries.size();
        if (reorder)
            task->phase = SearchPhase::Sorting;
        else
            report = [task](SearchPhase phase, int done, int total) {
                QMutexLocker lock(&task->mutex);
                task->phase = phase;
                task->processed = done;
                task->total = total;
            };
        updateProgress();
    }
    queryWorker_.setFuture(QtConcurrent::run([data, spec, stop, reorder, reverse, groups, rows,
                                              previousView, preserveSelection, changes, withheld, report]() mutable {
        const auto cancelled = [stop] { return stop->load(); };
        auto desktop = std::make_shared<DesktopResult>();
        auto &result = desktop->query;
        if (!reorder) {
            result = search(*data, spec, cancelled, report);
            if (!withheld.isEmpty() && !result.cancelled) {
                int kept = 0;
                for (int row = 0; row < result.rows.size(); ++row) {
                    if (row % 1024 == 0 && cancelled()) {
                        result.cancelled = true;
                        return desktop;
                    }
                    const int id = result.rows.at(row);
                    if (!underChangedTree(data->entries[id].path(), withheld))
                        result.rows[kept++] = id;
                }
                result.rows.resize(kept);
            }
            if (previousView && !result.cancelled) {
                desktop->unchanged = ResultView::unchangedRows(*previousView, rows, *data,
                    result.rows, changes, cancelled, preserveSelection ? &desktop->replacements : nullptr);
                if (preserveSelection && (!desktop->unchanged || !desktop->replacements.isEmpty()) && !cancelled())
                    desktop->previousRows = ResultView::previousRows(*previousView, rows, *data,
                                                                    result.rows, changes, cancelled);
                if (!desktop->previousRows.isEmpty())
                    releaseIndexScratch(desktop->previousRows.size());
            }
            result.cancelled |= cancelled();
            return desktop;
        }
        result.rows.swap(rows);
        if (reverse) {
            result.cancelled = !reverseRows(*data, spec.order, result.rows, cancelled, groups);
        } else {
            // All rows of a complete result are a permutation of the catalog.
            // Recover its name order without building a second table of counts.
            if (data->nameOrdered && result.rows.size() == data->entries.size() &&
                result.rows.size() >= 4096) {
                QVector<int> ranks(result.rows.size());
                std::iota(ranks.begin(), ranks.end(), 0);
                result.rows.swap(ranks);
            }
            result.cancelled = !sortRows(*data, spec.order, spec.descending, result.rows, cancelled,
                                         &desktop->groups);
        }
        return desktop;
    }));
}
void MainWindow::queryFinished() {
    queryRunning_ = false;
    queryProgress_.reset();
    updateProgress();
    // The watcher keeps its last future. Take the contents so the dense
    // selection map can be released immediately after the model update.
    auto result = std::move(*queryWorker_.result());
    if (querying_ != querySeq_) {
        if (pending_ && snapshot_ && isVisible())
            queryTimer_.start();
        return;
    }
    if (!snapshot_ || result.query.cancelled)
        return;
    const bool keepMapping = result.unchanged && !model_->referencesRows(result.replacements);
    displayQuery(std::move(result.query), result.previousRows, std::move(result.groups), keepMapping);
}
void MainWindow::displayQuery(QueryResult result, const QVector<int> &previousRows, SortGroups groups,
                              bool unchanged) {
    visibleGroups_ = std::move(groups);
    if (inputPending_)
        table_->restoreScrollWidths();
    pending_ = inputPending_ = false;
    error_ = result.error.isEmpty() ? QString() : errorMessage(result);
    if (sortOnly_) {
        previousOrder_ = SortedRows{visibleField_, visibleDescending_, model_->rows()};
        QPersistentModelIndex anchor(table_->indexAt(QPoint(1, 1)));
        const bool atTop = table_->verticalScrollBar()->value() == 0;
        table_->reorderRows(*model_, std::move(result.rows));
        if (atTop)
            table_->scrollToTop();
        else if (anchor.isValid())
            table_->scrollTo(anchor, QAbstractItemView::PositionAtTop);
    } else {
        table_->setHighlights(result);
        if (unchanged) {
            model_->adopt(snapshot_, std::move(result.rows));
        } else if (refreshRows_) {
            // Restoring the same selection after a live update is not a new user action.
            QScopedValueRollback<bool> restoring(restoringSelection_, true);
            table_->replaceLiveRows(*model_, snapshot_, std::move(result.rows), spec_, selectionChanges_, previousRows);
        } else
            model_->replace(snapshot_, std::move(result.rows));
        refreshRows_ = false;
        selectionChanges_ = {};
    }
    visibleField_ = spec_.order;
    visibleDescending_ = spec_.descending;
    if (!banner_->isVisible() || !error_.isEmpty())
        message_->setText(error_);
    status();
    if (firstAction_ != FirstAction::None)
        activateFirst(firstAction_);
}
void MainWindow::activateFirst(FirstAction action) {
    if (!hasSearch())
        return;
    if (pending_ || (scanning() && !model_->rowCount())) {
        firstAction_ = action;
        return;
    }
    firstAction_ = FirstAction::None;
    if (model_->rowCount() && isVisible()) {
        if (action != FirstAction::Focus)
            rememberQuery();
        table_->setCurrentIndex(model_->index(0, 0));
        table_->selectRow(0);
        table_->setFocus();
        if (action == FirstAction::Open)
            execute(Action::Open);
    }
}
void MainWindow::updateProgress() {
    const bool reading = scanning() && scanGate_;
    const bool querying = queryProgress_ && pending_ && querying_ == querySeq_;
    const bool active = isVisible() && !isMinimized() && !paused_ && (reading || querying);
    if (!active)
        progressTimer_.stop();
    else if (!progressTimer_.isActive())
        progressTimer_.start();

    // Short queries usually finish before the first tick. Keep the status bar
    // still while typing and use the shortcut area only for longer operations.
    const bool slowQuery = querying && queryProgress_->started.elapsed() >= progressTimer_.interval();
    const bool show = active && (reading || slowQuery);
    const int freeWidth = width() - count_->sizeHint().width() - coverage_->sizeHint().width()
                        - (shortcutNotice_->isHidden() ? 0 : shortcutNotice_->sizeHint().width()) - 48;
    copyHint_->setVisible(!show && width() >= 860 && freeWidth >= 360);
    keyHints_->setVisible(!show && model_->rowCount() && width() >= 720 &&
                          freeWidth >= keyHints_->sizeHint().width());
    if (!show) {
        if (scanLine_->isHidden() && progressText_->isHidden())
            return;
        scanLine_->hide();
        scanLine_->setAccessibleName({});
        progressText_->hide();
        progressText_->clear();
        progressText_->setToolTip({});
        return;
    }

    QString text, directory;
    int maximum = 0, value = 0;
    const auto number = [](int n) { return QLocale(QLocale::Chinese).toString(n); };
    if (reading) {
        QMutexLocker lock(&scanGate_->mutex);
        if (liveUpdate_)
            text = "正在同步文件变化…";
        else if (scanGate_->phase == ScanPhase::Organizing)
            text = QStringLiteral("正在整理索引 · %1 项").arg(number(scanGate_->scanned));
        else if (!scanGate_->scanned)
            text = "正在读取目录…";
        else {
            text = QStringLiteral("已读取 %1 项").arg(number(scanGate_->scanned));
            directory = scanGate_->directory;
        }
    } else {
        QMutexLocker lock(&queryProgress_->mutex);
        const auto total = queryProgress_->total;
        if (queryProgress_->phase == SearchPhase::Matching && total > 0) {
            maximum = total;
            value = queryProgress_->processed;
            text = QStringLiteral("匹配 %1% · %2 / %3 项")
                       .arg(qint64(value) * 100 / total).arg(number(value), number(total));
        } else if (queryProgress_->phase == SearchPhase::Sorting)
            text = QStringLiteral("正在排序 · %1 项").arg(number(total));
        else
            text = QStringLiteral("正在筛选 · 索引共 %1 项").arg(number(total));
    }
    // The number of entries on disk is unknown until traversal finishes.
    // Only matching a fixed set of candidates has a meaningful denominator.
    scanLine_->setRange(0, maximum);
    if (maximum)
        scanLine_->setValue(value);
    scanLine_->setFixedWidth(qBound(40, freeWidth / 5, 104));
    const int available = qMax(0, freeWidth - scanLine_->width());
    const auto metrics = progressText_->fontMetrics();
    QString detail = text;
    if (!directory.isEmpty()) {
        detail += QStringLiteral(" · 正在扫描 %1").arg(directory);
        // Keep the count readable before spending space on a long path.
        if (metrics.horizontalAdvance(detail) <= available)
            text = detail;
        else {
            const auto prefix = text + QStringLiteral(" · ");
            const int room = available - metrics.horizontalAdvance(prefix);
            if (room >= metrics.horizontalAdvance("目录名称"))
                text = prefix + metrics.elidedText(directory, Qt::ElideMiddle, room);
        }
    }
    if (scanLine_->accessibleName() != detail)
        scanLine_->setAccessibleName(detail);
    scanLine_->show();
    progressText_->setText(metrics.elidedText(text, Qt::ElideRight, available));
    if (progressText_->toolTip() != detail)
        progressText_->setToolTip(detail);
    progressText_->show();
}
void MainWindow::status() {
    if (!count_)
        return;
    QString count = QStringLiteral("%1 项结果").arg(model_->rowCount());
    if (scanning() && model_->rowCount())
        count = QStringLiteral("已找到 %1 项").arg(model_->rowCount());
    else if (paused_)
        count = "等待继续";
    else if (!hasSearch())
        count = "等待搜索";
    else if (scanning())
        count = "正在查找…";
    else if (pending_ && !model_->snapshot() && !sortOnly_)
        count = "正在查找…";
    else if (snapshot_ && (snapshot_->skipped || !snapshot_->watchError.isEmpty()) &&
             !model_->rowCount() && error_.isEmpty())
        count = "已收录范围内无匹配";
    int selected = 0;
    for (const auto &range : table_->selectionModel()->selection())
        if (range.left() == 0)
            selected += range.height();
    if (selected)
        count += QStringLiteral(" · 已选 %1 项").arg(selected);
    count_->setText(count);
    const auto dragHint = selected > 1 ? QStringLiteral("直接拖动只带一项。按住 Ctrl 从已选行拖动，可带上全部已选项。")
                                       : QString();
    if (count_->toolTip() != dragHint)
        count_->setToolTip(dragHint);
    const auto coverage = coverageStatus();
    const auto tip = snapshot_ && !snapshot_->watchError.isEmpty()
                         ? snapshot_->watchError + " 部分变化可能未更新，按 F5 重新校验。"
                         : cacheError_.isEmpty() ? shownRoot(scope_) : cacheError_;
    if (coverage_->toolTip() != tip)
        coverage_->setToolTip(tip);
    coverage_->setText(coverage);
    const bool dark = palette().base().color().lightness() < 128;
    if (!shortcutNotice_->isHidden()) {
        const int remaining = width() - count_->sizeHint().width() - coverage_->sizeHint().width();
        const bool compact = remaining < shortcutNotice_->fontMetrics().horizontalAdvance(shortcutNotice_->text()) + 64;
        const auto style = compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon;
        const auto warning = dark ? QColor("#ecc275") : QColor("#805515");
        if (shortcutNotice_->toolButtonStyle() != style || shortcutNotice_->property("dot") != warning) {
            shortcutNotice_->setToolButtonStyle(style);
            shortcutNotice_->setIcon(compact ? controlIcon(ControlGlyph::Keyboard, dark) : statusDot(warning));
            shortcutNotice_->setIconSize(compact ? QSize(16, 16) : QSize(10, 10));
            shortcutNotice_->setProperty("dot", warning);
        }
    }
    const auto color = !snapshot_ || scanning() || lostEvents_ || previewGuard_ || paused_
                           ? palette().link().color()
                       : !snapshot_->available ? QColor(dark ? "#ff9da4" : "#b93140")
                       : snapshot_->skipped || !snapshot_->watchError.isEmpty()
                           ? QColor(dark ? "#eec16a" : "#a8670e")
                           : QColor(dark ? "#51d6ad" : "#149972");
    if (coverage_->property("dot") != color) {
        coverage_->setIcon(statusDot(color));
        coverage_->setIconSize(QSize(10, 10));
        coverage_->setProperty("dot", color);
    }
    updateProgress();
    const bool empty = model_->rowCount() == 0 && (!pending_ || model_->snapshot() || scanRunning_);
    emptyState_->setVisible(empty);
    updateSearchFrame();
    if (!empty)
        return;
    // Partial coverage is already shown in the status bar. Keep the idle
    // prompt stationary while individual directories come and go.
    const bool issue = !error_.isEmpty() || (snapshot_ && (!snapshot_->available ||
                       (hasSearch() && (snapshot_->skipped || !snapshot_->watchError.isEmpty()))));
    const bool idle = !paused_ && !hasSearch() && !scope_.root.isEmpty() && !issue &&
                      (scanning() || (snapshot_ && snapshot_->available));
    quickSearches_->setVisible(idle);
    const int iconState = int(issue) + 2 * int(dark) + 4 * int(idle);
    if (stateIcon_->property("iconState") != iconState) {
        stateIcon_->setPixmap(idle ? windowIcon().pixmap(48, 48)
                                    : issue ? controlIcon(ControlGlyph::Error, dark).pixmap(32, 32)
                                    : emptySearchIcon(dark));
        stateIcon_->setProperty("iconState", iconState);
    }
    QString title, detail, action;
    if (paused_) {
        title = "扫描已暂停";
        detail = "继续后将从当前位置读取目录。";
        action = "继续扫描";
    } else if (idle) {
        title = "输入关键词开始查找";
    } else if (scanning()) {
        title = hasSearch() ? "正在查找" : "输入关键词开始查找";
        detail = hasSearch() ? "后台正在核对目录，找到匹配项后会先显示已核验的结果。"
                             : "后台正在核对目录，可以直接搜索。";
    } else if (scope_.root.isEmpty()) {
        title = "选择查找范围";
        detail = "选择一个或多个本地目录后，即可按名称查找文件。";
        action = "选择目录…";
    } else if (!error_.isEmpty()) {
        title = "查询语法有误";
        detail = error_;
        action = "返回搜索框";
    } else if (!snapshot_ || !snapshot_->available) {
        title = "目录暂不可用";
        detail = "请检查目录和读取权限，或重新选择查找范围。";
        action = "查看覆盖详情";
    } else if (snapshot_->skipped) {
        title = "已收录范围内无匹配";
        detail = "部分目录未能读取，可查看覆盖详情。";
        action = "查看覆盖详情";
    } else if (!snapshot_->watchError.isEmpty()) {
        title = "已收录范围内无匹配";
        detail = "部分目录的变化可能未更新，按 F5 重新校验。";
        action = "查看覆盖详情";
    } else {
        title = "没有找到匹配项";
        detail = "试试更短的关键词，或清除当前筛选。";
        action = "清除筛选";
    }
    stateTitle_->setText(title);
    stateDetail_->setText(detail);
    stateDetail_->setVisible(!detail.isEmpty());
    stateAction_->setText(action);
    stateAction_->setVisible(!action.isEmpty());
}
QString MainWindow::coverageStatus() const {
    if (paused_)
        return "扫描已暂停";
    // A normal inotify batch still has live coverage. The details dialog can
    // report the affected paths being verified without flashing the badge.
    if (lostEvents_ || previewGuard_)
        return "校验中";
    if (scanning())
        return hasCache_ ? "校验中" : "正在读取";
    if (scope_.root.isEmpty())
        return "选择查找范围";
    if (!snapshot_)
        return "等待校验";
    if (!snapshot_->available)
        return "目录不可用";
    QString state = snapshot_->skipped ? "部分覆盖" : snapshot_->watchError.isEmpty() ? "实时监听" : "监听受限";
    if (!cacheError_.isEmpty())
        state += " · 仅内存运行";
    return state;
}
void MainWindow::updateSearchFrame() {
    updateStyleFlag(searchFrame_, "focused", edit_->hasFocus());
    updateStyleFlag(searchFrame_, "invalid", !error_.isEmpty());
}
void MainWindow::notify(const QString &text, bool warning, bool retryReveal) {
    message_->setText(text);
    retrySeq_ = actionSeq_;
    retryReveal_->setVisible(retryReveal);
    updateStyleFlag(banner_, "warning", warning);
    if (isVisible()) {
        banner_->show();
        feedbackTimer_.start(5000);
    }
}
void MainWindow::saveGeometryIfEnabled() {
    if (shown_ && prefs_.geometry && !isMinimized())
        settings_.setValue("windowGeometry", saveGeometry());
}
void MainWindow::rememberQuery() {
    if (!prefs_.history || !error_.isEmpty() || edit_->text().trimmed().isEmpty())
        return;
    if (!storeQuery(settings_, edit_->text()))
        notify("无法保存最近查询，请检查用户配置目录。", true);
}
void MainWindow::applyOptions(const Preferences &next, Scope scope, bool resetWidths) {
    const auto old = prefs_;
    prefs_ = next;
    prefs_.save(settings_);
    historyMenu_->menuAction()->setVisible(prefs_.history);
    if (old.appearance != next.appearance) {
        setAppearance(next.appearance);
        for (auto *action : findChildren<QAction *>("themeAction"))
            action->setChecked(action->data() == next.appearance);
    }
    if (old.matchCase != next.matchCase)
        caseAction_->setChecked(next.matchCase);
    if (old.matchPath != next.matchPath)
        pathAction_->setChecked(next.matchPath);
    queryTimer_.setInterval(next.delay);
    if (old.order != next.order) {
        spec_.order = Order(next.order);
        spec_.descending = next.order >= int(Order::Size);
        table_->horizontalHeader()->setSortIndicator(next.order, spec_.descending ? Qt::DescendingOrder
                                                                                  : Qt::AscendingOrder);
        model_->showSort(next.order, spec_.descending);
        requestQuery(true);
    }
    if (resetWidths)
        static_cast<ResultHeader *>(table_->horizontalHeader())->resetWidths();
    if (scope.paths() != scope_.paths() || scope.excludes != scope_.excludes ||
        scope.skipHiddenRoots != scope_.skipHiddenRoots ||
        scope.disabledDefaultExclusions != scope_.disabledDefaultExclusions) {
        setPersistentScope(std::move(scope));
    }
    settings_.sync();
}
void MainWindow::setPersistentScope(Scope scope) {
    const bool defaultsChanged = scope.disabledDefaultExclusions != scope_.disabledDefaultExclusions;
    scope_ = std::move(scope);
    settings_.setValue("root", scope_.root);
    settings_.setValue("extraRoots", storedPaths(scope_.extraRoots));
    settings_.setValue("excludedPaths", storedPaths(scope_.excludes));
    settings_.setValue("skipHiddenRoots", storedPaths(scope_.skipHiddenRoots));
    settings_.setValue("disabledDefaultExclusions", storedPaths(scope_.disabledDefaultExclusions));
    settings_.sync();
    askedRoot_ = true;
    if (defaultsChanged)
        startFullScan(false); // Name rules apply at every depth, so show full scan progress.
    else
        rescope();
}
void MainWindow::rescope() {
    if (scanRunning_ || !index_ || !snapshot_ || scope_.root.isEmpty()) {
        startFullScan(false);
        return;
    }
    // Revoke the old view synchronously. Only the worker retains it to reuse still-indexed paths.
    disconnectWatcher();
    changeTimer_.stop();
    retryTimer_.stop();
    retryDelay_ = 15000;
    cacheWriter_.setScope(++scanSeq_, scope_);
    cacheChanges_ = {};
    cacheError_.clear();
    hasCache_ = false;
    clearIndexView();
    index_->drain(changes_);
    launchScan(true, true);
    emit snapshotChanged();
    status();
}
void MainWindow::showCoverage() {
    if (scope_.root.isEmpty()) {
        chooseRoot();
        return;
    }
    switch (coverageDialog(this, scope_, snapshot_, lostEvents_ || !withheld_.isEmpty() || (scanning() && (hasCache_ || previewGuard_)), cacheError_)) {
    case CoverageChoice::Settings:
        emit optionsRequested(OptionsDialog::Index);
        break;
    case CoverageChoice::Refresh:
        beginScan();
        break;
    default:
        break;
    }
}
void MainWindow::confirmLargeDrag(const Snapshot &data, int count) {
    // The dialog ends the mouse gesture. Consent applies only to the next
    // Ctrl-drag of the same selection, never to a later, unrelated press.
    invalidateAction();
    const auto seq = actionSeq_;
    if (confirmChange(this, QString("允许批量拖出 %1 项？").arg(count),
                      "文件数量超过 1 万项或路径数据超过 8 MiB。确认后，请按住 Ctrl 再拖一次。更改选择后需要重新确认。",
                      "允许下一次拖动") &&
        seq == actionSeq_ && data == model_->snapshot())
        approvedDrag_ = data;
}
void MainWindow::invalidateAction() {
    approvedDrag_.reset();
    ++actionSeq_;
    if (actionStop_)
        actionStop_->store(true);
    actionStop_.reset();
    actionPaths_.clear();
}
void MainWindow::invalidateChangedAction(const FileChanges &changes) {
    if (!actionStop_)
        return;
    // Small, unrelated selections can finish while other directories are being updated.
    if (!changes.rebuild && !actionPaths_.isEmpty() &&
        std::none_of(actionPaths_.cbegin(), actionPaths_.cend(), [&](const QByteArray &path) {
            return changes.paths.contains(path) || underChangedTree(path, changes.subtrees);
        }))
        return;
    invalidateAction();
    notify("目录内容已变化，请重新执行文件操作。", true);
}
void MainWindow::execute(Action action, QVector<int> ids, bool sizeConfirmed) {
    const auto data = model_->snapshot();
    if (inputPending_ || !data || (!model_->shows(snapshot_) && !refreshRows_))
        return;
    const auto gesture = table_->dragToken();
    const auto expiredDrag = [this, action, gesture] {
        return action == Action::Drag && (!gesture || gesture != table_->dragToken());
    };
    if (expiredDrag())
        return;
    SelectedRows selected;
    int count = 0;
    if (ids.isEmpty()) {
        selected.order = model_->rows();
        for (const auto &range : table_->selectionModel()->selection()) {
            if (range.left() == 0) {
                selected.ranges.append({range.top(), range.bottom()});
                count += range.height();
            }
        }
        std::sort(selected.ranges.begin(), selected.ranges.end());
    } else {
        count = ids.size();
        selected.order = std::move(ids);
        selected.ranges.append({0, count - 1});
    }
    if (!count)
        return;
    const auto revoked = model_->withheld() | withheld_;
    const auto clipSeq = clipboardSeq_;
    const bool large = count > 10000;
    if (action == Action::Drag && count > 1) {
        sizeConfirmed = approvedDrag_.lock() == data;
        if (large && !sizeConfirmed) {
            confirmLargeDrag(data, count);
            return;
        }
    }
    if (!sizeConfirmed && (large || (action == Action::Open && count > 5))) {
        const auto previous = actionSeq_;
        const bool open = action == Action::Open;
        if (!confirmChange(this, QString(open ? "继续打开选中的 %1 项？" : "继续处理选中的 %1 项？").arg(count),
                           open ? "系统可能同时打开多个关联程序窗口。" : "将处理当前选择的全部项目。",
                           open ? "继续打开" : "继续") ||
            previous != actionSeq_ || data != model_->snapshot() || expiredDrag())
            return;
    }
    const int first = selected.order.at(selected.ranges.first().first);
    const bool writesClipboard = action == Action::Copy || action == Action::CopyPath ||
                                 action == Action::CopyName || action == Action::CopyParent;
    if (writesClipboard && clipSeq != clipboardSeq_)
        return;
    if (action == Action::Properties)
        selected = {{first}, {{0, 0}}};
    selected.withheld = revoked;
    invalidateAction();
    const auto seq = actionSeq_;
    actionStop_ = std::make_shared<std::atomic_bool>(false);
    if (count <= 128)
        for (const auto &range : selected.ranges)
            for (int row = range.first; row <= range.second; ++row)
                actionPaths_.append(data->entries[selected.order.at(row)].path());
    const auto stop = actionStop_;
    const auto cancelled = [stop] { return stop->load(); };
    QProgressDialog *progress = nullptr;
    if ((large || sizeConfirmed) && action != Action::Properties && action != Action::Drag) {
        progress = new QProgressDialog(QString("正在准备选中的 %1 项…").arg(count), "取消", 0, 0, this);
        progress->setWindowTitle("准备文件操作");
        progress->setMinimumDuration(0);
        connect(progress, &QProgressDialog::canceled, this, [stop] { stop->store(true); });
        connect(progress, &QDialog::rejected, this, [stop] { stop->store(true); });
        progress->show();
    }
    auto *job = new QFutureWatcher<Transfer>(this);
    if (writesClipboard)
        connect(QApplication::clipboard(), &QClipboard::dataChanged, job, [stop] { stop->store(true); });
    connect(job, &QFutureWatcher<Transfer>::finished, this,
        [this, job, data, selected, action, seq, clipSeq, cancelled, expiredDrag, progress, count, first] {
            const auto result = job->result();
            job->deleteLater();
            if (progress) {
                progress->hide();
                progress->deleteLater();
            }
            if (cancelled() || seq != actionSeq_)
                return;
            if (expiredDrag()) {
                invalidateAction();
                return;
            }
            if (action == Action::Drag && result.error.isEmpty() && result.oversized) {
                if (data == model_->snapshot())
                    confirmLargeDrag(data, count);
                else
                    invalidateAction();
                return;
            }
            if (result.error.isEmpty() && (result.oversized || result.skipped)) {
                const auto valid = result.validIds.size();
                const auto title = result.skipped
                    ? QString("%1 项无法复制，仅复制其余 %2 项？").arg(result.skipped).arg(valid)
                    : QString("剪贴板数据超过 8 MiB，继续处理 %1 项？").arg(count);
                const auto detail = result.oversized
                    ? QString("编码后的数据超过 8 MiB。取消将保留原剪贴板。")
                    : QString("部分文件已变化、不可读取或名称无法交给桌面。取消将保留原剪贴板。");
                const bool approved = confirmChange(this, title, detail, result.skipped ? "仅复制有效项" : "继续");
                if (cancelled() || seq != actionSeq_)
                    return;
                invalidateAction();
                if (!approved || data != model_->snapshot() || clipSeq != clipboardSeq_ || expiredDrag())
                    return;
                // Re-check the exact subset after the modal event loop. Never include a
                // formerly invalid file merely because it has become readable meanwhile.
                if (!result.validIds.isEmpty())
                    execute(action, result.validIds, true);
                return;
            }
            actionStop_.reset();
            actionPaths_.clear();
            if (!result.error.isEmpty()) {
                notify(result.error, true);
                table_->clearSelection();
                return;
            }
            auto say = [this, seq](const QString &s) {
                if (seq == actionSeq_)
                    notify(s);
            };
            if (action == Action::Open) {
                for (const auto &u : result.urls)
                    if (!QDesktopServices::openUrl(u)) {
                        say("系统未能打开所选项。");
                        return;
                    }
                say("已提交打开请求。");
            } else if (action == Action::Reveal) {
                reveal(result.urls, this, say, [this, data, selected, cancelled, seq, say](QUrl parent) {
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
                                notify(QDesktopServices::openUrl(parent)
                                           ? "已打开父目录，未能自动选中文件。"
                                           : "文件管理器未能打开父目录。",
                                       true, true);
                            });
                    check->setFuture(
                        QtConcurrent::run([data, selected, cancelled] { return prepareSelection(data, selected, Action::Reveal, cancelled); }));
                });
            } else if (action == Action::Properties) {
                const auto answer = propertiesDialog(this, data->entries[first]);
                if (seq != actionSeq_ || data != model_->snapshot())
                    return;
                if (answer == PropertyChoice::CopyPath)
                    execute(Action::CopyPath, {first});
                if (answer == PropertyChoice::Reveal)
                    execute(Action::Reveal, {first});
            } else if (action == Action::Drag) {
                if (!(QApplication::mouseButtons() & Qt::LeftButton) || !isVisible() ||
                    (count > 1 && QApplication::keyboardModifiers() != Qt::ControlModifier) ||
                    QApplication::activeModalWidget())
                    return;
                // The X11 target can request the payload after exec returns. Qt owns the drag.
                auto *drag = new QDrag(table_);
                drag->setMimeData(fileMime(result));
                drag->exec(Qt::CopyAction, Qt::CopyAction);
            } else if (clipSeq == clipboardSeq_) {
                auto *clipboard = QApplication::clipboard();
                if (action == Action::Copy) {
                    clipboard->setMimeData(fileMime(result));
                    say(QStringLiteral("已复制 %1 个文件引用。").arg(count));
                } else {
                    clipboard->setText(result.clipboardText);
                    say(result.ambiguous ? "已复制文本，名称内含换行。" : "已复制文本。");
                }
            }
        });
    job->setFuture(QtConcurrent::run([data, selected, action, cancelled, large, sizeConfirmed] {
        return prepareSelection(data, selected, action, cancelled, large || sizeConfirmed);
    }));
}
void MainWindow::contextMenu(const QPoint &p) {
    if (inputPending_)
        return;
    const auto idx = table_->indexAt(p);
    if (idx.isValid() && !(idx.flags() & Qt::ItemIsEnabled))
        return;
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
    for (const auto &item : items) {
        if (item.second == Action::Copy || item.second == Action::Properties)
            menu.addSeparator();
        QString text = item.first;
        if (item.second == Action::Open)
            text += "\tEnter";
        if (item.second == Action::Reveal)
            text += "\tCtrl+Enter";
        if (item.second == Action::Copy)
            text += "\tCtrl+C";
        if (item.second == Action::CopyPath)
            text += "\tCtrl+Shift+C";
        if (item.second == Action::Properties)
            text += "\tAlt+Enter";
        menu.addAction(text, this, [this, item] { execute(item.second); });
    }
    menu.exec(table_->viewport()->mapToGlobal(p));
}
bool MainWindow::eventFilter(QObject *obj, QEvent *event) {
    if (scanning() && scanGate_ && (event->type() == QEvent::KeyPress ||
        event->type() == QEvent::InputMethod || event->type() == QEvent::Wheel ||
        event->type() == QEvent::MouseButtonPress))
        scanGate_->interaction.store(true);
    if (obj != edit_ && obj != table_)
        return QMainWindow::eventFilter(obj, event);
    if (obj == edit_ && event->type() == QEvent::FocusOut)
        firstAction_ = FirstAction::None;
    if (obj == edit_ && (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut))
        updateStyleFlag(searchFrame_, "focused", event->type() == QEvent::FocusIn);
    if (obj == edit_ && event->type() == QEvent::InputMethod) {
        composing_ = !static_cast<QInputMethodEvent *>(event)->preeditString().isEmpty();
        if (composing_)
            firstAction_ = FirstAction::None;
    }
    if (obj == edit_ && composing_)
        return QMainWindow::eventFilter(obj, event);
    if (obj == edit_ &&
        (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->modifiers() == Qt::ControlModifier &&
            (key->key() == Qt::Key_U || key->key() == Qt::Key_I)) {
            if (event->type() == QEvent::KeyPress)
                (key->key() == Qt::Key_U ? pathAction_ : caseAction_)->trigger();
            key->accept();
            return true;
        }
    }
    if (event->type() != QEvent::KeyPress)
        return QMainWindow::eventFilter(obj, event);
    auto *key = static_cast<QKeyEvent *>(event);
    const int k = key->key();
    const auto mods = key->modifiers();
    if (k == Qt::Key_Escape && table_->dragToken() && actionStop_) {
        invalidateAction();
        return true;
    }
    if (!mods && k == Qt::Key_Escape) {
        if (obj == table_)
            focusSearch();
        else
            hide();
        return true;
    }
    if ((k == Qt::Key_F3 && !mods) || (k == Qt::Key_D && mods == Qt::AltModifier)) {
        focusSearch();
        return true;
    }
    if (obj == edit_) {
        if (!mods && (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Down)) {
            auto action = FirstAction::Focus;
            if (k != Qt::Key_Down)
                action = firstAction_ == FirstAction::Focus || firstAction_ == FirstAction::Open
                             ? FirstAction::Open : FirstAction::Remember;
            activateFirst(action);
            return true;
        }

    } else if (obj == table_) {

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
void MainWindow::resizeEvent(QResizeEvent *e) {
    QMainWindow::resizeEvent(e);
    status();
}
} // namespace sf
