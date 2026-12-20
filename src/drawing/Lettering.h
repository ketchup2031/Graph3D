#pragma once

#include <QFont>
#include <QString>

#include <optional>

namespace graph3d::drawing {

enum class DrawingFont { Default, Sans, Serif, Mono, Technical };
inline constexpr auto newDrawingFont = DrawingFont::Technical;
QString drawingFontName(DrawingFont type);
QString drawingFontKey(DrawingFont type);
std::optional<DrawingFont> parseDrawingFont(const QString& key);
QFont drawingLettering(DrawingFont type, int size);

}  // namespace graph3d::drawing
