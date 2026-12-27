#include "document/Flange.h"
#include "io/ProjectIO.h"

#include <BRepCheck_Analyzer.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>

#include <QCoreApplication>

#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

using namespace graph3d;
using namespace graph3d::document;
namespace {

void check(bool value, const char* message)
{
    if (!value) { throw std::runtime_error(message); }
}

template<typename F>
void rejects(F action, const char* message)
{
    try { action(); } catch (const std::invalid_argument&) { return; }
    throw std::runtime_error(message);
}

void verify(const Document& model, double expected, double density)
{
    check(model.objects().size() == 5 && !model.firstFailedOperation(), "invalid feature tree");
    for (const auto& feature : model.objects()) {
        check(feature.visible == (feature.id == 5), "only the final feature should be visible");
    }
    const auto& shape = model.find(5)->shape;
    TopTools_IndexedMapOfShape solids;
    TopExp::MapShapes(shape, TopAbs_SOLID, solids);
    check(solids.Extent() == 1 && BRepCheck_Analyzer(shape).IsValid(), "not one valid solid");
    const auto measurement = model.measure(5);
    check(std::abs(measurement.geometric.volumeMm3 - expected) < .001, "unexpected flange volume");
    check(measurement.massKg && std::abs(*measurement.massKg - expected * density / 1.e9) < 1.e-7,
        "unexpected calculated mass");
    const auto center = measurement.geometric.centerMm;
    check(std::hypot(center[0], center[1]) < 1.e-6, "unbalanced bolt circle");
}

void scenario(const QString& example)
{
    const auto pi = std::numbers::pi;
    const auto nominal = flangeMetrics({});
    check(std::abs(nominal.minimumWebMm - 10) < 1.e-9 && nominal.angularPitch == 90, "wrong clearance or spacing");
    check(std::abs(nominal.volumeMm3 - 30000*pi) < 1.e-6, "wrong analytical volume");
    for (const auto& bad : {FlangeDimensions{80,40,15,70,10,4}, FlangeDimensions{100,60,15,70,10,4},
            FlangeDimensions{100,40,15,70,10,24}, FlangeDimensions{100,40,15,70,10,1},
            FlangeDimensions{100,40,15,70,10,101}, FlangeDimensions{100,40,0},
            FlangeDimensions{std::numeric_limits<double>::quiet_NaN()}}) {
        rejects([&] { flangeMetrics(bad); }, "invalid or intersecting flange accepted");
    }
    auto part = makeFlange({}, "Carbon steel");
    verify(part, 30000*pi, 7850);
    check(!part.canUndo(), "factory leaked its construction history");
    Document target;
    check(target.applyPrepared(std::move(part), 0), "failed to apply flange as one edit");
    check(target.undo() && target.objects().empty() && target.redo(), "flange undo/redo failed");
    verify(target, 30000*pi, 7850);
    auto config = target.configuration();
    config.variables.at("thickness") = "20";
    config.variables.at("count") = "6";
    config.variables.at("pcd") = "76";
    check(target.setConfiguration(config), "reconfiguration failed");
    verify(target, 39000*pi, 7850);
    const auto hole = std::get<Hole>(target.effectiveParameters(4));
    check(hole.face.center[0] == 38, "pitch diameter did not drive the hole position");
    const auto revision = target.revision();
    auto invalid = config;
    invalid.variables.at("pcd") = "96";
    rejects([&] { target.setConfiguration(invalid); }, "outside mounting hole was accepted");
    check(revision == target.revision() && target.configuration() == config, "bad parameter modified the document");
    invalid = config;
    invalid.variables.at("count") = "25";
    rejects([&] { target.setConfiguration(invalid); }, "overlapping rotated holes became slots");
    check(target.revision() == revision, "bad pattern was committed");
    config.variables.at("outer") = "60";
    config.variables.at("bore") = "20";
    config.variables.at("pcd") = "40";
    config.variables.at("hole") = "6";
    check(target.setConfiguration(config), "failed to move a formerly out-of-bounds center");
    verify(target, 20 * (30*30 - 10*10 - 6*3*3) * pi, 7850);
    verify(io::decodeProject(io::encodeProject(target, {})), 14920*pi, 7850);
    auto sample = io::openProject(example);
    verify(sample, 30000*pi, 7850);
    check(sample.selectVariant("H20-N4"), "could not select H20-N4");
    verify(sample, 40000*pi, 7850);
    check(sample.selectVariant("H20-N6"), "could not select H20-N6");
    verify(sample, 39000*pi, 7850);
    check(sample.selectVariant("H15-N4"), "could not select H15-N4");
    verify(sample, 30000*pi, 7850);
    verify(makeFlange({120, 60, 12, 90, 8, 8}, "Aluminium 6061"), 12*(3600-900-8*16)*pi, 2700);
}

}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        scenario(app.arguments().at(1));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    } catch (const Standard_Failure& error) {
        std::cerr << error.GetMessageString() << '\n';
    }
    return 1;
}
