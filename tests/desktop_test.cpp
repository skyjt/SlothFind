#include "ui/dialogs.h"
#include "ui/mainwindow.h"
#include "desktop/resident.h"
#include <QApplication>
#include <QClipboard>
#include <QDBusConnection>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QCheckBox>
#include <QHeaderView>
#include <QFontDatabase>
#include <QListWidget>
#include <QTreeWidget>
#include <QComboBox>
#include <QToolButton>
#include "ui/resultheader.h"
#include "ui/resultview.h"
#include <QPainter>
#include <QAbstractItemDelegate>
#include <QKeySequenceEdit>
#include <QPushButton>
#include <QDir>
#include <QFile>
#include <QInputMethodEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QScrollArea>
#include <QTextEdit>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QProcess>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPointer>
#include <QScrollBar>
#include <QScreen>
#include <QSemaphore>
#include <QStandardPaths>
#include <QTableView>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>
#include <QtTest>
#include <algorithm>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/inotify.h>
#include <cerrno>
#include <unistd.h>

static std::atomic_bool denyWatch{false};
// Delay the scanner's directory registrations only. Preview guards use an
// independent descriptor and must remain responsive while the scan is slow.
static std::atomic_int slowScanFd{-1};
struct SlowScan {
    SlowScan() { slowScanFd = -2; }
    ~SlowScan() { slowScanFd = -1; }
};
// Hold queued scans or queries independently of the machine's speed.
struct HoldWorker {
    QThreadPool *pool = QThreadPool::globalInstance();
    int previous = pool->maxThreadCount();
    QSemaphore release;
    QFuture<void> worker;
    HoldWorker() {
        pool->setMaxThreadCount(1);
        worker = QtConcurrent::run([this] { release.acquire(); });
    }
    ~HoldWorker() {
        release.release();
        worker.waitForFinished();
        pool->setMaxThreadCount(previous);
    }
};
extern "C" int __real_inotify_add_watch(int, const char *, uint32_t);
extern "C" int __wrap_inotify_add_watch(int fd, const char *path, uint32_t mask) {
    int unassigned = -2;
    if (slowScanFd == unassigned)
        slowScanFd.compare_exchange_strong(unassigned, fd);
    if (slowScanFd == fd && (mask & IN_CLOSE_WRITE))
        QThread::msleep(5);
    if (denyWatch && (mask & IN_MASK_ADD)) {
        errno = ENOSPC;
        return -1;
    }
    return __real_inotify_add_watch(fd, path, mask);
}

static QVector<int> columnWidths(QHeaderView *header) {
    QVector<int> widths;
    for (int i = 0; i < header->count(); ++i)
        widths.append(header->sectionSize(i));
    return widths;
}

static void dragDivider(QHeaderView *header, int column, int width) {
    QWidget *viewport = header->viewport();
    const int oldWidth = header->sectionSize(column);
    const QPoint start(header->sectionViewportPosition(column) + oldWidth - 1, viewport->height() / 2);
    const QPoint end = start + QPoint(width - oldWidth, 0);
    QTest::mousePress(viewport, Qt::LeftButton, {}, start);
    QMouseEvent move(QEvent::MouseMove, end, viewport->mapToGlobal(end), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(viewport, &move);
    QTest::mouseRelease(viewport, Qt::LeftButton, {}, end);
}

class DesktopTest : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.FileManager1")
    QStringList located;
    QUrl opened;
    int openedCount = 0;
    QTemporaryDir config;
  public slots:
    void ShowItems(const QStringList &urls, const QString &) {
        located = urls;
    }
    void openFile(const QUrl &url) {
        opened = url;
        ++openedCount;
    }
  private slots:
    void initTestCase() {
        QVERIFY(config.isValid());
    }
    void init() {
        const auto dir = config.filePath(QTest::currentTestFunction());
        QVERIFY(QDir().mkpath(dir));
        qputenv("XDG_CACHE_HOME", QFile::encodeName(dir + "/cache"));
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(dir));
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir);
        QApplication::clipboard()->clear();
    }
    void savedExclusionsAreAlwaysApplied() {
        QTemporaryDir dir;
        QDir root(dir.path());
        QVERIFY(root.mkdir("private") && root.mkdir("extra"));
        const auto path = QFile::encodeName(dir.path());
        QSettings settings(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind");
        settings.setValue("excludedPaths", QVariantList{path + "/private"});
        settings.sync();
        sf::MainWindow win({path, {path + "/extra"}});
        win.show();
        QTRY_VERIFY(win.snapshot());
        QCOMPARE(win.snapshot()->entries.size(), 0);
        win.useScope({path, {}}); // A second launch forwarded to the resident process.
        QTRY_VERIFY(win.snapshot() && win.snapshot()->entries.size() == 1);
        QCOMPARE(win.snapshot()->entries[0].path(), path + "/extra");
        QCOMPARE(win.scope().excludes, QVector<QByteArray>{path + "/private"});
        win.useScope({path, {path + "/private"}});
        QCOMPARE(win.scope().excludes.size(), 1);
    }
    void quotaRetryOnlyRechecksGaps() {
        struct Reset { ~Reset() { denyWatch = false; } } reset;
        QTemporaryDir dir;
        QDir root(dir.path());
        QVERIFY(root.mkdir("healthy"));
        const auto base = QFile::encodeName(dir.path());
        QFile file(dir.filePath("healthy/report.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        sf::MainWindow win({base, {}});
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        win.findChild<QLineEdit *>("searchEdit")->setText("report");
        QTRY_COMPARE(table->model()->rowCount(), 1);
        table->selectRow(0);
        QFile observed;
        QVERIFY(observed.open(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC), QIODevice::ReadOnly,
                              QFileDevice::AutoCloseHandle));
        QVERIFY(::inotify_add_watch(observed.handle(), base + "/healthy", IN_OPEN) >= 0);
        denyWatch = true;
        QVERIFY(root.mkdir("gap"));
        QTRY_VERIFY(win.snapshot() && !win.snapshot()->watchError.isEmpty());
        auto *retry = win.findChild<QTimer *>("coverageRetry");
        QVERIFY(retry && retry->isActive());
        QCOMPARE(retry->interval(), 15000);
        QFile missed(dir.filePath("gap/report.txt"));
        QVERIFY(missed.open(QIODevice::WriteOnly));
        missed.close();
        const auto before = win.snapshot();
        for (int delay : {30000, 60000, 120000, 240000, 300000, 300000}) {
            retry->start(1);
            QTRY_COMPARE(retry->interval(), delay);
            QCOMPARE(win.snapshot().get(), before.get());
            QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
        }
        QFile live(dir.filePath("report-live.txt"));
        QVERIFY(live.open(QIODevice::WriteOnly));
        live.close();
        QTRY_COMPARE(table->model()->rowCount(), 2);
        denyWatch = false;
        retry->start(1);
        QTRY_COMPARE(table->model()->rowCount(), 3);
        QCOMPARE(win.coverageStatus(), QString("实时监听"));
        QVERIFY(!retry->isActive());
        QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
        char event[1024];
        QCOMPARE(::read(observed.handle(), event, sizeof event), ssize_t(-1));
        QCOMPARE(errno, EAGAIN);
        QVERIFY(missed.remove());
        QTRY_COMPARE(table->model()->rowCount(), 2);
    }
    void skippedPermissionsKeepSelection() {
        if (!::geteuid())
            QSKIP("Requires an unprivileged process");
        QTemporaryDir dir;
        const auto root = QFile::encodeName(dir.path()), denied = root + "/blocked";
        QVERIFY(!::mkdir(denied, 0700));
        for (const auto &path : {"report", "blocked/report"}) {
            QFile file(dir.filePath(path));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        QVERIFY(!::chmod(denied, 0000));
        sf::MainWindow win({root, {}});
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        win.findChild<QLineEdit *>("searchEdit")->setText("report");
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QCOMPARE(win.coverageStatus(), QString("实时监听"));
        QCOMPARE(win.snapshot()->entries.size(), 1);
        table->selectRow(0);
        auto *retry = win.findChild<QTimer *>("coverageRetry");
        QVERIFY(retry && !retry->isActive());
        QFile file(dir.filePath("another-report"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QTRY_COMPARE(table->model()->rowCount(), 2);
        QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
        QVERIFY(!::chmod(denied, 0700));
        QTRY_COMPARE(table->model()->rowCount(), 3);
        QCOMPARE(win.coverageStatus(), QString("实时监听"));
        QVERIFY(!retry->isActive());
        QVERIFY(!::chmod(denied, 0000));
        QTRY_COMPARE(table->model()->rowCount(), 2);
        QCOMPARE(win.coverageStatus(), QString("实时监听"));
        QVERIFY(!retry->isActive());
        QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
        QCOMPARE(table->selectionModel()->selectedRows().first().data(Qt::ToolTipRole).toString(),
                 dir.filePath("report"));
        QVERIFY(!::chmod(denied, 0700));
    }
    void idlePermissionChangesLeavePromptAlone() {
        if (!::geteuid())
            QSKIP("Requires an unprivileged process");
        QTemporaryDir dir;
        const auto root = QFile::encodeName(dir.path()), child = root + "/restricted";
        QVERIFY(!::mkdir(child, 0700));
        QFile file(dir.filePath("log"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        sf::MainWindow win({root, {}});
        win.show();
        auto *view = win.findChild<sf::ResultView *>();
        auto *badge = win.findChild<QToolButton *>("scopeStatus");
        auto *prompt = win.findChild<QWidget *>("emptyState");
        auto *progress = win.findChild<QLabel *>("progressText");
        QTRY_COMPARE(badge->text(), QString("实时监听"));
        QTRY_VERIFY(prompt->isVisible());
        QTest::qWait(100);
        // Ignore the search edit's blinking caret. Watch only the idle UI.
        struct Activity : QObject {
            int events = 0;
            bool eventFilter(QObject *, QEvent *event) override {
                switch (event->type()) {
                case QEvent::ToolTipChange:
                case QEvent::Show:
                case QEvent::Hide:
                case QEvent::Paint:
                    ++events;
                    break;
                default:
                    break;
                }
                return false;
            }
        } activity;
        for (auto *widget : QList<QWidget *>{view->viewport(), prompt, badge, progress})
            widget->installEventFilter(&activity);
        QSignalSpy resets(view->model(), &QAbstractItemModel::modelReset);
        // The desktop may repeat a palette notification whose colors are
        // overridden by our theme. This must not reapply the stylesheet.
        auto palette = qApp->palette();
        palette.setColor(QPalette::Text, Qt::red);
        QVERIFY(QMetaObject::invokeMethod(qApp, "paletteChanged", Qt::DirectConnection,
                                          Q_ARG(QPalette, palette)));
        const auto initial = win.snapshot();
        QVERIFY(!::utimensat(AT_FDCWD, root, nullptr, 0));
        QTRY_VERIFY(win.snapshot() != initial);
        for (int i = 0; i < 2; ++i) {
            QVERIFY(!::chmod(child, 0000));
            QTRY_COMPARE(win.snapshot()->entries.size(), 1);
            QCOMPARE(badge->text(), QString("实时监听"));
            QVERIFY(!win.findChild<QTimer *>("coverageRetry")->isActive());
            QVERIFY(file.open(QIODevice::Append));
            QCOMPARE(file.write("x"), qint64(1));
            file.close();
            QVERIFY(!::chmod(child, 0700));
            QTRY_COMPARE(win.snapshot()->entries.size(), 2);
        }
        QTest::qWait(500); // Include the coalesced cache write.
        QCOMPARE(resets.count(), 0);
        QCOMPARE(activity.events, 0);
        QCOMPARE(view->model()->rowCount(), 0);
    }
    void idleSearchKeepsLiveIndex() {
        QTemporaryDir dir;
        const auto root = QFile::encodeName(dir.path());
        QVERIFY(QDir(dir.path()).mkdir("samples"));
        const sf::Scope scope{root, {}};
        sf::MainWindow win(scope);
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        auto *types = win.findChild<QComboBox *>("typeCombo");
        auto *badge = win.findChild<QToolButton *>("scopeStatus");
        auto *title = win.findChild<QLabel *>("stateTitle");
        auto *model = win.findChild<sf::ResultView *>()->model();
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        win.show();
        QTRY_COMPARE(badge->text(), QString("实时监听"));
        QCOMPARE(model->rowCount(), 0);
        QCOMPARE(title->text(), QString("输入关键词开始查找"));
        bool flashed = false;
        const auto connection = connect(&win, &sf::MainWindow::snapshotChanged, [&] {
            flashed |= win.coverageStatus() != "实时监听" || badge->text() != "实时监听";
        });
        // Attribute changes on an existing directory used to empty and re-query the table.
        const auto before = win.snapshot();
        QVERIFY(!::chmod(root + "/samples", 0700));
        QTRY_VERIFY(win.snapshot() != before);
        edit->setText("  ");
        QFile file(dir.filePath("samples/new.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QTRY_COMPARE(win.snapshot()->entries.size(), 2);
        QCOMPARE(resets.count(), 0);
        QVERIFY(!flashed);
        disconnect(connection);
        edit->setText("new");
        QTRY_COMPARE(model->rowCount(), 1);
        edit->setText("absent");
        QTRY_COMPARE(title->text(), QString("没有找到匹配项"));
        // An unrelated write must not hide the empty state or flash a query prompt.
        auto *count = win.findChild<QLabel *>("resultCount");
        const auto emptySnapshot = win.snapshot();
        resets.clear();
        QVERIFY(file.open(QIODevice::Append));
        QCOMPARE(file.write("text"), qint64(4));
        file.close();
        QTRY_VERIFY(win.snapshot() != emptySnapshot &&
                    static_cast<sf::ResultModel *>(model)->shows(win.snapshot()));
        QCOMPARE(resets.count(), 0);
        QVERIFY(title->isVisible());
        QCOMPARE(count->text(), QString("0 项结果"));
        edit->clear();
        QCOMPARE(model->rowCount(), 0);
        QCOMPARE(title->text(), QString("输入关键词开始查找"));
        types->setCurrentIndex(int(sf::Type::Folder));
        QTRY_COMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, 0).data().toString(), QString("samples"));
        types->setCurrentIndex(0);
        QCOMPARE(model->rowCount(), 0);
        edit->setText("*");
        QTRY_COMPARE(model->rowCount(), 2);
        edit->clear();
        resets.clear();
        win.beginScan();
        QVERIFY(win.scanning());
        QTRY_COMPARE(badge->text(), QString("实时监听"));
        QCOMPARE(model->rowCount(), 0);
        QCOMPARE(resets.count(), 0);
    }
    void typingPublishesOnlyCompleteResults() {
        QTemporaryDir dir;
        for (const auto &name : {"report-a", "report-b", "bill"}) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        QSettings settings(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind");
        settings.setValue("queryDelay", 50);
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        auto *table = win.findChild<sf::ResultView *>();
        auto *model = table->model();
        edit->setText("rep");
        QTRY_COMPARE(model->rowCount(), 2);
        table->selectRow(1);
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        edit->setText("report");
        QCOMPARE(model->rowCount(), 2);
        QTRY_COMPARE(table->terms(false), QStringList{"report"});
        QCOMPARE(resets.count(), 0);
        QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
        // Pending rows are for display only. No operation may act on the old term.
        QApplication::clipboard()->setText("original");
        edit->setText("report-a");
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        edit->setText("bill");
        QCOMPARE(model->rowCount(), 2);
        QTRY_COMPARE(model->index(0, 0).data().toString(), QString("bill"));
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(resets.count(), 1);
        QCOMPARE(QApplication::clipboard()->text(), QString("original"));
        QVERIFY(!table->selectionModel()->hasSelection());
        edit->setText("report");
        edit->clear();
        QCOMPARE(model->rowCount(), 0);
        QTest::qWait(90);
        QCOMPARE(model->rowCount(), 0);
    }
    void directoryAttributesKeepVisibleResults_data() {
        QTest::addColumn<bool>("overlap");
        QTest::newRow("parent and root") << false;
        QTest::newRow("while refreshing another file") << true;
    }
    void directoryAttributesKeepVisibleResults() {
        QFETCH(bool, overlap);
        QTemporaryDir dir;
        const auto root = QFile::encodeName(dir.path()), parent = root + "/docs";
        QVERIFY(!::mkdir(parent, 0700));
        for (int i = 0; i < 40; ++i) {
            QFile file(dir.filePath(QString("docs/report-%1").arg(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        sf::MainWindow win({root, {}});
        win.show();
        auto *table = win.findChild<sf::ResultView *>();
        auto *model = static_cast<sf::ResultModel *>(table->model());
        win.findChild<QLineEdit *>("searchEdit")->setText("report");
        QTRY_VERIFY(!win.scanning() && model->rowCount() == 40 && model->shows(win.snapshot()));
        table->selectRow(4);
        QCoreApplication::processEvents();
        const auto selected = model->index(4, 0).data();
        // A paint can show an empty viewport even when the row count never changes.
        struct Monitor : QObject {
            QAbstractItemModel *model;
            bool blank = false;
            bool eventFilter(QObject *, QEvent *event) override {
                if (event->type() == QEvent::Show ||
                    (event->type() == QEvent::Paint && !model->index(0, 0).data().isValid()))
                    blank = true;
                return false;
            }
        } monitor;
        monitor.model = model;
        table->viewport()->installEventFilter(&monitor);
        win.findChild<QWidget *>("emptyState")->installEventFilter(&monitor);
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        auto before = win.snapshot();
        if (overlap) {
            // Touch the parent just as a new snapshot schedules a query. An interim
            // query must not publish zero matches while the directory is checked.
            sf::Snapshot intermediate;
            const auto connection = connect(&win, &sf::MainWindow::snapshotChanged, [&] {
                if (!intermediate && win.snapshot() != before) {
                    intermediate = win.snapshot();
                    QVERIFY(!::chmod(parent, 0700));
                }
            });
            QFile log(dir.filePath("unrelated.log"));
            QVERIFY(log.open(QIODevice::WriteOnly));
            log.close();
            QTRY_VERIFY(intermediate && win.snapshot() != intermediate && model->shows(win.snapshot()));
            disconnect(connection);
        } else {
            QVERIFY(!::utimensat(AT_FDCWD, parent, nullptr, 0));
            QTRY_VERIFY(win.snapshot() != before && model->shows(win.snapshot()));
            before = win.snapshot();
            QVERIFY(!::chmod(root, 0700));
            QTRY_VERIFY(win.snapshot() != before && model->shows(win.snapshot()));
            // A second directory can change while the first is being verified.
            // Both checks must complete without discarding the first verdict.
            before = win.snapshot();
            bool queued = false;
            const auto connection = connect(&win, &sf::MainWindow::snapshotChanged, [&] {
                if (!queued && win.snapshot() == before) {
                    queued = true;
                    QVERIFY(!::chmod(root, 0700));
                }
            });
            QVERIFY(!::chmod(parent, 0700));
            QTRY_VERIFY(queued && win.snapshot() != before && model->shows(win.snapshot()));
            disconnect(connection);
        }
        QCOMPARE(resets.count(), 0);
        QVERIFY(!monitor.blank);
        QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
        QCOMPARE(table->selectionModel()->selectedRows().first().data(), selected);
        QCOMPARE(win.coverageStatus(), QString("实时监听"));
    }
    void directoryMoveOverridesPendingAttributeCheck() {
        sf::ResultModel model;
        auto data = std::make_shared<sf::Catalog>();
        sf::DirectoryEntries docs("/docs");
        data->entries.building().append(docs.make("report", {}, 10, 0));
        model.replace(data, {0});
        QSignalSpy changes(&model, &QAbstractItemModel::dataChanged);
        model.withhold({"/docs"}, {"/docs"});
        QVERIFY(!model.index(0, 0).data().isValid());
        QVERIFY(changes.isEmpty());
        model.withhold({"/docs"}); // Move/delete must conceal the row synchronously.
        QVERIFY(!changes.isEmpty());
        model.finishAttributeCheck({"/docs"});
        QVERIFY(!model.index(0, 0).data().isValid());
    }
    void revokedDirectoryBlocksActionsDuringVerification() {
        if (!::geteuid())
            QSKIP("Requires an unprivileged process");
        QTemporaryDir dir;
        const auto root = QFile::encodeName(dir.path()), parent = root + "/docs";
        QVERIFY(!::mkdir(parent, 0700));
        QFile file(dir.filePath("docs/report"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        sf::MainWindow win({root, {}});
        win.show();
        auto *table = win.findChild<sf::ResultView *>();
        auto *model = table->model();
        win.findChild<QLineEdit *>("searchEdit")->setText("report");
        QTRY_VERIFY(!win.scanning() && model->rowCount() == 1);
        table->selectRow(0);
        QApplication::clipboard()->setText("original");
        {
            HoldWorker hold;
            QSignalSpy changes(model, &QAbstractItemModel::dataChanged);
            QVERIFY(!::chmod(parent, 0000));
            QTRY_VERIFY(!model->index(0, 0).data().isValid());
            QCOMPARE(model->rowCount(), 1);
            QVERIFY(!model->index(0, 0).data(Qt::ToolTipRole).isValid());
            QCOMPARE(model->index(0, 0).flags(), Qt::ItemFlags(Qt::NoItemFlags));
            QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
            QTRY_VERIFY(!changes.isEmpty()); // A stalled worker cannot leave old pixels on screen.
            QVERIFY(!model->index(0, 0).data().isValid());
        }
        QTRY_COMPARE(model->rowCount(), 0);
        QVERIFY(!table->selectionModel()->hasSelection());
        QVERIFY(!::chmod(parent, 0700));
        QTRY_COMPARE(model->rowCount(), 1);
        QVERIFY(!table->selectionModel()->hasSelection());
        QCOMPARE(QApplication::clipboard()->text(), QString("original"));
        QVERIFY(!QApplication::clipboard()->mimeData()->hasUrls());
    }
    void unrelatedChangesKeepResultMappingAndSelection() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("other"));
        for (int i = 0; i < 60; ++i) {
            QFile file(dir.filePath(QString("report-%1.txt").arg(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        auto *table = win.findChild<sf::ResultView *>();
        auto *model = static_cast<sf::ResultModel *>(table->model());
        win.findChild<QLineEdit *>("searchEdit")->setText("report");
        QTRY_COMPARE(model->rowCount(), 60);
        table->selectRow(35);
        table->scrollTo(model->index(35, 0), QAbstractItemView::PositionAtCenter);
        QPersistentModelIndex selected(model->index(35, 0));
        const auto name = selected.data().toString();
        const int pos = table->verticalScrollBar()->value();
        const int oldIndex = model->entryIndex(35);
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        QSignalSpy changes(model, &QAbstractItemModel::dataChanged);
        QSignalSpy selections(table->selectionModel(), &QItemSelectionModel::selectionChanged);
        QFile log(dir.filePath("aaa.log"));
        QVERIFY(log.open(QIODevice::WriteOnly));
        log.close();
        QTRY_VERIFY(model->entryIndex(35) != oldIndex && model->shows(win.snapshot()));
        const auto before = win.snapshot();
        QVERIFY(!::chmod(QFile::encodeName(dir.filePath("other")), 0700));
        QTRY_VERIFY(win.snapshot() != before && model->shows(win.snapshot()));
        QCOMPARE(changes.count(), 0);
        QCOMPARE(resets.count(), 0);
        QCOMPARE(selections.count(), 0);
        QVERIFY(selected.isValid() && table->selectionModel()->isSelected(selected));
        QCOMPARE(selected.data().toString(), name);
        QCOMPARE(table->verticalScrollBar()->value(), pos);
        // A background editor replaces a file outside the visible rows.
        // Update the underlying identity and size without resetting the view.
        const auto other = model->index(5, 0).data(Qt::ToolTipRole).toString();
        QFile temporary(dir.filePath(".saving"));
        QVERIFY(temporary.open(QIODevice::WriteOnly));
        QCOMPARE(temporary.write("saved"), qint64(5));
        temporary.close();
        QVERIFY(!::rename(QFile::encodeName(temporary.fileName()), QFile::encodeName(other)));
        QTRY_COMPARE(model->index(5, 2).data().toString(), QString("5 B"));
        QCOMPARE(resets.count(), 0);
        QCOMPARE(changes.count(), 0);
        QVERIFY(selected.isValid() && table->selectionModel()->isSelected(selected));
        QCOMPARE(table->verticalScrollBar()->value(), pos);
        QFile target(dir.filePath(name));
        QVERIFY(target.open(QIODevice::Append));
        QCOMPARE(target.write("123"), qint64(3));
        target.close();
        QTRY_COMPARE(model->index(35, 2).data().toString(), QString("3 B"));
        QCOMPARE(resets.count(), 0);
        QVERIFY(!changes.isEmpty());
        for (const auto &event : changes) {
            QCOMPARE(event.at(0).toModelIndex(), event.at(1).toModelIndex());
            QCOMPARE(event.at(0).toModelIndex().row(), 35);
        }
        // Replace the same name with a distinct inode, never keep its selection.
        QVERIFY(!::rename(QFile::encodeName(log.fileName()), QFile::encodeName(target.fileName())));
        QTRY_VERIFY(!table->selectionModel()->hasSelection());
        QVERIFY(!selected.isValid());
        QCOMPARE(model->rowCount(), 60);
        QCOMPARE(model->index(35, 2).data().toString(), QString("0 B"));
    }
    void manualRescanKeepsOnlyGuardedResults() {
        QTemporaryDir dir;
        const auto root = QFile::encodeName(dir.path());
        QVERIFY(QDir(dir.path()).mkdir("team"));
        QFile file(dir.filePath("team/report.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        sf::MainWindow win({root, {}});
        win.show();
        auto *table = win.findChild<sf::ResultView *>();
        auto *model = static_cast<sf::ResultModel *>(table->model());
        win.findChild<QLineEdit *>("searchEdit")->setText("report");
        QTRY_VERIFY(!win.scanning() && model->rowCount() == 1 && model->shows(win.snapshot()));
        table->selectRow(0);
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        const auto before = win.snapshot();
        win.beginScan();
        QCOMPARE(model->rowCount(), 1);
        QTRY_VERIFY(win.snapshot() != before && !win.scanning() && model->shows(win.snapshot()));
        QCOMPARE(resets.count(), 0);
        QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
        win.beginScan();
        win.toggleScanPause();
        QVERIFY(win.scanPaused());
        QCOMPARE(model->rowCount(), 1);
        QVERIFY(QDir(dir.path()).rename("team", "archive"));
        QTRY_COMPARE(model->rowCount(), 0);
        win.toggleScanPause();
        QTRY_COMPARE(model->index(0, 0).data(Qt::ToolTipRole).toString(), dir.filePath("archive/report.txt"));
        QVERIFY(!table->selectionModel()->hasSelection());
    }
    void hiddenDirectoryChoicesPersist() {
        QTemporaryDir first, second;
        for (auto *dir : {&first, &second}) {
            QVERIFY(QDir(dir->path()).mkdir(".project"));
            QFile file(dir->filePath(".project/report.txt"));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        const auto root = QFile::encodeName(first.path());
        sf::Scope scope{root, {}, {QFile::encodeName(second.path())}};
        {
            sf::MainWindow win(scope);
            win.show();
            auto *table = win.findChild<QTableView *>("resultView");
            win.findChild<QLineEdit *>("searchEdit")->setText("report");
            QTRY_COMPARE(table->model()->rowCount(), 2);
            scope.skipHiddenRoots = {root};
            win.applyOptions({}, scope, false);
            QCOMPARE(table->model()->rowCount(), 0);
            QTRY_COMPARE(table->model()->rowCount(), 1);
            QCOMPARE(table->model()->index(0, 0).data(Qt::ToolTipRole).toString(),
                     second.filePath(".project/report.txt"));
        }
        sf::MainWindow reopened;
        reopened.show();
        QCOMPARE(reopened.scope().paths(), scope.paths());
        QCOMPARE(reopened.scope().skipHiddenRoots, QVector<QByteArray>{root});
        auto *model = reopened.findChild<QTableView *>("resultView")->model();
        reopened.findChild<QLineEdit *>("searchEdit")->setText("report");
        QTRY_COMPARE(model->rowCount(), 1);
        scope.skipHiddenRoots.clear();
        reopened.applyOptions({}, scope, false);
        QTRY_COMPARE(model->rowCount(), 2);
    }
    void firstRunRootChoices() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir(".含 空格"));
        const auto path = dir.filePath(".含 空格");
        QWidget parent;
        QTimer::singleShot(20, &parent, [&] {
            auto *dlg = parent.findChild<QDialog *>("scopeDialog");
            QVERIFY(dlg);
            QTimer::singleShot(3000, dlg, &QDialog::reject);
            auto *edit = dlg->findChild<QLineEdit *>("rootPath");
            auto *tree = dlg->findChild<QTreeWidget *>("scopeChoices");
            auto *ok = dlg->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
            QVERIFY(edit && tree && ok);
            QVERIFY(dlg->findChild<QPushButton *>("defaultExclusionsButton"));
            const QLabel *note = nullptr;
            for (const auto *label : dlg->findChildren<QLabel *>())
                if (label->text().contains("软链接") && label->text().contains("挂载点") &&
                    label->text().contains("/mnt/data"))
                    note = label;
            QVERIFY(note);
            const int initial = tree->topLevelItemCount();
            for (int i = 0; i < initial; ++i)
                tree->topLevelItem(i)->setCheckState(0, Qt::Unchecked);
            QVERIFY(!ok->isEnabled());
            edit->setText(dir.filePath("missing"));
            ok->click();
            QCOMPARE(tree->topLevelItemCount(), initial);
            QVERIFY(dlg->findChild<QLabel *>("rootFeedback")->isVisible());
            dlg->resize(488, 328);
            QTest::qWait(30);
            QVERIFY(note->mapTo(dlg, {}).y() >= tree->mapTo(dlg, {}).y() + tree->height());
            edit->setText(path + "/");
            edit->setFocus();
            QTest::keyClick(edit, Qt::Key_Return);
            QVERIFY(dlg->isVisible() && edit->text().isEmpty());
            QCOMPARE(tree->topLevelItemCount(), initial + 1);
            auto *item = tree->topLevelItem(initial);
            QCOMPARE(item->checkState(0), Qt::Checked);
            auto *box = qobject_cast<QCheckBox *>(tree->itemWidget(item, 1));
            QVERIFY(box && box->isChecked());
            box->click();
            edit->setText(path);
            dlg->findChild<QPushButton *>("addRoot")->click();
            QCOMPARE(tree->topLevelItemCount(), initial + 1);
            QVERIFY(!box->isChecked());
            edit->setText(dir.path());
            ok->click();
        });
        const auto result = sf::chooseScope(&parent, {});
        QVERIFY(result);
        QCOMPARE(result->root, QFile::encodeName(path));
        QCOMPARE(result->extraRoots, QVector<QByteArray>{QFile::encodeName(dir.path())});
        QCOMPARE(result->skipHiddenRoots, QVector<QByteArray>{QFile::encodeName(path)});
    }
    void longPathsWrapInProperties() {
        sf::DirectoryEntries folder("/home/user/" + QByteArray(360, 'p'));
        const auto entry = folder.make(QByteArray(180, 'm') + ".txt", {}, 15, 0);
        QWidget parent;
        QTimer::singleShot(60, &parent, [&] {
            auto *dialog = parent.findChild<QDialog *>("propertiesDialog");
            QVERIFY(dialog);
            QTimer::singleShot(3000, dialog, &QDialog::reject);
            auto *area = dialog->findChild<QScrollArea *>();
            QVERIFY(area);
            QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
            QStringList fields;
            for (auto *value : dialog->findChildren<QTextEdit *>()) {
                QVERIFY(value->isReadOnly());
                QTRY_VERIFY(value->viewport()->height() >= value->document()->size().toSize().height());
                fields.append(value->toPlainText());
            }
            QVERIFY(fields.contains(entry.parent()));
            QVERIFY(fields.contains(entry.name().toString()));
            dialog->reject();
        });
        QCOMPARE(sf::propertiesDialog(&parent, entry), sf::PropertyChoice::Close);
    }
    void reversibleDefaultExclusions() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("project/node_modules"));
        QFile file(dir.filePath("project/node_modules/marker.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const sf::Scope scope{QFile::encodeName(dir.path()), {}};
        {
            sf::MainWindow win(scope);
            win.show();
            QTRY_VERIFY(win.snapshot() && !win.scanning());
            QCOMPARE(win.snapshot()->entries.size(), 1);
            sf::OptionsDialog dlg({}, scope, win.snapshot(), {}, false, {}, sf::OptionsDialog::Index, &win);
            auto *button = dlg.findChild<QPushButton *>("defaultExclusionsButton");
            QVERIFY(button);
            for (const bool accept : {false, true}) {
                QTimer::singleShot(0, &dlg, [&dlg, accept] {
                    auto *defaults = dlg.findChild<QDialog *>("defaultExclusionsDialog");
                    QVERIFY(defaults);
                    QTimer::singleShot(3000, defaults, &QDialog::reject);
                    const auto boxes = defaults->findChildren<QCheckBox *>("defaultExclusion");
                    QCOMPARE(boxes.size(), sf::defaultExclusions().size());
                    for (auto *box : boxes) {
                        QVERIFY(box->isChecked());
                        if (box->property("ruleKey").toByteArray() == "node_modules")
                            box->click();
                    }
                    defaults->findChild<QDialogButtonBox *>()->button(
                        accept ? QDialogButtonBox::Ok : QDialogButtonBox::Cancel)->click();
                });
                button->click();
                QCOMPARE(dlg.scope().disabledDefaultExclusions.size(), int(accept));
            }
            win.applyOptions({}, dlg.scope(), false);
            auto *model = win.findChild<sf::ResultView *>()->model();
            win.findChild<QLineEdit *>("searchEdit")->setText("marker");
            QTRY_COMPARE(model->rowCount(), 1);
        }
        sf::MainWindow reopened;
        reopened.show();
        QCOMPARE(reopened.scope().disabledDefaultExclusions, QVector<QByteArray>{"node_modules"});
        auto *model = reopened.findChild<sf::ResultView *>()->model();
        reopened.findChild<QLineEdit *>("searchEdit")->setText("marker");
        QTRY_COMPARE(model->rowCount(), 1);
        reopened.applyOptions({}, scope, false);
        QCOMPARE(model->rowCount(), 0);
        QTRY_VERIFY(reopened.snapshot() && !reopened.scanning());
        QCOMPARE(reopened.snapshot()->entries.size(), 1);
    }
    void optionsShowEachRoot() {
        QTemporaryDir dir;
        const auto root = QFile::encodeName(dir.path());
        const auto good = root + "/good", missing = root + "/missing";
        QVERIFY(!::mkdir(good, 0700));
        sf::Scope scope{good, {}, {missing}, {missing}};
        sf::LiveIndex index(scope);
        QWidget parent;
        sf::OptionsDialog dlg({}, scope, index.refresh(), {}, false, {}, sf::OptionsDialog::Index, &parent);
        auto *list = dlg.findChild<QTreeWidget *>("includedRoots");
        bool note = false;
        for (const auto *label : dlg.findChildren<QLabel *>())
            note |= label->text().contains("软链接") && label->text().contains("挂载点") &&
                    label->text().contains("/mnt/data");
        QVERIFY(note);
        QVERIFY(list && list->topLevelItemCount() == 2);
        QVERIFY(list->topLevelItem(0)->text(0).contains("实时监听 · 1 个目录监听 · 校验于"));
        QVERIFY(list->topLevelItem(1)->text(0).contains("不可访问 · 0 个目录监听"));
        QVERIFY(list->topLevelItem(1)->text(0).contains("目录不可访问或经过符号链接"));
        QCOMPARE(dlg.scope().skipHiddenRoots, QVector<QByteArray>{missing});
        auto *first = qobject_cast<QCheckBox *>(list->itemWidget(list->topLevelItem(0), 1));
        auto *second = qobject_cast<QCheckBox *>(list->itemWidget(list->topLevelItem(1), 1));
        QVERIFY(first && second && first->isChecked() && !second->isChecked());
        first->click();
        second->click();
        QVERIFY(!::mkdir(missing, 0700));
        sf::FileChanges changes;
        index.drain(changes);
        dlg.setSnapshot(index.update(changes));
        QVERIFY(list->topLevelItem(1)->text(0).contains("实时监听 · 1 个目录监听"));
        QCOMPARE(dlg.scope().paths(), scope.paths());
        QCOMPARE(dlg.scope().skipHiddenRoots, QVector<QByteArray>{good});
    }
    void selectionFollowsVerifiedMoves() {
        QTemporaryDir dir, other;
        QDir root(dir.path());
        QVERIFY(root.mkdir("team") && root.mkdir("archive"));
        QFile file(dir.filePath("team/report.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        sf::Scope scope{QFile::encodeName(dir.path()), {}, {QFile::encodeName(other.path())}};
        sf::MainWindow win(scope);
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        win.findChild<QLineEdit *>("searchEdit")->setText("report");
        QTRY_COMPARE(table->model()->rowCount(), 1);
        table->selectRow(0);
        auto selected = [&]() {
            return table->selectionModel()->selectedRows().value(0).data(Qt::ToolTipRole).toString();
        };
        QVERIFY(root.rename("team/report.txt", "archive/report-new.txt"));
        QTRY_COMPARE(selected(), dir.filePath("archive/report-new.txt"));
        QVERIFY(root.rename("archive", "saved"));
        QTRY_COMPARE(selected(), dir.filePath("saved/report-new.txt"));
        const auto destination = other.filePath("report-outside.txt");
        QVERIFY(QFile::rename(dir.filePath("saved/report-new.txt"), destination));
        QTRY_COMPARE(table->model()->index(0, 0).data(Qt::ToolTipRole).toString(), destination);
        QVERIFY(selected().isEmpty());
        table->selectRow(0);
        QVERIFY(QFile::rename(destination, other.filePath("unrelated.txt")));
        QTRY_COMPARE(table->model()->rowCount(), 0);
        QVERIFY(selected().isEmpty());
    }
    void denseSelectionFollowsRename() {
        QTemporaryDir dir;
        for (int i = 0; i < 4100; ++i) {
            QFile file(dir.filePath(QString::number(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        win.findChild<QLineEdit *>("searchEdit")->setText("*");
        QTRY_COMPARE(table->model()->rowCount(), 4100);
        table->selectRow(0);
        QVERIFY(QDir(dir.path()).rename("0", "z"));
        QTRY_COMPARE(table->selectionModel()->selectedRows().value(0).data().toString(), QString("z"));
        QCOMPARE(table->selectionModel()->selectedRows().first().row(), 4099);
        QVERIFY(QDir(dir.path()).rename("z", "0"));
        QTRY_COMPARE(table->selectionModel()->selectedRows().value(0).data().toString(), QString("0"));
    }
    void searchableDuringFirstScan() {
        QTemporaryDir dir;
        const auto root = QFile::encodeName(dir.path());
        for (int i = 0; i < 20000; ++i) {
            QFile file(dir.filePath(QString("报表-%1.txt").arg(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        sf::MainWindow win({root, {}});
        auto *table = win.findChild<QTableView *>("resultView");
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        edit->setText("报表 ext:txt");
        bool sawPreview = false;
        connect(&win, &sf::MainWindow::snapshotChanged, &win, [&] {
            auto view = win.snapshot();
            if (!view || !view->partial || !win.scanning() || sawPreview)
                return;
            sawPreview = true;
            QVERIFY(table->model()->rowCount() > 0 && table->model()->rowCount() <= 256);
            QVERIFY(win.findChild<QLabel *>("resultCount")->text().startsWith("已找到 "));
            QVERIFY(win.findChild<QProgressBar *>("scanLine")->isVisible());
            QVERIFY(sf::currentEntry(*view, view->entries.first()));
            table->selectRow(0);
        });
        win.show();
        QTRY_COMPARE(table->model()->rowCount(), 20000);
        QVERIFY(sawPreview);
        QVERIFY(!win.scanning() && !win.snapshot()->partial);
        QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
    }
    void todayRefreshesWithoutFileEvents() {
        QTemporaryDir dir;
        QFile marker(dir.filePath("today.txt"));
        QVERIFY(marker.open(QIODevice::WriteOnly));
        marker.close();
        const auto day = QFileInfo(marker).lastModified().date();
        QDateTime now(day, QTime(23,59,59,800));
        sf::MainWindow win({QFile::encodeName(dir.path()), {}}, nullptr, [&] { return now; });
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        edit->setText("file: dm:ToDaY");
        QTRY_COMPARE(table->model()->rowCount(), 1);
        now = now.addSecs(1);
        QTRY_COMPARE(table->model()->rowCount(), 0);
        now = now.addDays(-1);
        QVERIFY(QMetaObject::invokeMethod(&win, "sleepChanged", Q_ARG(bool, false)));
        QTRY_COMPARE(table->model()->rowCount(), 1);
        win.hide();
        now = now.addDays(1);
        win.show();
        QTRY_COMPARE(table->model()->rowCount(), 0);
        edit->setText("dm:" + day.toString(Qt::ISODate));
        QTRY_COMPARE(table->model()->rowCount(), 1);
        now = now.addDays(1);
        QVERIFY(QMetaObject::invokeMethod(&win, "sleepChanged", Q_ARG(bool, false)));
        QCOMPARE(table->model()->rowCount(), 1);
    }
    void partialClipboardConfirmation() {
        QTemporaryDir dir;
        const auto root = QFile::encodeName(dir.path());
        QVERIFY(!::symlink("missing", root + "/broken"));
        QList<QUrl> expected;
        for (const auto &name : {"a.txt", "z.txt"}) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            expected.append(QUrl::fromLocalFile(file.fileName()));
        }
        sf::MainWindow win({root, {}});
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        win.findChild<QLineEdit *>("searchEdit")->setText("*");
        QTRY_COMPARE(table->model()->rowCount(), 3);
        table->setFocus();
        table->selectAll();
        auto *clip = QApplication::clipboard();
        clip->setText("original");
        QTimer answer;
        int prompts = 0;
        bool correct = true;
        connect(&answer, &QTimer::timeout, &win, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                correct &= dialog->windowTitle().contains("1 项无法复制，仅复制其余 2 项");
                if (++prompts == 1)
                    dialog->reject();
                else {
                    if (prompts == 2)
                        clip->setText("external");
                    dialog->accept();
                }
            }
        });
        answer.start(10);
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QTRY_COMPARE(prompts, 1);
        QCOMPARE(clip->text(), QString("original"));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QTRY_COMPARE(prompts, 2);
        QCOMPARE(clip->text(), QString("external"));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QTRY_COMPARE(prompts, 3);
        QTRY_COMPARE(clip->mimeData()->urls(), expected);
        QVERIFY(correct);
    }
    void clipboardByteLimit() {
        QTemporaryDir dir;
        QString folder = dir.path();
        for (int i = 0; i < 4; ++i)
            folder += "/" + QString(70, QChar(0x62a5));
        QVERIFY(QDir().mkpath(folder));
        const int count = 3500;
        QList<QUrl> expected;
        for (int i = 0; i < count; ++i) {
            QFile file(folder + QString("/%1.txt").arg(i, 4, 10, QChar('0')));
            QVERIFY(file.open(QIODevice::WriteOnly));
            expected.append(QUrl::fromLocalFile(file.fileName()));
        }
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        win.findChild<QLineEdit *>("searchEdit")->setText("file:");
        auto *table = win.findChild<QTableView *>("resultView");
        QTRY_COMPARE(table->model()->rowCount(), count);
        table->setFocus();
        table->selectAll();
        auto *clip = QApplication::clipboard();
        clip->setText("original");
        int prompts = 0;
        bool correct = true;
        QTimer answer;
        connect(&answer, &QTimer::timeout, &win, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                correct &= dialog->windowTitle().contains("8 MiB");
                if (++prompts == 1)
                    dialog->reject();
                else
                    dialog->accept();
            }
        });
        answer.start(10);
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QTRY_COMPARE(prompts, 1);
        QCOMPARE(clip->text(), QString("original"));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QTRY_COMPARE(prompts, 2);
        QVERIFY(correct);
        QTRY_VERIFY(clip->mimeData()->hasUrls());
        QVERIFY(clip->mimeData()->data("text/uri-list").size() > 8 * 1024 * 1024);
        QCOMPARE(clip->mimeData()->urls(), expected);
    }
    void cancelledFirstScope() {
        sf::MainWindow win;
        bool dismissed = false;
        QTimer dismiss;
        connect(&dismiss, &QTimer::timeout, &win, [&] {
            if (auto *scope = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                scope->reject();
                dismissed = true;
                dismiss.stop();
            }
        });
        dismiss.start(20);
        win.show();
        QTRY_VERIFY(dismissed);
        auto *search = win.findChild<QLineEdit *>("searchEdit");
        auto *count = win.findChild<QLabel *>("resultCount");
        QVERIFY(search && count);
        search->setText("报告");
        QCOMPARE(count->text(), QString("0 项结果"));
    }
    void programRequiresFileManagerConfirmation() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile script(dir.filePath("处理.sh"));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("echo example");
        script.close();
        auto snapshot = sf::scan({QFile::encodeName(dir.path()), {}});
        QCOMPARE(snapshot->entries.size(), 1);
        QVERIFY(!sf::prepare(snapshot, {0}, sf::Action::Open).error.isEmpty());
        QVERIFY(sf::prepare(snapshot, {0}, sf::Action::Reveal).error.isEmpty());
    }
    void cancelConfirmedBulkCopy() {
        QTemporaryDir dir;
        const int entries = 10010;
        for (int i = 0; i < entries; ++i) {
            QFile file(dir.filePath(QString("报告%1.txt").arg(i, 5, 10, QChar('0'))));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        win.findChild<QLineEdit *>("searchEdit")->setText("*");
        QTRY_COMPARE(table->model()->rowCount(), entries);
        table->setFocus();
        QTest::keyClick(table, Qt::Key_A, Qt::ControlModifier);
        auto *clipboard = QApplication::clipboard();
        clipboard->setText("原剪贴板");
        bool confirmed = false;
        QTimer::singleShot(0, &win, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                confirmed = dialog->windowTitle().contains(QString::number(entries));
                dialog->accept();
            }
        });
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QVERIFY(confirmed);
        QPointer<QProgressDialog> progress = win.findChild<QProgressDialog *>();
        QVERIFY(progress);
        QTest::keyClick(progress.data(), Qt::Key_Escape);
        QTRY_VERIFY(progress.isNull());
        QCOMPARE(clipboard->text(), QString("原剪贴板"));

        // Two disjoint ranges, selected bottom first, spanning several preparation batches.
        table->clearSelection();
        QItemSelection selection;
        for (int first : {450, 20})
            selection.select(table->model()->index(first, 0), table->model()->index(first+139, 3));
        table->selectionModel()->select(selection, QItemSelectionModel::Select);
        QList<QUrl> expected;
        for (int first : {20, 450})
            for (int row = first; row < first+140; ++row)
                expected.append(QUrl::fromLocalFile(dir.filePath(table->model()->index(row, 0).data().toString())));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QTRY_COMPARE(clipboard->mimeData()->urls(), expected);
        clipboard->clear();
    }
    void menusRespectSelectionAndKeepOriginalHistory() {
        QTemporaryDir dir;
        QFile file(dir.filePath("report"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QSettings settings(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind");
        settings.setValue("rememberSearches", true);
        settings.sync();
        const auto text = QString("report & ") + QString(300, 'x') + "\tend";
        QVERIFY(sf::storeQuery(settings, text));
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        auto *bar = win.findChild<QMenuBar *>();
        auto *files = bar->actions().at(0)->menu();
        auto *edit = bar->actions().at(1)->menu();
        auto *history = edit->actions().last()->menu();
        QVERIFY(history && history->menuAction()->isVisible());
        files->aboutToShow();
        QVERIFY(!files->actions().at(1)->isEnabled());
        QVERIFY(!edit->actions().first()->isEnabled());
        auto *input = win.findChild<QLineEdit *>("searchEdit");
        input->setText("report");
        auto *table = win.findChild<sf::ResultView *>();
        QTRY_COMPARE(table->model()->rowCount(), 1);
        table->selectRow(0);
        edit->aboutToShow();
        QVERIFY(files->actions().at(1)->isEnabled());
        QVERIFY(edit->actions().first()->isEnabled());
        history->aboutToShow();
        QVERIFY(!history->actions().isEmpty());
        auto *item = history->actions().first();
        QVERIFY(item->text().size() < text.size());
        QVERIFY(!item->text().contains('\t'));
        item->trigger();
        QCOMPARE(input->text(), text);
    }
    void idleShortcutsUseSearchField() {
        QTemporaryDir dir;
        for (const auto *name : {"report.pdf", "notes.txt"}) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.resize(488, 328);
        win.show();
        win.activateWindow();
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        auto *view = win.findChild<sf::ResultView *>();
        auto *choices = win.findChild<QWidget *>("quickSearches");
        auto *type = win.findChild<QComboBox *>("typeCombo");
        auto *clear = win.findChild<QToolButton *>("clearSearch");
        auto *path = win.findChild<QToolButton *>("pathButton");
        QVERIFY(edit && view && choices && type && clear && path);
        QTRY_COMPARE(win.coverageStatus(), QString("实时监听"));
        QCOMPARE(view->model()->rowCount(), 0);
        const auto check = [&](const char *name, const QString &query, int count) {
            auto *button = choices->findChild<QPushButton *>(name);
            QTRY_VERIFY(button && button->isVisible() && !button->icon().isNull());
            const QRect rect(button->mapTo(view->viewport(), {}), button->size());
            QVERIFY(view->viewport()->rect().contains(rect));
            QTest::mouseClick(button, Qt::LeftButton);
            QCOMPARE(edit->text(), query);
            QTRY_COMPARE(view->model()->rowCount(), count);
            QVERIFY(!choices->isVisible());
            QTest::mouseClick(clear, Qt::LeftButton);
            QTRY_VERIFY(choices->isVisible());
            QCOMPARE(view->model()->rowCount(), 0);
            QVERIFY(edit->hasFocus());
        };
        check("findToday", "dm:today", 2);
        check("findPdf", "ext:pdf", 1);
        if (path->isChecked())
            path->click();
        check("findAll", "*", 2);
        path->click();
        check("findAll", "wfn:*", 2);
        for (int i = 0; i < type->count(); ++i)
            QVERIFY(!type->itemIcon(i).isNull());
        type->setCurrentIndex(int(sf::Type::Folder));
        QTRY_VERIFY(type->property("filtered").toBool());
        QTRY_COMPARE(win.findChild<QLabel *>("stateTitle")->text(), QString("没有找到匹配项"));
        QVERIFY(!choices->isVisible());
        type->setCurrentIndex(0);
        QTRY_VERIFY(choices->isVisible());
        QVERIFY(!type->property("filtered").toBool());
    }
    void menuAndSearchAlignment() {
        QTemporaryDir dir;
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        auto *bar = win.findChild<QMenuBar *>();
        QVERIFY(bar && bar->actions().size() == 5);
        QVERIFY(!win.findChild<QToolButton *>("settingsButton"));
        auto *frame = win.findChild<QFrame *>("searchFrame");
        auto *type = win.findChild<QComboBox *>("typeCombo");
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        for (int width : {960, 488, 960}) {
            win.resize(width, 485);
            QTRY_COMPARE(win.width(), width);
            QCoreApplication::processEvents();
            auto *search = win.findChild<QLineEdit *>("searchEdit");
            search->setText("报告");
            QCoreApplication::processEvents();
            QVERIFY(search->width() >= 110);
            QTRY_COMPARE(win.width(), width);
            const auto baseline = bar->mapTo(&win, bar->actionGeometry(bar->actions().first()).center()).y();
            const bool merged = win.windowFlags().testFlag(Qt::FramelessWindowHint);
            QStringList aligned;
            if (merged) {
                aligned << "brandIcon" << "menuDivider" << "minimizeWindow" << "maximizeWindow" << "closeWindow";
                auto *label = win.findChild<QWidget *>("brandName");
                QVERIFY(label);
                QCOMPARE(label->isVisible(), width == 960);
                if (label->isVisible())
                    aligned << "brandName";
            } else {
                QVERIFY(!win.menuWidget());
                QVERIFY(!win.findChild<QWidget *>("brandName"));
                QVERIFY(!win.findChild<QWidget *>("closeWindow"));
                aligned << "searchFrame" << "typeCombo";
            }
            for (const auto &name : aligned) {
                auto *item = win.findChild<QWidget *>(name);
                QVERIFY(item && item->isVisible());
                QVERIFY2(qAbs(baseline - item->mapTo(&win, item->rect().center()).y()) <= 1, qPrintable(name));
            }
            QCOMPARE(frame->geometry().top(), type->geometry().top());
            QCOMPARE(frame->height(), type->height());
            auto *path = win.findChild<QToolButton *>("pathButton");
            auto *aa = win.findChild<QToolButton *>("caseButton");
            QVERIFY(path && !path->icon().isNull() && aa);
            QCOMPARE(aa->size(), path->size());
            QCOMPARE(aa->geometry().center().y(), path->geometry().center().y());
        }
    }
    void smallDesktopLayout() {
        QTemporaryDir dir;
        sf::Scope scope{QFile::encodeName(dir.path()), {}};
        scope.excludes.append(scope.root + "/" + QByteArray(220, 'a'));
        sf::MainWindow win(scope);
        win.resize(3000, 2000); // Simulate reopening on a smaller display.
        win.show();
        const auto screen = QGuiApplication::primaryScreen()->availableGeometry().size();
        QVERIFY(win.width() <= screen.width() && win.height() <= screen.height());
        for (int size : {16, 20, 24, 32, 48, 128}) {
            QVERIFY(win.windowIcon().availableSizes().contains(QSize(size, size)));
            const auto path = size == 128 ? QStringLiteral(":/slothfind.png")
                                          : QStringLiteral(":/slothfind-%1.png").arg(size);
            const QImage icon(path);
            QCOMPARE(icon.size(), QSize(size, size));
            for (int x : {0, size - 1})
                for (int y : {0, size - 1})
                    QVERIFY2(icon.pixelColor(x, y).alpha() == 0, qPrintable(path));
            QVERIFY2(icon.pixelColor(size / 2, size / 2).alpha() == 255, qPrintable(path));
        }
        win.resize(488, 328);
        auto *view = win.findChild<QTableView *>("resultView");
        QTRY_COMPARE(view->horizontalHeader()->length(), view->viewport()->width());
        auto digits = view->font();
        digits.setFamily(QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
        QVERIFY(view->columnWidth(2) >= QFontMetrics(digits).horizontalAdvance("1024.0 KiB") + 16);
        auto *status = win.findChild<QToolButton *>("scopeStatus");
        auto *count = win.findChild<QLabel *>("resultCount");
        QVERIFY(status && count && status->isVisible() && count->isVisible());
        QVERIFY(!win.findChild<QWidget *>("keyHints")->isVisible());
        sf::OptionsDialog dlg({}, scope, {}, {}, false, {}, sf::OptionsDialog::Index, &win);
        dlg.resize(488, 328);
        dlg.show();
        QTRY_VERIFY(dlg.width() <= 488 && dlg.height() <= 328);
        for (auto *button : dlg.findChild<QDialogButtonBox *>()->buttons()) {
            QVERIFY(button->isVisible());
            QVERIFY(dlg.rect().contains(QRect(button->mapTo(&dlg, {}), button->size())));
        }
        auto *excluded = dlg.findChild<QListWidget *>("excludedPaths");
        QVERIFY(excluded && excluded->count() == 1);
        QCOMPARE(excluded->item(0)->toolTip(), QFile::decodeName(scope.excludes.first()));
        QTRY_COMPARE(excluded->horizontalScrollBar()->maximum(), 0);
        dlg.findChild<QListWidget *>("optionsNav")->setCurrentRow(sf::OptionsDialog::SearchPage);
        auto *order = dlg.findChild<QComboBox *>("defaultOrder");
        auto *delay = dlg.findChild<QComboBox *>("queryDelay");
        QVERIFY(order && delay);
        QTRY_COMPARE(order->size(), delay->size());
    }
    void themeTextContrast() {
        QTemporaryDir dir;
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        auto *count = win.findChild<QLabel *>("resultCount");
        QVERIFY(edit && count);
        for (const auto &mode : QStringList{"深色", "浅色"}) {
            auto actions = win.findChildren<QAction *>();
            auto chosen = std::find_if(actions.begin(), actions.end(),
                                       [&](const QAction *a) { return a->text() == mode; });
            QVERIFY(chosen != actions.end());
            (*chosen)->trigger();
            const bool dark = mode == "深色";
            auto *view = win.findChild<QTableView *>("resultView");
            QVERIFY(view);
            const auto palette = view->palette();
            QCOMPARE(palette.base().color().lightness() < 128, dark);
            QVERIFY(palette.highlight().color() != palette.base().color());
            const auto readable = [dark](QColor fg, QColor bg) {
                return dark ? fg.lightness() - bg.lightness() > 95
                            : bg.lightness() - fg.lightness() > 95;
            };
            QVERIFY(readable(palette.text().color(), palette.base().color()));
            QVERIFY(readable(palette.highlightedText().color(), palette.highlight().color()));
            QVERIFY(readable(palette.color(QPalette::Dark), palette.base().color()));
            QTRY_VERIFY2(readable(edit->palette().text().color(), edit->palette().base().color()),
                         qPrintable(mode + " edit " + edit->palette().text().color().name() + " / " +
                                    edit->palette().base().color().name()));
            QVERIFY(readable(count->palette().windowText().color(), win.palette().window().color()));
            QVERIFY(readable(win.findChild<QMenuBar *>()->palette().windowText().color(),
                             win.palette().window().color()));
        }
    }
    void dragIsBoundToOnePress() {
        sf::ResultModel model;
        sf::ResultView table;
        table.setModel(&model);
        table.setSelectionMode(QAbstractItemView::ExtendedSelection);
        table.setSelectionBehavior(QAbstractItemView::SelectRows);
        table.setEditTriggers(QAbstractItemView::NoEditTriggers);
        auto data = std::make_shared<sf::Catalog>();
        sf::DirectoryEntries dir("/documents");
        for (const auto &name : {"one", "two", "three"})
            data->entries.building().append(dir.make(name, {}, 0, 0));
        model.replace(data, {0, 1, 2});
        table.resize(640, 240);
        table.show();
        QApplication::processEvents();
        auto *viewport = table.viewport();
        table.horizontalHeader()->moveSection(3, 0);
        const auto origin = table.visualRect(model.index(1, 3)).center();
        auto move = [&](int dx) {
            const QPoint pos = origin + QPoint(dx, 0);
            QMouseEvent event(QEvent::MouseMove, pos, viewport->mapToGlobal(pos), Qt::NoButton,
                              Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(viewport, &event);
        };
        auto drag = [&] {
            QTest::mousePress(viewport, Qt::LeftButton, {}, origin);
            move(2);
            move(QApplication::startDragDistance() + 8);
        };
        QSignalSpy requests(&table, &sf::ResultView::dragFilesRequested);
        table.selectAll();
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier, origin);
        QVERIFY(!table.selectionModel()->isRowSelected(1, {}));
        QCOMPARE(table.selectionModel()->selectedRows().size(), 2);
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier, origin);
        QCOMPARE(table.selectionModel()->selectedRows().size(), 3);
        drag();
        QCOMPARE(requests.count(), 1);
        QCOMPARE(requests.first().at(0).toInt(), 1);
        QVERIFY(!requests.first().at(1).toBool());
        QCOMPARE(table.selectionModel()->selectedRows().size(), 1);
        QVERIFY(table.selectionModel()->isRowSelected(1, {}));
        const auto first = table.dragToken();
        QVERIFY(first);
        move(40);
        QCOMPARE(requests.count(), 1);
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, origin);
        QVERIFY(!table.dragToken());
        drag();
        QVERIFY(table.dragToken() && table.dragToken() != first);
        QCOMPARE(requests.count(), 2);
        model.replace(data, {2, 0, 1});
        QVERIFY(!table.dragToken());
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, origin);

        table.selectAll();
        QTest::mousePress(viewport, Qt::LeftButton, {}, origin);
        model.replace(data, {0, 1, 2});
        table.selectAll();
        move(2);
        move(QApplication::startDragDistance() + 8);
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, origin);
        QCOMPARE(requests.count(), 2);
        table.selectAll();
        model.withhold({"/documents"});
        drag();
        QTest::mouseRelease(viewport, Qt::LeftButton, {}, origin);
        QCOMPARE(requests.count(), 2);
    }
    void filenameGeometryStaysFixedOnSelection() {
        sf::ResultModel model;
        sf::ResultView table;
        table.setModel(&model);
        auto data = std::make_shared<sf::Catalog>();
        sf::DirectoryEntries dir("/documents");
        const QByteArray name = "Quarterly-报告-International-2026-12.docx";
        data->entries.building().append(dir.make(name, {}, 0, 0));
        model.replace(data, {0});
        sf::QueryResult result;
        result.literals = QStringList{"international", "报告"};
        table.setHighlights(result);
        const int full = table.fontMetrics().horizontalAdvance(QString::fromUtf8(name)) + 39;
        // Neutralize the color differences. A heavier glyph, new ellipsis
        // or shifted character would still change the rendered image.
        const auto render = [&](int width, bool selected) {
            QImage image(width, 36, QImage::Format_ARGB32_Premultiplied);
            const QColor paper("#eef2ff");
            image.fill(paper);
            QPainter painter(&image);
            QStyleOptionViewItem option;
            option.initFrom(&table);
            option.font = table.font();
            option.palette.setColor(QPalette::Base, paper);
            option.palette.setColor(QPalette::Midlight, paper);
            option.palette.setColor(QPalette::Highlight, paper);
            option.palette.setColor(QPalette::HighlightedText, Qt::black);
            option.palette.setColor(QPalette::Text, Qt::black);
            option.palette.setColor(QPalette::Link, QColor("#2549b9"));
            option.state.setFlag(QStyle::State_Selected, selected);
            option.rect = image.rect();
            table.itemDelegate()->paint(&painter, option, model.index(0, 0));
            painter.end();
            return image;
        };
        for (int width : {full, full - 8, full / 2})
            QCOMPARE(render(width, true), render(width, false));
    }
    void numericLabelsAfterChanges() {
        sf::ResultModel model;
        sf::ResultView table;
        table.setModel(&model);
        auto data = std::make_shared<sf::Catalog>();
        sf::DirectoryEntries a("/one"), b("/two");
        auto &entries = data->entries.building();
        for (qint64 time : {0LL, -86401LL, 2147483648LL, -62167219200LL, 253402300800LL}) {
            entries.append(a.make(QByteArray::number(time), {}, 32768, time));
            entries.append(b.make(QByteArray::number(time), {}, 513, time + 90));
        }
        QVector<int> rows;
        for (int i = 0; i < entries.size(); ++i)
            rows.append(i);
        model.replace(data, rows);
        for (int i = 0; i < entries.size(); ++i) {
            const auto time = QDateTime::fromSecsSinceEpoch(entries.at(i).modified);
            QCOMPARE(model.index(i, 3).data().toString(), time.toString("yyyy-MM-dd HH:mm"));
        }
        const auto render = [&](int column, int width, int pointSize, bool selected) {
            QImage image(width, 32, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::white);
            QPainter painter(&image);
            QStyleOptionViewItem option;
            option.initFrom(&table);
            option.font = table.font();
            option.font.setPointSize(pointSize);
            option.state.setFlag(QStyle::State_Selected, selected);
            option.rect = image.rect();
            table.itemDelegate()->paint(&painter, option, model.index(0, column));
            painter.end();
            return image;
        };
        for (int col : {1, 2, 3}) {
            const auto original = render(col, 250, 10, false);
            QCOMPARE(render(col, 250, 10, false), original);
            QVERIFY(render(col, 250, 10, true) != original);
            render(col, 60, 12, false);
            QCOMPARE(render(col, 250, 10, false), original);
            auto moved = rows;
            std::swap(moved[0], moved[1]);
            model.reorder(moved);
            QVERIFY(render(col, 250, 10, false) != original);
            model.reorder(rows);
            QCOMPARE(render(col, 250, 10, false), original);
        }
        model.withhold({"/one"});
        const auto hidden = render(1, 250, 10, false);
        for (int col : {1, 2, 3}) {
            QVERIFY(!model.index(0, col).data().isValid());
            QCOMPARE(render(col, 250, 10, false), hidden);
        }
    }

    void sortByClickingHeaders() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir root(dir.path());
        struct Sample {
            const char *folder, *name;
            int bytes;
            long when;
        };
        for (const auto &s : {Sample{"Z", "a.txt", 10, 300}, Sample{"A", "m.txt", 200, 100},
                              Sample{"B", "z.txt", 20, 200}}) {
            QVERIFY(root.mkdir(s.folder));
            QFile file(dir.filePath(QString(s.folder) + '/' + s.name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QByteArray(s.bytes, 'x'));
            file.close();
            timespec times[2] = {{s.when, 0}, {s.when, 0}};
            QCOMPARE(utimensat(AT_FDCWD, QFile::encodeName(file.fileName()).constData(), times, 0), 0);
        }
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        auto *view = win.findChild<QTableView *>("resultView");
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        edit->setText("ext:txt");
        QTRY_COMPARE(view->model()->rowCount(), 3);
        auto names = [view] {
            QStringList out;
            for (int i = 0; i < view->model()->rowCount(); ++i)
                out.append(view->model()->index(i, 0).data().toString());
            return out.join(' ');
        };
        const QString byName = "a.txt m.txt z.txt", bySize = "m.txt z.txt a.txt";
        QCOMPARE(names(), byName);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, {},
                          view->visualRect(view->model()->index(1, 0)).center());
        QCOMPARE(view->selectionModel()->selectedRows().size(), 1);
        auto *head = view->horizontalHeader();
        auto click = [&](int col) {
            QTest::mouseClick(head->viewport(), Qt::LeftButton, {},
                              QPoint(head->sectionViewportPosition(col) + head->sectionSize(col) / 2,
                                     head->height() / 2));
        };
        QSignalSpy resets(view->model(), &QAbstractItemModel::modelReset);
        click(2);
        QCOMPARE(view->model()->rowCount(), 3);
        QTRY_COMPARE(names(), bySize);
        QCOMPARE(head->sortIndicatorOrder(), Qt::DescendingOrder);
        QCOMPARE(view->model()->headerData(2, Qt::Horizontal).toString(), QString("大小 ↓"));
        win.hide();
        win.presentSearch();
        QCOMPARE(names(), bySize);
        QCOMPARE(view->selectionModel()->selectedRows().size(), 1);
        QCOMPARE(view->selectionModel()->selectedRows().first().data().toString(), QString("m.txt"));
        click(2);
        QTRY_COMPARE(names(), QString("a.txt z.txt m.txt"));
        click(3);
        QTRY_COMPARE(head->sortIndicatorSection(), 3);
        QTRY_COMPARE(names(), QString("a.txt z.txt m.txt"));
        click(3);
        QTRY_COMPARE(names(), bySize);
        click(1);
        QTRY_COMPARE(names(), bySize);
        click(1);
        QTRY_COMPARE(names(), QString("a.txt z.txt m.txt"));
        click(2);
        click(3);
        click(0);
        click(0);
        QTRY_COMPARE(names(), QString("z.txt m.txt a.txt"));
        QCOMPARE(resets.count(), 0);
        QCOMPARE(view->currentIndex().data().toString(), QString("m.txt"));
        QCOMPARE(view->selectionModel()->selectedRows().size(), 1);
        QCOMPARE(view->selectionModel()->selectedRows().first().data().toString(), QString("m.txt"));
        QVERIFY(view->rowHeight(0) <= qMax(24, view->fontMetrics().height() + 3));
        // A small screen can reduce the initial height. Check the actual selection
        // there, then measure the 15-row density at the reference window size.
        QVERIFY(view->viewport()->rect().intersects(view->visualRect(view->currentIndex())));
        win.resize(960, 485);
        QVERIFY2(view->viewport()->height() / view->rowHeight(0) >= 15,
                 qPrintable(QString("window=%1 viewport=%2 row=%3 font=%4")
                                .arg(win.height())
                                .arg(view->viewport()->height())
                                .arg(view->rowHeight(0))
                                .arg(view->fontMetrics().height())));
    }
    void rapidHeaderClicksCountBothPresses() {
        QTemporaryDir dir;
        for (int i = 0; i < 3; ++i) {
            QFile f(dir.filePath(QString::number(i)));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QByteArray(i + 1, 'x'));
        }
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        auto *header = table->horizontalHeader();
        auto *surface = header->viewport();
        win.findChild<QLineEdit *>("searchEdit")->setText("*");
        QTRY_COMPARE(table->model()->rowCount(), 3);
        const QPoint label(header->sectionViewportPosition(2) + 15, header->height() / 2);
        QTest::mouseClick(surface, Qt::LeftButton, {}, label);
        QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);
        QTest::mouseDClick(surface, Qt::LeftButton, {}, label);
        QTest::mouseRelease(surface, Qt::LeftButton, {}, label);
        QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);
        QTRY_COMPARE(table->model()->index(0, 0).data().toString(), QString("0"));
    }
    void residentSettingsAndClose() {
        QTemporaryDir d;
        sf::MainWindow win({QFile::encodeName(d.path()), {}});
        sf::Resident resident(win);
        win.presentSearch();
        win.close();
        QVERIFY(!win.isVisible());
        resident.launch("background", {}, {});
        QVERIFY(!win.isVisible());
        resident.launch("show", {}, {});
        QVERIFY(win.isVisible());
        auto setLogin = [&](bool enabled) {
            QTimer::singleShot(0, &win, [&, enabled] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                auto *key = dialog->findChild<QKeySequenceEdit *>("globalShortcutEdit");
                auto *login = dialog->findChild<QCheckBox *>("loginStartup");
                QVERIFY(key && login);
                QCOMPARE(login->isChecked(), !enabled);
                key->clear();
                login->setChecked(enabled);
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
            });
            win.shortcutSettingsRequested();
        };
        setLogin(true);
        QFile entry(QDir(QFile::decodeName(qgetenv("XDG_CONFIG_HOME"))).filePath("autostart/slothfind-background.desktop"));
        QVERIFY(entry.open(QIODevice::ReadOnly));
        QVERIFY(entry.readAll().contains("Exec=slothfind --background\n"));
        entry.close();
        setLogin(false);
        QVERIFY(!entry.exists());
    }
    void conflictingRebindKeepsPreviousShortcut() {
        if (QApplication::platformName() != "xcb")
            QSKIP("Uses a private X11 display");
        sf::GlobalShortcut owner, editing, observer;
        QKeySequence reserved(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_J);
        QKeySequence previous(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_K);
        QVERIFY(owner.bind(reserved).isEmpty());
        QVERIFY(editing.bind(previous).isEmpty());
        QVERIFY(editing.bind(reserved).contains("占用"));
        QVERIFY(observer.bind(previous).contains("占用"));
        QVERIFY(owner.bind({}).isEmpty());
        QVERIFY(editing.bind(reserved).isEmpty());
        QVERIFY(observer.bind(previous).isEmpty());
    }
    void workflow() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QString base = dir.path(), name = QStringLiteral("年度 报告#%25\n.pdf");
        QDir root(base);
        for (auto sub : {"A", "B"}) {
            QVERIFY(root.mkdir(sub));
            QFile f(base + '/' + sub + '/' + name);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(sub);
        }
        sf::MainWindow win({QFile::encodeName(base), {}});
        win.show();
        win.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&win));
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        auto *table = win.findChild<QTableView *>("resultView");
        auto *status = win.findChild<QLabel *>("feedback");
        QVERIFY(edit && table && status);
        edit->setText("报告");
        QTRY_COMPARE(table->model()->rowCount(), 2);
        QInputMethodEvent composition("ba", {});
        QApplication::sendEvent(edit, &composition);
        QTest::keyClick(edit, Qt::Key_Down);
        QVERIFY(!table->hasFocus());
        QInputMethodEvent end;
        QApplication::sendEvent(edit, &end);
        edit->setFocus();
        QTest::keyClick(edit, Qt::Key_Return);
        QCOMPARE(table->currentIndex().row(), 0);
        QTest::keyClick(table, Qt::Key_Down);
        QCOMPARE(table->currentIndex().row(), 1);
        const QString path = base + "/B/" + name;
        const QUrl wanted = QUrl::fromLocalFile(path);
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QTRY_VERIFY(QApplication::clipboard()->mimeData() &&
                    QApplication::clipboard()->mimeData()->hasUrls());
        QCOMPARE(QApplication::clipboard()->mimeData()->urls(), QList<QUrl>{wanted});
        QCOMPARE(QApplication::clipboard()->mimeData()->data("x-special/gnome-copied-files"),
                 QByteArray("copy\n") + wanted.toEncoded());
        if (QApplication::platformName() == "xcb" &&
            !QStandardPaths::findExecutable("xclip").isEmpty()) {
            QProcess reader;
            reader.start("xclip", {"-selection", "clipboard", "-t", "text/uri-list", "-o"});
            QTRY_COMPARE(reader.state(), QProcess::NotRunning);
            QCOMPARE(reader.exitCode(), 0);
            QCOMPARE(reader.readAllStandardOutput().trimmed(), wanted.toEncoded());
        }
        if (qEnvironmentVariableIsSet("SLOTHFIND_TEST_BUS")) {
            auto bus = QDBusConnection::sessionBus();
            QVERIFY(bus.registerService("org.freedesktop.FileManager1"));
            QVERIFY(bus.registerObject("/org/freedesktop/FileManager1", this,
                                       QDBusConnection::ExportAllSlots));
            QTest::keyClick(table, Qt::Key_Return, Qt::ControlModifier);
            QTRY_COMPARE(located, QStringList{QString::fromLatin1(wanted.toEncoded())});
            bus.unregisterObject("/org/freedesktop/FileManager1");
            bus.unregisterService("org.freedesktop.FileManager1");
        }
        QDesktopServices::setUrlHandler("file", this, "openFile");
        QTest::keyClick(table, Qt::Key_Return);
        QTRY_COMPARE(opened, wanted);
        QDesktopServices::unsetUrlHandler("file");
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_COMPARE(QApplication::clipboard()->text(), path);
        QVERIFY(QFile::rename(path, path + ".old"));
        QFile replacement(path);
        QVERIFY(replacement.open(QIODevice::WriteOnly));
        replacement.write("new");
        replacement.close();
        QApplication::clipboard()->setText("existing");
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QTRY_VERIFY(status->text().contains("变化"));
        QCOMPARE(QApplication::clipboard()->text(), QString("existing"));
        edit->setText("\"报告");
        QTRY_COMPARE(table->model()->rowCount(), 0);
        QTRY_VERIFY(status->text().contains("E_QUOTE"));
        edit->setFocus();
        edit->setText("报告");
        QTest::keyClick(edit, Qt::Key_F5);
        QTRY_COMPARE(table->model()->rowCount(), 3);
        win.resize(600, 300);
        QTRY_VERIFY(!table->isColumnHidden(3));
        QVERIFY(!table->isColumnHidden(2));
        QVERIFY(table->columnViewportPosition(3) + table->columnWidth(3) <= table->viewport()->width());
    }
    void rapidCommittedInput() {
        QTemporaryDir dir;
        for (const auto &name : {"A-报告.txt", "B-年度报告.txt", "C-终稿.txt"}) {
            QFile f(dir.filePath(name));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("document");
        }
        QSettings settings(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind");
        const auto previousDelay = settings.value("queryDelay");
        settings.setValue("queryDelay", 80);
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        if (previousDelay.isValid())
            settings.setValue("queryDelay", previousDelay);
        else
            settings.remove("queryDelay");
        win.show();
        win.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&win));
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        auto *table = win.findChild<QTableView *>("resultView");
        QTRY_VERIFY(win.snapshot());
        QCOMPARE(table->model()->rowCount(), 0);
        QDesktopServices::setUrlHandler("file", this, "openFile");
        struct HandlerGuard {
            ~HandlerGuard() { QDesktopServices::unsetUrlHandler("file"); }
        } guard;
        auto submit = [&](const QString &text) {
            edit->selectAll();
            QInputMethodEvent commit;
            commit.setCommitString(text);
            QApplication::sendEvent(edit, &commit);
        };
        edit->setFocus();
        submit("报告");
        QTRY_COMPARE(table->model()->rowCount(), 2);
        const int before = openedCount;
        QInputMethodEvent compose("niandu", {});
        QApplication::sendEvent(edit, &compose);
        QTest::keyClick(edit, Qt::Key_Return);
        QVERIFY(edit->hasFocus());
        submit("年度报告");
        QTest::keyClick(edit, Qt::Key_Down);
        QTest::keyClick(edit, Qt::Key_Return);
        QTRY_COMPARE(openedCount, before + 1);
        QCOMPARE(opened, QUrl::fromLocalFile(dir.filePath("B-年度报告.txt")));

        edit->setFocus();
        submit("报告X");
        QTest::keyClick(edit, Qt::Key_Backspace);
        QTest::keyClick(edit, Qt::Key_Down);
        QTest::keyClick(edit, Qt::Key_Return);
        edit->selectAll();
        QApplication::clipboard()->setText("终稿");
        QTest::keyClick(edit, Qt::Key_V, Qt::ControlModifier);
        QTRY_COMPARE(table->model()->index(0, 0).data().toString(), QString("C-终稿.txt"));
        QCOMPARE(openedCount, before + 1);
        QVERIFY(edit->hasFocus());

        submit("年度");
        QTest::keyClick(edit, Qt::Key_Down);
        QTest::keyClick(edit, Qt::Key_Return);
        QInputMethodEvent nextComposition("zhong", {});
        QApplication::sendEvent(edit, &nextComposition);
        QTRY_COMPARE(table->model()->index(0, 0).data().toString(), QString("B-年度报告.txt"));
        QCOMPARE(openedCount, before + 1);
        QVERIFY(edit->hasFocus());
    }
    void moveResultColumns() {
        QTemporaryDir dir;
        const sf::Scope scope{QFile::encodeName(dir.path()), {}};
        for (int i = 1; i <= 3; ++i) {
            QFile sample(dir.filePath(QString("report-%1.txt").arg(i)));
            QVERIFY(sample.open(QIODevice::WriteOnly));
            QCOMPARE(sample.write(QByteArray(i, 'a')), qint64(i));
        }
        QSettings settings(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind");
        const QString key = "resultColumnOrder";
        const QStringList order{"modified", "name", "parent", "size"};
        settings.setValue(key, QStringList{"size", "size", "parent", "name"});
        {
            sf::MainWindow win(scope);
            win.show();
            auto *view = win.findChild<sf::ResultView *>();
            auto *head = view->horizontalHeader();
            win.findChild<QLineEdit *>("searchEdit")->setText("report");
            QTRY_COMPARE(view->model()->rowCount(), 3);
            QCOMPARE(head->logicalIndex(0), 0); // Ignore invalid saved layouts.
            dragDivider(head, 0, 180);
            const auto widths = columnWidths(head);
            auto *vp = head->viewport();
            const QPoint from(head->sectionViewportPosition(3) + head->sectionSize(3) / 2, vp->height() / 2);
            const QPoint to(10, from.y());
            QTest::mousePress(vp, Qt::LeftButton, {}, from);
            for (int step = 1; step <= 12; ++step) {
                const auto pos = from + (to - from) * step / 12;
                QMouseEvent move(QEvent::MouseMove, pos, vp->mapToGlobal(pos), Qt::NoButton,
                                 Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(vp, &move);
            }
            QTest::mouseRelease(vp, Qt::LeftButton, {}, to);
            QCOMPARE(head->logicalIndex(0), 3);
            QCOMPARE(head->sortIndicatorSection(), 0);
            QCOMPARE(columnWidths(head), widths);
            QCOMPARE(settings.value(key).toStringList(), order);
            for (int row : {0, 1})
                QTest::mouseClick(view->viewport(), Qt::LeftButton, row ? Qt::ShiftModifier : Qt::NoModifier,
                                  view->visualRect(view->model()->index(row, 3)).center());
            QCOMPARE(view->selectionModel()->selectedRows().size(), 2);
            QTest::mouseClick(vp, Qt::LeftButton, {}, QPoint(head->sectionViewportPosition(2) + 15, from.y()));
            QTRY_COMPARE(view->model()->index(0, 0).data().toString(), QString("report-3.txt"));
            QCOMPARE(head->sortIndicatorSection(), 2);
            QCOMPARE(view->selectionModel()->selectedRows().size(), 2);
            QTest::keyClick(view, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
            QTRY_COMPARE(QApplication::clipboard()->text(), dir.filePath("report-2.txt") + "\n" +
                                                           dir.filePath("report-1.txt"));
        }
        sf::MainWindow reopened(scope);
        reopened.show();
        auto *head = reopened.findChild<sf::ResultHeader *>();
        QVERIFY(head);
        QCOMPARE(head->logicalIndex(0), 3);
        QCOMPARE(head->sectionSize(0), 180);
        head->resetOrder();
        QVERIFY(!settings.contains(key));
        for (int i = 0; i < 4; ++i)
            QCOMPARE(head->logicalIndex(i), i);
        QCOMPARE(head->sectionSize(0), 180);
    }
    void shiftWheelRevealsLongNames() {
        QTemporaryDir dir;
        const QString stem(140, 'm');
        for (int i = 0; i < 50; ++i) {
            QFile sample(dir.filePath(stem + QString::number(i) + ".txt"));
            QVERIFY(sample.open(QIODevice::WriteOnly));
        }
        QSettings settings(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind");
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.resize(680, 340);
        win.show();
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        auto *view = win.findChild<sf::ResultView *>();
        auto *head = view->horizontalHeader();
        auto *x = view->horizontalScrollBar(), *y = view->verticalScrollBar();
        auto *vp = view->viewport();
        const auto wheel = [&](QPoint angle, QPoint pixel = {}, Qt::KeyboardModifiers mods = Qt::ShiftModifier) {
            const auto pos = vp->rect().center();
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
            QWheelEvent event(pos, vp->mapToGlobal(pos), pixel, angle, Qt::NoButton, mods,
                              Qt::NoScrollPhase, false);
#else
            QWheelEvent event(pos, vp->mapToGlobal(pos), pixel, angle,
                              angle.y() ? angle.y() : angle.x(), angle.x() ? Qt::Horizontal : Qt::Vertical,
                              Qt::NoButton, mods);
#endif
            QApplication::sendEvent(vp, &event);
        };
        edit->setText("txt");
        QTRY_COMPARE(view->model()->rowCount(), 50);
        QTRY_VERIFY(y->maximum() > 0 && head->length() == vp->width());
        const auto widths = columnWidths(head);
        QCOMPARE(x->maximum(), 0);
        wheel({0, -120});
        QVERIFY(x->value() > 0 && head->sectionSize(0) > widths.at(0));
        QCOMPARE(y->value(), 0);
        wheel({0, 120});
        QTRY_COMPARE(columnWidths(head), widths);
        QCOMPARE(x->value(), 0);
        QVERIFY(!settings.contains("resultColumnWidths"));
        wheel({}, {0, -13});
        QCOMPARE(x->value(), 13);
        edit->setText(stem + "1.");
        QTRY_COMPARE(view->model()->rowCount(), 1);
        QTRY_COMPARE(head->length(), vp->width());
        QCOMPARE(x->value(), 0);
        edit->setText("txt");
        QTRY_COMPARE(view->model()->rowCount(), 50);
        QTRY_COMPARE(columnWidths(head), widths);
        dragDivider(head, 0, widths.at(0) + 180);
        QTRY_VERIFY(x->maximum() >= 180);
        const auto manual = columnWidths(head);
        wheel({-120, 0});
        QVERIFY(x->value() > 0);
        QCOMPARE(y->value(), 0);
        wheel({0, 120});
        QCOMPARE(x->value(), 0);
        wheel({0, -120}, {}, Qt::NoModifier);
        QTRY_VERIFY(y->value() > 0);
        QCOMPARE(columnWidths(head), manual);
        QCOMPARE(x->value(), 0);
    }
    void rememberManualColumnWidths() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto scope = sf::Scope{QFile::encodeName(dir.path()), {}};
        for (int i = 0; i < 40; ++i) {
            QFile sample(dir.filePath(QString("report-%1.txt").arg(i)));
            QVERIFY(sample.open(QIODevice::WriteOnly));
        }
        QSettings settings(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind");
        const QString key = "resultColumnWidths";
        QVERIFY(!settings.contains(key));
        const QVector<int> wanted{190, 260, 105, 160};
        {
            sf::MainWindow win(scope);
            win.show();
            auto *table = win.findChild<QTableView *>("resultView");
            auto *edit = win.findChild<QLineEdit *>("searchEdit");
            QVERIFY(table && edit);
            auto *header = table->horizontalHeader();
            edit->setText("*");
            QTRY_COMPARE(table->model()->rowCount(), 40);
            QTest::mouseClick(header->viewport(), Qt::LeftButton, {}, QPoint(20, header->height() / 2));
            QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);
            win.resize(600, 320);
            QTRY_COMPARE(header->length(), table->viewport()->width());
            QVERIFY(!settings.contains(key));
            win.resize(960, 485);
            QTRY_COMPARE(header->length(), table->viewport()->width());
            auto expected = columnWidths(header);
            QCOMPARE(expected.size(), wanted.size());
            for (int i = 0; i < wanted.size(); ++i) {
                expected[i] = wanted[i];
                dragDivider(header, i, wanted[i]);
                QTRY_COMPARE(columnWidths(header), expected);
            }
            QCOMPARE(header->sortIndicatorSection(), 0);
            QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);
            const QVariantMap saved{{"name", 190}, {"parent", 260}, {"size", 105}, {"modified", 160}};
            QCOMPARE(settings.value(key).toMap(), saved);

            // A later gesture replaces just this column in the last saved layout.
            dragDivider(header, 1, 275);
            expected[1] = 275;
            QTRY_COMPARE(columnWidths(header), expected);
            edit->setText("absent");
            QTRY_COMPARE(table->model()->rowCount(), 0);
            edit->setText("*");
            QTRY_COMPARE(table->model()->rowCount(), 40);
            QTest::mouseClick(header->viewport(), Qt::LeftButton, {},
                              QPoint(header->sectionViewportPosition(2) + 15, header->height() / 2));
            QCOMPARE(header->sortIndicatorSection(), 2);
            QFile extra(dir.filePath("added.txt"));
            QVERIFY(extra.open(QIODevice::WriteOnly));
            extra.close();
            edit->setFocus();
            QTest::keyClick(edit, Qt::Key_F5);
            QTRY_COMPARE(table->model()->rowCount(), 41);
            win.resize(600, 320);
            auto *scroll = table->horizontalScrollBar();
            QTRY_VERIFY(scroll->isVisible());
            scroll->setValue(scroll->maximum());
            QTRY_COMPARE(header->sectionViewportPosition(3) + header->sectionSize(3),
                         table->viewport()->width());
            QCOMPARE(columnWidths(header), expected);
            win.hide();
            win.resize(1030, 500);
            win.presentSearch();
            QCOMPARE(columnWidths(header), expected);
            // Restoring the window on a narrow screen may constrain its width.
            QTRY_COMPARE(scroll->isVisible(), header->length() > table->viewport()->width());
            if (scroll->isVisible()) {
                scroll->setValue(scroll->maximum());
                QTRY_COMPARE(header->sectionViewportPosition(3) + header->sectionSize(3),
                             table->viewport()->width());
                win.resize(1030, 500);
            }
            QTRY_VERIFY(!scroll->isVisible());
            QCOMPARE(columnWidths(header), expected);
        }
        sf::MainWindow reopened(scope);
        reopened.resize(650, 340);
        reopened.show();
        reopened.findChild<QLineEdit *>("searchEdit")->setText("*");
        auto *table = reopened.findChild<QTableView *>("resultView");
        QVERIFY(table);
        QTRY_COMPARE(table->model()->rowCount(), 41);
        QCOMPARE(columnWidths(table->horizontalHeader()), QVector<int>({190, 275, 105, 160}));
    }
    void searchControlsAndDesignStates() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir("Team"));
        QFile report(dir.filePath("Team/Report.txt"));
        QVERIFY(report.open(QIODevice::WriteOnly));
        report.close();
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        win.activateWindow();
        auto *table = win.findChild<QTableView *>("resultView");
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        auto *aa = win.findChild<QToolButton *>("caseButton");
        auto *path = win.findChild<QToolButton *>("pathButton");
        auto *title = win.findChild<QLabel *>("stateTitle");
        auto *action = win.findChild<QPushButton *>("stateAction");
        auto *frame = win.findChild<QFrame *>("searchFrame");
        QVERIFY(table && edit && aa && path && title && action && frame);
        edit->setText("report");
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QTest::mouseClick(aa, Qt::LeftButton);
        QTRY_COMPARE(title->text(), QString("没有找到匹配项"));
        QCOMPARE(aa->text(), QString("Aa"));
        QTest::keyClick(edit, Qt::Key_I, Qt::ControlModifier);
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QVERIFY(!aa->isChecked());
        edit->setText("Team");
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QTest::mouseClick(path, Qt::LeftButton);
        QTRY_COMPARE(table->model()->rowCount(), 2);
        QTest::keyClick(edit, Qt::Key_U, Qt::ControlModifier);
        QCOMPARE(edit->text(), QString("Team"));
        QTRY_COMPARE(table->model()->rowCount(), 1);
        edit->setText("\"报告");
        QTRY_VERIFY(frame->property("invalid").toBool());
        QVERIFY(title->isVisible());
        QTest::mouseClick(action, Qt::LeftButton);
        QVERIFY(edit->hasFocus());
        edit->setText("not-found");
        QTRY_COMPARE(action->text(), QString("清除筛选"));
        QTest::mouseClick(action, Qt::LeftButton);
        QTRY_COMPARE(table->model()->rowCount(), 0);
        QCOMPARE(title->text(), QString("输入关键词开始查找"));
        QVERIFY(!frame->property("invalid").toBool());
        auto *header = qobject_cast<sf::ResultHeader *>(table->horizontalHeader());
        QVERIFY(header);
        header->resetWidths();
        win.resize(600, 300);
        QTRY_COMPARE(header->length(), table->viewport()->width());
        QSettings settings(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind");
        QVERIFY(!settings.contains("resultColumnWidths"));
    }
    void optionsScopeAndPrivateHistory() {
        QTemporaryDir dir, second;
        QFile file(dir.filePath("report.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QFile other(second.filePath("second.txt"));
        QVERIFY(other.open(QIODevice::WriteOnly));
        other.close();
        const auto root = QFile::encodeName(dir.path());
        sf::MainWindow win({root, {}});
        sf::Resident resident(win);
        win.presentSearch();
        auto *table = win.findChild<QTableView *>("resultView");
        win.findChild<QLineEdit *>("searchEdit")->setText("*");
        QTRY_COMPARE(table->model()->rowCount(), 1);
        auto *bar = win.findChild<QMenuBar *>();
        QVERIFY(bar);
        QAction *options = nullptr;
        for (auto *item : bar->actions()) {
            if (item->text() != "工具" || !item->menu())
                continue;
            for (auto *action : item->menu()->actions())
                if (action->text() == "选项…")
                    options = action;
        }
        QVERIFY(options && options->isEnabled() && options->isVisible());
        QCOMPARE(options->shortcut(), QKeySequence("Ctrl+P"));
        auto visit = [&](bool save, auto openOptions) {
            bool visited = false;
            QTimer handleDialog;
            handleDialog.setSingleShot(true);
            connect(&handleDialog, &QTimer::timeout, &win, [&] {
                auto *dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dlg)
                    return;
                auto *nav = dlg->findChild<QListWidget *>("optionsNav");
                auto *history = dlg->findChild<QCheckBox *>("rememberSearches");
                auto *path = dlg->findChild<QLineEdit *>("rootPath");
                auto *buttons = dlg->findChild<QDialogButtonBox *>();
                if (!nav || !history || !path || !buttons || nav->count() != 4) {
                    dlg->reject();
                    return;
                }
                nav->setCurrentRow(1);
                path->setText(second.path());
                nav->setCurrentRow(2);
                history->setChecked(true);
                visited = true;
                buttons->button(save ? QDialogButtonBox::Save : QDialogButtonBox::Cancel)->click();
            });
            handleDialog.start(0);
            openOptions();
            return visited;
        };
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        win.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&win));
        edit->setFocus();
        QVERIFY(visit(false, [edit] { QTest::keyClick(edit, Qt::Key_P, Qt::ControlModifier); }));
        QCOMPARE(win.scope().paths().size(), 1);
        QVERIFY(visit(true, [options] { options->trigger(); }));
        QTRY_COMPARE(table->model()->rowCount(), 2);
        edit->setText("report");
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QTest::keyClick(edit, Qt::Key_Return);
        QSettings settings(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind");
        QCOMPARE(sf::recentQueries(settings), QStringList{"report"});
        const auto info =
            QFileInfo(QFileInfo(settings.fileName()).dir().filePath("recent-queries.json"));
        QVERIFY(info.exists());
        QVERIFY(!(info.permissions() & (QFile::ReadOther | QFile::ReadGroup)));
        auto prefs = sf::Preferences::read(settings);
        prefs.history = false;
        win.applyOptions(prefs, {}, false);
        edit->clear();
        QTRY_COMPARE(table->model()->rowCount(), 0);
        QCOMPARE(win.findChild<QLabel *>("stateTitle")->text(), QString("选择查找范围"));
        QVERIFY(!QFileInfo::exists(info.filePath()));
        QVERIFY(other.exists());
        QVERIFY(file.exists());
    }
    void multiSelectionFollowsModifiedTime() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir root(dir.path());
        const auto path = [&](const QString &folder) { return root.filePath(folder + "/报告.txt"); };
        const auto stamp = [&](const QString &folder, long seconds) {
            const timespec time[2] = {{seconds, 0}, {seconds, 0}};
            return ::utimensat(AT_FDCWD, QFile::encodeName(path(folder)), time, 0) == 0;
        };
        const QStringList folders{"A", "B", "C"};
        for (int i = 0; i < folders.size(); ++i) {
            QVERIFY(root.mkdir(folders.at(i)));
            QFile file(path(folders.at(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.close();
            QVERIFY(stamp(folders.at(i), 1000 + i));
        }
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        auto *header = table->horizontalHeader();
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        edit->setText("报告");
        QTRY_COMPARE(table->model()->rowCount(), 3);
        QTest::mouseClick(header->viewport(), Qt::LeftButton, {},
                          QPoint(header->sectionViewportPosition(3) + 8, header->height()/2));
        const auto firstParent = [&] { return table->model()->index(0, 1).data().toString(); };
        QTRY_COMPARE(firstParent(), root.filePath("C"));
        auto *selection = table->selectionModel();
        for (int row : {0, 2})
            selection->select(table->model()->index(row, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        const auto selected = [&] {
            QStringList parents;
            for (const auto &index : selection->selectedRows(1))
                parents.append(index.data().toString());
            parents.sort();
            return parents;
        };
        const QStringList both{root.filePath("A"), root.filePath("C")};
        QCOMPARE(selected(), both);
        QVERIFY(stamp("A", 2000));
        QTRY_COMPARE(firstParent(), root.filePath("A"));
        QCOMPARE(selected(), both);
        QFile replacement(root.filePath(".临时保存"));
        QVERIFY(replacement.open(QIODevice::WriteOnly));
        replacement.close();
        QVERIFY(::rename(QFile::encodeName(replacement.fileName()), QFile::encodeName(path("C"))) == 0);
        QTRY_COMPARE(selected(), QStringList{root.filePath("A")});
    }
    void directoryChangesKeepUnrelatedRows() {
        QTemporaryDir dir, outside;
        QVERIFY(QDir(dir.path()).mkdir("team") && QDir(dir.path()).mkdir("team-old"));
        const auto stable = dir.filePath("team-old/report.txt");
        for (const auto &path : {stable, dir.filePath("team/report.txt")}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("document");
        }
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        auto *model = table->model();
        win.findChild<QLineEdit *>("searchEdit")->setText("report.txt");
        auto rowFor = [&](const QString &path) {
            for (int i = 0; i < model->rowCount(); ++i)
                if (model->index(i, 0).data(Qt::ToolTipRole).toString() == path)
                    return i;
            return -1;
        };
        QTRY_COMPARE(model->rowCount(), 2);
        dragDivider(table->horizontalHeader(), 0, 212);
        table->selectRow(rowFor(stable));
        QDesktopServices::setUrlHandler("file", this, "openFile");
        struct ResetHandler { ~ResetHandler() { QDesktopServices::unsetUrlHandler("file"); } } guard;
        const auto branch = dir.filePath("team");
        const auto renamed = dir.filePath("archive");
        for (const auto &move : {qMakePair(branch, renamed), qMakePair(renamed, outside.filePath("archive"))}) {
            const auto old = move.first + "/report.txt";
            const int oldRow = rowFor(old);
            QVERIFY(oldRow >= 0);
            bool observed = false;
            opened = QUrl();
            const auto listener = connect(&win, &sf::MainWindow::snapshotChanged, [&] {
                if (observed || model->index(oldRow, 0).data().isValid())
                    return;
                observed = true;
                QCOMPARE(win.coverageStatus(), QString("实时监听"));
                QVERIFY(!model->index(oldRow, 0).data().isValid());
                QVERIFY(!model->index(oldRow, 0).data(Qt::ToolTipRole).isValid());
                QCOMPARE(model->flags(model->index(oldRow, 0)), Qt::ItemFlags(Qt::NoItemFlags));
                QVERIFY(table->selectionModel()->isRowSelected(rowFor(stable), {}));
                QTest::keyClick(table, Qt::Key_Return);
            });
            QVERIFY(QDir().rename(move.first, move.second));
            QTRY_VERIFY(observed);
            QTRY_COMPARE(opened.toLocalFile(), stable);
            const bool inside = move.first == branch;
            QTRY_VERIFY(win.coverageStatus() == "实时监听" && model->rowCount() == (inside ? 2 : 1) &&
                        (!inside || rowFor(renamed + "/report.txt") >= 0));
            QVERIFY(rowFor(old) < 0);
            QVERIFY(table->selectionModel()->isRowSelected(rowFor(stable), {}));
            QCOMPARE(table->horizontalHeader()->sectionSize(0), 212);
            disconnect(listener);
        }
    }
    void liveSearchAndBackground() {
        QTemporaryDir dir;
        const auto root = dir.path();
        QVERIFY(QDir(root).mkdir("skip"));
        sf::Scope scope{QFile::encodeName(root), {QFile::encodeName(dir.filePath("skip"))}};
        sf::MainWindow win(scope);
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        auto *badge = win.findChild<QToolButton *>("scopeStatus");
        QTRY_COMPARE(badge->text(), QString("实时监听"));
        edit->setText("报告");
        auto names = [&] {
            QStringList result;
            for (int row = 0; row < table->model()->rowCount(); ++row)
                result.append(table->model()->index(row, 0).data().toString());
            return result;
        };
        auto put = [&](const QString &name, const QByteArray &content) {
            QFile file(dir.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
        };
        auto selected = [&] {
            const auto list = table->selectionModel()->selectedRows();
            return list.isEmpty() ? QString() : list.first().data().toString();
        };
        QVERIFY(put("待命.txt", "x") && put("skip/排除报告", "x") && put(".隐藏报告", "x"));
        QVERIFY(put("季度报告", "123"));
        QTRY_COMPARE(names(), QStringList{"季度报告"});
        auto *header = table->horizontalHeader();
        QTest::mouseClick(header->viewport(), Qt::LeftButton, {},
                          QPoint(header->sectionViewportPosition(2) + 8, header->height()/2));
        dragDivider(header, 0, 205);
        table->selectRow(0);
        QCOMPARE(selected(), QString("季度报告"));
        const auto widths = columnWidths(header);
        QVERIFY(put("年度报告", "123456789"));
        QTRY_COMPARE(names(), (QStringList{"年度报告", "季度报告"}));
        QCOMPARE(selected(), QString("季度报告"));
        QVERIFY(put("季度报告", "变更后的同一份报告"));
        QTRY_COMPARE(names(), (QStringList{"季度报告", "年度报告"}));
        QCOMPARE(selected(), QString("季度报告"));
        QCOMPARE(columnWidths(header), widths);
        QVERIFY(put("季度报告", "123"));
        QTRY_COMPARE(names(), (QStringList{"年度报告", "季度报告"}));
        QCOMPARE(selected(), QString("季度报告"));
        QVERIFY(QFile::rename(dir.filePath("年度报告"), dir.filePath("已归档")));
        QTRY_COMPARE(names(), QStringList{"季度报告"});
        QCOMPARE(selected(), QString("季度报告"));
        QVERIFY(QFile::rename(dir.filePath("待命.txt"), dir.filePath("临时报告")));
        QTRY_COMPARE(names().size(), 2);
        QVERIFY(QFile::remove(dir.filePath("临时报告")));
        QTRY_COMPARE(names(), QStringList{"季度报告"});
        QVERIFY(put(".保存中", "replacement"));
        QVERIFY(::rename(QFile::encodeName(dir.filePath(".保存中")), QFile::encodeName(dir.filePath("季度报告"))) == 0);
        QTRY_VERIFY(selected().isEmpty());
        QCOMPARE(names(), QStringList{"季度报告"});
        win.hide();
        QVERIFY(QFile::remove(dir.filePath("季度报告")));
        QVERIFY(QDir(root).mkdir("新目录") && put("新目录/后台报告", "background"));
        QTRY_VERIFY(
            win.snapshot() &&
            std::any_of(win.snapshot()->entries.cbegin(), win.snapshot()->entries.cend(),
                        [](const sf::Entry &e) { return e.name() == QStringLiteral("后台报告"); }));
        win.presentSearch();
        QTRY_COMPARE(names(), QStringList{"后台报告"});
        QCOMPARE(edit->text(), QString("报告"));
        QCOMPARE(columnWidths(header), widths);
        QVERIFY(QDir(root).rename("新目录", "归档"));
        QTRY_COMPARE(table->model()->index(0, 1).data().toString(), dir.filePath("归档"));
        sf::Preferences prefs;
        scope.excludes.append(QFile::encodeName(dir.filePath("归档")));
        win.applyOptions(prefs, scope, false);
        QCOMPARE(names().size(), 0);
        QTRY_COMPARE(badge->text(), QString("实时监听"));
        QVERIFY(put("归档/范围外报告", "x") && put("范围内报告", "yes"));
        QTRY_COMPARE(names(), QStringList{"范围内报告"});
    }
    void cacheWriterCoalescesAndFlushesAtExit() {
        QTemporaryDir dir;
        const sf::Scope scope{QFile::encodeName(dir.path()), {}};
        const auto folder = scope.root + "/新目录";
        {
            sf::CacheWriter writer;
            QSignalSpy saved(&writer, &sf::CacheWriter::saved);
            writer.setScope(1, scope);
            writer.submit(sf::scan(scope), {});
            QTRY_COMPARE(saved.count(), 1);
            QVERIFY(!::mkdir(folder, 0700));
            sf::FileChanges delta;
            delta.add(folder, true);
            writer.submit(sf::scan(scope), delta);
            for (int i = 0; i < 4; ++i) {
                QTest::qWait(60);
                const auto path = folder + "/" + QByteArray::number(i);
                QFile file(QFile::decodeName(path));
                QVERIFY(file.open(QIODevice::WriteOnly));
                file.close();
                sf::FileChanges fileChange;
                fileChange.add(path, false);
                writer.submit(sf::scan(scope), fileChange);
            }
            QCOMPARE(saved.count(), 1);
            QTRY_COMPARE(saved.count(), 2);
            QCOMPARE(sf::IndexCache::hints(sf::cacheDirectory(), scope, {}).names.value(folder).size(), 4);
            QVERIFY(!::rename(folder, scope.root + "/已归档"));
            delta.add(scope.root + "/已归档", true);
            writer.submit(sf::scan(scope), delta);
        }
        const auto hints = sf::IndexCache::hints(sf::cacheDirectory(), scope, {});
        QVERIFY(!hints.names.contains(folder));
        QCOMPARE(hints.names.value(scope.root + "/已归档").size(), 4);
        sf::IndexCache cache;
        QVERIFY(cache.open(scope));
        QCOMPARE(cache.generation(), qint64(3));
    }
    void continuousCacheWritesHaveADeadlineAndRespectScope() {
        QTemporaryDir first, second;
        const sf::Scope a{QFile::encodeName(first.path()), {}}, b{QFile::encodeName(second.path()), {}};
        sf::CacheWriter writer;
        QSignalSpy saved(&writer, &sf::CacheWriter::saved);
        writer.setScope(1, a);
        writer.submit(sf::scan(a), {});
        QTRY_COMPARE(saved.count(), 1);
        sf::FileChanges change;
        change.add(a.root + "/open", false);
        QFile file(first.filePath("open"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const auto view = sf::scan(a);
        for (int i = 0; i < 24 && saved.count() == 1; ++i) {
            writer.submit(view, change);
            QTest::qWait(100);
        }
        QCOMPARE(saved.count(), 2);
        QVERIFY(!sf::IndexCache::hints(sf::cacheDirectory(), a, {}).names.isEmpty());
        writer.submit(view, change);
        writer.setScope(2, b);
        writer.submit(sf::scan(b), {});
        QTRY_COMPARE(saved.count(), 3);
        QCOMPARE(saved.last().at(0).toULongLong(), quint64(2));
        QVERIFY(saved.last().at(1).toString().isEmpty());
        QVERIFY(sf::IndexCache::hints(sf::cacheDirectory(), a, {}).names.isEmpty());
    }
    void delayedQueryActivityStopsOnNewInput() {
        QTemporaryDir dir;
        QFile file(dir.filePath("report.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        win.show();
        QTRY_COMPARE(win.coverageStatus(), QString("实时监听"));
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        auto *bar = win.findChild<QProgressBar *>("scanLine");
        auto *progress = win.findChild<QLabel *>("progressText");
        auto *model = win.findChild<QTableView *>("resultView")->model();
        {
            HoldWorker hold;
            edit->setText("absent");
            QTest::qWait(75);
            QVERIFY(!bar->isVisible());
            QTRY_VERIFY(bar->isVisible() && progress->isVisible());
            QCOMPARE(bar->maximum(), 0);
            QVERIFY(progress->text().contains("索引共 1 项"));
            edit->clear();
            QVERIFY(!bar->isVisible() && !progress->isVisible());
            edit->setText("report");
        }
        QTRY_COMPARE(model->rowCount(), 1);
        QVERIFY(!bar->isVisible() && !progress->isVisible());
    }
    void cachedRestartFindsOfflineAdditionBeforeFullScan() {
        QTemporaryDir dir;
        const sf::Scope scope{QFile::encodeName(dir.path()), {}};
        QVERIFY(QDir(dir.path()).mkdir("Documents"));
        {
            sf::IndexCache cache;
            QVERIFY(cache.open(scope));
            QVERIFY(cache.store(*sf::scan(scope), {}));
            QVERIFY(cache.generation() > 0);
        }
        QFile added(dir.filePath("Documents/离线新增.txt"));
        QVERIFY(added.open(QIODevice::WriteOnly));
        added.close();
        // A busy hidden tree makes the scan noticeably slower than the cache lookup.
        for (int i = 0; i < 150; ++i) {
            QDir folder(dir.filePath(QString(".cache/%1").arg(i)));
            QVERIFY(folder.mkpath("."));
            for (int j = 0; j < 32; ++j) {
                QFile file(folder.filePath(QString::number(j)));
                QVERIFY(file.open(QIODevice::WriteOnly));
            }
        }
        SlowScan slowScan;
        sf::MainWindow win(scope);
        win.show();
        auto *model = win.findChild<QTableView *>("resultView")->model();
        auto *progress = win.findChild<QLabel *>("progressText");
        auto *bar = win.findChild<QProgressBar *>("scanLine");
        QTRY_COMPARE(win.coverageStatus(), QString("校验中"));
        QCOMPARE(model->rowCount(), 0);
        QCOMPARE(win.findChild<QLabel *>("stateTitle")->text(), QString("输入关键词开始查找"));
        QTRY_VERIFY(progress->text().startsWith("已读取 "));
        QVERIFY(progress->text().contains(".cache"));
        QVERIFY(bar->isVisible() && bar->maximum() == 0);
        const auto before = progress->text();
        win.findChild<QLineEdit *>("searchEdit")->setText("离线新增");
        QTRY_COMPARE(model->rowCount(), 1);
        QVERIFY(win.scanning() && win.snapshot()->partial);
        QCOMPARE(model->index(0, 0).data(Qt::ToolTipRole).toString(), added.fileName());
        QTRY_VERIFY(progress->isVisible() && progress->text() != before);
        QCOMPARE(model->rowCount(), 1);
        QTRY_VERIFY(!win.scanning());
        QVERIFY(!progress->isVisible() && !bar->isVisible());
        QVERIFY(progress->toolTip().isEmpty());
        QVERIFY(!win.snapshot()->partial);
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(win.snapshot()->entries.size(), 3 + 150 * 33);
    }
    void startupSearchFollowsLatestQueryAndRevokesChangedRows() {
        QTemporaryDir dir;
        QDir root(dir.path());
        QVERIFY(root.mkdir("文档"));
        for (const auto &name : {"文档/报告.txt", "文档/账单.txt"}) {
            QFile file(root.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        for (int i = 0; i < 180; ++i)
            QVERIFY(root.mkpath(QString(".cache/%1").arg(i)));
        SlowScan slowScan;
        sf::MainWindow win({QFile::encodeName(dir.path()), {}});
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        auto *model = win.findChild<QTableView *>("resultView")->model();
        win.show();
        edit->setText("报告");
        QTRY_COMPARE(model->rowCount(), 1);
        QVERIFY(win.scanning() && win.snapshot()->partial);
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        edit->setText("报告.txt");
        QCOMPARE(model->rowCount(), 1);
        QTRY_COMPARE(win.findChild<sf::ResultView *>()->terms(false), QStringList{"报告.txt"});
        QCOMPARE(resets.count(), 0);
        QFile noise(root.filePath("文档/other.log"));
        QVERIFY(noise.open(QIODevice::WriteOnly));
        noise.close();
        QTest::qWait(50);
        QCOMPARE(resets.count(), 0);
        QCOMPARE(model->rowCount(), 1);
        auto *bar = win.findChild<QProgressBar *>("scanLine");
        auto *progress = win.findChild<QLabel *>("progressText");
        win.resize(488, 328);
        QTRY_VERIFY(bar->isVisible() && progress->isVisible());
        QVERIFY(bar->geometry().right() < progress->geometry().left());
        QVERIFY(progress->geometry().right() < win.findChild<QToolButton *>("scopeStatus")->geometry().left());
        win.toggleScanPause();
        QVERIFY(!bar->isVisible() && !progress->isVisible());
        QCOMPARE(model->rowCount(), 1);
        edit->setText("账");
        QCOMPARE(model->rowCount(), 0);
        win.toggleScanPause();
        QVERIFY(bar->isVisible());
        edit->setText("报告");
        edit->setText("账单");
        QTRY_COMPARE(model->index(0, 0).data().toString(), QString("账单.txt"));
        QVERIFY(win.scanning() && win.snapshot()->partial);
        // The preview guard must revoke a stale row even when the scanner is paused.
        win.toggleScanPause();
        QVERIFY(root.rename("文档", "已归档"));
        QTRY_COMPARE(model->rowCount(), 0);
        win.toggleScanPause();
        QTRY_VERIFY(!win.scanning());
        QTRY_COMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, 0).data(Qt::ToolTipRole).toString(), root.filePath("已归档/账单.txt"));
    }
    void startupResultsGrowWithoutLosingSelection() {
        QTemporaryDir dir;
        const sf::Scope scope{QFile::encodeName(dir.path()), {}};
        QVERIFY(QDir(dir.path()).mkdir("Documents"));
        QFile first(dir.filePath("Documents/报告-旧版.txt"));
        QVERIFY(first.open(QIODevice::WriteOnly));
        first.close();
        {
            sf::IndexCache cache;
            QVERIFY(cache.open(scope));
            QVERIFY(cache.store(*sf::scan(scope), {}));
        }
        // The old cached hit will also occur in the scan. New matches arrive in
        // several batches, in different parents, ahead of it in name order.
        for (int i = 0; i < 120; ++i) {
            QDir folder(dir.filePath(QString(".cache/%1").arg(i)));
            QVERIFY(folder.mkpath("."));
            for (int j = 0; j < 36; ++j) {
                QFile file(folder.filePath(QString("报告-%1.txt").arg(j)));
                QVERIFY(file.open(QIODevice::WriteOnly));
            }
        }
        SlowScan slowScan;
        sf::MainWindow win(scope);
        auto *table = win.findChild<QTableView *>("resultView");
        auto *model = table->model();
        auto *edit = win.findChild<QLineEdit *>("searchEdit");
        int partialCount = 0, lastSize = 0;
        auto selected = [&] {
            const auto rows = table->selectionModel()->selectedRows();
            return rows.size() == 1 ? rows.first().data(Qt::ToolTipRole).toString() : QString();
        };
        connect(&win, &sf::MainWindow::snapshotChanged, &win, [&] {
            if (!win.scanning() || !win.snapshot() || !win.snapshot()->partial)
                return;
            if (!partialCount) {
                QCOMPARE(model->rowCount(), 1);
                table->selectRow(0);
            }
            QCOMPARE(selected(), first.fileName());
            QVERIFY(win.findChild<QProgressBar *>("scanLine")->isVisible());
            QVERIFY(!win.findChild<QWidget *>("keyHints")->isVisible());
            QVERIFY(model->rowCount() > lastSize);
            lastSize = model->rowCount();
            ++partialCount;
        });
        win.show();
        QTRY_COMPARE(win.coverageStatus(), QString("校验中"));
        edit->setText("报告");
        QTRY_VERIFY(!win.scanning());
        QTRY_COMPARE(model->rowCount(), 4321);
        QVERIFY(partialCount >= 3);
        QCOMPARE(selected(), first.fileName());
        QVERIFY(!win.findChild<QProgressBar *>("scanLine")->isVisible());
        if (win.width() >= 900)
            QVERIFY(win.findChild<QWidget *>("keyHints")->isVisible());
    }
    void restartReconcilesOfflineChanges() {
        QTemporaryDir dir;
        const auto root = QFile::encodeName(dir.path());
        const auto hiddenParent = root + "/收回权限";
        QVERIFY(!::mkdir(hiddenParent, 0700));
        auto write = [&](const QString &relative) {
            QFile f(dir.filePath(relative));
            return f.open(QIODevice::WriteOnly) && f.write("contents") == 8;
        };
        QVERIFY(write("交接-保留.pdf") && write("交接-旧名.pdf") && write("交接-删除.pdf"));
        QVERIFY(write("收回权限/交接-个人.pdf"));
        const sf::Scope scope{root, {}};
        auto openQuery = [](sf::MainWindow &win) {
            win.show();
            win.findChild<QLineEdit *>("searchEdit")->setText("交接 ext:pdf");
            return win.findChild<QTableView *>("resultView")->model();
        };
        {
            sf::MainWindow first(scope);
            auto *model = openQuery(first);
            QTRY_COMPARE(model->rowCount(), 4);
        }
        sf::Search spec;
        spec.text = "交接 ext:pdf";
        QVERIFY(!sf::IndexCache::hints(sf::cacheDirectory(), scope, spec).names.isEmpty());
        QVERIFY(QFile::rename(dir.filePath("交接-旧名.pdf"), dir.filePath("交接-改名.pdf")));
        QVERIFY(QFile::remove(dir.filePath("交接-删除.pdf")));
        QVERIFY(write("交接-新建.pdf"));
        const bool checkPermissions = ::geteuid() != 0;
        if (checkPermissions)
            QVERIFY(!::chmod(hiddenParent, 0111));
        {
            sf::MainWindow second(scope);
            auto *model = openQuery(second);
            auto names = [model] {
                QStringList out;
                for (int i = 0; i < model->rowCount(); ++i)
                    out.append(model->index(i, 0).data().toString());
                return out;
            };
            bool stale = false;
            auto check = [&] {
                const auto shown = names();
                stale |= shown.contains("交接-旧名.pdf") || shown.contains("交接-删除.pdf") ||
                         (checkPermissions && shown.contains("交接-个人.pdf"));
            };
            connect(model, &QAbstractItemModel::modelReset, this, check);
            QStringList expected{"交接-保留.pdf", "交接-改名.pdf", "交接-新建.pdf"};
            if (!checkPermissions)
                expected.append("交接-个人.pdf");
            expected.sort();
            QTRY_COMPARE(names(), expected);
            QTRY_VERIFY(!second.scanning());
            QVERIFY(!stale);
            disconnect(model, &QAbstractItemModel::modelReset, this, nullptr);
        }
        if (checkPermissions)
            QVERIFY(!::chmod(hiddenParent, 0700));
    }
    void inMemoryFallbackAndRetry() {
        QTemporaryDir dir;
        const sf::Scope scope{QFile::encodeName(dir.path()), {}};
        QFile file(dir.filePath("仍可搜索.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        {
            sf::IndexCache held;
            QVERIFY(held.open(scope));
            sf::MainWindow win(scope);
            win.show();
            auto *model = win.findChild<QTableView *>("resultView")->model();
            win.findChild<QLineEdit *>("searchEdit")->setText("*");
            QTRY_COMPARE(model->rowCount(), 1);
            QTRY_VERIFY(win.coverageStatus().contains("仅内存运行"));
            QFile added(dir.filePath("后台更新.txt"));
            QVERIFY(added.open(QIODevice::WriteOnly));
            added.close();
            QTRY_COMPARE(model->rowCount(), 2);
        }
        sf::MainWindow retry(scope);
        retry.show();
        QTRY_COMPARE(retry.coverageStatus(), QString("实时监听"));
        QTRY_VERIFY(!sf::IndexCache::hints(sf::cacheDirectory(), scope, {}).names.isEmpty());
    }
    void scopeRevocationDuringPausedScan() {
        QTemporaryDir dir;
        for (int i = 0; i < 100; ++i) {
            QFile file(dir.filePath(QString("项目-%1").arg(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        sf::Scope original{QFile::encodeName(dir.path()), {}};
        sf::MainWindow win(original);
        win.show();
        auto *table = win.findChild<QTableView *>("resultView");
        win.findChild<QLineEdit *>("searchEdit")->setText("*");
        QTRY_COMPARE(table->model()->rowCount(), 100);
        win.beginScan();
        win.toggleScanPause();
        QVERIFY(win.scanPaused());
        sf::Preferences prefs;
        win.applyOptions(prefs, {}, false);
        QCOMPARE(table->model()->rowCount(), 0);
        QTRY_VERIFY(!win.scanning());
        win.useScope(original);
        QTRY_COMPARE(table->model()->rowCount(), 100);
        table->selectRow(0);
        table->setCurrentIndex(table->model()->index(0, 0));
        table->setFocus();
        QTimer poll;
        bool properties = false;
        connect(&poll, &QTimer::timeout, &win, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (dialog && dialog->objectName() == "propertiesDialog") {
                properties = true;
                dialog->accept();
                poll.stop();
            }
        });
        poll.start(15);
        QTest::keyClick(table, Qt::Key_Return, Qt::AltModifier);
        QTRY_VERIFY(properties);
        auto *badge = win.findChild<QToolButton *>("scopeStatus");
        QTimer::singleShot(0, &win, [] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                dialog->accept();
        });
        badge->click();
        QCOMPARE(table->model()->rowCount(), 100);
    }
};
QTEST_MAIN(DesktopTest)
#include "desktop_test.moc"
