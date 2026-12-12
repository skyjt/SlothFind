#pragma once
#include "core/catalog.h"
#include "ui/application.h"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEvent>
#include <QThread>
#include <QUrl>

namespace sfbench {
class FrameApplication : public sf::WidgetApplication {
    Q_OBJECT
  public slots:
    void recordOpen(const QUrl &url) { opened.append(url); }

  public:
    QList<QUrl> opened;
    using sf::WidgetApplication::WidgetApplication;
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

inline bool waitFor(const std::function<bool()> &done, int ms) {
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        if (!done())
            QThread::usleep(250);
    }
    return done();
}

inline bool orderedPaths(const sf::Catalog &view, const QByteArray &base, const QByteArray &hash) {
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

} // namespace sfbench
