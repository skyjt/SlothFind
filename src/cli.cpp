#include "core/query.h"
#include "core/scopeconfig.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <cstdio>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    app.setApplicationName("slothfind-cli");
    app.setApplicationVersion(SLOTHFIND_VERSION);
    QCommandLineParser p;
    p.setApplicationDescription(
        "SlothFind 本地目录快照查找。按回车输出的转义路径供阅读，--null 输出原始路径。");
    p.addHelpOption();
    p.addVersionOption();
    p.addOptions({{{"r", "root"}, "要枚举的本地目录", "directory"},
                  {"exclude", "本次额外排除的目录，可重复。保留已保存的排除项", "directory"},
                  {{"0", "null"}, "使用 NUL 分隔原始路径"},
                  {"type", "all/file/folder/document/image/audio/video/archive", "type", "all"},
                  {"sort", "name/path/size/modified", "field", "name"},
                  {"descending", "降序"},
                  {"case-sensitive", "区分大小写"},
                  {"match-path", "匹配完整路径"}});
    p.addPositionalArgument("query", "查找表达式", "[query ...]");
    p.process(app);
    auto path = [](const QString &s) {
        return QFile::encodeName(QDir::cleanPath(QFileInfo(s).absoluteFilePath()));
    };
    if (!p.isSet("root") || p.value("root").isEmpty()) {
        std::fputs("请用 --root 指定本地目录。\n", stderr);
        return 2;
    }
    sf::Scope scope{path(p.value("root")), {}};
    for (const auto &s : p.values("exclude"))
        scope.excludes.append(path(s));
    QSettings settings(QSettings::IniFormat, QSettings::UserScope, "slothfind", "slothfind");
    sf::applySavedExclusions(scope, settings);
    const QStringList types = {"all",   "file",  "folder", "document",
                               "image", "audio", "video",  "archive"},
                      sorts = {"name", "path", "size", "modified"};
    int type = types.indexOf(p.value("type")), sort = sorts.indexOf(p.value("sort"));
    if (type < 0 || sort < 0) {
        std::fputs("无效的类型或排序字段。\n", stderr);
        return 2;
    }
    sf::Search spec;
    spec.text = p.positionalArguments().join(' ');
    spec.type = sf::Type(type);
    spec.order = sf::Order(sort);
    spec.caseSensitive = p.isSet("case-sensitive");
    spec.matchPath = p.isSet("match-path");
    spec.descending = p.isSet("descending");
    const auto snap = sf::scan(scope);
    auto found = sf::search(*snap, spec);
    if (!found.error.isEmpty()) {
        std::fprintf(stderr, "%s\n", qPrintable(sf::errorMessage(found)));
        return 2;
    }
    const bool binary = p.isSet("null");
    for (int i : found.rows) {
        const auto path = snap->entries[i].path();
        const auto out = binary ? path : sf::displayPath(path).toUtf8();
        if (std::fwrite(out.constData(), 1, out.size(), stdout) != size_t(out.size()) ||
            std::fputc(binary ? 0 : '\n', stdout) == EOF)
            return 1;
    }
    if (snap->skipped) {
        std::fprintf(stderr, "范围未完整覆盖 (%d)\n%s\n", snap->skipped,
                     qPrintable(snap->issues.join('\n')));
        return snap->available ? 3 : 1;
    }
    return std::fflush(stdout) == 0 ? 0 : 1;
}
