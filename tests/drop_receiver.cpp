#include <QApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QLabel>
#include <QMimeData>
#include <QSaveFile>
#include <QUrl>

class Receiver final : public QLabel {
  public:
    explicit Receiver(const QString &output) : QLabel("Drop a file here"), output_(output) {
        setAcceptDrops(true);
        setWindowTitle("SlothFind transfer fixture");
        resize(280, 160);
    }

  protected:
    void dragEnterEvent(QDragEnterEvent *e) override {
        if (e->mimeData()->hasUrls() && e->proposedAction() == Qt::CopyAction)
            e->acceptProposedAction();
    }
    void dropEvent(QDropEvent *e) override {
        QSaveFile out(output_);
        if (!out.open(QIODevice::WriteOnly) || e->proposedAction() != Qt::CopyAction)
            return;
        out.write(e->mimeData()->data("x-special/gnome-copied-files"));
        for (const auto &url : e->mimeData()->urls()) {
            out.write("\nuri=");
            out.write(url.toEncoded());
        }
        if (out.commit())
            e->acceptProposedAction();
    }

  private:
    QString output_;
};
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc != 2)
        return 2;
    Receiver receiver(QString::fromLocal8Bit(argv[1]));
    receiver.show();
    return app.exec();
}
