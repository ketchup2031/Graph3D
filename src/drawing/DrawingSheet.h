#pragma once

#include "drawing/Lettering.h"
#include "drawing/Projection.h"

#include <optional>
#include <QSizeF>
#include <QString>

class QPainter;
class QRectF;

namespace graph3d::drawing {

struct SheetOptions {
    QString title;
    QString designation;
    bool dimensions = true;
    bool hiddenLines = true;
    DrawingFont font = DrawingFont::Default;
    bool eskd = false;
};

inline constexpr double sheetWidth = 297;
inline constexpr double sheetHeight = 210;
QSizeF quickSheetSize(const SheetOptions& options);

// Return a centre line only for one unambiguous concentric, equally spaced pattern.
std::optional<RoundContour> boltCircle(const View& view);

void paintSheet(QPainter& painter, const QRectF& area, const Projections& views, const SheetOptions& options,
                const Section* section = nullptr);
void savePdf(const QString& path, const Projections& views, const SheetOptions& options,
             const Section* section = nullptr);

}  // namespace graph3d::drawing
