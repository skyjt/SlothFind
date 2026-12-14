#include "ui/mainwindow.h"
#include "ui/icons.h"
#include "ui/resultview.h"
#include <QAction>
#include <QApplication>
#include <QLabel>
#include <QToolButton>

namespace sf {
void MainWindow::setAppearance(const QString &mode) {
    const bool dark = mode == "dark" ||
                      (mode == "system" && systemPalette_.color(QPalette::Window).lightness() < 128);
    auto p = systemPalette_;
    const QColor paper(dark ? "#222329" : "#ffffff"), bar(dark ? "#292a30" : "#f6f7f9"),
        ink(dark ? "#f1f2f7" : "#1d2230"), accent(dark ? "#9cb1ff" : "#3153c9");
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(role, ink);
    p.setColor(QPalette::Window, bar);
    p.setColor(QPalette::Button, bar);
    p.setColor(QPalette::Base, paper);
    p.setColor(QPalette::AlternateBase, dark ? QColor("#26272e") : QColor("#f8f9fb"));
    p.setColor(QPalette::Dark, dark ? QColor("#a6aab9") : QColor("#596271"));
    p.setColor(QPalette::Mid, dark ? QColor("#484a57") : QColor("#d5d9e1"));
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::Midlight, dark ? QColor("#32343f") : QColor("#eaecef"));
    p.setColor(QPalette::Highlight, dark ? QColor("#38486f") : QColor("#d4e2ff"));
    p.setColor(QPalette::HighlightedText, dark ? QColor("#edf1ff") : QColor("#172f77"));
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
            "QMenu::separator{background:%1;height:1px;margin:3px 6px;}"
            "QMenu::item:disabled{color:%14;} QMenu::item:selected{background:%7;color:%8;} "
            "QLabel#keycap{font-family:monospace;font-size:12px;background:%2;color:%5;border:1px "
            "solid %1;border-radius:3px;padding:0 3px;}"
            "QFrame#settingRule{background:palette(midlight);} QLabel#settingTitle{font-weight:bold;}"
            "QFrame#searchFrame{background:%2;border:1px solid %1;border-radius:6px;padding:1px;}"
            "QFrame#searchFrame[focused=true]{border:2px solid %3;padding:0;}"
            "QFrame#searchFrame[invalid=true]{border:2px solid %9;padding:0;}"
            "QLineEdit#searchEdit{background:%2;color:%6;border:0;padding:0 2px;}"
            "QLineEdit#rootPath,QLineEdit#shortcutInput{background:%2;border:1px solid %1;border-radius:4px;padding:4px 7px;}"
            "QLineEdit#rootPath:focus,QLineEdit#shortcutInput:focus{border-color:%3;}"
            "QTreeWidget#scopeChoices,QTreeWidget#includedRoots,QListWidget#excludedPaths{"
            "border:1px solid %1;border-radius:4px;background:%2;}"
            "QListWidget#excludedPaths::item{padding:2px 5px;}"
            "QCheckBox#defaultExclusion::indicator:unchecked,QTreeWidget#scopeChoices::indicator:unchecked{"
            "border:1px solid %5;background:%2;border-radius:2px;width:12px;height:12px;}"
            "QToolButton#caseButton,QToolButton#pathButton{color:%5;border:0;border-radius:3px;padding:"
            "1px 5px;}"
            "QToolButton#caseButton:checked,QToolButton#pathButton:checked{background:%7;color:%8;}"
            "QFrame#menuStrip{background:%4;border-bottom:1px solid %1;}"
            "QFrame#menuDivider{background:%1;}"
            "QMenuBar{background:%4;border:0;spacing:1px;}"
            "QMenuBar::item{padding:3px 8px;background:transparent;border-radius:4px;}"
            "QToolButton#settingsButton{border:0;border-radius:4px;}"
            "QMenuBar::item:selected,QToolButton#settingsButton:hover{background:%7;color:%8;}"
            "QComboBox{background:%4;border:1px solid %1;border-radius:5px;padding:0 5px 0 8px;} "
            "QComboBox:focus{border:1px solid %3;} QComboBox::drop-down{border:0;width:20px;}"
            "QComboBox::down-arrow{image:url(:/chevron-%10.png);width:12px;height:12px;}"
            "QTableView{border:0;} QHeaderView::section{border:0;padding:2px 4px;}"
            "QScrollBar:vertical{width:8px;background:%4;} "
            "QScrollBar:horizontal{height:8px;background:%4;}"
            "QScrollBar::handle{background:%5;border-radius:3px;min-height:18px;min-width:18px;}"
            "QScrollBar::add-line,QScrollBar::sub-line{height:0;width:0;} "
            "QScrollBar::add-page,QScrollBar::sub-page{background:transparent;}"
            "QStatusBar{border-top:1px solid %1;} QStatusBar::item{border:0;} "
            "QLabel#secondary,QLabel#keyHints{color:%5;}"
            "QLabel#stateTitle{font-weight:bold;color:%6;} "
            "QFrame#feedbackBar{background:%7;border-left:3px solid %3;}"
            "QFrame#feedbackBar[warning=true],QLabel#shortcutFeedback,QLabel#rootFeedback{"
            "background:%11;color:%12;}"
            "QListWidget#optionsNav{background:palette(alternate-base);border:0;border-right:1px solid "
            "%1;padding:10px 4px;outline:0;}"
            "QListWidget#optionsNav::item{padding:9px 7px;border-left:3px solid transparent;} "
            "QListWidget#optionsNav::item:selected{background:%7;color:%8;border-left:3px solid %3;}"
            "QWidget#optionsPage{background:%2;} "
            "QLabel#note{background:palette(alternate-base);border:1px solid "
            "%1;border-radius:4px;padding:8px;color:%5;}"
            "QDialog QPushButton,QPushButton#stateAction{background:%2;color:%6;border:1px solid "
            "%1;border-radius:4px;padding:4px 9px;}"
            "QDialog QPushButton:focus,QPushButton#stateAction:focus{border:1px solid %3;}"
            "QPushButton#primaryButton{background:%3;color:%13;border:1px solid %3;font-weight:bold;}"
            "QDialog "
            "QPushButton:disabled{color:%5;border-color:palette(midlight);background:palette(alternate-"
            "base);}"
            "QProgressBar#scanLine{border:0;border-radius:3px;background:%7;} "
            "QProgressBar#scanLine::chunk{border-radius:3px;background:%3;}")
            .arg(dark ? "#484a57" : "#d5d9e1", paper.name(), accent.name(), bar.name(),
                 dark ? "#a6aab9" : "#596271", ink.name(), p.color(QPalette::Highlight).name(),
                 p.color(QPalette::HighlightedText).name(), dark ? "#ffa4b0" : "#a12c3b")
            .arg(dark ? "dark" : "light")
            .arg(dark ? "#3b3225" : "#faf1df")
            .arg(dark ? "#ecc275" : "#805515")
            .arg(dark ? "#172552" : "#ffffff")
            .arg(dark ? "#9499a8" : "#797f8b"));
    settingsButton_->setIcon(controlIcon(ControlGlyph::Settings, dark));
    status();
}
} // namespace sf
