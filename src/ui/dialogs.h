#pragma once
#include "core/catalog.h"
#include <QWidget>
#include <optional>
class QCheckBox;
class QTreeWidget;
class QLineEdit;
class QVBoxLayout;
class QLabel;
class QPushButton;
namespace sf {
void updateStyleFlag(QWidget *widget, const char *name, bool value);
void fitDesktop(QWidget *window);
void aboutDialog(QWidget *parent);
QLabel *plainLabel(const QString &text, const char *name = nullptr);
void dialogHeading(QVBoxLayout *layout, const QString &title, const QString &detail = {});
QCheckBox *toggleSwitch(const QString &label, bool enabled, const char *name);
class RootEditor final : public QWidget {
  public:
    RootEditor(const Scope &current, bool firstRun);
    QTreeWidget *list() const { return list_; }
    void bindStartButton(QPushButton *button);
    bool addPending();
    Scope scope() const;

  private:
    void append(const QByteArray &path, bool selected, bool includeHidden = true);
    void editDefaultExclusions();
    void updateDefaultExclusionsButton();
    QTreeWidget *list_;
    QLineEdit *input_;
    QLabel *error_;
    QPushButton *defaults_;
    QVector<QByteArray> disabledDefaultExclusions_;
    bool firstRun_;
};
std::optional<Scope> chooseScope(QWidget *parent, const Scope &current);
enum class CoverageChoice { Close, Settings, Refresh };
CoverageChoice coverageDialog(QWidget *parent, const Scope &scope, const Snapshot &snapshot, bool verifying = false, const QString &cacheError = {});
enum class PropertyChoice { Close, CopyPath, Reveal };
PropertyChoice propertiesDialog(QWidget *parent, const Entry &entry);
void syntaxDialog(QWidget *parent);
bool confirmChange(QWidget *parent, const QString &title, const QString &detail, const QString &action);
} // namespace sf
