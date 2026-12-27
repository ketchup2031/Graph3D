#include "drawing/DrawingSheet.h"
#include "drawing/Draft.h"
#include "drawing/ModelViews.h"

#include <QCoreApplication>
#include <QFontMetrics>
#include <QLineF>
#include <QPageLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QSaveFile>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace graph3d::drawing {

std::optional<RoundContour> boltCircle(const View& view)
{
    if (view.circles.size() < 4) { return std::nullopt; }
    const auto& rim = *std::ranges::max_element(view.circles, {}, &RoundContour::radius);
    const auto tolerance = std::max(view.width, view.height) * 1.e-6;
    if (std::abs(2 * rim.radius - view.width) > tolerance
        || std::abs(2 * rim.radius - view.height) > tolerance) { return std::nullopt; }

    double pitch = 0, hole = 0;
    std::vector<double> angles;
    for (const auto& circle : view.circles) {
        const auto dx = circle.center.x - rim.center.x;
        const auto dy = circle.center.y - rim.center.y;
        const auto distance = std::hypot(dx, dy);
        if (distance <= tolerance) { continue; }
        if (angles.empty()) { pitch = distance; hole = circle.radius; }
        if (std::abs(distance - pitch) > tolerance || std::abs(circle.radius - hole) > tolerance
            || distance + hole >= rim.radius - tolerance) { return std::nullopt; }
        angles.push_back(std::atan2(dy, dx));
    }
    if (angles.size() < 3) { return std::nullopt; }
    std::ranges::sort(angles);
    const double step = 2 * std::numbers::pi / angles.size();
    if (pitch * std::sin(step / 2) <= hole + tolerance) { return std::nullopt; }
    for (std::size_t i = 0; i < angles.size(); ++i) {
        const double next = i + 1 == angles.size() ? angles.front() + 2 * std::numbers::pi : angles[i+1];
        if (pitch * std::abs(next - angles[i] - step) > tolerance) { return std::nullopt; }
    }
    return RoundContour{rim.center, pitch};
}

namespace {

struct Scale { double factor; QString text; };

Scale standardScale(double ratio)
{
    constexpr std::array scales{10.0, 5.0, 2.0, 1.0, 0.5, 0.2, 0.1, 0.05, 0.02, 0.01,
                                0.005, 0.002, 0.001};
    for (const double factor : scales) {
        if (factor <= ratio) {
            return factor >= 1 ? Scale{factor, QStringLiteral("%1:1").arg(factor)}
                               : Scale{factor, QStringLiteral("1:%1").arg(std::round(1 / factor))};
        }
    }
    const double denominator = std::ceil(1 / ratio);
    return {1 / denominator, QStringLiteral("1:%1").arg(denominator, 0, 'g', 8)};
}

Scale chooseScale(const Projections& views, double maxRatio = 10)
{
    const auto& front = views.front;
    const auto& top = views.top;
    return standardScale(std::min({102 / std::max(front.width, top.height),
                                   51 / std::max(front.height, top.height), maxRatio}));
}

void pen(QPainter& p, double width, Qt::PenStyle style = Qt::SolidLine)
{
    QPen line(Qt::black, width, style, Qt::FlatCap, Qt::MiterJoin);
    if (style == Qt::DashLine) {
        line.setDashPattern({9, 5});
    }
    p.setPen(line);
}

void text(QPainter& p, QRectF rect, const QString& value, int size, int alignment, bool bold = false)
{
    auto font = p.font();
    font.setPixelSize(size);
    font.setBold(bold);
    p.setFont(font);
    const auto label = QFontMetrics(font).elidedText(value.simplified(), Qt::ElideRight,
                                                    static_cast<int>(rect.width()));
    p.drawText(rect, alignment | Qt::TextSingleLine, label);
}

void paintEdges(QPainter& p, const Linework& edges, QPointF center, double scale)
{
    QPainterPath path;
    for (const auto& line : edges) {
        const auto convert = [scale, center](Point point) {
            return center + QPointF(point.x * scale, -point.y * scale);
        };
        path.moveTo(convert(line.front()));
        for (std::size_t i = 1; i < line.size(); ++i) {
            path.lineTo(convert(line[i]));
        }
    }
    p.drawPath(path);
}

void paintView(QPainter& p, const View& view, QPointF center, double scale, bool hidden)
{
    if (hidden) {
        pen(p, 0.19, Qt::DashLine);
        paintEdges(p, view.hidden, center, scale);
    }
    pen(p, 0.40);
    paintEdges(p, view.visible, center, scale);
}

QString digits(double length)
{
    return QString::number(length, 'g', 7);
}

void arrow(QPainter& p, QPointF tip, double direction)
{
    p.setBrush(Qt::black);
    p.drawPolygon(QPolygonF{tip, tip + QPointF(direction * 2.3, -0.57),
                            tip + QPointF(direction * 2.3, 0.57)});
    p.setBrush(Qt::NoBrush);
}

// In this coordinate frame the measured span lies horizontally, with the dimension below it.
void dimension(QPainter& p, double from, double to, double modelEdge, double line, double value)
{
    pen(p, 0.16);
    for (const auto x : {from, to}) {
        p.drawLine(QPointF(x, modelEdge + 1), QPointF(x, line + 1.5));
    }
    const bool exterior = to - from < 11;
    p.drawLine(QPointF(from - (exterior ? 4 : 0), line), QPointF(to + (exterior ? 4 : 0), line));
    arrow(p, {from, line}, exterior ? -1 : 1);
    arrow(p, {to, line}, exterior ? 1 : -1);
    const auto label = QRectF((from + to) / 2 - 16, line - 5, 32, 4.5);
    text(p, label, digits(value), 3, Qt::AlignCenter);
}

void roundDimensions(QPainter& p, const View& view, QPointF origin, double scale)
{
    if (view.circles.empty()) {
        return;
    }
    struct Group {
        RoundContour representative;
        int quantity = 1;
    };
    const auto paperPoint = [origin, scale](Point point) {
        return origin + QPointF(point.x * scale, -point.y * scale);
    };
    const double tolerance = std::max(view.width, view.height) * 1.e-7;
    std::vector<Group> groups;
    std::vector<RoundContour> marked;
    for (const auto& contour : view.circles) {
        const auto same = [radius = contour.radius, tolerance](const Group& group) {
            return std::abs(group.representative.radius - radius) <= tolerance;
        };
        auto group = std::find_if(groups.begin(), groups.end(), same);
        if (group == groups.end()) {
            groups.push_back({contour});
        } else {
            ++group->quantity;
            if (contour.center.x < group->representative.center.x) {
                group->representative = contour;
            }
        }
        auto mark = std::find_if(marked.begin(), marked.end(), [c = contour.center, tolerance](const auto& item) {
            return std::hypot(item.center.x - c.x, item.center.y - c.y) <= tolerance;
        });
        if (mark == marked.end()) {
            marked.push_back(contour);
        } else {
            mark->radius = std::min(mark->radius, contour.radius);
        }
    }
    if (const auto pitch = boltCircle(view)) {
        QPen centerLine(Qt::black, .16, Qt::DashDotLine, Qt::FlatCap);
        centerLine.setDashPattern({32, 7, 3, 7});
        p.setPen(centerLine);
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(paperPoint(pitch->center), pitch->radius * scale, pitch->radius * scale);
        groups.push_back({*pitch});
    }
    pen(p, 0.16);
    for (const auto& mark : marked) {
        const auto point = paperPoint(mark.center);
        const double halfMark = std::min(1.6, mark.radius * scale * 0.5);
        if (halfMark >= 0.3) {
            p.drawLine(point - QPointF(halfMark, 0), point + QPointF(halfMark, 0));
            p.drawLine(point - QPointF(0, halfMark), point + QPointF(0, halfMark));
        }
    }

    const double left = p.hasClipping() ? p.clipBoundingRect().left() : 0;
    const double bendX = std::max(left + 33, origin.x() - std::max(75.0, view.width * scale / 2 + 12));
    const double textX = bendX - 32;
    // Reserve the lower-left quadrant for callouts. Largest circles take the
    // upper rows; stagger the touch points so concentric leaders do not coincide.
    std::sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) {
        return a.representative.radius > b.representative.radius;
    });
    constexpr std::size_t maxRows = 5;
    const auto rows = std::min(maxRows, groups.size());
    for (std::size_t i = 0; i < rows; ++i) {
        const auto& entry = groups[i];
        const auto center = paperPoint(entry.representative.center);
        const auto radius = entry.representative.radius * scale;
        const double relative = static_cast<double>(i) - (rows - 1) / 2.0;
        const double angle = rows == 1 ? 0 : relative * 0.82 / (rows - 1);
        const QPointF bend(bendX, origin.y() + 10 * relative);
        const auto onCircle = [center, radius](double direction) {
            return center + QPointF(-std::cos(direction), std::sin(direction)) * radius;
        };
        auto tip = onCircle(angle);
        for (const double turn : {0.0, -0.22, 0.22, -0.44, 0.44, -0.66, 0.66}) {
            const auto candidate = onCircle(std::clamp(angle + turn, -1.0, 1.0));
            const auto path = candidate - bend;
            const bool clear = std::none_of(view.circles.begin(), view.circles.end(),
                [&](const RoundContour& other) {
                    const auto at = paperPoint(other.center);
                    const auto limit = other.radius * scale;
                    if (QLineF(center, at).length() <= tolerance * scale
                        || QLineF(center, at).length() + radius <= limit + tolerance * scale) {
                        return false;
                    }
                    const double t = std::clamp(QPointF::dotProduct(at - bend, path)
                        / QPointF::dotProduct(path, path), 0.0, 1.0);
                    return QLineF(at, bend + path * t).length() <= limit + 0.25;
                });
            if (clear) {
                tip = candidate;
                break;
            }
        }
        pen(p, 0.16);
        p.drawLine(QPointF(textX, bend.y()), bend);
        p.drawLine(bend, tip);

        const auto ray = tip - bend;
        const double length = std::hypot(ray.x(), ray.y());
        const auto direction = length > 0 ? ray / length : QPointF(1, 0);
        const auto normal = QPointF(-direction.y(), direction.x());
        const auto wing = tip - direction * 2.3;
        p.setBrush(Qt::black);
        p.drawPolygon(QPolygonF{tip, wing + normal * 0.55, wing - normal * 0.55});
        p.setBrush(Qt::NoBrush);

        const auto diameter = QStringLiteral("⌀%1").arg(digits(entry.representative.radius * 2));
        const auto label = entry.quantity > 1 ? QStringLiteral("%1× %2").arg(entry.quantity).arg(diameter) : diameter;
        text(p, {textX, bend.y() - 6, 32, 5.5}, label, 4, Qt::AlignHCenter | Qt::AlignVCenter);
    }
    if (groups.size() > maxRows) {
        text(p, {textX, origin.y() + 25, 46, 5}, QCoreApplication::translate("DrawingSheet", "More diameters omitted"), 3, Qt::AlignLeft);
    }
}

void paintHatch(QPainter& p, const std::vector<Linework>& material, QPointF center, double scale)
{
    for (const auto& face : material) {
        QPainterPath mask;
        mask.setFillRule(Qt::OddEvenFill);
        for (const auto& loop : face) {
            QPolygonF polygon;
            polygon.reserve(static_cast<qsizetype>(loop.size()));
            for (const auto& point : loop) {
                polygon.append(center + QPointF(point.x * scale, -point.y * scale));
            }
            mask.addPolygon(polygon);
            mask.closeSubpath();
        }
        p.save();
        p.setClipPath(mask, Qt::IntersectClip);
        pen(p, 0.15);
        const auto box = p.clipBoundingRect();
        constexpr double pitch = 3;
        const double first = std::floor((box.left() + box.top()) / pitch) * pitch - box.bottom();
        for (double x = first; x <= box.right(); x += pitch) {
            p.drawLine(QPointF(x, box.bottom()), QPointF(x + box.height(), box.top()));
        }
        p.restore();
    }
}

void paintCutLine(QPainter& p, const Section& section, const Projections& views,
                  const ViewLayout& layout)
{
    using geometry::Plane;
    const bool vertical = section.plane == Plane::YZ;
    const bool onTop = section.plane == Plane::XZ;
    const auto& placement = layout[onTop ? 2 : 0];
    const auto origin = placement.center;
    const auto scale = placement.scale;
    const auto& view = onTop ? views.top : views.front;
    const QPointF center = origin + (vertical ? QPointF(section.offset * scale, 0)
                                               : QPointF(0, -section.offset * scale));
    const double extent = (vertical ? view.height : view.width) * scale / 2 + 5;
    const QPointF along = vertical ? QPointF(0, 1) : QPointF(1, 0);
    const QPointF direction = vertical ? QPointF(-1, 0) : QPointF(0, onTop ? -1 : 1);
    for (const double side : {-1.0, 1.0}) {
        const auto start = center + along * (side * extent);
        pen(p, .5);
        p.drawLine(start - along * (side * 2), start + along * (side * 3));
        const auto tip = start + direction * 5;
        pen(p, 0.28);
        p.drawLine(start, tip);
        const auto base = tip - direction * 2.4;
        p.setBrush(Qt::black);
        p.drawPolygon(QPolygonF{tip, base + along * 0.75, base - along * 0.75});
        p.setBrush(Qt::NoBrush);
        const auto labelAt = tip + (vertical ? QPointF(-4, 0) : QPointF(0, onTop ? -3 : 3));
        text(p, {labelAt.x() - 2, labelAt.y() - 2.5, 4, 5}, QCoreApplication::translate("DrawingSheet", "A"), 3, Qt::AlignCenter, true);
    }
}

void titleBlock(QPainter& p, const SheetOptions& options, const Scale& scale)
{
    pen(p, 0.26);
    p.drawRect(QRectF(143, 174, 144, 26));
    p.drawLine(QPointF(143, 185), QPointF(287, 185));
    p.drawLine(QPointF(143, 192.5), QPointF(287, 192.5));
    for (const auto x : {210.0, 238.0, 266.0}) {
        p.drawLine(QPointF(x, 185), QPointF(x, 192.5));
    }
    text(p, {146, 175, 138, 9}, options.title, 5, Qt::AlignVCenter | Qt::AlignLeft, true);
    text(p, {146, 185, 61, 7.5}, options.designation, 4, Qt::AlignVCenter | Qt::AlignLeft);
    text(p, {210, 185, 28, 7.5}, scale.text, 4, Qt::AlignCenter);
    text(p, {238, 185, 28, 7.5}, QCoreApplication::translate("DrawingSheet", "mm"), 3, Qt::AlignCenter);
    text(p, {266, 185, 21, 7.5}, QStringLiteral("1 / 1"), 3, Qt::AlignCenter);
    text(p, {146, 192.5, 118, 7}, QCoreApplication::translate("DrawingSheet", "Graph3D  |  First-angle projection"), 3,
         Qt::AlignVCenter | Qt::AlignLeft);
    text(p, {266, 192.5, 21, 7}, QStringLiteral("A4"), 3, Qt::AlignCenter);
}

}  // namespace

namespace {

void paintViews(QPainter& painter, const Projections& views, const ViewLayout& layout,
                bool dimensions, bool hiddenLines, const Section* section, bool showScales,
                const LocalSection* local = nullptr, const std::array<bool, 3>& show = {true, true, true})
{
    const auto& [front, right, top] = layout;
    using geometry::Plane;
    const bool cutFront = section && section->plane == Plane::XZ;
    const bool cutRight = section && section->plane == Plane::YZ;
    const bool cutTop = section && section->plane == Plane::XY;
    const auto paint = [&](const View& view, const ViewPlacement& place, bool cut) {
        if (cut) {
            if (local) {
                const auto center = place.center + QPointF(local->center.x(), -local->center.y()) * place.scale;
                const auto radius = local->radius * place.scale;
                QPainterPath boundary;
                for (int i = 0; i <= 144; ++i) {
                    const double angle = i * std::acos(-1.0) / 72;
                    const double r = radius * (1 + 0.045 * std::sin(angle * 12));
                    const auto point = center + QPointF(std::cos(angle), std::sin(angle)) * r;
                    if (i == 0) {
                        boundary.moveTo(point);
                    } else {
                        boundary.lineTo(point);
                    }
                }
                boundary.closeSubpath();
                painter.save();
                painter.setClipPath(boundary, Qt::IntersectClip);
                paintHatch(painter, section->material, place.center, place.scale);
                paintView(painter, section->view, place.center, place.scale, false);
                painter.restore();
                QPainterPath outside;
                outside.addRect(painter.clipBoundingRect());
                outside.addPath(boundary);
                outside.setFillRule(Qt::OddEvenFill);
                painter.save();
                painter.setClipPath(outside, Qt::IntersectClip);
                paintView(painter, view, place.center, place.scale, hiddenLines);
                painter.restore();
                pen(painter, .18);
                painter.drawPath(boundary);
                return;
            }
            paintHatch(painter, section->material, place.center, place.scale);
            paintView(painter, section->view, place.center, place.scale, false);
        } else {
            paintView(painter, view, place.center, place.scale, hiddenLines);
        }
    };
    if (show[0]) { paint(views.front, front, cutFront); }
    if (show[1]) { paint(views.right, right, cutRight); }
    if (show[2]) { paint(views.top, top, cutTop); }
    if (section) {
        paintCutLine(painter, *section, views, layout);
    }
    if (dimensions) {
        const auto width = [&](const View& view, const ViewPlacement& place) {
            const double halfWidth = view.width * place.scale / 2;
            const double lower = place.center.y() + view.height * place.scale / 2;
            dimension(painter, place.center.x() - halfWidth, place.center.x() + halfWidth,
                      lower, lower + 8, view.width);
        };
        if (show[1] && !cutRight) {
            width(views.right, right);
        }
        if (show[0] && !cutFront) {
            width(views.front, front);
            const double halfX = views.front.width * front.scale / 2;
            const double halfZ = views.front.height * front.scale / 2;
            painter.save();
            painter.translate(front.center + QPointF(halfX, 0));
            painter.rotate(-90);
            dimension(painter, -halfZ, halfZ, 0, 8, views.front.height);
            painter.restore();
        }
        if (show[2] && (showScales || (!cutTop && !cutFront))) {
            roundDimensions(painter, cutTop ? section->view : views.top, top.center, top.scale);
        }
    }
    const auto label = [&](const View& view, const ViewPlacement& place, const QString& name,
                           bool cut, bool dimensioned) {
        const double offset = dimensions && dimensioned && !cut ? 11 : 4;
        const double y = place.center.y() + view.height * place.scale / 2 + offset;
        auto caption = cut && !local ? QCoreApplication::translate("DrawingSheet", "A–A") : name;
        if (showScales) {
            const auto ratio = place.scale >= 1 ? QStringLiteral("%1:1").arg(digits(place.scale))
                                                : QStringLiteral("1:%1").arg(digits(1 / place.scale));
            caption += QStringLiteral("  ·  ") + ratio;
        }
        text(painter, {place.center.x() - 29, y, 58, 6}, caption, 4, Qt::AlignCenter, cut);
    };
    if (show[1]) { label(views.right, right, QCoreApplication::translate("DrawingSheet", "Right"), cutRight, true); }
    if (show[0]) { label(views.front, front, QCoreApplication::translate("DrawingSheet", "Front"), cutFront, true); }
    if (show[2]) { label(views.top, top, QCoreApplication::translate("DrawingSheet", "Top"), cutTop, false); }
}

}  // namespace

namespace {

QPointF paperPoint(QPointF modelPoint, const ViewPlacement& place)
{
    return place.center + QPointF(modelPoint.x(), -modelPoint.y()) * place.scale;
}

void pathArrow(QPainter& p, QPointF at, QPointF direction)
{
    const auto length = std::hypot(direction.x(), direction.y());
    if (length < 1.e-6) {
        return;
    }
    direction /= length;
    const auto across = QPointF(-direction.y(), direction.x()) * .9;
    const auto base = at - direction * 3;
    p.setBrush(Qt::black);
    p.drawPolygon(QPolygonF{at, base + across, base - across});
    p.setBrush(Qt::NoBrush);
}

void paintAdditionalViews(QPainter& p, const ModelViews& model)
{
    using enum DrawingViewKind;
    for (const auto& spec : model.additional) {
        if (!spec.geometry) {
            continue;
        }
        const auto parent = locateModelView(model, spec.source);
        const auto& geometry = *spec.geometry;
        const auto label = spec.name.isEmpty() ? drawingViewName(spec.kind) : spec.name;
        const auto& place = spec.placement;
        const bool section = spec.kind == SteppedSection || spec.kind == AlignedSection;
        if (spec.kind == Local && parent) {
            const auto center = paperPoint(spec.focus, parent->placement);
            const double radius = spec.radius * parent->placement.scale;
            QPainterPath boundary;
            for (int i = 0; i < 144; ++i) {
                const double angle = i * std::numbers::pi / 72;
                const auto point = center + QPointF(std::cos(angle), std::sin(angle))
                    * (radius * (1 + .045 * std::sin(angle * 12)));
                if (i == 0) {
                    boundary.moveTo(point);
                } else {
                    boundary.lineTo(point);
                }
            }
            boundary.closeSubpath();
            p.save();
            p.setClipPath(boundary, Qt::IntersectClip);
            p.fillPath(boundary, Qt::white);
            paintHatch(p, geometry.material, parent->placement.center, parent->placement.scale);
            paintView(p, geometry.view, parent->placement.center, parent->placement.scale, false);
            p.restore();
            pen(p, .18);
            p.drawPath(boundary);
            continue;
        }

        auto center = place.center;
        double halfHeight = geometry.view.height * place.scale / 2;
        p.save();
        if (spec.kind == Detail && parent) {
            const auto position = paperPoint(spec.focus, parent->placement);
            const auto radius = spec.radius * parent->placement.scale;
            pen(p, .18);
            p.drawEllipse(position, radius, radius);
            text(p, {position.x() + radius, position.y() - 5, 32, 5}, label, 3, Qt::AlignLeft, true);
            halfHeight = spec.radius * place.scale;
            QPainterPath mask;
            mask.addEllipse(place.center, halfHeight, halfHeight);
            p.setClipPath(mask, Qt::IntersectClip);
            center = place.center - QPointF(spec.focus.x(), -spec.focus.y()) * place.scale;
        }
        paintHatch(p, geometry.material, center, place.scale);
        paintView(p, geometry.view, center, place.scale, model.hiddenLines && !section);
        p.restore();

        if (spec.kind == Detail) {
            pen(p, .18);
            p.drawEllipse(place.center, halfHeight, halfHeight);
        }
        if (parent && spec.path.size() >= 2 && (section || spec.kind == Arrow)) {
            QPolygonF path;
            for (const auto point : spec.path) {
                path.append(paperPoint(point, parent->placement));
            }
            pen(p, .32, section ? Qt::DashLine : Qt::SolidLine);
            p.drawPolyline(path);
            if (section) {
                const auto tangent = path[1] - path[0];
                const QPointF direction(tangent.y(), -tangent.x());
                pathArrow(p, path.front(), direction);
                pathArrow(p, path.back(), direction);
            } else {
                pathArrow(p, path.back(), path.back() - path.front());
            }
            text(p, {path.front().x() - 18, path.front().y() - 6, 36, 5}, label, 3, Qt::AlignCenter, true);
        }
        const auto ratio = place.scale >= 1 ? QStringLiteral("%1:1").arg(digits(place.scale))
                                           : QStringLiteral("1:%1").arg(digits(1 / place.scale));
        text(p, {place.center.x() - 38, place.center.y() + halfHeight + 3, 76, 6},
             label + QStringLiteral("  ·  ") + ratio, 4, Qt::AlignCenter, section);
    }
}

}  // namespace

ViewLayout defaultViewLayout(const Projections& views, QSizeF paper)
{
    if (paper.width() < paper.height()) {
        // Fit both upper views to columns and reserve space below the top view for the title block.
        const double left = 20, right = paper.width() - 5, usable = right - left;
        const double upperY = paper.height() * .23;
        const double lowerY = paper.height() * .57;
        const double maxRatio = std::min({(usable * .38 - 13) / views.front.width,
            (usable * .38 - 13) / views.right.width, (usable * .38 - 13) / views.top.width,
            2 * (upperY - 13) / std::max(views.front.height, views.right.height),
            2 * (paper.height() - 60 - lowerY - 14) / views.top.height});
        const auto scale = chooseScale(views, maxRatio).factor;
        // A flange needs more room for its plan view. Keep the two elevations
        // aligned above it and print each view's actual scale in its caption.
        const bool ring = boltCircle(views.top).has_value();
        const double centerX = left + usable * (ring ? .68 : .73);
        const double topRatio = std::min({2 * (right - centerX - 6) / views.top.width,
            2 * (paper.height() - 60 - lowerY - 14) / views.top.height,
            2 * (lowerY - upperY - std::max(views.front.height, views.right.height) * scale / 2 - 22)
                / views.top.height});
        const double topScale = ring && topRatio > scale ? standardScale(topRatio).factor : scale;
        return {{{{centerX, upperY}, scale},
                 {{left + usable * .24, upperY}, scale},
                 {{centerX, lowerY}, topScale}}};
    }
    const double scale = chooseScale(views).factor;
    const auto point = [paper](double x, double y) {
        return QPointF(x * paper.width() / sheetWidth, y * paper.height() / sheetHeight);
    };
    return {{{point(211, 51), scale}, {point(77, 51), scale}, {point(211, 126), scale}}};
}

std::optional<SectionSettings> sectionSettings(const ModelViews& model)
{
    if (model.geometry && model.geometry->section) {
        const auto& section = model.geometry->section;
        return SectionSettings{section->plane, section->offset};
    }
    return std::nullopt;
}

void paintModelViews(QPainter& painter, const ModelViews& model, bool eskd)
{
    if (!model.geometry) {
        return;
    }
    const auto& cut = model.geometry->section;
    paintViews(painter, model.geometry->views, model.layout, model.dimensions, model.hiddenLines,
               cut ? &*cut : nullptr, true, model.local ? &*model.local : nullptr, model.showBase);
    paintAdditionalViews(painter, model);
    for (const auto& thread : model.threads) {
        if (!model.showBase[thread.view]) { continue; }
        const auto& place = model.layout[thread.view];
        const auto center = place.center + QPointF(thread.center.x(), -thread.center.y()) * place.scale;
        const auto radius = thread.diameter * place.scale / 2;
        pen(painter, .18);
        painter.setBrush(Qt::NoBrush);
        painter.drawArc(QRectF(center.x() - radius, center.y() - radius, 2*radius, 2*radius), 25*16, 270*16);
        const auto tip = center + QPointF(.7 * radius, -.7 * radius);
        const auto elbow = tip + QPointF(7, -7);
        painter.drawLine(tip, elbow);
        painter.drawLine(elbow, elbow + QPointF(30, 0));
        text(painter, {elbow.x(), elbow.y() - 5, 43, 5}, thread.designation, 3, Qt::AlignLeft, false);
    }
    if (model.detail) {
        const auto& detail = *model.detail;
        const auto& views = model.geometry->views;
        const auto& source = *std::array{&views.front, &views.right, &views.top}[detail.source];
        const auto& parent = model.layout[detail.source];
        const QPointF shift(detail.center.x(), -detail.center.y());
        const QPointF center = parent.center + shift * parent.scale;
        const double radius = detail.radius * parent.scale;
        pen(painter, .18);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(center, radius, radius);
        const double side = shift.x() > 0 ? -1 : 1;
        const auto tip = center + QPointF(side * radius, -radius) / std::sqrt(2.0);
        const auto elbow = tip + QPointF(side * 5, -5);
        painter.drawLine(tip, elbow);
        painter.drawLine(elbow, elbow + QPointF(side * 8, 0));
        const auto mark = eskd ? QStringLiteral("Б") : QCoreApplication::translate("DrawingSheet", "B");
        text(painter, {std::min(elbow.x(), elbow.x() + side * 8), elbow.y() - 5, 8, 5},
             mark, 4, Qt::AlignCenter, true);

        const auto& place = detail.placement;
        const auto zoomRadius = detail.radius * place.scale;
        QPainterPath region;
        region.addEllipse(place.center, zoomRadius, zoomRadius);
        painter.save();
        painter.setClipPath(region, Qt::IntersectClip);
        paintView(painter, source, place.center - shift * place.scale, place.scale, model.hiddenLines);
        painter.restore();
        pen(painter, .18);
        painter.drawEllipse(place.center, zoomRadius, zoomRadius);
        const auto ratio = place.scale >= 1 ? QStringLiteral("%1:1").arg(digits(place.scale))
                                           : QStringLiteral("1:%1").arg(digits(1 / place.scale));
        text(painter, {place.center.x() - 30, place.center.y() - zoomRadius - 8, 60, 6},
             QStringLiteral("%1 (%2)").arg(mark, ratio), 4, Qt::AlignCenter, true);
    }
}

QSizeF quickSheetSize(const SheetOptions& options)
{
    return options.eskd ? draftSize(newEskdDrawing()) : QSizeF(sheetWidth, sheetHeight);
}

static Draft quickEskdDraft(const Projections& views, const SheetOptions& options, const Section* section)
{
    auto draft = newEskdDrawing();
    draft.paper.font = options.font;
    draft.title = options.title;
    draft.number = options.designation;
    auto& model = draft.modelViews.emplace();
    model.layout = defaultViewLayout(views, draftSize(draft));
    model.geometry = std::make_shared<ModelProjection>(ModelProjection{
        views, section ? std::optional<Section>(*section) : std::nullopt});
    model.dimensions = options.dimensions;
    model.hiddenLines = options.hiddenLines;
    return draft;
}

void paintSheet(QPainter& painter, const QRectF& area, const Projections& views, const SheetOptions& options,
                const Section* section)
{
    if (options.eskd) {
        const auto draft = quickEskdDraft(views, options, section);
        const auto size = draftSize(draft);
        painter.save();
        painter.translate(area.topLeft());
        painter.scale(area.width() / size.width(), area.height() / size.height());
        paintDraft(painter, draft);
        painter.restore();
        return;
    }
    painter.save();
    painter.translate(area.topLeft());
    painter.scale(area.width() / sheetWidth, area.height() / sheetHeight);
    painter.setRenderHint(QPainter::Antialiasing);
    if (options.font != DrawingFont::Default) { painter.setFont(drawingLettering(options.font, 4)); }
    painter.fillRect(QRectF(0, 0, sheetWidth, sheetHeight), Qt::white);
    pen(painter, 0.5);
    painter.drawRect(QRectF(10, 10, 277, 190));
    painter.setClipRect(QRectF(10, 10, 277, 190), Qt::IntersectClip);
    const auto scale = chooseScale(views);
    const auto layout = defaultViewLayout(views, QSizeF(sheetWidth, sheetHeight));
    paintViews(painter, views, layout, options.dimensions, options.hiddenLines, section, false);
    titleBlock(painter, options, scale);
    painter.restore();
}

void savePdf(const QString& path, const Projections& views, const SheetOptions& options,
                const Section* section)
{
    if (options.eskd) {
        exportDraftPdf(path, quickEskdDraft(views, options, section));
        return;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        throw std::runtime_error(file.errorString().toStdString());
    }
    {
        QPdfWriter writer(&file);
        writer.setPageLayout(QPageLayout(QPageSize(QPageSize::A4), QPageLayout::Landscape,
                                         QMarginsF{}, QPageLayout::Millimeter));
        writer.setResolution(300);
        writer.setTitle(options.title);
        writer.setCreator(QStringLiteral("Graph3D"));
        QPainter painter;
        if (!painter.begin(&writer)) {
            throw std::runtime_error("Could not open the PDF painting device.");
        }
        paintSheet(painter, QRectF(0, 0, writer.width(), writer.height()), views, options, section);
        if (!painter.end()) {
            throw std::runtime_error("Could not finish the PDF drawing.");
        }
    }
    if (file.error() != QFileDevice::NoError || !file.commit()) {
        throw std::runtime_error(file.errorString().toStdString());
    }
}

}  // namespace graph3d::drawing
