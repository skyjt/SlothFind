#pragma once
#include <QDBusConnection>
#include <QLocalServer>
#include <QLockFile>
#include <QStringList>
#include <memory>

namespace sf {
class Instance : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.slothfind.Instance1")
  public:
    enum class State { Owner, Forwarded, Failed };
    State start(const QString &mode, const QString &root, const QStringList &excludes);
    QString error() const {
        return error_;
    }
  public slots:
    bool Request(const QByteArray &payload);
  signals:
    void requested(const QString &mode, const QString &root, const QStringList &excludes);

  private:
    void acceptSockets();
    std::unique_ptr<QLockFile> lock_; // The listener closes before the owner lock is released.
    QLocalServer server_;
    QString error_;
};
} // namespace sf
