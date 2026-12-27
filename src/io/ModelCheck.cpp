#include "io/ModelCheck.h"

#include "io/Exchange.h"
#include "io/FileIO.h"

#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>

#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace graph3d::io {
namespace {

QJsonArray point(const geometry::Point3& p) { return {p[0], p[1], p[2]}; }

QJsonObject summarize(const TopoDS_Shape& shape)
{
    TopTools_IndexedMapOfShape solids;
    TopExp::MapShapes(shape, TopAbs_SOLID, solids);
    if (solids.IsEmpty() || !BRepCheck_Analyzer(shape).IsValid()) {
        fileError(QStringLiteral("Expected valid solid geometry."));
    }
    Bnd_Box bounds;
    BRepBndLib::AddOptimal(shape, bounds, false, false);
    if (bounds.IsVoid() || bounds.IsOpen()) { fileError(QStringLiteral("The bounding box is not finite.")); }
    double x0, y0, z0, x1, y1, z1;
    bounds.Get(x0, y0, z0, x1, y1, z1);
    GProp_GProps surface;
    BRepGProp::SurfaceProperties(shape, surface);
    if (!std::isfinite(surface.Mass()) || surface.Mass() <= 0.) { fileError(QStringLiteral("Invalid surface area.")); }
    return {{"solid_count", solids.Extent()}, {"min_mm", QJsonArray{x0, y0, z0}},
            {"max_mm", QJsonArray{x1, y1, z1}}, {"size_mm", QJsonArray{x1-x0, y1-y0, z1-z0}},
            {"area_mm2", surface.Mass()}};
}

QJsonObject checkExecution(const ModelSource& source, const QString& variant, int bodyId)
{
    auto model = source.document.workingCopy();
    model.selectVariant(variant.toStdString());
    if (bodyId && !model.find(bodyId)) { fileError(QStringLiteral("Body #%1 not found.").arg(bodyId)); }
    QJsonArray measurements;
    QJsonArray issues;
    for (const auto& item : model.objects()) {
        if (item.status != document::Status::Ready) {
            issues.append(QJsonObject{{"id", item.id}, {"error", QString::fromStdString(item.error)},
                {"status", item.status == document::Status::Blocked ? "blocked" : "failed"}});
            continue;
        }
        if (bodyId ? item.id != bodyId : (!item.visible || !document::isBody(item.parameters))) { continue; }
        try {
            measurements.append(bodyReport(model, item.id));
        } catch (const std::exception& error) {
            issues.append(QJsonObject{{"id", item.id}, {"status", "invalid"}, {"error", QString::fromUtf8(error.what())}});
        }
    }
    if (measurements.isEmpty() && issues.isEmpty()) {
        issues.append(QJsonObject{{"error", "No visible solid body. Specify --body to check a hidden result."}});
    }
    return {{"variant", variant}, {"status", issues.isEmpty() ? "ok" : "failed"},
            {"operations", static_cast<qint64>(model.objects().size())}, {"bodies", measurements}, {"issues", issues}};
}

}  // namespace

QJsonObject bodyReport(const document::Document& model, int bodyId)
{
    const auto* item = model.find(bodyId);
    if (!item || !canProjectBody(*item)) { fileError(QStringLiteral("Body #%1 is not ready.").arg(bodyId)); }
    const auto measured = model.measure(bodyId);
    auto result = summarize(item->shape);
    result.insert("body", bodyId);
    result.insert("name", QString::fromStdString(item->properties.name));
    result.insert("designation", QString::fromStdString(item->properties.designation));
    result.insert("volume_mm3", measured.geometric.volumeMm3);
    result.insert("centroid_mm", point(measured.geometric.centerMm));
    result.insert("missing_densities", measured.missingDensities);
    result.insert("mass_kg", measured.massKg ? QJsonValue(*measured.massKg) : QJsonValue(QJsonValue::Null));
    if (measured.centerMm) { result.insert("center_of_mass_mm", point(*measured.centerMm)); }
    return result;
}

QStringList variantSelection(const document::Document& model, QStringList names, bool includeBase)
{
    if (names.contains(QString{})) { fileError(QStringLiteral("Use --base to select the base model.")); }
    if (names.isEmpty() && !includeBase) {
        for (const auto& [name, overrides] : model.configuration().variants) {
            names << QString::fromStdString(name);
        }
        includeBase = names.isEmpty();
    }
    names.removeDuplicates();
    if (includeBase) { names.prepend(QString{}); }
    return names;
}

QJsonObject checkModel(const ModelSource& source, QStringList variants, bool includeBase, int bodyId)
{
    const auto selected = variantSelection(source.document, std::move(variants), includeBase);
    QJsonArray rows;
    int failed = 0;
    for (const auto& name : selected) {
        QJsonObject row{{"variant", name}, {"status", "failed"}};
        try {
            row = checkExecution(source, name, bodyId);
        } catch (const Standard_Failure& error) {
            row.insert("error", QString::fromUtf8(error.GetMessageString() ? error.GetMessageString() : "Open CASCADE failure"));
        } catch (const std::exception& error) {
            row.insert("error", QString::fromUtf8(error.what()));
        }
        if (row.value("status") != "ok") { ++failed; }
        rows.append(row);
    }
    return {{"input", source.path}, {"checked", rows.size()}, {"failed", failed},
            {"status", failed ? "failed" : "ok"}, {"variants", rows}};
}

QJsonObject checkStepTransfer(const QJsonObject& expected, const QString& stepPath)
{
    const auto shape = readStep(stepPath);
    auto actual = summarize(shape);
    GProp_GProps volume;
    BRepGProp::VolumeProperties(shape, volume, true);
    actual.insert("volume_mm3", volume.Mass());
    bool matches = actual.value("solid_count") == expected.value("solid_count");
    double maxError = 0;
    for (const auto* key : {"min_mm", "max_mm"}) {
        const auto before = expected.value(key).toArray();
        const auto after = actual.value(key).toArray();
        for (int i = 0; i < 3; ++i) {
            maxError = std::max(maxError, std::abs(before.at(i).toDouble() - after.at(i).toDouble()));
        }
    }
    const auto nominal = expected.value("volume_mm3").toDouble();
    const auto volumeError = std::abs(nominal - volume.Mass());
    if (!matches || maxError > .001 || !std::isfinite(volumeError)
        || volumeError > std::max(.001, std::abs(nominal) * 1.e-6)) {
        fileError(QStringLiteral("STEP round trip changed the solid count, bounding box or volume."));
    }
    actual.insert("max_bounds_error_mm", maxError);
    actual.insert("volume_error_mm3", volumeError);
    actual.insert("status", "ok");
    return actual;
}

}  // namespace graph3d::io
