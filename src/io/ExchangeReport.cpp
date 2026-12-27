#include "io/ExchangeReport.h"

#include "drawing/DraftCurves.h"
#include "io/DraftIO.h"
#include "io/DxfIO.h"
#include "io/Exchange.h"
#include "io/FileIO.h"
#include "io/ProjectIO.h"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListOfShape.hxx>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QLineF>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <tuple>

namespace graph3d::io {
namespace {

namespace draw = graph3d::drawing;

QString extension(const QString& path) { return QFileInfo(path).suffix().toLower(); }
bool step(const QString& kind) { return kind == "step" || kind == "stp"; }
bool cadDrawing(const QString& kind) { return kind == "dxf" || kind == "dwg"; }

QJsonObject counts(const QMap<QString, int>& entries)
{
    QJsonObject result;
    for (auto it = entries.cbegin(); it != entries.cend(); ++it) { result.insert(it.key(), it.value()); }
    return result;
}

class Report {
public:
    void changed(QString code, QJsonObject detail = {})
    {
        detail.insert("code", std::move(code));
        detail.insert("severity", "difference");
        findings_.append(detail);
        changed_ = true;
    }

    void uncertain(QString code, QJsonObject detail = {})
    {
        detail.insert("code", std::move(code));
        detail.insert("severity", "unverified");
        findings_.append(detail);
        unverified_ = true;
    }

    QJsonObject result(QString kind, QJsonObject reference, QJsonObject received) const
    {
        return {{"type", kind}, {"status", changed_ ? "different" : unverified_ ? "inconclusive" : "match"},
                {"reference", reference}, {"received", received}, {"findings", findings_}};
    }

private:
    QJsonArray findings_;
    bool changed_ = false, unverified_ = false;
};

struct Bounds {
    std::array<double, 6> coordinates{};

    QJsonArray json() const
    {
        QJsonArray array;
        for (auto coordinate : coordinates) { array.append(coordinate); }
        return array;
    }
};

Bounds bounds(const TopoDS_Shape& shape)
{
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, false, false);
    auto result = Bounds{};
    auto& [x0, y0, z0, x1, y1, z1] = result.coordinates;
    box.Get(x0, y0, z0, x1, y1, z1);
    return result;
}

double volume(const TopoDS_Shape& shape)
{
    GProp_GProps mass;
    BRepGProp::VolumeProperties(shape, mass, true);
    return std::abs(mass.Mass());
}

double area(const TopoDS_Shape& shape)
{
    GProp_GProps mass;
    BRepGProp::SurfaceProperties(shape, mass);
    return mass.Mass();
}

struct Solid {
    TopoDS_Shape shape;
    Bounds limits;
    double volume = 0;
    double area = 0;
};

struct ModelAudit {
    std::vector<Solid> solids;
    QStringList names, hierarchy, colors;
    int openGeometry = 0;

    void visit(const document::ExchangeNode& node, int depth)
    {
        const auto name = QString::fromStdString(node.properties.name);
        if (!name.isEmpty()) { names.append(name); }
        hierarchy.append(QStringLiteral("%1/%2").arg(depth).arg(node.children.size()));
        if (node.properties.color) {
            const auto& c = *node.properties.color;
            colors.append(QStringLiteral("%1:%2:%3").arg(qRound(c[0] * 255)).arg(qRound(c[1] * 255)).arg(qRound(c[2] * 255)));
        }
        if (!node.children.empty()) {
            for (const auto& child : node.children) { visit(child, depth + 1); }
            return;
        }
        TopTools_IndexedMapOfShape bodies;
        TopExp::MapShapes(node.shape, TopAbs_SOLID, bodies);
        if (bodies.IsEmpty()) { ++openGeometry; }
        for (int i = 1; i <= bodies.Extent(); ++i) {
            const auto& shape = bodies(i);
            solids.push_back({shape, bounds(shape), volume(shape), area(shape)});
        }
    }

    explicit ModelAudit(const QString& path)
    {
        for (const auto& root : readStepTree(path)) { visit(root, 0); }
        names.sort();
        hierarchy.sort();
        colors.sort();
        std::ranges::sort(solids, [](const Solid& a, const Solid& b) {
            return std::tie(a.limits.coordinates, a.volume, a.area) < std::tie(b.limits.coordinates, b.volume, b.area);
        });
    }

    QJsonObject summary() const
    {
        QJsonArray geometry;
        double total = 0;
        for (const auto& solid : solids) {
            total += solid.volume;
            if (geometry.size() < 64) {
                geometry.append(QJsonObject{{"bounds_mm", solid.limits.json()}, {"volume_mm3", solid.volume}});
            }
        }
        return {{"solid_count", static_cast<qint64>(solids.size())}, {"volume_mm3", total}, {"first_solids", geometry},
                {"open_geometry_nodes", openGeometry}, {"assembly_nodes", hierarchy.size()}, {"named_nodes", names.size()},
                {"colored_nodes", colors.size()}};
    }
};

QJsonObject compareStep(const QString& reference, const QString& received, double tolerance)
{
    const ModelAudit first(reference), second(received);
    Report report;
    const auto compare = [&](const char* code, const auto& a, const auto& b) {
        if (a != b) {
            report.changed(code, {{"reference", QJsonArray::fromStringList(a)}, {"received", QJsonArray::fromStringList(b)}});
        }
    };
    compare("step.assembly_structure", first.hierarchy, second.hierarchy);
    compare("step.component_names", first.names, second.names);
    compare("step.colors", first.colors, second.colors);
    if (first.solids.size() != second.solids.size()) {
        report.changed("step.solid_count", {{"reference", static_cast<qint64>(first.solids.size())},
                                           {"received", static_cast<qint64>(second.solids.size())}});
    }
    if (first.openGeometry || second.openGeometry) {
        report.uncertain("step.open_geometry", {{"reference", first.openGeometry}, {"received", second.openGeometry}});
    }
    std::vector<bool> used(second.solids.size());
    int missing = 0, overlapDifferences = 0, unchecked = 0, checks = 0;
    for (const auto& a : first.solids) {
        const auto low = std::ranges::lower_bound(second.solids, a.limits.coordinates.front() - tolerance, {},
            [](const Solid& item) { return item.limits.coordinates.front(); });
        auto candidate = second.solids.end();
        double best = std::numeric_limits<double>::infinity();
        for (auto it = low; it != second.solids.end() && it->limits.coordinates.front() <= a.limits.coordinates.front() + tolerance; ++it) {
            if (used[it - second.solids.begin()]) { continue; }
            double distance = 0;
            for (std::size_t j = 0; j < a.limits.coordinates.size(); ++j) {
                distance = std::max(distance, std::abs(a.limits.coordinates[j] - it->limits.coordinates[j]));
            }
            const auto massTolerance = std::max(1.e-9, tolerance * std::max(a.area, it->area));
            const auto massDifference = std::abs(a.volume - it->volume);
            if (distance > tolerance || massDifference > massTolerance) { continue; }
            const auto score = distance / tolerance + massDifference / massTolerance;
            if (score < best) { best = score; candidate = it; }
        }
        if (candidate == second.solids.end()) {
            if (++missing <= 12) {
                report.changed("step.solid_bounds_or_volume", {{"reference_bounds_mm", a.limits.json()},
                                                               {"reference_volume_mm3", a.volume}});
            }
            continue;
        }
        used[candidate - second.solids.begin()] = true;
        if (checks++ >= 64) { ++unchecked; continue; }
        try {
            TopTools_ListOfShape arguments, tools;
            arguments.Append(a.shape);
            tools.Append(candidate->shape);
            BRepAlgoAPI_Common common;
            common.SetArguments(arguments);
            common.SetTools(tools);
            common.SetNonDestructive(true);
            common.SetFuzzyValue(std::min(tolerance * .1, .001));
            common.Build();
            if (!common.IsDone() || common.HasErrors() || common.Shape().IsNull()) { ++unchecked; continue; }
            const auto mismatch = a.volume + candidate->volume - 2 * volume(common.Shape());
            const auto limit = std::max(1.e-9, tolerance * std::max(a.area, candidate->area));
            if (mismatch > limit && ++overlapDifferences <= 12) {
                report.changed("step.solid_geometry", {{"bounds_mm", a.limits.json()}, {"different_volume_mm3", mismatch},
                                                        {"allowed_volume_mm3", limit}});
            }
        } catch (const Standard_Failure&) {
            ++unchecked;
        }
    }
    if (missing > 12 || overlapDifferences > 12) {
        report.changed("step.more_differences", {{"unmatched", missing}, {"geometry_differences", overlapDifferences}});
    }
    if (unchecked) { report.uncertain("step.solid_overlap_not_checked", {{"count", unchecked}}); }
    return report.result("step", first.summary(), second.summary());
}

enum class DrawingCategory { Line, Arc, Circle, Dimension, Label, Hatch };

struct DrawingMark {
    DrawingCategory kind;
    QPointF a, b, middle;
    double radius = 0;
    QString notation, layer;
    draw::DraftStroke stroke;

    QPointF keyPoint() const { return (a + b) / 2; }
};

void addMarks(std::vector<DrawingMark>& result, const draw::DraftItem& item, QPointF offset, const QString& layer)
{
    using enum draw::DraftKind;
    if (item.kind == Fragment) {
        for (const auto& child : item.fragment) { addMarks(result, child, offset + item.a, layer); }
    } else if (draw::isDimension(item.kind)) {
        const bool angular = item.kind == Angular && !item.points.empty();
        // Use the reference points, not the label location, to match a dimension.
        // The label location and override text are checked as formatting below.
        const auto a = angular ? item.b : item.a;
        const auto b = angular ? item.points.front() : item.b;
        result.push_back({DrawingCategory::Dimension, a + offset, b + offset,
            (angular ? item.a : item.label) + offset, 0,
            item.text.isEmpty() ? draw::draftDimensionText(item) : item.text, layer, item.stroke});
    } else if (item.kind == Text) {
        result.push_back({DrawingCategory::Label, item.a + offset, item.a + offset, {}, 0, item.text, layer, item.stroke});
    } else if (item.kind == Hatch) {
        for (const auto& loop : item.loops) {
            for (std::size_t i = 0; i < loop.size(); ++i) {
                result.push_back({DrawingCategory::Hatch, loop[i] + offset, loop[(i + 1) % loop.size()] + offset,
                                  {}, 0, item.text, layer, item.stroke});
            }
        }
    } else {
        for (const auto& curve : draw::draftCurves(item)) {
            if (curve.radius > 0 && std::abs(std::abs(curve.sweep) - 2 * std::numbers::pi) < 1.e-7) {
                result.push_back({DrawingCategory::Circle, curve.a + offset, curve.a + offset, {},
                                  curve.radius, {}, layer, item.stroke});
            } else {
                result.push_back({curve.radius > 0 ? DrawingCategory::Arc : DrawingCategory::Line,
                    curve.at(0) + offset, curve.at(1) + offset, curve.at(.5) + offset, curve.radius, {}, layer, item.stroke});
            }
        }
    }
}

const char* categoryName(DrawingCategory kind)
{
    switch (kind) {
    case DrawingCategory::Line: return "lines";
    case DrawingCategory::Arc: return "arcs";
    case DrawingCategory::Circle: return "circles";
    case DrawingCategory::Dimension: return "dimensions";
    case DrawingCategory::Label: return "text";
    case DrawingCategory::Hatch: return "hatch_edges";
    }
    return "other";
}

struct SheetAudit {
    std::vector<DrawingMark> marks;
    QStringList layers;
    QJsonObject summary;

    SheetAudit(const draw::Draft& sheet, QPointF shift)
    {
        for (const auto& layer : sheet.layers) {
            if (layer.name.isEmpty() || layer.name == "0") { continue; }
            layers << QStringLiteral("%1 · %2 · %3").arg(layer.name,
                layer.visible ? "visible" : "hidden", layer.locked ? "locked" : "editable");
        }
        layers.sort();
        QMap<QString, int> categories;
        for (const auto& item : sheet.items) {
            const auto name = sheet.layers.at(item.layer).name;
            addMarks(marks, item, -shift, name.isEmpty() || name == "0" ? QString{} : name);
        }
        for (const auto& mark : marks) { ++categories[QString::fromLatin1(categoryName(mark.kind))]; }
        summary = {{"layout", sheet.title}, {"geometry", counts(categories)}, {"layers", QJsonArray::fromStringList(layers)}};
    }
};

using Cell = std::pair<qint64, qint64>;

void compareSheet(Report& report, const SheetAudit& a, const SheetAudit& b, int sheet, double tolerance)
{
    if (a.layers != b.layers) {
        report.changed("drawing.layers", {{"sheet", sheet}, {"reference", QJsonArray::fromStringList(a.layers)},
                                                {"received", QJsonArray::fromStringList(b.layers)}});
    }
    const auto cell = [&](QPointF p) -> Cell {
        const auto index = [&](double coordinate) {
            const auto value = std::floor(coordinate / tolerance);
            if (!std::isfinite(value) || std::abs(value) > 9.e18) {
                fileError(QStringLiteral("Drawing coordinates are too large for this comparison tolerance."));
            }
            return static_cast<qint64>(value);
        };
        return {index(p.x()), index(p.y())};
    };
    QHash<Cell, QList<qsizetype>> indexed;
    for (qsizetype i = 0; i < static_cast<qsizetype>(b.marks.size()); ++i) {
        indexed[cell(b.marks[i].keyPoint())].append(i);
    }
    const auto distance = [](QPointF a, QPointF b) { return QLineF(a, b).length(); };
    const auto closePoint = [&](QPointF a, QPointF b) { return distance(a, b) <= tolerance; };
    const auto sameStyle = [&](const auto& before, const auto& after) {
        return before.layer == after.layer && before.stroke == after.stroke && before.notation == after.notation
            && (before.kind != DrawingCategory::Dimension || closePoint(before.middle, after.middle));
    };
    std::vector<bool> used(b.marks.size());
    QMap<QString, int> missing, added, changed;
    for (const auto& mark : a.marks) {
        const auto [x, y] = cell(mark.keyPoint());
        qsizetype best = -1;
        double score = std::numeric_limits<double>::infinity();
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                const auto group = indexed.constFind({x + dx, y + dy});
                if (group == indexed.cend()) { continue; }
                for (const auto i : *group) {
                    if (used[i]) { continue; }
                    const auto& other = b.marks[i];
                    if (mark.kind != other.kind || std::abs(mark.radius - other.radius) > tolerance
                        || (mark.kind == DrawingCategory::Arc && !closePoint(mark.middle, other.middle))) { continue; }
                    if (!(closePoint(mark.a, other.a) && closePoint(mark.b, other.b))
                        && !(closePoint(mark.a, other.b) && closePoint(mark.b, other.a))) {
                        continue;
                    }
                    const auto rank = (sameStyle(mark, other) ? 0 : 2 * tolerance) + distance(mark.keyPoint(), other.keyPoint());
                    if (rank < score) { best = i; score = rank; }
                }
            }
        }
        const auto type = QString::fromLatin1(categoryName(mark.kind));
        if (best < 0) { ++missing[type]; }
        else {
            used[best] = true;
            if (!sameStyle(mark, b.marks[best])) { ++changed[type]; }
        }
    }
    for (std::size_t i = 0; i < b.marks.size(); ++i) {
        if (!used[i]) { ++added[QString::fromLatin1(categoryName(b.marks[i].kind))]; }
    }
    if (!missing.isEmpty() || !added.isEmpty()) {
        report.changed("drawing.geometry_or_dimension_references", {{"sheet", sheet}, {"missing", counts(missing)}, {"added", counts(added)}});
    }
    if (!changed.isEmpty()) {
        report.changed("drawing.layer_style_or_dimension_text", {{"sheet", sheet}, {"changed", counts(changed)}});
    }
}

QJsonObject compareDrawings(const QString& reference, const QString& received, double tolerance)
{
    const auto load = [](const QString& path) { return extension(path) == "dxf" ? importDxf(path) : importDwg(path); };
    const auto first = load(reference), second = load(received);
    const auto audit = [](const DxfDrawing& input) {
        std::vector<SheetAudit> result;
        result.emplace_back(input.drawing, input.sheetShifts.at(0));
        for (std::size_t i = 0; i < input.drawing.additionalSheets.size(); ++i) {
            result.emplace_back(input.drawing.additionalSheets[i], input.sheetShifts.at(i + 1));
        }
        return result;
    };
    const auto a = audit(first), b = audit(second);
    Report report;
    if (!first.losses.isEmpty() || !second.losses.isEmpty()) {
        report.uncertain("drawing.unsupported_input", {{"reference", counts(first.losses)}, {"received", counts(second.losses)}});
    }
    if (first.assumedMillimetres || second.assumedMillimetres) {
        report.uncertain("drawing.units_assumed_mm", {{"reference", first.assumedMillimetres}, {"received", second.assumedMillimetres}});
    }
    if (a.size() != b.size()) {
        report.changed("drawing.sheet_count", {{"reference", static_cast<qint64>(a.size())}, {"received", static_cast<qint64>(b.size())}});
    }
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        compareSheet(report, a[i], b[i], static_cast<int>(i + 1), tolerance);
    }
    const auto overview = [](const auto& sheets) {
        QJsonArray result;
        for (const auto& sheet : sheets) { result.append(sheet.summary); }
        return QJsonObject{{"sheets", result}};
    };
    return report.result("drawing", overview(a), overview(b));
}

}  // namespace

QJsonObject exportForExchange(const QString& input, const QString& output, bool allSheets)
{
    const auto from = extension(input), to = extension(output);
    const QFileInfo target(output);
    if (target.exists() || target.isSymLink()) { fileError(QStringLiteral("Choose a new exchange file name.")); }
    const bool modelOutput = step(to) || to == "stl" || to == "iges" || to == "igs";
    if ((allSheets && to != "dxf") || (modelOutput && from != "graph3d") || (cadDrawing(to) && from != "g3draw")
        || (!modelOutput && !cadDrawing(to))) {
        fileError(QStringLiteral("Export .graph3d to STEP, STL or IGES, or .g3draw to DXF/DWG. Only DXF supports --all-sheets."));
    }
    QTemporaryDir stage(target.absoluteDir().filePath(".graph3d-exchange-XXXXXX"));
    if (!stage.isValid()) { fileError(QStringLiteral("The output folder must exist and be writable.")); }
    const auto staged = stage.filePath(QStringLiteral("exchange.") + to);
    QJsonObject losses;
    QJsonArray notes;
    if (to == "stl" || to == "iges" || to == "igs") {
        const auto model = openProject(input);
        exportVisible(staged, model, to == "stl" ? ExchangeFormat::Stl : ExchangeFormat::Iges);
        notes.append(to == "stl" ? "Binary triangle mesh. Interpret coordinates in millimetres. STL does not store units."
                                : "IGES transfers visible solid geometry without the assembly hierarchy.");
        notes.append("Keep the native project to edit features, variables, names, materials and variants.");
    } else if (step(to)) {
        const auto model = openProject(input);
        exportVisible(staged, model, ExchangeFormat::Step);
        notes.append("STEP exports geometry, available assembly hierarchy, names and colors. "
                     "Feature history, formulas, variants and drawing associations stay in the native project.");
    } else {
        const auto draft = openDraft(input);
        losses = counts(to == "dwg" ? exportDwg(staged, draft) : exportDxfReport(staged, draft, allSheets));
        if (to == "dxf" && !allSheets && !draft.additionalSheets.empty()) {
            losses.insert("Additional sheets", static_cast<qint64>(draft.additionalSheets.size()));
        }
    }
    if (!QFile::rename(staged, target.absoluteFilePath())) { fileError(QStringLiteral("Could not publish the exchange file.")); }
    return {{"status", "exported"}, {"file", target.absoluteFilePath()}, {"losses", losses}, {"notes", notes}};
}

QJsonObject compareExchange(const QString& reference, const QString& received, double toleranceMm)
{
    QJsonObject report;
    if (step(extension(reference)) && step(extension(received))) {
        report = compareStep(reference, received, toleranceMm);
    } else if (cadDrawing(extension(reference)) && cadDrawing(extension(received))) {
        report = compareDrawings(reference, received, toleranceMm);
    } else {
        fileError(QStringLiteral("Compare two STEP files or two DXF/DWG drawings."));
    }
    report.insert("reference_file", reference);
    report.insert("received_file", received);
    report.insert("tolerance_mm", toleranceMm);
    return report;
}

}  // namespace graph3d::io
