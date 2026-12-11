#pragma once
#include "desktop/actions.h"
#include "ui/resultmodel.h"
#include <QFutureWatcher>
#include <QMainWindow>
#include <QSettings>
#include <QTimer>
#include <atomic>
#include <optional>

class QComboBox;
class QLabel;
class QLineEdit;
class QTableView;
class QToolButton;

namespace sf {
class MainWindow : public QMainWindow {
    Q_OBJECT
  public:
    explicit MainWindow(Scope initial = {}, QWidget *parent = nullptr);
    ~MainWindow() override;
    void presentSearch();
    void useScope(Scope scope);
    void setShortcutNotice(const QString &reason);
  signals:
    void shortcutSettingsRequested();
    void quitRequested();

  protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;

  private:
    void makeMenus();
    void chooseRoot();
    void beginScan();
    void launchScan();
    void requestQuery(bool sortOnly = false);
    void launchQuery();
    void scanFinished();
    void queryFinished();
    void displayQuery(QueryResult result);
    void status();
    void showCoverage();
    void execute(Action action);
    void contextMenu(const QPoint &point);
    void setAppearance(const QString &mode);
    void focusSearch();
    void activateFirst();

    QSettings settings_;
    Scope scope_;
    Snapshot snapshot_;
    Search spec_;
    struct SortedRows {
        Order field;
        bool descending;
        QVector<int> rows;
    };
    Order visibleField_ = Order::Name;
    bool visibleDescending_ = false;
    std::optional<SortedRows> previousOrder_;
    QFutureWatcher<Snapshot> scanWorker_;
    QFutureWatcher<QueryResult> queryWorker_;
    std::shared_ptr<std::atomic_bool> scanStop_, queryStop_;
    quint64 scanSeq_ = 0, scanning_ = 0, querySeq_ = 0, querying_ = 0, actionSeq_ = 0,
            clipboardSeq_ = 0;
    bool scanRunning_ = false, queryRunning_ = false, enterWhenReady_ = false, pending_ = false,
         composing_ = false, rememberScope_ = false, sortOnly_ = false, askedRoot_ = false;
    QTimer queryTimer_;
    QLineEdit *edit_;
    QAction *searchGlyph_, *clearGlyph_;
    QTableView *table_ = nullptr;
    QComboBox *type_;
    QLabel *count_ = nullptr, *message_ = nullptr;
    QToolButton *coverage_, *shortcutNotice_;
    ResultModel *model_;
    QString error_;
    QPalette systemPalette_, appliedPalette_;
};
} // namespace sf
