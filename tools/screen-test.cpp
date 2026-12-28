#include "ui/application.h"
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
    const bool bench = mode=="bench";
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
    if (!bench) capture(&win, "idle");
    edit->setText("报告");
    for(int j=0; j<150 && view->model()->rowCount()!=names.size();++j) QTest::qWait(20);
    if (view->model()->rowCount()!=names.size()) qFatal("incomplete");
    view->selectRow(5);
    view->setFocus();
    QTest::qWait(100);
    qInfo() << "DENSITY" << mode << view->viewport()->mapTo(&win,{}) << view->rowHeight(0)
            << view->viewport()->height() << "rows" << view->viewport()->height()/view->rowHeight(0)
            << "search" << win.findChild<QFrame *>("searchFrame")->geometry() << "window" << win.size();
    if (bench) {
        QImage im(view->size(),QImage::Format_ARGB32_Premultiplied);
        QElapsedTimer timer;
        for(int trial=0; trial<6; ++trial){
            timer.start();
            for(int j=0; j<180; ++j) view->render(&im);
            qInfo() << "PAINT_US" << trial << timer.nsecsElapsed()/180000;
        }
        rusage rss{};
        getrusage(RUSAGE_SELF,&rss);
        qInfo() << "RSS_KIB" << rss.ru_maxrss;
        return 0;
    }
    capture(&win,"list");
    edit->setFocus();
    win.findChild<QToolButton *>("pathButton")->click();
    capture(&win,"focus");
    edit->setText("不存在的样本");
    capture(&win,"miss");
    if(mode=="light"){
        auto menu=win.findChild<QMenuBar *>()->actions().first()->menu();
        menu->popup(win.mapToGlobal(QPoint(0,40)));
        capture(menu,"menu");
        menu->hide();
    }
    sf::OptionsDialog dlg({}, scope, win.snapshot(), QKeySequence("Meta+Space"), false, {}, sf::OptionsDialog::SearchPage,&win);
    if (small) dlg.resize(488,328);
    dlg.show();
    auto *nav=dlg.findChild<QListWidget *>("optionsNav");
    for (int i=0;i<4;++i) {
        nav->setCurrentRow(i);
        capture(&dlg,QString("opt%1").arg(i));
    }
    dlg.reject();
    QTimer::singleShot(100, [&] {
        auto *d=qobject_cast<QDialog *>(app.activeModalWidget());
        if(!d) qFatal("missing");
        if(small) d->resize(488,328);
        capture(d,"scope");
        d->findChild<QLineEdit *>("rootPath")->setText("/not-found");
        d->findChild<QPushButton *>("addRoot")->click();
        capture(d,"scopeError");
        d->reject();
    });
    sf::chooseScope(&win, {});
    return 0;
}
