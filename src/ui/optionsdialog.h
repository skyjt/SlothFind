#pragma once
#include "core/query.h"
#include <QDialog>
#include <QKeySequence>
#include <QSettings>
class QCheckBox;
class QComboBox;
class QKeySequenceEdit;
class QLabel;
class QListWidget;
class QStackedWidget;
class QPushButton;
namespace sf {
class RootEditor;
QStringList recentQueries(const QSettings &settings);
bool storeQuery(const QSettings &settings, const QString &text);
struct Preferences {
    QString appearance = "system";
    bool hideOnClose = true, geometry = true, matchCase = false, matchPath = false, history = false;
    int order = 0, delay = 0;
    static Preferences read(QSettings &settings);
    void save(QSettings &settings) const;
};
class OptionsDialog final : public QDialog {
    Q_OBJECT
  public:
    enum Page { General, Index, SearchPage, Shortcuts };
    OptionsDialog(const Preferences &prefs, const Scope &scope, const Snapshot &snapshot,
                  const QKeySequence &shortcut, bool autostart, const QString &error, Page page,
                  QWidget *parent);
    Preferences preferences() const;
    Scope scope() const;
    QKeySequence shortcut() const;
    bool autostart() const;
    void showShortcutError(const QString &text);
    bool resetColumns() const {
        return resetColumns_;
    }
  signals:
    void saveRequested();
    void refreshRequested();
    void pauseRequested();

  private:
    QListWidget *nav_, *excludes_;
    RootEditor *roots_;
    QComboBox *theme_, *sort_, *delay_;
    QCheckBox *login_, *hide_, *geometry_, *case_, *path_, *history_;
    QKeySequenceEdit *key_;
    QLabel *error_, *summary_;
    QPushButton *pause_;
    bool resetColumns_ = false;

  public:
    void setSnapshot(const Snapshot &snapshot);
    void setScanState(bool scanning, bool paused);
};
} // namespace sf
