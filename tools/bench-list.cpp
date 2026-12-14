#include "bench-window.h"
#include "bench-pss.h"
#include "desktop/resident.h"
#include "ui/mainwindow.h"
#include <QBitArray>
#include <QClipboard>
#include <QDialog>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QScrollBar>
#include <QTableView>
#include <QTemporaryFile>
#include <QtTest/QTest>
#include <algorithm>
#include <cstdio>
#include <time.h>

namespace {
using namespace sfbench;

qint64 cpuMicros(clockid_t id) {
    timespec t{};
    if (::clock_gettime(id, &t))
        qFatal("Cannot read CPU clock");
    return t.tv_sec * qint64(1000000) + t.tv_nsec / 1000;
}

void record(QJsonObject row) {
    const auto line = QJsonDocument(row).toJson(QJsonDocument::Compact);
    std::printf("%s\n", line.constData());
    std::fflush(stdout);
}

// Measure how long a runnable GUI timer has to wait, including time in modal event loops.
class Heartbeat {
  public:
    Heartbeat() {
        timer_.setTimerType(Qt::PreciseTimer);
        QObject::connect(&timer_, &QTimer::timeout, [&] { tick(); });
    }
    void start() {
        maximum_ = 0;
        clock_.start();
        timer_.start(4);
    }
    qint64 finish() {
        tick();
        timer_.stop();
        return maximum_;
    }
  private:
    void tick() {
        maximum_ = qMax(maximum_, clock_.nsecsElapsed() / 1000);
        clock_.restart();
    }
    QElapsedTimer clock_;
    QTimer timer_;
    qint64 maximum_ = 0;
};

class ListBench {
  public:
    ListBench(FrameApplication &app, sf::MainWindow &win, QJsonObject manifest)
        : app_(app), win_(win), manifest_(std::move(manifest)),
          count_(win.findChild<QLabel *>("resultCount")), table_(win.findChild<QTableView *>("resultView")),
          header_(table_->horizontalHeader()), model_(*static_cast<sf::ResultModel *>(table_->model())),
          entries_(manifest_["entries"].toInt()), readyText_(QString("%1 项结果").arg(entries_)) {
        app_.window = &win_;
        app_.surface = table_->viewport();
    }

    bool ready(const QByteArray &root) {
        win_.presentSearch();
        win_.findChild<QLineEdit *>("searchEdit")->setText("*");
        return waitFor([&] { return win_.coverageStatus() == "实时监听" && count_->text() == readyText_; }, 180000)
            && model_.rowCount() == entries_ && model_.shows(win_.snapshot())
            && orderedPaths(*win_.snapshot(), root, manifest_["paths_sha256"].toString().toLatin1());
    }

    bool sort(int column, bool desc, const QString &stage, int round) {
        static const QStringList columns = {"name", "parent", "size", "modified"};
        const auto order = columns.at(column) + (desc ? "-desc" : "-asc");
        const auto expected = manifest_["list_orders"].toObject().value(order).toString().toLatin1();
        QElapsedTimer elapsed;
        qint64 us = -1;
        app_.frameComplete = [&] {
            if (us < 0 && count_->text().startsWith(readyText_) && header_->sortIndicatorSection() == column &&
                header_->sortIndicatorOrder() == (desc ? Qt::DescendingOrder : Qt::AscendingOrder))
                us = elapsed.nsecsElapsed() / 1000;
        };
        heartbeat_.start();
        elapsed.start();
        if (stage == "burst") {
            click(1);
            click(2);
        }
        click(column);
        const bool painted = waitFor([&] { return us >= 0; }, 30000);
        const auto gap = heartbeat_.finish();
        app_.frameComplete = {};
        const auto &rows = model_.rows();
        static_assert(Q_BYTE_ORDER == Q_LITTLE_ENDIAN && sizeof(int) == 4, "amd64 result ranks");
        const auto bytes = QByteArray::fromRawData(reinterpret_cast<const char *>(rows.constData()),
                                                  rows.size() * int(sizeof(int)));
        const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
        const bool ok = painted && rows.size() == entries_ && hash == expected;
        record({{"event","sort"},{"round",round},{"stage",stage},{"order",order},{"us",us},
                {"gui_gap_us",gap},{"sha256",QString::fromLatin1(hash)},{"ok",ok}});
        return ok;
    }

    bool liveSelection(const QString &root) {
        table_->setFocus();
        QTest::keyClick(table_, Qt::Key_A, Qt::ControlModifier);
        const auto selectedText = QString(" · 已选 %1 项").arg(entries_);
        if (!sort(2, true, "selected", 0) || count_->text() != readyText_ + selectedText) {
            std::fprintf(stderr, "Selection after sort: %s\n", qPrintable(count_->text()));
            return false;
        }
        // The test root itself is excluded from the index. Adding a child there leaves the
        // independent directory mtime oracle intact after the temporary file is removed.
        QTemporaryFile file(root + "/SlothFind-dev9-XXXXXX.txt");
        QElapsedTimer clock;
        heartbeat_.start();
        clock.start();
        if (!file.open() || file.fileName().isEmpty() || file.write("live") != 4 || !file.flush())
            return false;
        file.close();
        if (!waitFor([&] { return count_->text() == QString("%1 项结果").arg(entries_+1) + selectedText; }, 10000)) {
            std::fprintf(stderr, "Selection after create: %s\n", qPrintable(count_->text()));
            return false;
        }
        const auto createUs = clock.nsecsElapsed()/1000;
        const auto createGap = heartbeat_.finish();
        // The only unselected item must be this new child, whichever row its size sorted into.
        const auto ranges = table_->selectionModel()->selection();
        QBitArray covered(entries_+1);
        for (const auto &r : ranges)
            covered.fill(true, r.top(), r.bottom()+1);
        int missing = 0;
        while (missing < covered.size() && covered.testBit(missing))
            ++missing;
        const bool rightFile = missing < covered.size() && covered.count(false) == 1 &&
            model_.snapshot()->entries[model_.entryIndex(missing)].path() == QFile::encodeName(file.fileName());
        heartbeat_.start();
        clock.restart();
        if (!file.remove() || !waitFor([&] { return count_->text() == readyText_ + selectedText; }, 10000))
            return false;
        const auto removeUs = clock.nsecsElapsed()/1000;
        const auto removeGap = heartbeat_.finish();
        record({{"event","live_selection"},{"items",entries_},{"create_us",createUs},{"remove_us",removeUs},
                {"gui_gap_us",qMax(createGap,removeGap)},{"ok",rightFile}});
        table_->clearSelection();
        return rightFile;
    }

    bool cancelAll(int round) {
        auto *clip = QApplication::clipboard();
        clip->setText("保留已有剪贴板");
        table_->setFocus();
        QElapsedTimer clock;
        heartbeat_.start();
        clock.start();
        QTest::keyClick(table_, Qt::Key_A, Qt::ControlModifier);
        const auto selectUs = clock.nsecsElapsed() / 1000;
        const auto expected = QString("已选 %1 项").arg(entries_);
        qint64 shown = -1;
        QTimer close;
        close.setTimerType(Qt::PreciseTimer);
        QObject::connect(&close, &QTimer::timeout, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (dialog && clock.elapsed() > 10000) {
                close.stop();
                dialog->reject();
                return;
            }
            if (dialog && dialog->isVisible() && dialog->windowTitle().contains(QString::number(entries_))) {
                shown = clock.nsecsElapsed() / 1000;
                close.stop();
                QTest::keyClick(dialog, Qt::Key_Escape);
            }
        });
        close.start(1);
        clock.restart();
        QTest::keyClick(table_, Qt::Key_C, Qt::ControlModifier);
        const auto returned = clock.nsecsElapsed() / 1000;
        const auto gap = heartbeat_.finish();
        const bool ok = shown >= 0 && clip->text() == "保留已有剪贴板" && count_->text().contains(expected)
                        && !QApplication::activeModalWidget();
        record({{"event","cancel"},{"round",round},{"items",entries_},{"select_us",selectUs},{"dialog_us",shown},
                {"returned_us",returned},{"gui_gap_us",gap},{"ok",ok}});
        table_->clearSelection();
        return ok;
    }

    bool scroll(int seconds) {
        QElapsedTimer clock;
        QVector<qint64> frames;
        int last = -1;
        auto *bar = table_->verticalScrollBar();
        table_->scrollToTop();
        QCoreApplication::processEvents();
        app_.frameComplete = [&] {
            if (bar->value() != last) {
                frames.append(clock.nsecsElapsed() / 1000);
                last = bar->value();
            }
        };
        heartbeat_.start();
        clock.start();
        const auto cpuStart = cpuMicros(CLOCK_THREAD_CPUTIME_ID);
        int tick = -1;
        while (clock.elapsed() < seconds * 1000) {
            const auto due = int(clock.nsecsElapsed() * 60 / 1000000000);
            if (tick != due) {
                tick = due;
                bar->setValue(1 + (qint64(tick) * 19) % qMax(1, bar->maximum()));
            }
            QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
            QThread::usleep(200);
        }
        const auto cpuTime = cpuMicros(CLOCK_THREAD_CPUTIME_ID) - cpuStart;
        const auto gap = heartbeat_.finish();
        app_.frameComplete = {};
        QJsonArray intervals;
        QVector<qint64> sorted;
        for (int i = 1; i < frames.size(); ++i) {
            const auto interval = frames[i] - frames[i-1];
            intervals.append(interval);
            sorted.append(interval);
        }
        if (sorted.isEmpty())
            return false;
        std::sort(sorted.begin(), sorted.end());
        const auto p95 = sorted.at((95 * sorted.size() + 99) / 100 - 1);
        table_->scrollToBottom();
        const bool end = waitFor([&] {
            return table_->visualRect(model_.index(entries_-1, 0)).intersects(table_->viewport()->rect());
        }, 5000);
        record({{"event","scroll"},{"seconds",seconds},{"frames",frames.size()},{"gui_cpu_us",cpuTime},{"p95_us",p95},
                {"max_us",sorted.last()},{"over_50ms",int(sorted.end()-std::upper_bound(sorted.begin(),sorted.end(),50000))},
                {"gui_gap_us",gap},{"intervals_us",intervals},{"last_row_visible",end}});
        return end;
    }
  private:
    void click(int column) {
        QTest::mouseClick(header_->viewport(), Qt::LeftButton, {},
                          QPoint(header_->sectionViewportPosition(column) + 8, header_->height()/2), 0);
    }
    FrameApplication &app_;
    sf::MainWindow &win_;
    const QJsonObject manifest_;
    QLabel *count_;
    QTableView *table_;
    QHeaderView *header_;
    sf::ResultModel &model_;
    int entries_;
    const QString readyText_;
    Heartbeat heartbeat_;
};
} // namespace

int main(int argc, char **argv) {
    sfbench::FrameApplication app(argc, argv);
    auto args = app.arguments();
    const bool live = args.removeOne("--live-selection");
    const bool measureMemory = args.removeOne("--idle");
    const int rounds = args.value(3).toInt(), seconds = args.value(4).toInt();
    if (args.size()!=5 || app.platformName()!="xcb" || rounds < 1 || rounds > 100 || seconds < 1 || seconds > 60) {
        std::fprintf(stderr,"Usage: slothfind-list-bench ROOT MANIFEST ROUNDS(1..100) SCROLL_SECONDS(1..60) [--live-selection] [--idle]\n");
        return 2;
    }
    const auto root = QFile::encodeName(QFileInfo(args[1]).canonicalFilePath());
    QFile file(args[2]);
    if (root.isEmpty() || !file.open(QIODevice::ReadOnly))
        return 2;
    auto manifest = QJsonDocument::fromJson(file.readAll()).object();
    if (manifest["list_orders"].toObject().size() != 8 || manifest["entries"].toInt() <= 0)
        return 2;
    sf::MainWindow window({root, {}});
    std::unique_ptr<sf::Resident> resident;
    if (measureMemory)
        resident = std::make_unique<sf::Resident>(window);
    ListBench bench(app, window, manifest);
    if (!bench.ready(root))
        return 1;
    for (int round = 1; round <= rounds; ++round) {
        for (int column : {1, 2, 3, 0}) {
            const bool desc = column >= 2;
            if (!bench.sort(column,desc,"first",round) || !bench.sort(column,!desc,"reverse",round) ||
                !bench.sort(column,desc,"repeat",round))
                return 1;
        }
        if (!bench.sort(3,true,"burst",round))
            return 1;
    }
    for (int round = 1; round <= rounds; ++round)
        if (!bench.cancelAll(round))
            return 1;
    if ((live && !bench.liveSelection(args[1])) || !bench.scroll(seconds))
        return 1;
    if (measureMemory) {
        const auto start = cpuMicros(CLOCK_PROCESS_CPUTIME_ID);
        const auto shown = sfbench::idlePssKiB(60);
        const auto visibleCpu = cpuMicros(CLOCK_PROCESS_CPUTIME_ID) - start;
        window.hide();
        const auto hiddenStart = cpuMicros(CLOCK_PROCESS_CPUTIME_ID);
        const auto hidden = sfbench::idlePssKiB(60);
        const auto hiddenCpu = cpuMicros(CLOCK_PROCESS_CPUTIME_ID) - hiddenStart;
        record({{"event","pss"},{"seconds_each",60},{"visible_kib",shown},{"resident_kib",hidden},
                {"visible_cpu_us",visibleCpu},{"resident_cpu_us",hiddenCpu}});
    }
    return 0;
}
