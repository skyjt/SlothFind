#include "bench-manifest.h"
#include "bench-window.h"
#include "ui/mainwindow.h"
#include "ui/resultmodel.h"
#include <QDesktopServices>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QTableView>
#include <QTimer>
#include <QtTest/QTest>
#include <chrono>
#include <cstdio>

namespace {
void require(bool ok, const char *check) {
    if (!ok)
        qFatal("Failed: %s", check);
}
double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}
int main(int argc, char **argv) {
    sfbench::FrameApplication app(argc, argv);
    const bool directoriesOnly = argc == 3 && QByteArray(argv[2]) == "--directories-only";
    if (!directoriesOnly && argc != 5) {
        std::fprintf(stderr, "Usage: slothfind-watch-bench ROOT OUTPUT_DIRECTORY PRODUCER SECONDS\n       slothfind-watch-bench ROOT --directories-only\n");
        return 2;
    }
    const QDir root(QString::fromLocal8Bit(argv[1]));
    const QString stable = root.filePath("财务/年度报告.txt");
    sf::MainWindow window({QFile::encodeName(root.path()), {}});
    window.presentSearch();
    auto *table = window.findChild<QTableView *>("resultView");
    auto *model = static_cast<sf::ResultModel *>(table->model());
    auto *edit = window.findChild<QLineEdit *>("searchEdit");
    auto *header = table->horizontalHeader();
    edit->setText("年度报告.txt");
    auto pathRow = [&](const QString &path) {
        for (int i = 0; i < model->rowCount(); ++i)
            if (model->index(i, 0).data(Qt::ToolTipRole).toString() == path)
                return i;
        return -1;
    };
    const auto steady = [&] {
        return window.coverageStatus() == "实时监听" && model->withheld().isEmpty() &&
               model->shows(window.snapshot());
    };
    require(sfbench::waitFor([&] { return steady() && model->rowCount() == 2; }, 180000), "initial results");
    if (!directoriesOnly)
        require(window.snapshot()->entries.size() == 1000000, "one million entries");
    const auto project = QFile::encodeName(root.filePath("项目资料"));
    int branchEntries = 0;
    for (const auto &entry : window.snapshot()->entries)
        if (sf::within(entry.path(), project))
            ++branchEntries;
    require(branchEntries == 100000, "100,000 entries in moving directory");
    QDesktopServices::setUrlHandler("file", &app, "recordOpen");
    table->selectRow(pathRow(stable));
    const int before = header->sectionSize(0);
    const QPoint divider(before - 1, header->height() / 2), end(316, divider.y());
    auto *surface = header->viewport();
    QTest::mousePress(surface, Qt::LeftButton, {}, divider);
    QMouseEvent drag(QEvent::MouseMove, end, surface->mapToGlobal(end), Qt::NoButton, Qt::LeftButton, {});
    QApplication::sendEvent(surface, &drag);
    QTest::mouseRelease(surface, Qt::LeftButton, {}, end);
    require(header->sectionSize(0) == 317, "manual column drag");
    const auto source = root.filePath("项目资料"), renamed = root.filePath("归档项目");
    const auto outside = QFileInfo(root.path()).dir().filePath("移出范围的项目");
    for (const auto &move : {qMakePair(source, renamed), qMakePair(renamed, outside)}) {
        const QString old = move.first + "/年度报告.txt";
        const auto branch = QFile::encodeName(move.first);
        bool revoked = false;
        double withdrawn = 0, start = now();
        const auto observe = QObject::connect(&window, &sf::MainWindow::snapshotChanged, [&] {
            if (revoked || !model->withheld().contains(branch))
                return;
            revoked = true;
            withdrawn = now();
            require(pathRow(old) < 0, "old name and tooltip immediately inaccessible");
            const int keep = pathRow(stable);
            require(keep >= 0 && table->selectionModel()->isRowSelected(keep, {}), "unrelated selection");
            require(header->sectionSize(0) == 317, "manual width");
            QTest::keyClick(table, Qt::Key_Return);
        });
        app.opened.clear();
        require(QDir().rename(move.first, move.second), "rename directory");
        if (!sfbench::waitFor([&] { return !app.opened.isEmpty(); }, 7000))
            qFatal("Open failed: revoked=%d state=%s feedback=%s",int(revoked),qPrintable(window.coverageStatus()),qPrintable(window.findChild<QLabel *>("feedback")->text()));
        const double opened = now();
        require(revoked && app.opened.first().toLocalFile() == stable, "opened unrelated file");
        require(model->withheld().contains(branch) && model->shows(window.snapshot()),
                "open completed before local reconciliation");
        const bool included = move.second == renamed;
        require(sfbench::waitFor([&] {
            return steady() && model->rowCount()==(included ? 2 : 1) &&
                   (!included || pathRow(renamed+"/年度报告.txt")>=0) && pathRow(old)<0;
        }, 30000), "rename converged");
        require(table->selectionModel()->isRowSelected(pathRow(stable), {}) && header->sectionSize(0)==317,
                "selection and width after reconciliation");
        QObject::disconnect(observe);
        std::printf("directory %s withdraw_ms=%.2f open_ms=%.2f converge_ms=%.2f entries=100000 selection=1 width=317\n",
                    included ? "rename" : "move_out", (withdrawn-start)*1000, (opened-start)*1000, (now()-start)*1000);
        std::fflush(stdout);
    }
    require(QDir().rename(outside, source), "restore test subtree");
    require(sfbench::waitFor([&] { return steady() && model->rowCount()==2; }, 30000), "moved in");
    if (directoriesOnly)
        return 0;
    const QDir out(QString::fromLocal8Bit(argv[2]));
    const QString script = QString::fromLocal8Bit(argv[3]), duration = QString::fromLatin1(argv[4]);
    const auto extractDir = root.filePath("dev10-extracted");
    require(QDir().mkdir(extractDir), "create extraction destination");
    require(sfbench::waitFor([&] { return steady() && window.snapshot()->directories.contains(QFile::encodeName(extractDir)); }, 30000),
            "watch extraction destination before writing");
    bool overflowVerifying = false;
    const auto overflow = QObject::connect(&window, &sf::MainWindow::snapshotChanged, [&] {
        if (window.scanning() && window.coverageStatus()=="校验中")
            overflowVerifying = true;
    });
    // Hold delivery to this test window while a separate process really extracts the archive.
    // The existing inotify watches and ordinary filesystem are both live during extraction.
    require(QProcess::execute("python3", {script, "extract", root.path(), out.path()}) == 0, "extract 10k");
    require(sfbench::waitFor([&] { return overflowVerifying; }, 30000), "overflow shown as verifying");
    require(sfbench::waitFor([&] {
        return steady() && window.snapshot()->entries.size() == 1010001;
    }, 30000), "extracted tree converged");
    QObject::disconnect(overflow);
    edit->setText("slothfind-final-marker");
    QProcess writer;
    writer.setProcessChannelMode(QProcess::ForwardedChannels);
    writer.start("python3", {script, "churn", root.path(), out.path(), duration});
    require(writer.waitForStarted(), "start churn");
    require(sfbench::waitFor([&] { return writer.state()==QProcess::NotRunning; },
                             (duration.toInt()+90)*1000), "finish churn");
    require(writer.exitCode()==0 && writer.exitStatus()==QProcess::NormalExit, "producer success");
    QFile finish(out.filePath("stop-time"));
    require(finish.open(QIODevice::ReadOnly), "stop timestamp");
    const double stopped = finish.readAll().trimmed().toDouble();
    require(sfbench::waitFor([&] { return steady() && model->rowCount()==1 &&
        model->index(0,0).data().toString()=="slothfind-final-marker"; }, 30000), "final marker");
    const double markerMs=(now()-stopped)*1000;
    edit->setText("*");
    require(sfbench::waitFor([&] { return steady() && model->rowCount()==window.snapshot()->entries.size() &&
        model->rowCount()==1010001; }, 30000), "model enumerates all final entries");
    const double allMs=(now()-stopped)*1000;
    std::printf("overflow_verifying=1 marker_ms=%.2f all_rows_ms=%.2f rows=%d\n",markerMs,allMs,model->rowCount());
    std::fflush(stdout);
    require(allMs <= 30000, "convergence deadline");
    QFile manifest(out.filePath("gui.tsv"));
    require(manifest.open(QIODevice::WriteOnly), "open manifest");
    const auto snapshot=model->snapshot();
    for (int id : model->rows())
        require(sfbench::writeEntry(manifest,snapshot->entries[id]), "write actual model row");
    require(manifest.flush(), "flush manifest");
}
