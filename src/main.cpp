#include "desktop/instance.h"
#include "desktop/resident.h"
#include "ui/application.h"
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QTranslator>
#include <cstdio>

namespace {
// Some offline installations lack the optional Qt language pack. Keep the
// standard edit menu (including its native actions and keyboard shortcuts).
class EditTranslations final : public QTranslator {
  public:
    bool isEmpty() const override { return false; }
    QString translate(const char *context, const char *source, const char *, int) const override {
        if (qstrcmp(context, "QLineEdit") && qstrcmp(context, "QWidgetTextControl") && qstrcmp(context, "QTextEdit"))
            return {};
        static const QHash<QString, QString> labels{
            {"&Undo", "撤销"}, {"&Redo", "重做"}, {"Cu&t", "剪切"}, {"&Copy", "复制"},
            {"&Paste", "粘贴"}, {"Delete", "删除"}, {"Select All", "全选"}};
        return labels.value(QLatin1String(source));
    }
};
} // namespace

int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    sf::WidgetApplication app(argc, argv);
    app.setApplicationName("slothfind");
    app.setApplicationDisplayName("SlothFind · 树懒查找");
    app.setDesktopFileName("slothfind");
    app.setApplicationVersion(SLOTHFIND_VERSION);
    QCommandLineParser p;
    p.setApplicationDescription("SlothFind 树懒查找 · UOS 20 试用版");
    p.addVersionOption();
    p.addHelpOption();
    p.addOption({{"r", "root"}, "本次查找的本地目录", "directory"});
    p.addOption({"exclude", "本次额外排除的目录，可重复。保留已保存的排除项", "directory"});
    p.addOption({"show", "显示查找窗口并聚焦搜索框"});
    p.addOption({"toggle", "切换查找窗口的可见状态"});
    p.addOption({"background", "在后台启动，等待快捷键或启动器唤起"});
    p.process(app);
    auto path = [](const QString &s) { return QDir::cleanPath(QFileInfo(s).absoluteFilePath()); };
    if (int(p.isSet("show")) + int(p.isSet("toggle")) + int(p.isSet("background")) > 1 ||
        (p.isSet("root") && p.value("root").isEmpty()))
        p.showHelp(2);
    const QString mode = p.isSet("background") ? "background" : p.isSet("toggle") ? "toggle" : "show";
    const QString root = p.isSet("root") ? path(p.value("root")) : QString();
    QStringList excludes;
    for (const auto &v : p.values("exclude"))
        excludes.append(path(v));
    sf::Instance instance;
    const auto state = instance.start(mode, root, excludes);
    if (state == sf::Instance::State::Forwarded)
        return 0;
    if (state == sf::Instance::State::Failed) {
        std::fprintf(stderr, "%s\n", qPrintable(instance.error()));
        return 1;
    }
    QTranslator qt;
    EditTranslations fallback;
    if (qt.load("qtbase_zh_CN", QLibraryInfo::location(QLibraryInfo::TranslationsPath)))
        app.installTranslator(&qt);
    else
        app.installTranslator(&fallback);
    sf::Scope scope{QFile::encodeName(root), {}};
    for (const auto &v : excludes)
        scope.excludes.append(QFile::encodeName(v));
    sf::MainWindow window(scope);
    sf::Resident resident(window);
    QObject::connect(&instance, &sf::Instance::requested, &resident, &sf::Resident::launch);
    if (mode != "background")
        window.presentSearch();
    return app.exec();
}
