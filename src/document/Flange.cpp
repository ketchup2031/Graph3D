#include "document/Flange.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace graph3d::document {
namespace {

std::string formula(double value)
{
    char buffer[48];
    const auto converted = std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (converted.ec != std::errc{}) { throw std::invalid_argument("Invalid flange dimension."); }
    return {buffer, converted.ptr};
}

}  // namespace

FlangeMetrics flangeMetrics(const FlangeDimensions& d)
{
    for (const auto length : {d.outer, d.bore, d.thickness, d.pitchDiameter, d.holeDiameter}) {
        if (!std::isfinite(length) || length < .01 || length > 100000) {
            throw std::invalid_argument("Flange dimensions must be between 0.01 and 100000 mm.");
        }
    }
    if (d.count < 2 || d.count > geometry::maxArrayInstances) {
        throw std::invalid_argument("Use 2 to 100 pattern instances.");
    }
    constexpr double tolerance = 1.e-5;
    const auto outerWeb = (d.outer - d.pitchDiameter - d.holeDiameter) / 2;
    const auto innerWeb = (d.pitchDiameter - d.bore - d.holeDiameter) / 2;
    const auto between = d.pitchDiameter * std::sin(std::numbers::pi / d.count) - d.holeDiameter;
    if (outerWeb <= tolerance) {
        throw std::invalid_argument("The mounting holes touch or cross the outer edge. Reduce the pitch diameter.");
    }
    if (innerWeb <= tolerance) {
        throw std::invalid_argument("The mounting holes touch or cross the bore. Increase the pitch diameter.");
    }
    if (between <= tolerance) {
        throw std::invalid_argument("Adjacent holes touch or overlap. Reduce the hole count or diameter.");
    }
    const auto area = std::numbers::pi / 4 * (d.outer*d.outer - d.bore*d.bore - d.count*d.holeDiameter*d.holeDiameter);
    return {area * d.thickness, std::min({outerWeb, innerWeb, between}), 360. / d.count};
}

Document makeFlange(const FlangeDimensions& d, std::string_view material)
{
    const auto expected = flangeMetrics(d);
    geometry::Sketch sketch;
    sketch.entities = {geometry::Circle{{0, 0}, d.outer / 2}};
    sketch.constraints = {{geometry::ConstraintKind::Diameter, {0, 0}, {}, d.outer},
                          {geometry::ConstraintKind::FixPoint, {0, 0}, {}, 0, {}, {}, {0, 0}}};
    // Both holes start on the invariant XY plane, even when thickness changes.
    const Hole bore{2, {{0, 0, 0}, {0, 0, -1}}, {d.bore, d.thickness, true}};
    const Hole seed{3, {{d.pitchDiameter / 2, 0, 0}, {0, 0, -1}}, {d.holeDiameter, d.thickness, true}};
    const FeaturePattern pattern{4, d.count, {}, 0, false, geometry::CircularPattern{}};
    Configuration config;
    config.variables = {{"outer", formula(d.outer)}, {"bore", formula(d.bore)}, {"thickness", formula(d.thickness)},
        {"pcd", formula(d.pitchDiameter)}, {"hole", formula(d.holeDiameter)}, {"count", std::to_string(d.count)}};
    config.bindings = {{1, {{"dimension.1", "outer"}}}, {2, {{"distance", "thickness"}}},
        {3, {{"diameter", "bore"}}}, {4, {{"diameter", "hole"}, {"centerX", "pcd / 2"}}},
        {5, {{"count", "count"}}}};
    auto model = Document::fromDefinitions({{sketch, false}, {Extrude{1, d.thickness}, false},
        {bore, false}, {seed, false}, {pattern, true}}, std::move(config));
    if (const auto* failure = model.firstFailedOperation()) { throw std::invalid_argument(failure->error); }
    const auto actual = model.measure(5).geometric.volumeMm3;
    if (!std::isfinite(actual) || std::abs(actual - expected.volumeMm3) > std::max(1.e-5, 1.e-7 * expected.volumeMm3)) {
        throw std::invalid_argument("The flange volume does not match the specified hole pattern.");
    }
    model.setCatalogMaterial(5, material);
    model.clearHistory();
    return model;
}

}  // namespace graph3d::document
