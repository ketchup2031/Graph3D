#include "drawing/Lettering.h"

#include <QFontDatabase>
#include <QResource>

static void loadDrawingFonts()
{
    Q_INIT_RESOURCE(drawing_fonts);
    for (const auto* name : {
        "Graph3DTechnical-Italic",
        "DejaVuSans", "DejaVuSans-Bold", "DejaVuSans-Oblique", "DejaVuSans-BoldOblique",
        "DejaVuSerif", "DejaVuSerif-Bold", "DejaVuSerif-Italic", "DejaVuSerif-BoldItalic",
        "DejaVuSansMono", "DejaVuSansMono-Bold", "DejaVuSansMono-Oblique", "DejaVuSansMono-BoldOblique"
    }) {
        if (QFontDatabase::addApplicationFont(QStringLiteral(":/resources/fonts/%1.ttf").arg(QLatin1String(name))) < 0) {
            qWarning("Could not register drawing font %s.", name);
        }
    }
}

namespace graph3d::drawing {

QString drawingFontName(DrawingFont type)
{
    switch (type) {
    case DrawingFont::Sans: return QStringLiteral("DejaVu Sans");
    case DrawingFont::Serif: return QStringLiteral("DejaVu Serif");
    case DrawingFont::Mono: return QStringLiteral("DejaVu Sans Mono");
    case DrawingFont::Technical: return QStringLiteral("Graph3D Technical");
    default: return QStringLiteral("Sans Serif");
    }
}

QString drawingFontKey(DrawingFont type)
{
    switch (type) {
    case DrawingFont::Sans: return QStringLiteral("dejavu-sans");
    case DrawingFont::Serif: return QStringLiteral("dejavu-serif");
    case DrawingFont::Mono: return QStringLiteral("dejavu-mono");
    case DrawingFont::Technical: return QStringLiteral("graph3d-technical");
    default: return QStringLiteral("default");
    }
}

std::optional<DrawingFont> parseDrawingFont(const QString& key)
{
    for (const auto type : {DrawingFont::Default, DrawingFont::Sans, DrawingFont::Serif, DrawingFont::Mono, DrawingFont::Technical}) {
        if (key == drawingFontKey(type)) { return type; }
    }
    return {};
}

QFont drawingLettering(DrawingFont type, int size)
{
    if (type != DrawingFont::Default) {
        static const bool loaded = [] { loadDrawingFonts(); return true; }();
        (void)loaded;
    }
    QFont font(drawingFontName(type));
    if (type == DrawingFont::Technical) {
        font.setFamilies({drawingFontName(type), drawingFontName(DrawingFont::Sans)});
        font.setItalic(true);
    }
    font.setPixelSize(size);
    return font;
}

}  // namespace graph3d::drawing
