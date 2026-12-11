#include "desktop/instance.h"
#include <QCryptographicHash>
#include <QDBusMessage>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <sys/stat.h>
#include <unistd.h>

namespace sf {
namespace {
const char objectPath[] = "/SlothFind";
constexpr int maxMessage = 256 * 1024;
QString sessionTag() {
    QByteArray display;
    if (qgetenv("XDG_SESSION_TYPE").toLower() != "x11")
        display = qgetenv("WAYLAND_DISPLAY");
    if (display.isEmpty()) {
        display = qgetenv("DISPLAY");
        const int screen = display.lastIndexOf('.');
        if (screen > display.lastIndexOf(':'))
            display.truncate(screen);
    }
    if (display.isEmpty())
        display = qgetenv("XDG_SESSION_ID") + '/' + QGuiApplication::platformName().toUtf8();
    return QString::fromLatin1(
        QCryptographicHash::hash(display, QCryptographicHash::Sha256).toHex().left(20));
}
bool privateDirectory(const QString &dir) {
    const QFileInfo info(dir);
    return !dir.isEmpty() && !info.isSymLink() && info.isDir() && info.ownerId() == ::geteuid() &&
           !(info.permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup |
                                   QFile::ReadOther | QFile::WriteOther | QFile::ExeOther));
}
enum class Delivery { Done, Unavailable, Unconfirmed };
Delivery sendBus(QDBusConnection &bus, const QString &service, const QByteArray &data) {
    if (!bus.isConnected())
        return Delivery::Unavailable;
    auto call =
        QDBusMessage::createMethodCall(service, objectPath, "org.slothfind.Instance1", "Request");
    call.setAutoStartService(false);
    call << data;
    const auto reply = bus.call(call, QDBus::Block, 2000);
    if (reply.type() == QDBusMessage::ReplyMessage && reply.arguments().value(0).toBool())
        return Delivery::Done;
    // A timed-out toggle might already have run. Never send it twice.
    if (reply.errorName() == "org.freedesktop.DBus.Error.NoReply" ||
        reply.errorName() == "org.freedesktop.DBus.Error.Timeout")
        return Delivery::Unconfirmed;
    return Delivery::Unavailable;
}
} // namespace
Instance::State Instance::start(const QString &mode, const QString &root, const QStringList &excludes) {
    auto dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (!privateDirectory(dir)) {
        dir = QDir(QDir::tempPath()).filePath(QStringLiteral("slothfind-runtime-%1").arg(::geteuid()));
        ::mkdir(QFile::encodeName(dir).constData(), 0700);
        if (!privateDirectory(dir)) {
            error_ = "无法使用本用户的桌面运行目录。";
            return State::Failed;
        }
    }
    const QByteArray data =
        QJsonDocument(QJsonObject{{"mode", mode},
                                  {"root", root},
                                  {"excludes", QJsonArray::fromStringList(excludes)}})
            .toJson(QJsonDocument::Compact);
    if (data.size() >= maxMessage) {
        error_ = "启动参数过长。";
        return State::Failed;
    }
    const auto tag = sessionTag();
    const auto service = "org.slothfind.SlothFind.s" + tag;
    const auto file = QDir(dir).filePath("slothfind-" + tag);
    lock_ = std::make_unique<QLockFile>(file + ".lock");
    lock_->setStaleLockTime(0);
    auto bus = QDBusConnection::sessionBus();
    if (lock_->tryLock(0)) {
        server_.setSocketOptions(QLocalServer::UserAccessOption);
        QLocalServer::removeServer(file);
        if (!server_.listen(file)) {
            error_ = server_.errorString();
            return State::Failed;
        }
        connect(&server_, &QLocalServer::newConnection, this, &Instance::acceptSockets);
        if (bus.isConnected() &&
            bus.registerObject(objectPath, this, QDBusConnection::ExportAllSlots) &&
            !bus.registerService(service)) {
            // Two launchers can inherit different runtime directories on the same desktop.
            const auto delivery = sendBus(bus, service, data);
            if (delivery == Delivery::Done)
                return State::Forwarded;
            if (delivery == Delivery::Unconfirmed) {
                error_ = "已有窗口暂时没有回应。";
                return State::Failed;
            }
        }
        return State::Owner;
    }
    if (lock_->error() != QLockFile::LockFailedError) {
        error_ = "无法锁定本用户的桌面运行目录。";
        return State::Failed;
    }
    const auto delivery = sendBus(bus, service, data);
    if (delivery == Delivery::Done)
        return State::Forwarded;
    if (delivery == Delivery::Unconfirmed) {
        error_ = "已有窗口暂时没有回应。";
        return State::Failed;
    }
    QElapsedTimer deadline;
    deadline.start();
    QLocalSocket peer;
    do {
        peer.connectToServer(file);
        if (peer.waitForConnected(150))
            break;
        peer.abort();
        QThread::msleep(25);
    } while (deadline.elapsed() < 1800);
    if (peer.state() == QLocalSocket::ConnectedState) {
        peer.write(data + '\n');
        peer.flush();
        if ((peer.bytesAvailable() || peer.waitForReadyRead(2000)) && peer.readAll().startsWith("OK"))
            return State::Forwarded;
    }
    error_ = "已有 SlothFind 实例，但未能唤起。";
    return State::Failed;
}
void Instance::acceptSockets() {
    while (auto *peer = server_.nextPendingConnection()) {
        peer->setReadBufferSize(maxMessage);
        connect(peer, &QLocalSocket::disconnected, peer, &QObject::deleteLater);
        auto receive = [this, peer] {
            if (peer->canReadLine()) {
                const bool ok = Request(peer->readLine(maxMessage));
                peer->write(ok ? "OK\n" : "ERR\n");
                peer->disconnectFromServer();
            } else if (peer->bytesAvailable() >= maxMessage)
                peer->abort();
        };
        connect(peer, &QLocalSocket::readyRead, peer, receive);
        QTimer::singleShot(3000, peer, [peer] { peer->abort(); });
        receive();
    }
}
bool Instance::Request(const QByteArray &data) {
    if (data.size() > maxMessage)
        return false;
    auto obj = QJsonDocument::fromJson(data).object();
    const auto mode = obj.value("mode").toString();
    const auto root = obj.value("root").toString();
    if ((mode != "show" && mode != "toggle" && mode != "background") ||
        (!root.isEmpty() && !QDir::isAbsolutePath(root)) || !obj.value("excludes").isArray())
        return false;
    QStringList excludes;
    for (const auto &v : obj.value("excludes").toArray()) {
        if (!v.isString() || !QDir::isAbsolutePath(v.toString()))
            return false;
        excludes.append(v.toString());
    }
    emit requested(mode, root, excludes);
    return true;
}
} // namespace sf
