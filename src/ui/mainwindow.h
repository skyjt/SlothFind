#pragma once
#include "desktop/actions.h"
#include "core/cachewriter.h"
#include "ui/resultmodel.h"
#include "ui/optionsdialog.h"
#include <QFutureWatcher>
#include <QMainWindow>
#include <QSettings>
#include <QTimer>
#include <atomic>
#include <optional>

class QHBoxLayout;
class QComboBox;
class QLabel;
class QLineEdit;
class QFrame;
class QProgressBar;
class QPushButton;
class QToolButton;
class QSocketNotifier;

namespace sf {
class ResultView;
struct ScanGate;
struct QueryProgress;
struct StartupPreview {
    Snapshot view;
    std::shared_ptr<IndexWatcher> guard;
    QueryResult result;
    QVector<int> previousRows;
    bool unchanged = false;
};
class MainWindow : public QMainWindow {
    Q_OBJECT
  public:
    explicit MainWindow(Scope initial = {}, QWidget *parent = nullptr,
                        std::function<QDateTime()> clock = QDateTime::currentDateTime);
    ~MainWindow() override;
    void presentSearch();
    void useScope(Scope scope);
    void setShortcutNotice(const QString &reason);
    const Scope &scope() const {
        return scope_;
    }
    Snapshot snapshot() const {
        return snapshot_;
    }
    QString coverageStatus() const;
    void applyOptions(const Preferences &next, Scope scope, bool resetWidths);
    void beginScan();
    bool scanning() const {
        return scanRunning_ && (!liveUpdate_ || !snapshot_ || previewGuard_) &&
               scanning_ == scanSeq_ && !scope_.root.isEmpty();
    }
    bool scanPaused() const {
        return paused_;
    }
    void toggleScanPause();
  signals:
    void shortcutSettingsRequested();
    void optionsRequested(OptionsDialog::Page page);
    void snapshotChanged();
    void quitRequested();

  protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;

  private slots:
    void sleepChanged(bool sleeping);

  private:
    void checkDay();
    void makeMenus(QHBoxLayout *searchRow);
    void chooseRoot();
    void setPersistentScope(Scope scope);
    void launchScan(bool live = false, bool changeScope = false);
    void rescope();
    void disconnectWatcher();
    void listenForChanges();
    void readChanges();
    bool hasSearch() const;
    void clearResults();
    void clearIndexView();
    void withholdDirectories(const FileChanges &changes);
    void startFullScan(bool lostEvents, bool manual = false);
    void requestQuery(bool sortOnly = false, bool indexChanged = false);
    void launchQuery();
    void launchPreview(CacheHints hints = {});
    void requestScanPreview();
    void cancelPreviewRequest();
    void watchPreview(std::shared_ptr<IndexWatcher> guard);
    void releasePreviewGuard();
    void stopPreview();
    void previewFinished();
    void invalidatePreview();
    void scanFinished();
    void queryFinished();
    void displayQuery(QueryResult result, const QVector<int> &previousRows = {}, SortGroups groups = {},
                      bool unchanged = false);
    void status();
    void updateProgress();
    void showCoverage();
    void execute(Action action, QVector<int> ids = {}, bool sizeConfirmed = false);
    void confirmLargeDrag(const Snapshot &data, int count);
    void invalidateAction();
    void invalidateChangedAction(const FileChanges &changes);
    void notify(const QString &text, bool warning = false, bool retryReveal = false);
    void updateSearchFrame();
    void saveGeometryIfEnabled();
    void rememberQuery();
    void contextMenu(const QPoint &point);
    void setAppearance(const QString &mode);
    void focusSearch();
    enum class FirstAction { None, Focus, Remember, Open };
    void activateFirst(FirstAction action);

    QSettings settings_;
    Preferences prefs_;
    Scope scope_;
    Snapshot snapshot_;
    Search spec_;
    std::function<QDateTime()> clock_;
    QTimer midnight_;
    bool relativeDate_ = false;
    struct SortedRows {
        Order field;
        bool descending;
        QVector<int> rows;
    };
    Order visibleField_ = Order::Name;
    bool visibleDescending_ = false;
    SortGroups visibleGroups_;
    std::optional<SortedRows> previousOrder_;
    QFutureWatcher<Snapshot> scanWorker_;
    struct DesktopResult {
        QueryResult query;
        QVector<int> previousRows, replacements;
        SortGroups groups;
        bool unchanged = false;
    };
    QFutureWatcher<std::shared_ptr<DesktopResult>> queryWorker_;
    std::shared_ptr<ScanGate> scanGate_;
    std::shared_ptr<LiveIndex> index_;
    CacheWriter cacheWriter_;
    QFutureWatcher<std::shared_ptr<StartupPreview>> previewWorker_;
    std::shared_ptr<std::atomic_bool> previewStop_;
    std::shared_ptr<IndexWatcher> previewGuard_;
    QSocketNotifier *previewNotifier_ = nullptr;
    QTimer previewTimer_, previewExpiry_;
    FileChanges previewChanges_;
    quint64 previewSeq_ = 0, previewRunningSeq_ = 0;
    bool hasCache_ = false, rotationalCache_ = false, previewRunning_ = false;
    std::shared_ptr<QueryProgress> queryProgress_;
    QString cacheError_;
    bool lostEvents_ = false, restoringSelection_ = false;
    QSet<QByteArray> withheld_;
    FileChanges changes_, scanBatch_, selectionChanges_, cacheChanges_;
    QSocketNotifier *notifier_ = nullptr;
    QTimer changeTimer_, retryTimer_;
    bool liveUpdate_ = false, refreshRows_ = false, inputPending_ = false;
    int retryDelay_ = 15000;
    std::shared_ptr<std::atomic_bool> queryStop_;
    std::shared_ptr<std::atomic_bool> actionStop_;
    QVector<QByteArray> actionPaths_;
    std::weak_ptr<const Catalog> approvedDrag_;
    quint64 scanSeq_ = 0, scanning_ = 0, querySeq_ = 0, querying_ = 0, actionSeq_ = 0,
            clipboardSeq_ = 0;
    bool scanRunning_ = false, queryRunning_ = false, pending_ = false,
         composing_ = false, sortOnly_ = false, askedRoot_ = false;
    QTimer queryTimer_, feedbackTimer_, progressTimer_;
    QFrame *searchFrame_, *banner_, *emptyState_;
    QProgressBar *scanLine_;
    QLabel *progressText_;
    QLabel *stateTitle_, *stateDetail_, *stateIcon_;
    QWidget *keyHints_, *copyHint_, *quickSearches_;
    QPushButton *findToday_, *findPdf_, *findAll_;
    QPushButton *stateAction_, *retryReveal_;
    quint64 retrySeq_ = 0;
    QToolButton *caseButton_, *pathButton_, *settingsButton_;
    QAction *caseAction_, *pathAction_;
    QMenu *historyMenu_;
    QLineEdit *edit_;
    QAction *searchGlyph_;
    QToolButton *clearButton_;
    ResultView *table_ = nullptr;
    QComboBox *type_;
    QLabel *count_ = nullptr, *message_ = nullptr;
    QToolButton *coverage_, *shortcutNotice_;
    ResultModel *model_;
    QString error_;
    bool shown_ = false, paused_ = false;
    FirstAction firstAction_ = FirstAction::None;
    QPalette systemPalette_, appliedPalette_;
};
} // namespace sf
