#include "ui/application.h"
#include "ui/optionsdialog.h"
#include "ui/dialogs.h"
#include "ui/mainwindow.h"
#include <QtWidgets>
#include <QtTest>
#include <cstdio>
#include <utime.h>
#include <sys/resource.h>

void capture(QWidget *window, QString name) {
    QTest::qWait(85);
    auto pixels = window->grab();
    QByteArray png;
    QBuffer buf(&png);
    buf.open(QBuffer::WriteOnly);
    if (!pixels.save(&buf, "PNG")) qFatal("save");
    const auto data = png.toBase64();
    for (int i = 0; i < data.size(); i+=6000)
        printf("SHOT_%s %s\n", qPrintable(name), data.mid(i,6000).constData());
    fflush(stdout);
}

int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    sf::WidgetApplication app(argc,argv);
    app.setApplicationName("slothfind");
    app.setApplicationVersion(SLOTHFIND_VERSION);
    app.setCursorFlashTime(0);
    const auto mode = app.arguments().at(1);
    
    const bool small = mode=="small";
    const bool dark = mode=="dark" || small;
    QSettings cfg(QSettings::IniFormat, QSettings::UserScope, "slothfind","slothfind");
    cfg.clear();
    cfg.setValue("appearance", dark?"dark":"light");
    cfg.sync();
    QDir home(QDir::homePath());
    const QString root = home.filePath("文档");
    home.mkpath("Documents");
    const QStringList names = {
        "项目/2026 年度报告.pdf","财务部/2026 年度报告.xlsx","档案室/培训报告.zip",
        "研发部/第三季度/季度报告.txt","财务部/第三季度/季度报告.txt",
        "财务部/第三季度/季度报告（项目进度与财务收支明细）终稿.xlsx",
        "设计/报告封面.png","财务部/报告明细.xlsx","行政部/工作总结/报告模板.docx",
        "研发部/测试报告.txt","档案室/评审报告.pdf","项目/分析/调研报告.pdf",
        "项目/会议资料/进度报告.pptx","项目/周会/项目进展报告与会议记录.docx"};
    int i=0;
    for(auto name:names){
        QFile file(root + "/" + name);
        home.mkpath(QFileInfo(file).path());
        if (!file.open(QIODevice::WriteOnly)) qFatal("write");
        file.resize(901+i*14131+((i*i+2)%5==2?1511248:0));
        file.close();
        utimbuf times{1791273300+i*300443,1791273300+i*300443};
        utime(QFile::encodeName(file.fileName()).constData(), &times);
        ++i;
    }
    sf::Scope scope{QFile::encodeName(root),{}};
    sf::MainWindow win(scope);
    win.resize(small?488:960, small?328:485);
    win.presentSearch();
    win.activateWindow();
    auto *view=win.findChild<QTableView *>("resultView");
    auto *edit=win.findChild<QLineEdit *>("searchEdit");
    auto *header=view->horizontalHeader();
    header->moveSection(3,1);
    QCursor::setPos(12,12);
    QTest::qWait(400);
    
    if(mode!="retina") capture(&win,mode+"Idle");
    edit->setText("报告");
    for(int j=0; j<150 && view->model()->rowCount()!=names.size();++j) QTest::qWait(20);
    if (view->model()->rowCount()!=names.size()) qFatal("incomplete");
    view->selectRow(5);
    view->setFocus();
    QTest::qWait(100);

    if(mode!="retina") capture(&win,mode);
    edit->setFocus();
    if(mode=="retina"){
        QTest::qWait(150);
        QByteArray png;
        QBuffer buf(&png); buf.open(QBuffer::WriteOnly);
        win.grab(QRect(0,0,win.width(),156)).save(&buf,"PNG");
        auto data=png.toBase64();
        for(int i=0;i<data.size();i+=5500)printf("SHOT_retina %s\n", data.mid(i,5500).constData());
        return 0;
    }
    if(mode=="light"||small){
        win.findChild<QToolButton *>("caseButton")->click();
        win.findChild<QToolButton *>("pathButton")->click();
        auto *combo=win.findChild<QComboBox *>("typeCombo");
        combo->setCurrentIndex(3);
        QTest::qWait(180);
        capture(&win,mode+"Filter");
        if (!small) {
            combo->showPopup();
            QTest::qWait(180);
            capture(combo->view()->window(),"types");
            combo->hidePopup();
        }
        edit->setText("abcd-missing");
        QTest::qWait(200);
        capture(&win,mode+"None");
        edit->setText("\"文件");
        QTest::qWait(120);
        capture(&win,mode+"Invalid");
    }
    {
        sf::OptionsDialog dlg({},scope,win.snapshot(),QKeySequence(Qt::META|Qt::Key_Space),false,{},sf::OptionsDialog::General,&win);
        if(small)dlg.resize(488,328);
        dlg.show();
        auto *nav=dlg.findChild<QListWidget *>("optionsNav");
        for (int i=0;i<4;i++){
            nav->setCurrentRow(i);
            QTest::qWait(100);
            capture(&dlg,mode+"Page"+QString::number(i));
        }
        dlg.close();
    }
    if(!small) {
        QTimer::singleShot(200,[&]{
            auto *dlg=qobject_cast<QDialog *>(app.activeModalWidget());
            if(!dlg) qFatal("missing scope");
            capture(dlg,mode+"Scope");
            dlg->reject();
        });
        sf::chooseScope(&win,{});
    }
    return 0;
}
