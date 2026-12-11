#include "ui/mainwindow.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QTableView>
#include <QThread>
#include <algorithm>
#include <cstdio>
#include <numeric>
#include <random>

namespace {
struct Term {
    QString text;
    int hits;
    QByteArray hash;
};

class FrameApplication : public QApplication {
  public:
    using QApplication::QApplication;
    QObject *window = nullptr, *surface = nullptr;
    std::function<void()> frameComplete;
    bool painted = false;
    bool notify(QObject *receiver, QEvent *event) override {
        const auto type = event->type();
        const bool flush = frameComplete && receiver == window && type == QEvent::UpdateRequest;
        if (flush)
            painted = false;
        const bool result = QApplication::notify(receiver, event);
        if (frameComplete && receiver == surface && type == QEvent::Paint)
            painted = true;
        // Qt's raster backing store has returned from drawing the viewport (or the zero-hit label).
        if (flush && painted && frameComplete)
            frameComplete();
        return result;
    }
};

bool waitFor(const std::function<bool()> &done, int ms) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        if (!done())
            QThread::usleep(250);
    }
    return done();
}

bool orderedPaths(const sf::Catalog &view, const QByteArray &base, const QByteArray &hash) {
    QCryptographicHash sum(QCryptographicHash::Sha256);
    const auto prefix = base + '/';
    for (const auto &entry : view.entries) {
        const auto path = entry.path();
        if (!path.startsWith(prefix))
            return false;
        sum.addData(path.constData() + prefix.size(), path.size() - prefix.size());
        sum.addData("\0", 1);
    }
    return sum.result().toHex() == hash;
}

class Desktop {
  public:
    Desktop(FrameApplication &app, const QByteArray &root) : app_(app), window_({root, {}}) {
        table_ = window_.findChild<QTableView *>("resultView");
        model_ = static_cast<sf::ResultModel *>(table_->model());
        edit_ = window_.findChild<QLineEdit *>("searchEdit");
        count_ = window_.findChild<QLabel *>("resultCount");
        emptyTitle_ = window_.findChild<QLabel *>("stateTitle");
        window_.presentSearch();
        app_.window = &window_;
    }
    sf::Snapshot ready(int entries) {
        if (waitFor([&] { return window_.coverageStatus() == "实时监听" &&
                                count_->text() == QString("%1 项结果").arg(entries); }, 180000))
            return window_.snapshot();
        return {};
    }
    qint64 sample(const Term &term, QVector<int> &rows) {
        edit_->selectAll();
        QInputMethodEvent commit;
        commit.setCommitString(term.text);
        const QString label = QString("%1 项结果").arg(term.hits);
        qint64 elapsed = -1;
        QElapsedTimer timer;
        app_.surface = term.hits ? table_->viewport() : static_cast<QWidget *>(emptyTitle_);
        app_.frameComplete = [&] {
            if (elapsed < 0 && edit_->text() == term.text && count_->text() == label &&
                model_->shows(window_.snapshot())) {
                elapsed = timer.nsecsElapsed();
                rows = model_->rows();
            }
        };
        timer.start();
        QApplication::sendEvent(edit_, &commit);
        waitFor([&] { return elapsed >= 0; }, 5000);
        app_.frameComplete = {};
        return elapsed;
    }
  private:
    FrameApplication &app_;
    sf::MainWindow window_;
    QTableView *table_;
    sf::ResultModel *model_;
    QLineEdit *edit_;
    QLabel *count_, *emptyTitle_;
};

bool correctRows(const QVector<int> &rows, const Term &term) {
    // Both the fixture and the supported amd64 target use little-endian 32-bit row ranks.
    static_assert(sizeof(int) == 4 && Q_BYTE_ORDER == Q_LITTLE_ENDIAN, "unexpected benchmark ABI");
    QCryptographicHash sum(QCryptographicHash::Sha256);
    sum.addData(reinterpret_cast<const char *>(rows.constData()), rows.size() * int(sizeof(int)));
    return rows.size() == term.hits && sum.result().toHex() == term.hash;
}
} // namespace

int main(int argc, char **argv) {
    FrameApplication app(argc, argv);
    const auto args = app.arguments();
    const bool gui = args.value(1) == "desktop";
    const int rounds = args.size() == 5 ? args.at(4).toInt() : 5;
    if (args.size() < 4 || args.size() > 5 || (!gui && args.value(1) != "engine") ||
        (gui && app.platformName() != "xcb") || rounds < 1 || rounds > 5) {
        std::fprintf(stderr, "Usage: slothfind-frame-bench engine|desktop ABSOLUTE_ROOT MANIFEST [ROUNDS 1..5]\n");
        return 2;
    }
    const auto root = QFile::encodeName(QFileInfo(args[2]).canonicalFilePath());
    QFile file(args[3]);
    if (root.isEmpty() || !file.open(QIODevice::ReadOnly))
        return 2;
    const auto manifest = QJsonDocument::fromJson(file.readAll()).object();
    QVector<Term> terms;
    for (const auto &value : manifest["queries"].toArray()) {
        const auto term = value.toObject();
        terms.append({term["text"].toString(), term["hits"].toInt(), term["sha256"].toString().toLatin1()});
    }
    const int expected = manifest["entries"].toInt();
    if (terms.size() != 1000 || expected <= 0)
        return 2;
    std::unique_ptr<Desktop> desktop;
    sf::Snapshot data;
    if (gui) {
        desktop = std::make_unique<Desktop>(app, root);
        data = desktop->ready(expected);
    } else
        data = sf::scan({root, {}});
    if (!data || data->entries.size() != expected ||
        !orderedPaths(*data, root, manifest["paths_sha256"].toString().toLatin1())) {
        std::fprintf(stderr, "Ordered relative paths differ from reference or index is incomplete\n");
        return 1;
    }
    QVector<int> order(terms.size());
    std::iota(order.begin(), order.end(), 0);
    std::mt19937 rng(manifest["seed"].toInt());
    int previous = -1;
    for (int round = 1; round <= rounds; ++round) {
        for (int warm : {1, 0}) {
            std::shuffle(order.begin(), order.end(), rng);
            if (order.first() == previous)
                std::swap(order[0], order[1]);
            for (int index : order.mid(0, warm ? 100 : order.size())) {
                previous = index;
                const auto &term = terms.at(index);
                QVector<int> rows;
                qint64 ns;
                if (gui) {
                    ns = desktop->sample(term, rows);
                } else {
                    sf::Search query;
                    query.text = term.text;
                    QElapsedTimer timer;
                    timer.start();
                    auto result = sf::search(*data, query);
                    ns = timer.nsecsElapsed();
                    if (result.cancelled || !result.error.isEmpty())
                        return 1;
                    rows.swap(result.rows);
                }
                const bool valid = ns >= 0 && correctRows(rows, term);
                if (!warm || !valid)
                    std::printf("{\"mode\":\"%s\",\"round\":%d,\"query\":%d,\"hits\":%d,"
                                "\"us\":%lld,\"ok\":%s}\n", gui ? "desktop" : "engine",
                                round, index, rows.size(), ns < 0 ? -1LL : ns / 1000, valid ? "true" : "false");
                if (!valid) {
                    std::fprintf(stderr, "Wrong rows or timeout: %s expected=%d actual=%d elapsed_ns=%lld\n",
                                 qPrintable(term.text), term.hits, rows.size(), ns);
                    return 1;
                }
            }
            std::fflush(stdout);
        }
    }
}
