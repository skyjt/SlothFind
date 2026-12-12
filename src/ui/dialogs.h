#pragma once
#include "core/catalog.h"
#include <optional>
class QWidget;
class QVBoxLayout;
class QLabel;
class QPushButton;
namespace sf {
void fitDesktop(QWidget *window);
void aboutDialog(QWidget *parent);
QLabel *plainLabel(const QString &text, const char *name = nullptr);
void dialogHeading(QVBoxLayout *layout, const QString &title, const QString &detail = {});
std::optional<Scope> chooseScope(QWidget *parent, const Scope &current);
enum class CoverageChoice { Close, Settings, Refresh };
CoverageChoice coverageDialog(QWidget *parent, const Scope &scope, const Snapshot &snapshot, bool verifying = false, const QString &cacheError = {});
enum class PropertyChoice { Close, CopyPath, Reveal };
PropertyChoice propertiesDialog(QWidget *parent, const Entry &entry);
void syntaxDialog(QWidget *parent);
bool confirmChange(QWidget *parent, const QString &title, const QString &detail, const QString &action);
} // namespace sf
