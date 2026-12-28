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
    
    edit->setText("报告");
    for(int j=0; j<150 && view->model()->rowCount()!=names.size();++j) QTest::qWait(20);
    if (view->model()->rowCount()!=names.size()) qFatal("incomplete");
    view->selectRow(5);
    view->setFocus();
    QTest::qWait(100);
    for (int s : {16,20,24,32,48,128}) {
        QString file = s==128?"slothfind.png":QString("slothfind-%1.png").arg(s);
        QImage source("assets/"+file), resource(":/"+file);
        if (source.isNull() || source.size()!=QSize(s,s) || source!=resource ||
            !win.windowIcon().availableSizes().contains(QSize(s,s)) ||
            source.pixelColor(0,0).alpha()!=0 || source.pixelColor(s/2,s/2).alpha()!=255)
            qFatal("bad icon or resource");
    }
    auto brand=win.findChild<QLabel *>("brandIcon");
    if(!brand || !brand->pixmap() || brand->pixmap()->isNull()) qFatal("no brand");
    qInfo() << "Verified icon set" << mode << "brand size" << brand->pixmap()->size() << "DPR" << brand->pixmap()->devicePixelRatio();
    if(mode=="light"||mode=="dark") capture(&win,mode);
    capture(win.menuWidget(),mode+"Menu");
    if(mode=="light"||mode=="dark"){
        QTimer::singleShot(150,[&]{
            auto *d=qobject_cast<QDialog *>(app.activeModalWidget());
            if(!d) qFatal("missing about");
            capture(d,mode+"About");
            d->reject();
        });
        sf::aboutDialog(&win);
    }
    return 0;
}
