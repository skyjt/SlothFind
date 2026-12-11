#include "ui/icons.h"
#include <QHash>
#include <QPainter>
#include <QPixmap>
#include <array>

namespace sf {
namespace {
// Tiles use the same Lucide artwork and color roles as the approved design.
enum Glyph {
    File,
    Folder,
    Pdf,
    Document,
    Sheet,
    Slides,
    Image,
    Archive,
    Link,
    Audio,
    Video,
    SearchGlyph,
    Count
};
template <size_t N> std::array<QIcon, N> loadIcons(const QString &resource) {
    std::array<QIcon, N> icons;
    QPixmap strip(resource);
    for (size_t i = 0; i < N; ++i) {
        auto tile = strip.copy(i * 48, 0, 48, 48);
        tile.setDevicePixelRatio(2.0);
        icons[i] = QIcon(tile);
    }
    return icons;
}
const std::array<QIcon, Count> &icons(bool dark) {
    static const auto light = loadIcons<Count>(":/glyphs-light.png");
    static const auto night = loadIcons<Count>(":/glyphs-dark.png");
    return dark ? night : light;
}
} // namespace
QIcon controlIcon(ControlGlyph glyph, bool dark) {
    static const auto light = loadIcons<5>(":/controls-light.png");
    static const auto night = loadIcons<5>(":/controls-dark.png");
    return (dark ? night : light)[size_t(glyph)];
}
QIcon searchIcon(bool dark) {
    return icons(dark)[SearchGlyph];
}
QIcon clearIcon(bool dark) {
    QPixmap pixmap(40, 40);
    pixmap.fill(Qt::transparent);
    pixmap.setDevicePixelRatio(2);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(
        QPen(dark ? QColor("#bcc3d5") : QColor("#5b657a"), 1.3, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QLineF(6, 6, 14, 14));
    painter.drawLine(QLineF(14, 6, 6, 14));
    painter.end();
    return QIcon(pixmap);
}
QIcon fileIcon(const Entry &entry, bool dark) {
    if (entry.directory())
        return icons(dark)[Folder];
    if (entry.link())
        return icons(dark)[Link];
    static const QHash<QString, Glyph> types = {
        {"pdf", Pdf},     {"doc", Document}, {"docx", Document}, {"odt", Document}, {"txt", Document},
        {"md", Document}, {"wps", Document}, {"xls", Sheet},     {"xlsx", Sheet},   {"ods", Sheet},
        {"csv", Sheet},   {"et", Sheet},     {"ppt", Slides},    {"pptx", Slides},  {"odp", Slides},
        {"dps", Slides},  {"jpg", Image},    {"jpeg", Image},    {"png", Image},    {"gif", Image},
        {"svg", Image},   {"webp", Image},   {"zip", Archive},   {"7z", Archive},   {"tar", Archive},
        {"gz", Archive},  {"xz", Archive},   {"rar", Archive},   {"mp3", Audio},    {"flac", Audio},
        {"wav", Audio},   {"mp4", Video},    {"mkv", Video},     {"webm", Video}};
    const auto name = entry.name();
    const int dot = name.lastIndexOf('.');
    return icons(dark)[dot > 0 ? types.value(name.mid(dot + 1).toString().toLower(), File) : File];
}
} // namespace sf
