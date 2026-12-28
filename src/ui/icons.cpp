#include "ui/icons.h"
#include "core/query.h"
#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <array>

namespace sf {
namespace {
// The strip supplies the Lucide glyphs for media, links and archives.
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
QIcon pageIcon(Glyph glyph, const QColor &fill) {
    QPixmap pix(32, 32);
    pix.setDevicePixelRatio(2);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    QPainterPath page;
    page.moveTo(4, 1);
    page.lineTo(10, 1);
    page.lineTo(14, 5);
    page.lineTo(14, 13.5);
    page.quadTo(14, 15, 12.5, 15);
    page.lineTo(3.5, 15);
    page.quadTo(2, 15, 2, 13.5);
    page.lineTo(2, 2.5);
    page.quadTo(2, 1, 4, 1);
    p.drawPath(page);
    p.setBrush(QColor(255, 255, 255, 135));
    p.drawPolygon(QPolygonF() << QPointF(10, 1) << QPointF(10, 5) << QPointF(14, 5));
    p.setPen(QPen(Qt::white, 1.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    if (glyph == Sheet) {
        p.drawRect(QRectF(4.5, 6.5, 7, 6));
        p.drawLine(QLineF(8, 7, 8, 12));
        p.drawLine(QLineF(5, 9.5, 11, 9.5));
    } else if (glyph == Slides) {
        p.setBrush(Qt::white);
        p.setPen(Qt::NoPen);
        p.drawPie(QRectF(4.5, 6.5, 6.5, 6.5), 90 * 16, 270 * 16);
        p.drawPie(QRectF(5.5, 5.5, 6.5, 6.5), 0, 90 * 16);
    } else if (glyph == Pdf) {
        QPainterPath mark;
        mark.moveTo(4.5, 12);
        mark.cubicTo(7, 10, 8.5, 4.5, 7, 6);
        mark.cubicTo(6, 7.5, 10, 12, 11.5, 10.5);
        mark.cubicTo(11.5, 9, 6.5, 10, 4.5, 12);
        p.drawPath(mark);
    } else {
        p.drawLine(QLineF(5, 7, 11, 7));
        p.drawLine(QLineF(5, 9.5, 11, 9.5));
        p.drawLine(QLineF(5, 12, 8, 12));
    }
    p.end();
    return QIcon(pix);
}
std::array<QIcon, Count> fileIcons(bool dark) {
    auto set = loadIcons<Count>(dark ? ":/glyphs-dark.png" : ":/glyphs-light.png");
    // Render at the list's logical size once. No file or theme lookups per row.
    set[Pdf] = pageIcon(Pdf, dark ? "#de625a" : "#e15049");
    set[Sheet] = pageIcon(Sheet, dark ? "#279876" : "#199268");
    set[Document] = pageIcon(Document, dark ? "#548cf1" : "#3976dc");
    set[Slides] = pageIcon(Slides, dark ? "#d58637" : "#de7b26");
    return set;
}
const std::array<QIcon, Count> &icons(bool dark) {
    static const auto light = fileIcons(false);
    static const auto night = fileIcons(true);
    return dark ? night : light;
}
} // namespace
QIcon controlIcon(ControlGlyph glyph, bool dark) {
    static const auto light = loadIcons<5>(":/controls-light.png");
    static const auto night = loadIcons<5>(":/controls-dark.png");
    return (dark ? night : light)[size_t(glyph)];
}
QIcon searchIcon(bool dark) {
    QPixmap pix(36, 36);
    pix.setDevicePixelRatio(2);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(dark ? "#97bdff" : "#2360cf"), 1.65, Qt::SolidLine, Qt::RoundCap));
    p.drawEllipse(QPointF(7.6, 7.6), 5.3, 5.3);
    p.drawLine(QPointF(11.5, 11.5), QPointF(15.7, 15.7));
    p.end();
    return QIcon(pix);
}
QIcon quickSearchIcon(QuickSearch search, bool dark) {
    if (search == QuickSearch::Pdf)
        return icons(dark)[Pdf];
    QPixmap pix(32, 32);
    pix.setDevicePixelRatio(2);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(dark ? "#97bdff" : "#2360cf"), 1.4, Qt::SolidLine, Qt::RoundCap));
    if (search == QuickSearch::Today) {
        p.drawEllipse(QPointF(8, 8), 6.1, 6.1);
        p.drawLine(QPointF(8, 4.5), QPointF(8, 8));
        p.drawLine(QPointF(8, 8), QPointF(10.5, 9.5));
    } else {
        for (int x : {2, 9})
            for (int y : {2, 9})
                p.drawRoundedRect(QRectF(x, y, 5, 5), 1.3, 1.3);
    }
    p.end();
    return QIcon(pix);
}
QIcon filterIcon(Type type, bool dark) {
    switch (type) {
    case Type::All: return quickSearchIcon(QuickSearch::All, dark);
    case Type::File: return icons(dark)[File];
    case Type::Folder: return icons(dark)[Folder];
    case Type::Document: return icons(dark)[Document];
    case Type::Image: return icons(dark)[Image];
    case Type::Audio: return icons(dark)[Audio];
    case Type::Video: return icons(dark)[Video];
    case Type::Archive: return icons(dark)[Archive];
    }
    return {};
}
QIcon pathIcon(bool dark) {
    QIcon icon;
    for (auto state : {QIcon::Off, QIcon::On}) {
        QPixmap pix(36, 36);
        pix.setDevicePixelRatio(2);
        pix.fill(Qt::transparent);
        QPainter p(&pix);
        p.setRenderHint(QPainter::Antialiasing);
        QColor line = state == QIcon::On ? (dark ? "#b8d8ff" : "#1754c5")
                                         : (dark ? "#acb7cb" : "#59687c");
        p.setPen(QPen(line, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath folder;
        folder.moveTo(2, 6);
        folder.quadTo(2, 3.5, 4, 3.5);
        folder.lineTo(7, 3.5);
        folder.lineTo(9, 5.5);
        folder.lineTo(14, 5.5);
        folder.quadTo(16, 5.5, 16, 7.5);
        folder.lineTo(16, 13);
        folder.quadTo(16, 15, 14, 15);
        folder.lineTo(4, 15);
        folder.quadTo(2, 15, 2, 13);
        folder.closeSubpath();
        p.drawPath(folder);
        p.end();
        icon.addPixmap(pix, QIcon::Normal, state);
    }
    return icon;
}

QPixmap emptySearchIcon(bool dark) {
    QPixmap pix(176, 120);
    pix.setDevicePixelRatio(2);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor accent(dark ? "#9ec6ff" : "#326ad9");
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(dark ? "#304a70" : "#a2c3ff"));
    p.drawRoundedRect(QRectF(15, 9, 24, 19), 4, 4);
    p.drawRoundedRect(QRectF(15, 14, 54, 35), 5, 5);
    p.save();
    p.translate(42, 26);
    p.rotate(-8);
    p.setBrush(QColor(dark ? "#637eaa" : "#dae8ff"));
    p.drawRoundedRect(QRectF(-21, -17, 42, 31), 3, 3);
    p.rotate(14);
    p.setBrush(QColor(dark ? "#b6cdf0" : "#ffffff"));
    p.drawRoundedRect(QRectF(-18, -15, 38, 26), 3, 3);
    p.restore();
    p.setBrush(QColor(dark ? "#416399" : "#c5ddff"));
    p.drawRoundedRect(QRectF(15, 21, 54, 28), 5, 5);
    p.setBrush(QColor(dark ? "#253951" : "#f5f9ff"));
    p.setPen(QPen(accent, 3.5, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QLineF(65, 44, 74, 53));
    p.drawEllipse(QPointF(58, 37), 11, 11);
    p.setPen(QPen(accent, 1.8, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(QRectF(52, 31, 12, 12), 98 * 16, 68 * 16);
    p.end();
    return pix;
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
