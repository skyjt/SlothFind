#include "ui/mainwindow.h"
#include "ui/icons.h"
#include "ui/resultview.h"
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>

namespace sf {
void MainWindow::setAppearance(const QString &mode) {
    const bool dark = mode == "dark" ||
                      (mode == "system" && systemPalette_.color(QPalette::Window).lightness() < 128);
    auto p = systemPalette_;
    const QColor paper(dark ? "#191c23" : "#ffffff"), bar(dark ? "#222630" : "#f6f8fc"),
        ink(dark ? "#e9edf5" : "#1b2435"), accent(dark ? "#99c1ff" : "#225bcf");
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(role, ink);
    p.setColor(QPalette::Window, bar);
    p.setColor(QPalette::Button, bar);
    p.setColor(QPalette::Base, paper);
    p.setColor(QPalette::AlternateBase, dark ? QColor("#262f40") : QColor("#f1f5fc"));
    p.setColor(QPalette::Dark, dark ? QColor("#acb7cb") : QColor("#57667b"));
    p.setColor(QPalette::Mid, dark ? QColor("#404958") : QColor("#d5dee9"));
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::Midlight, dark ? QColor("#303745") : QColor("#e5eaf1"));
    p.setColor(QPalette::Highlight, dark ? QColor("#293f61") : QColor("#dfebff"));
    p.setColor(QPalette::HighlightedText, dark ? QColor("#f1f6ff") : QColor("#133363"));
    // A desktop theme notification can repeat the existing colors. Avoid
    // unpolishing every widget and invalidating the entire result table.
    if (!styleSheet().isEmpty() && p == appliedPalette_) {
        if (qApp->palette() != p)
            qApp->setPalette(p);
        return;
    }
    // Qt 5.11 restores the previous stylesheet's saved palettes during unpolish.
    // Complete that step before installing the next palette.
    if (!styleSheet().isEmpty())
        setStyleSheet({});
    searchGlyph_->setIcon(searchIcon(dark));
    clearButton_->setIcon(clearIcon(dark));
    for (int i = 0; i < type_->count(); ++i)
        type_->setItemIcon(i, filterIcon(Type(i), dark));
    findToday_->setIcon(quickSearchIcon(QuickSearch::Today, dark));
    findPdf_->setIcon(quickSearchIcon(QuickSearch::Pdf, dark));
    findAll_->setIcon(type_->itemIcon(int(Type::All)));
    pathAction_->setIcon(pathIcon(dark));
    model_->setDark(dark);
    appliedPalette_ = p;
    if (qApp->palette() != p)
        qApp->setPalette(p);
    setPalette(p);
    table_->setPalette(p);
    setStyleSheet(
        QStringLiteral(
            "QLabel,QMenuBar,QMenu,QToolButton#scopeStatus,QComboBox,QLineEdit {color:%6;} "
            "QMenu,QComboBox QAbstractItemView{background:%2;color:%6;selection-background-color:%7;"
            "selection-color:%8;border:1px solid %1;} "
            "QMenu{padding:4px;} QMenu::item{padding:5px 22px 5px 18px;border-radius:4px;}"
            "QMenu::separator{background:palette(midlight);height:1px;margin:4px 8px;}"
            "QMenu::item:disabled{color:%14;} QMenu::item:selected{background:%7;color:%8;} "
            "QLabel#keycap{font-size:12px;background:%2;color:%5;border:1px solid palette(midlight);"
            "border-radius:4px;padding:0 4px;}"
            "QFrame#settingRule{background:palette(midlight);}"
            "QWidget#searchBody,QFrame#menuStrip{background:%4;}"
            "QWidget#quickSearches QPushButton{background:%2;color:%6;border:1px solid %1;"
            "border-radius:8px;padding:5px 10px;}"
            "QWidget#quickSearches QPushButton:hover,QWidget#quickSearches QPushButton:focus{"
            "border-color:%3;color:%3;background:palette(alternate-base);}"
            "QWidget#quickSearches QPushButton:pressed{background:%7;}"
            "QLabel#dialogHeading,QLabel#stateTitle{font-weight:600;}"
            "QFrame#searchFrame{background:%2;border:1px solid %1;border-radius:8px;}"
            "QFrame#searchFrame[focused=true]{border:1px solid %3;}"
            "QFrame#searchFrame[invalid=true]{border:1px solid %9;}"
            "QLineEdit#searchEdit{background:%2;color:%6;border:0;padding:0 3px;}"
            "QLineEdit#rootPath,QLineEdit#shortcutInput{background:%2;border:1px solid %1;border-radius:6px;padding:4px 7px;}"
            "QLineEdit#rootPath:focus,QLineEdit#shortcutInput:focus{border-color:%3;}"
            "QTreeWidget#scopeChoices,QTreeWidget#includedRoots,QListWidget#excludedPaths{"
            "border:1px solid %1;border-radius:4px;background:%2;}"
            "QListWidget#excludedPaths::item{padding:2px 5px;}"
            "QCheckBox#defaultExclusion::indicator:unchecked,QTreeWidget#scopeChoices::indicator:unchecked{"
            "border:1px solid %5;background:%2;border-radius:2px;width:12px;height:12px;}"
            "QToolButton#caseButton,QToolButton#pathButton,QToolButton#clearSearch{"
            "color:%5;border:0;border-radius:5px;background:transparent;padding:0;}"
            "QToolButton#caseButton:hover,QToolButton#pathButton:hover,QToolButton#clearSearch:hover{"
            "background:palette(midlight);color:%6;}"
            "QToolButton#caseButton:checked,QToolButton#pathButton:checked{background:%7;color:%8;}"
            "QFrame#menuDivider,QFrame#searchDivider{background:%1;}"
            "QMenuBar{background:%4;color:%6;border:0;spacing:2px;}"
            "QMenuBar::item{padding:3px 8px;background:transparent;border-radius:4px;}"
            "QToolButton#settingsButton{border:0;border-radius:4px;}"
            "QMenuBar::item:selected,QToolButton#settingsButton:hover{background:%7;color:%8;}"
            "QComboBox{background:%2;border:1px solid %1;border-radius:6px;padding:0 6px 0 9px;}"
            "QComboBox#typeCombo{border-radius:8px;padding-left:8px;}"
            "QComboBox#typeCombo[filtered=true]{background:%7;color:%8;border-color:%3;}"
            "QComboBox#typeCombo QAbstractItemView{padding:3px;outline:0;}"
            "QComboBox#typeCombo QAbstractItemView::item{min-height:26px;padding:1px 6px;}"
            "QComboBox:hover{background:%4;}"
            "QComboBox:focus{border:1px solid %3;} QComboBox::drop-down{border:0;width:20px;}"
            "QComboBox::down-arrow{image:url(:/chevron-%10.png);width:12px;height:12px;}"
            "QTableView{border:0;} QHeaderView::section{background:%4;color:%5;border:0;padding:3px 6px;}"
            "QScrollBar:vertical{width:8px;background:%4;} "
            "QScrollBar:horizontal{height:8px;background:%4;}"
            "QScrollBar::handle{background:%14;border-radius:4px;min-height:18px;min-width:18px;}"
            "QScrollBar::handle:hover{background:%5;}"
            "QScrollBar::add-line,QScrollBar::sub-line{height:0;width:0;} "
            "QScrollBar::add-page,QScrollBar::sub-page{background:transparent;}"
            "QStatusBar{background:%4;border-top:1px solid palette(midlight);} QStatusBar::item{border:0;}"
            "QToolButton#scopeStatus{color:%5;border:0;border-radius:4px;padding:3px;}"
            "QToolButton#scopeStatus:hover{background:palette(midlight);color:%6;}"
            "QLabel#secondary,QLabel#keyHints{color:%5;}"
            "QLabel#settingTitle{font-weight:500;}"
            "QTreeWidget#scopeChoices::item,QTreeWidget#includedRoots::item{padding:1px 4px;}"
            "QFrame#feedbackBar{background:%7;border-left:3px solid %3;}"
            "QFrame#feedbackBar[warning=true],QLabel#shortcutFeedback,QLabel#rootFeedback{"
            "background:%11;color:%12;border-radius:5px;}"
            "QLineEdit#rootPath[invalid=true]{border-color:%12;}"
            "QListWidget#optionsNav{background:%4;border:0;border-right:1px solid "
            "palette(midlight);padding:13px 7px;outline:0;}"
            "QListWidget#optionsNav::item{margin:2px 0;padding:8px 9px;border-radius:8px;color:%5;}"
            "QListWidget#optionsNav::item:hover{background:palette(midlight);color:%6;}"
            "QListWidget#optionsNav::item:selected{background:%7;color:%8;}"
            "QWidget#optionsPage{background:%2;} "
            "QLabel#note{background:palette(alternate-base);border:1px solid "
            "%1;border-radius:4px;padding:8px;color:%5;}"
            "QDialog QPushButton,QPushButton#stateAction{background:%2;color:%6;border:1px solid "
            "%1;border-radius:6px;padding:4px 9px;}"
            "QDialog QPushButton:hover,QPushButton#stateAction:hover{background:%4;border-color:%5;}"
            "QDialog QPushButton:focus,QPushButton#stateAction:focus{border-color:%3;}"
            "QPushButton#primaryButton{background:%3;color:%13;border:1px solid %3;}"
            "QPushButton#primaryButton:hover{background:%15;border-color:%15;}"
            "QDialog "
            "QPushButton:disabled{color:%5;border-color:palette(midlight);background:palette(alternate-"
            "base);}"
            "QProgressBar#scanLine{border:0;border-radius:3px;background:%7;} "
            "QProgressBar#scanLine::chunk{border-radius:3px;background:%3;}")
            .arg(dark ? "#404958" : "#d5dee9", paper.name(), accent.name(), bar.name(),
                 dark ? "#acb7cb" : "#57667b", ink.name(), p.color(QPalette::Highlight).name(),
                 p.color(QPalette::HighlightedText).name(), dark ? "#ffa4b0" : "#a12c3b")
            .arg(dark ? "dark" : "light")
            .arg(dark ? "#3b3225" : "#faf1df")
            .arg(dark ? "#ecc275" : "#805515")
            .arg(dark ? "#172552" : "#ffffff")
            .arg(dark ? "#818da3" : "#8996a8")
            .arg(dark ? "#abcbff" : "#194ec2"));
    settingsButton_->setIcon(controlIcon(ControlGlyph::Settings, dark));
    status();
}
} // namespace sf
