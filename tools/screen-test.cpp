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
    auto pixels = name.endsWith("Example") ? window->grab(QRect(0,0,window->width(),156)) : window->grab();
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
    const bool sample = app.arguments().size()==3;
    const QString root = home.filePath(sample ? "样本" : "文档");
    home.mkpath("Documents");
    const QStringList names = {
        "项目/2026 年度报告.pdf","财务部/2026 年度报告.xlsx","档案室/培训报告.zip",
        "研发部/第三季度/季度报告.txt","财务部/第三季度/季度报告.txt",
        "财务部/第三季度/季度报告（项目进度与财务收支明细）终稿.xlsx",
        "设计/报告封面.png","财务部/报告明细.xlsx","行政部/工作总结/报告模板.docx",
        "研发部/测试报告.txt","档案室/评审报告.pdf","项目/分析/调研报告.pdf",
        "项目/会议资料/进度报告.pptx","项目/周会/项目进展报告与会议记录.docx"};
    int i=0;
    if(!sample) for(auto name:names){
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
    win.resize(960, 459);
    win.presentSearch();
    win.activateWindow();
    auto *view=win.findChild<QTableView *>("resultView");
    auto *edit=win.findChild<QLineEdit *>("searchEdit");

    QCursor::setPos(40,8);
    QTest::qWait(500);
    auto search = [&](QString text, int expected) {
        edit->setText(text);
        for(int i=0;i<150 && view->model()->rowCount()!=expected;++i) QTest::qWait(20);
        if(view->model()->rowCount()!=expected) qFatal("wrong result count");
        auto *model=view->model();
        bool found=false;
        for(int i=0;i<expected;++i) {
            if(model->index(i,0).data().toString()=="季度报告.txt" && model->index(i,1).data().toString().contains("财务部")){
                view->selectRow(i);
                found=true;
                break;
            }
        }
        if (!found) qFatal("finance not found");
        view->setFocus();
        QTest::qWait(150);
    };
    if (sample) {
        search("季度 报告",3);
        search("季度 报告 !草稿",2);
        capture(&win,mode+"Example");
        search("path:财务部 报告",1);
        printf("Verified sample queries and selection\n");
    } else {
        capture(&win,mode+"Idle");
        search("报告",names.size());
        capture(&win,mode+"Main");
        QTimer::singleShot(180,[&]{
            auto *dlg=qobject_cast<QDialog *>(app.activeModalWidget());
            if(!dlg) qFatal("missing dialog");
            capture(dlg,mode+"About");
            dlg->reject();
        });
        sf::aboutDialog(&win);
        QTimer::singleShot(180,[&]{
            auto *dlg=qobject_cast<QDialog *>(app.activeModalWidget());
            if(!dlg) qFatal("missing scope");
            capture(dlg,mode+"Scope");
            dlg->reject();
        });
        sf::chooseScope(&win,{});
    }
    return 0;
}
