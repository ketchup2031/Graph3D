#include "geometry/BodyTransform.h"

#include <BRepBuilderAPI_Transform.hxx>
#include <BRep_Builder.hxx>
#include <Precision.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>
#include <gp.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <cmath>
#include <numbers>
#include <stdexcept>
#include <type_traits>

namespace graph3d::geometry {
namespace {

gp_Dir direction(ModelAxis axis)
{
    switch (axis) {
    case ModelAxis::X: return gp::DX();
    case ModelAxis::Y: return gp::DY();
    case ModelAxis::Z: return gp::DZ();
    }
    throw std::invalid_argument("Select a model axis.");
}

gp_Dir normal(Plane plane)
{
    switch (plane) {
    case Plane::XY: return gp::DZ();
    case Plane::XZ: return gp::DY();
    case Plane::YZ: return gp::DX();
    }
    throw std::invalid_argument("Select a mirror plane.");
}

template<class TransformAt>
TopoDS_Shape makeArray(const TopoDS_Shape& body, int count, TransformAt transformAt)
{
    if (count < 2 || count > maxArrayInstances) {
        throw std::invalid_argument("An array needs 2 to 100 instances.");
    }
    constexpr int maxSolids = 1000;
    int solids = 0;
    for (TopExp_Explorer explorer(body, TopAbs_SOLID); explorer.More(); explorer.Next()) {
        if (++solids > maxSolids / count) {
            throw std::invalid_argument("An array can contain at most 1000 solids.");
        }
    }

    BRep_Builder builder;
    TopoDS_Compound array;
    builder.MakeCompound(array);
    builder.Add(array, body);
    for (int i = 1; i < count; ++i) {
        // Rigid copies can share topology and carry their own locations.
        builder.Add(array, BRepBuilderAPI_Transform(body, transformAt(i)).Shape());
    }
    return array;
}

}  // namespace

std::vector<gp_Trsf> circularPlacements(const CircularPattern& pattern, int count)
{
    if (count < 2 || count > maxArrayInstances) {
        throw std::invalid_argument("Use 2 to 100 pattern instances.");
    }
    const auto sweep = pattern.sweep;
    if (!std::isfinite(sweep) || std::abs(sweep) < 1.e-6 || std::abs(sweep) > 360) {
        throw std::invalid_argument("Enter a nonzero sweep between -360 and 360 degrees.");
    }
    const auto& p = pattern.origin;
    for (const auto coordinate : p) {
        if (!std::isfinite(coordinate) || std::abs(coordinate) > 1.e8) {
            throw std::invalid_argument("Enter a valid point on the rotation axis.");
        }
    }
    const gp_Ax1 axis(gp_Pnt(p[0], p[1], p[2]), direction(pattern.axis));
    const auto intervals = std::abs(sweep) == 360 ? count : count - 1;
    const auto step = (sweep / intervals) * std::numbers::pi / 180;
    std::vector<gp_Trsf> placements(count - 1);
    for (int i = 1; i < count; ++i) { placements[i - 1].SetRotation(axis, i * step); }
    return placements;
}

TopoDS_Shape transformBody(const TopoDS_Shape& body, const BodyTransform& parameters)
{
    if (body.IsNull() || !TopExp_Explorer(body, TopAbs_SOLID).More()) {
        throw std::invalid_argument("Select a solid body.");
    }
    return std::visit([&body](const auto& operation) -> TopoDS_Shape {
        using Type = std::decay_t<decltype(operation)>;
        if constexpr (std::is_same_v<Type, LinearArray>) {
            if (!std::isfinite(operation.spacing) || std::abs(operation.spacing) <= Precision::Confusion()
                || !std::isfinite(operation.spacing * operation.count)) {
                throw std::invalid_argument("Enter a finite, nonzero spacing.");
            }
            const gp_Vec step = gp_Vec(direction(operation.axis)) * operation.spacing;
            return makeArray(body, operation.count, [&step](int i) {
                gp_Trsf move;
                move.SetTranslation(step * i);
                return move;
            });
        } else if constexpr (std::is_same_v<Type, PolarArray>) {
            if (!std::isfinite(operation.sweep) || operation.sweep <= 0 || operation.sweep > 360) {
                throw std::invalid_argument("Enter a sweep greater than 0 and up to 360 degrees.");
            }
            const auto transforms = circularPlacements({operation.axis, {}, operation.sweep}, operation.count);
            return makeArray(body, operation.count, [&](int i) { return transforms[i - 1]; });
        } else {
            if (!std::isfinite(2 * operation.offset)) {
                throw std::invalid_argument("Enter a finite mirror plane offset.");
            }
            const auto perpendicular = normal(operation.plane);
            const auto origin = gp::Origin().Translated(gp_Vec(perpendicular) * operation.offset);
            gp_Trsf reflect;
            reflect.SetMirror(gp_Ax2(origin, perpendicular));
            return BRepBuilderAPI_Transform(body, reflect).Shape();
        }
    }, parameters);
}

}  // namespace graph3d::geometry
