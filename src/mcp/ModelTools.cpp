#include "mcp/ModelTools.h"

#include "drawing/Draft.h"
#include "io/Exchange.h"
#include "io/FileIO.h"
#include "io/ModelViewsIO.h"
#include "io/ProjectIO.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopoDS_Face.hxx>
#include <TopTools_IndexedMapOfShape.hxx>

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>

#include <cmath>
#include <stdexcept>

namespace graph3d::mcp {
namespace {

namespace cad = graph3d::document;
namespace geom = graph3d::geometry;
namespace draw = graph3d::drawing;

[[noreturn]] void reject(const QString& message)
{
    throw std::invalid_argument(message.toStdString());
}

QJsonObject schema(QJsonObject fields, QJsonArray required)
{
    return {{"type", "object"}, {"properties", fields}, {"required", required}, {"additionalProperties", false}};
}

QJsonObject number(double minimum, double maximum, const char* type = "number")
{
    return {{"type", type}, {"minimum", minimum}, {"maximum", maximum}};
}

QJsonObject array(const QJsonObject& items, int minimum, int maximum)
{
    return {{"type", "array"}, {"items", items}, {"minItems", minimum}, {"maxItems", maximum}};
}

QJsonObject choices(const QJsonArray& values)
{
    return {{"type", "string"}, {"enum", values}};
}

QJsonObject typed(const char* type, QJsonObject fields, QJsonArray required, const char* key = "type")
{
    fields.insert(key, choices({type}));
    required.prepend(key);
    return schema(fields, required);
}

QJsonObject tool(const char* name, const char* description, const QJsonObject& input,
                 bool readOnly = false, bool destructive = false)
{
    return {{"name", name}, {"description", description}, {"inputSchema", input},
            {"annotations", QJsonObject{{"readOnlyHint", readOnly}, {"destructiveHint", destructive},
                                        {"openWorldHint", false}}}};
}

const QJsonArray& definitions()
{
    static const auto tools = [] {
        const auto coordinate = number(-100000, 100000);
        const auto size = number(0.0001, 100000);
        const auto id = number(1, 100000, "integer");
        const auto point = array(coordinate, 2, 2);
        const auto point3 = array(coordinate, 3, 3);
        const auto unit = array(number(-1, 1), 3, 3);
        const QJsonObject entity{{"oneOf", QJsonArray{
            typed("line", {{"from", point}, {"to", point}}, {"from", "to"}),
            typed("rectangle", {{"from", point}, {"to", point}}, {"from", "to"}),
            typed("circle", {{"center", point}, {"radius_mm", size}}, {"center", "radius_mm"})}}};
        const auto distance = number(-100000, 100000);
        const auto angle = number(-360, 360);
        const auto axis = choices({"U", "V"});
        const auto modelAxis = choices({"X", "Y", "Z"});
        const auto instances = number(2, geom::maxArrayInstances, "integer");
        const QJsonObject actions{{"oneOf", QJsonArray{
            typed("sketch", {{"plane", choices({"XY", "XZ", "YZ"})}, {"entities", array(entity, 1, 128)}},
                  {"plane", "entities"}, "op"),
            typed("extrude", {{"sketch", id}, {"distance_mm", distance}}, {"sketch", "distance_mm"}, "op"),
            typed("revolve", {{"sketch", id}, {"axis", axis}, {"offset_mm", coordinate}, {"angle_deg", angle}},
                  {"sketch", "axis", "offset_mm", "angle_deg"}, "op"),
            typed("boolean", {{"first", id}, {"second", id}, {"mode", choices({"union", "difference", "intersection"})}},
                  {"first", "second", "mode"}, "op"),
            typed("hole", {{"body", id}, {"center_mm", point3}, {"outward", unit},
                           {"diameter_mm", size}, {"depth_mm", size}},
                  {"body", "center_mm", "outward", "diameter_mm"}, "op"),
            typed("circular_pattern", {{"seed", id}, {"count", instances}, {"axis", modelAxis},
                  {"origin_mm", point3}, {"angle_deg", angle}}, {"seed", "count", "axis", "origin_mm", "angle_deg"}, "op"),
            typed("edit_circular_pattern", {{"id", id}, {"count", instances}, {"axis", modelAxis},
                  {"origin_mm", point3}, {"angle_deg", angle}}, {"id", "count", "axis", "origin_mm", "angle_deg"}, "op"),
            typed("edit_extrude", {{"id", id}, {"distance_mm", distance}}, {"id", "distance_mm"}, "op"),
            typed("edit_revolve", {{"id", id}, {"axis", axis}, {"offset_mm", coordinate}, {"angle_deg", angle}},
                  {"id", "axis", "offset_mm", "angle_deg"}, "op"),
            typed("edit_hole", {{"id", id}, {"diameter_mm", size}, {"depth_mm", size}}, {"id", "diameter_mm"}, "op"),
            typed("edit_entity", {{"id", id}, {"entity_index", number(0, 10000, "integer")}, {"geometry", entity}},
                  {"id", "entity_index", "geometry"}, "op"),
            typed("edit_constraint", {{"id", id}, {"constraint_index", number(0, 10000, "integer")}, {"value", coordinate}},
                  {"id", "constraint_index", "value"}, "op"),
            typed("set_variable", {{"name", QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 64}}},
                {"value", coordinate}, {"active_variant_only", QJsonObject{{"type", "boolean"}}}},
                {"name", "value"}, "op"),
            typed("rebuild", {}, {}, "op")}}};
        const auto path = QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 512}};
        const auto file = schema({{"path", path}}, {"path"});
        const auto body = schema({{"body", id}}, {"body"});
        return QJsonArray{
            tool("new_model", "Start a new empty model and discard the current in-memory session.", schema({}, {}), false, true),
            tool("open_model", "Open a workspace-relative .graph3d file, replacing the in-memory session.", file, false, true),
            tool("inspect_model", "List operations, parameters, diagnostics, the next ID and recent changes.", schema({}, {}), true),
            tool("apply_operations", "Apply an atomic batch in order. Units are mm and degrees. Newly created objects use sequential "
                "IDs from inspect_model.next_id. For holes, omit depth_mm to drill through; use a planar face normal and a point "
                "on that face. For circular_pattern, seed is one feature (e.g. a hole), count includes it and the signed "
                "angle in degrees spans the array about a line parallel to X, Y or Z through origin_mm. "
                "A full turn does not repeat the endpoint. Sketch and constraint indices start at zero.",
                schema({{"operations", array(actions, 1, 32)}}, {"operations"}), false, true),
            tool("planar_faces", "List planar face reference points and outward normals for a solid.", body, true),
            tool("measure_body", "Report bounding box, solid count and volume in cubic millimetres.", body, true),
            tool("preview_body", "Render an A4 orthographic preview as a PNG without creating a file.", body, true),
            tool("save_model", "Write the current document to a new workspace-relative .graph3d file.", file),
            tool("export_body", "Export one selected body to a new .step, .stp or .pdf file.",
                schema({{"body", id}, {"path", path}, {"format", choices({"step", "pdf"})}},
                       {"body", "path", "format"}))
        };
    }();
    return tools;
}

bool valid(const QJsonValue& value, const QJsonObject& rule)
{
    if (rule.contains("oneOf")) {
        for (const auto option : rule.value("oneOf").toArray()) {
            if (valid(value, option.toObject())) { return true; }
        }
        return false;
    }
    const auto type = rule.value("type").toString();
    if (type == "boolean") { return value.isBool(); }
    if (type == "object") {
        if (!value.isObject()) { return false; }
        const auto fields = rule.value("properties").toObject();
        const auto object = value.toObject();
        for (const auto required : rule.value("required").toArray()) {
            if (!object.contains(required.toString())) { return false; }
        }
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (!fields.contains(it.key()) || !valid(it.value(), fields.value(it.key()).toObject())) { return false; }
        }
        return true;
    }
    if (type == "array") {
        if (!value.isArray()) { return false; }
        const auto items = value.toArray();
        if (items.size() < rule.value("minItems").toInt() || items.size() > rule.value("maxItems").toInt()) { return false; }
        for (const auto item : items) {
            if (!valid(item, rule.value("items").toObject())) { return false; }
        }
        return true;
    }
    if (type == "string") {
        if (!value.isString()) { return false; }
        if (rule.contains("enum")) { return rule.value("enum").toArray().contains(value); }
        const auto length = value.toString().size();
        return length >= rule.value("minLength").toInt() && length <= rule.value("maxLength").toInt();
    }
    if (!value.isDouble()) { return false; }
    const auto n = value.toDouble();
    return std::isfinite(n) && n >= rule.value("minimum").toDouble() && n <= rule.value("maximum").toDouble()
        && (type != "integer" || std::trunc(n) == n);
}

template<typename Point>
QJsonArray pointJson(const Point& point)
{
    QJsonArray result;
    for (double coordinate : point) { result.append(coordinate); }
    return result;
}

geom::Point2 point2(const QJsonValue& value)
{
    const auto a = value.toArray();
    return {a[0].toDouble(), a[1].toDouble()};
}

geom::Point3 point3(const QJsonValue& value)
{
    const auto a = value.toArray();
    return {a[0].toDouble(), a[1].toDouble(), a[2].toDouble()};
}

geom::SketchEntity entity(const QJsonObject& data)
{
    const auto type = data.value("type");
    if (type == "circle") {
        return geom::Circle{point2(data.value("center")), data.value("radius_mm").toDouble()};
    }
    const auto from = point2(data.value("from")), to = point2(data.value("to"));
    if (type == "rectangle") { return geom::Rectangle{from, to}; }
    return geom::Line{from, to};
}

QJsonObject entityJson(const geom::SketchEntity& entity)
{
    const auto point = [](geom::Point2 p) { return QJsonArray{p.u, p.v}; };
    if (const auto* line = std::get_if<geom::Line>(&entity)) {
        return {{"type", "line"}, {"from", point(line->start)}, {"to", point(line->end)}};
    }
    if (const auto* rectangle = std::get_if<geom::Rectangle>(&entity)) {
        return {{"type", "rectangle"}, {"from", point(rectangle->first)}, {"to", point(rectangle->opposite)}};
    }
    if (const auto* circle = std::get_if<geom::Circle>(&entity)) {
        return {{"type", "circle"}, {"center", point(circle->center)}, {"radius_mm", circle->radius}};
    }
    return {{"type", std::holds_alternative<geom::Arc>(entity) ? "arc" : "spline"}};
}

const cad::Object& object(const cad::Document& model, int id)
{
    if (const auto* entry = model.find(id)) { return *entry; }
    reject(QStringLiteral("Object #%1 does not exist.").arg(id));
}

const TopoDS_Shape& body(const cad::Document& model, int id)
{
    const auto& entry = object(model, id);
    if (!io::canProjectBody(entry)) { reject(QStringLiteral("Object #%1 is not a ready body.").arg(id)); }
    return entry.shape;
}

template<typename T>
T parameters(const cad::Document& model, int id)
{
    if (const auto* value = std::get_if<T>(&object(model, id).parameters)) { return *value; }
    reject(QStringLiteral("Object #%1 has the wrong operation type for this edit.").arg(id));
}

geom::HoleSize holeSize(const QJsonObject& args, geom::HoleSize current = {})
{
    current.diameter = args.value("diameter_mm").toDouble();
    if (args.contains("depth_mm")) {
        current.depth = args.value("depth_mm").toDouble();
        current.through = false;
    } else {
        current.depth = 1;
        current.through = true;
    }
    return current;
}

int perform(cad::Document& model, const QJsonObject& args)
{
    const auto op = args.value("op");
    const int id = args.value("id").toInt();
    const auto distance = args.value("distance_mm").toDouble();
    const auto axis = args.value("axis") == "U" ? geom::Axis::U : geom::Axis::V;
    const auto offset = args.value("offset_mm").toDouble(), angle = args.value("angle_deg").toDouble();
    const auto requireLiteral = [&](const std::string& field) {
        const auto bindings = model.configuration().bindings.find(id);
        if (bindings != model.configuration().bindings.end() && bindings->second.contains(field)) {
            reject(QStringLiteral("Object #%1 field %2 is driven by a formula. Use set_variable to change its driving variable.")
                .arg(id).arg(QString::fromStdString(field)));
        }
    };
    if (op == "sketch") {
        geom::Sketch sketch;
        const auto plane = args.value("plane");
        sketch.plane = plane == "XY" ? geom::Plane::XY : plane == "XZ" ? geom::Plane::XZ : geom::Plane::YZ;
        for (const auto item : args.value("entities").toArray()) { sketch.entities.push_back(entity(item.toObject())); }
        return model.addSketch(std::move(sketch));
    }
    if (op == "extrude") { return model.addExtrude(args.value("sketch").toInt(), distance); }
    if (op == "revolve") { return model.addRevolve(args.value("sketch").toInt(), axis, offset, angle); }
    if (op == "boolean") {
        const auto mode = args.value("mode");
        return model.addBoolean(args.value("first").toInt(), args.value("second").toInt(),
            mode == "union" ? geom::BooleanOperation::Union
                : mode == "difference" ? geom::BooleanOperation::Difference : geom::BooleanOperation::Intersection);
    }
    if (op == "hole") {
        return model.addHole(args.value("body").toInt(), {point3(args.value("center_mm")), point3(args.value("outward"))},
                             holeSize(args));
    }
    if (op == "circular_pattern" || op == "edit_circular_pattern") {
        const auto direction = args.value("axis");
        const auto rotationAxis = direction == "X" ? geom::ModelAxis::X
            : direction == "Y" ? geom::ModelAxis::Y : geom::ModelAxis::Z;
        const geom::CircularPattern circle{rotationAxis, point3(args.value("origin_mm")), angle};
        const auto count = args.value("count").toInt();
        if (op == "circular_pattern") {
            return model.addAdvanced(cad::FeaturePattern{args.value("seed").toInt(), count, {}, 0, false, circle});
        }
        auto pattern = parameters<cad::FeaturePattern>(model, id);
        if (!pattern.circular) { reject("Select an existing circular operation pattern."); }
        if (pattern.count != count) { requireLiteral("count"); }
        if (pattern.circular->sweep != angle) { requireLiteral("angle"); }
        for (int i = 0; i < 3; ++i) {
            if (pattern.circular->origin[i] != circle.origin[i]) { requireLiteral(std::string("origin") + "XYZ"[i]); }
        }
        pattern.count = count;
        pattern.circular = circle;
        model.editAdvanced(id, pattern);
        return id;
    }
    if (op == "edit_extrude") {
        requireLiteral("distance");
        model.editExtrude(id, distance);
    }
    if (op == "edit_revolve") {
        const auto prior = parameters<cad::Revolve>(model, id);
        if (offset != prior.offset) { requireLiteral("offset"); }
        if (angle != prior.angle) { requireLiteral("angle"); }
        model.editRevolve(id, axis, offset, angle);
    }
    if (op == "edit_hole") {
        const auto prior = parameters<cad::Hole>(model, id);
        const auto next = holeSize(args, prior.size);
        if (next.diameter != prior.size.diameter) { requireLiteral("diameter"); }
        if (!next.through && next.depth != prior.size.depth) { requireLiteral("depth"); }
        model.editHole(id, next);
    }
    if (op == "edit_entity") {
        auto sketch = parameters<geom::Sketch>(model, id);
        const auto index = static_cast<std::size_t>(args.value("entity_index").toInt());
        const auto next = entity(args.value("geometry").toObject());
        if (index >= sketch.entities.size() || sketch.entities[index].index() != next.index()) {
            reject("Select an existing entity and keep its geometry type.");
        }
        sketch.entities[index] = next;
        model.editSketch(id, std::move(sketch));
    }
    if (op == "edit_constraint") {
        auto sketch = parameters<geom::Sketch>(model, id);
        const auto index = static_cast<std::size_t>(args.value("constraint_index").toInt());
        if (index >= sketch.constraints.size()) { reject("Constraint index is out of range."); }
        requireLiteral("dimension." + std::to_string(index + 1));
        switch (sketch.constraints[index].kind) {
        case geom::ConstraintKind::Length:
        case geom::ConstraintKind::Diameter:
        case geom::ConstraintKind::Angle:
            break;
        default:
            reject("The selected constraint does not have a supported driving dimension.");
        }
        sketch.constraints[index].value = args.value("value").toDouble();
        model.editSketch(id, std::move(sketch));
    }
    if (op == "set_variable") {
        auto config = model.configuration();
        const auto name = args.value("name").toString().toStdString();
        if (!config.variables.contains(name)) { reject("Choose an existing variable."); }
        const auto value = QString::number(args.value("value").toDouble(), 'g', 16).toStdString();
        if (args.value("active_variant_only").toBool()) {
            if (config.activeVariant.empty()) { reject("Select a named variant before setting a variant override."); }
            config.variants.at(config.activeVariant)[name] = value;
        } else {
            config.variables[name] = value;
        }
        model.setConfiguration(std::move(config));
    }
    if (op == "rebuild") { model.rebuildAll(); }
    return id;
}

QJsonObject operation(const cad::Object& entry)
{
    QJsonObject result{{"id", entry.id}, {"visible", entry.visible},
        {"status", entry.status == cad::Status::Ready ? "ready" : entry.status == cad::Status::Failed ? "failed" : "blocked"}};
    if (!entry.error.empty()) { result.insert("error", QString::fromStdString(entry.error)); }
    if (const auto* value = std::get_if<geom::Sketch>(&entry.parameters)) {
        QJsonArray entities, dimensions;
        for (const auto& item : value->entities) { entities.append(entityJson(item)); }
        int index = 0;
        for (const auto& constraint : value->constraints) {
            const char* kind = nullptr;
            if (constraint.kind == geom::ConstraintKind::Length) { kind = "length_mm"; }
            if (constraint.kind == geom::ConstraintKind::Diameter) { kind = "diameter_mm"; }
            if (constraint.kind == geom::ConstraintKind::Angle) { kind = "angle_deg"; }
            if (kind) { dimensions.append(QJsonObject{{"index", index}, {"kind", kind}, {"value", constraint.value}}); }
            ++index;
        }
        result.insert("operation", "sketch");
        result.insert("plane", value->plane == geom::Plane::XY ? "XY" : value->plane == geom::Plane::XZ ? "XZ" : "YZ");
        result.insert("entities", entities);
        result.insert("dimensions", dimensions);
    } else if (const auto* value = std::get_if<cad::Extrude>(&entry.parameters)) {
        result.insert("operation", "extrude");
        result.insert("sketch", value->profile);
        result.insert("distance_mm", value->distance);
    } else if (const auto* value = std::get_if<cad::Revolve>(&entry.parameters)) {
        result.insert("operation", "revolve");
        result.insert("sketch", value->profile);
        result.insert("axis", value->axis == geom::Axis::U ? "U" : "V");
        result.insert("offset_mm", value->offset);
        result.insert("angle_deg", value->angle);
    } else if (const auto* value = std::get_if<cad::Boolean>(&entry.parameters)) {
        result.insert("operation", "boolean");
        result.insert("first", value->first);
        result.insert("second", value->second);
        result.insert("mode", value->operation == geom::BooleanOperation::Union ? "union"
            : value->operation == geom::BooleanOperation::Difference ? "difference" : "intersection");
    } else if (const auto* value = std::get_if<cad::Hole>(&entry.parameters)) {
        result.insert("operation", "hole");
        result.insert("body", value->body);
        result.insert("center_mm", pointJson(value->face.center));
        result.insert("outward", pointJson(value->face.outward));
        result.insert("diameter_mm", value->size.diameter);
        if (!value->size.through) { result.insert("depth_mm", value->size.depth); }
    } else if (const auto* pattern = std::get_if<cad::FeaturePattern>(&entry.parameters)) {
        result.insert("seed", pattern->seed);
        result.insert("count", pattern->count);
        if (pattern->circular) {
            const auto& circle = *pattern->circular;
            result.insert("operation", "circular_pattern");
            result.insert("axis", circle.axis == geom::ModelAxis::X ? "X" : circle.axis == geom::ModelAxis::Y ? "Y" : "Z");
            result.insert("angle_deg", circle.sweep);
            result.insert("origin_mm", pointJson(circle.origin));
        } else if (pattern->path) {
            result.insert("operation", "path_pattern");
            result.insert("path", pattern->path);
            result.insert("reverse", pattern->reverse);
        } else {
            result.insert("operation", "linear_pattern");
            result.insert("step_mm", pointJson(pattern->step));
        }
    } else {
        result.insert("operation", "other");
    }
    return result;
}

bool within(const QString& path, const QString& workspace)
{
    const auto relative = QDir(workspace).relativeFilePath(path);
    return !QDir::isAbsolutePath(relative) && relative != ".." && !relative.startsWith("../");
}

draw::Draft drawing(const cad::Document& model, int id)
{
    draw::Draft draft;
    draft.modelViews = io::buildModelViews({{}, {}, model}, id, {}, draw::draftSize(draft));
    return draft;
}

}  // namespace

ModelTools::ModelTools(const QString& workspace)
{
    const QFileInfo directory(workspace);
    workspace_ = directory.canonicalFilePath();
    if (!directory.isDir() || workspace_.isEmpty()) { reject("Choose an existing workspace directory."); }
}

QJsonArray ModelTools::list() { return definitions(); }

QString ModelTools::path(const QString& name, const QString& extension, bool existing) const
{
    // Use forward slashes in RPC paths on all platforms. Disallow parent
    // traversal, device paths, alternate streams and trailing dot aliases.
    const auto pieces = name.split('/');
    for (const auto& part : pieces) {
        if (part.isEmpty() || part.endsWith('.') || part.endsWith(' ') || part.contains('\\') || part.contains(':')
            || part.contains(QChar::Null) || part == ".." || part == ".") {
            reject("Use a workspace-relative file path with forward slashes.");
        }
#ifdef Q_OS_WIN
        const auto stem = part.section('.', 0, 0).trimmed().toUpper();
        if (QStringList{"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"}.contains(stem)
            || (stem.size() == 4 && (stem.startsWith("COM") || stem.startsWith("LPT")) && stem.back().isDigit())) {
            reject("Windows device names are not valid workspace paths.");
        }
#endif
    }
    const QFileInfo file(QDir(workspace_).filePath(name));
    if (file.suffix().compare(extension, Qt::CaseInsensitive) != 0) { reject("File extension does not match the requested format."); }
    const auto parent = QFileInfo(file.absolutePath()).canonicalFilePath();
    if (parent.isEmpty() || !within(parent, workspace_)) { reject("The parent directory must exist inside the workspace."); }
    if (existing) {
        const auto canonical = file.canonicalFilePath();
        if (!file.isFile() || canonical.isEmpty() || !within(canonical, workspace_)) { reject("File is outside the workspace or missing."); }
        return canonical;
    }
    if (file.exists() || file.isSymLink()) { reject("Choose a new file name. Existing files are never overwritten."); }
    return QDir(parent).filePath(file.fileName());
}

QJsonObject ModelTools::inspection() const
{
    auto result = inspect(model_);
    result.insert("source", source_.isEmpty() ? QString{} : QDir(workspace_).relativeFilePath(source_));
    result.insert("changes", changes_);
    return result;
}

QJsonObject ModelTools::inspect(const cad::Document& model)
{
    QJsonArray operations;
    const auto& config = model.configuration();
    for (const auto& entry : model.objects()) {
        auto row = operation(entry);
        if (const auto binding = config.bindings.find(entry.id); binding != config.bindings.end()) {
            QJsonObject fields;
            for (const auto& [field, formula] : binding->second) {
                fields.insert(QString::fromStdString(field), QString::fromStdString(formula));
            }
            row.insert("formulas", fields);
            try {
                auto effective = entry;
                effective.parameters = model.effectiveParameters(entry.id);
                row.insert("effective", operation(effective));
            } catch (const std::exception&) {
                // Keep the original operation and its diagnostic available.
            }
        }
        operations.append(row);
    }
    QJsonObject variables, overrides;
    QJsonArray variants;
    for (const auto& [name, expression] : config.variables) {
        variables.insert(QString::fromStdString(name), QString::fromStdString(expression));
    }
    for (const auto& [name, values] : config.variants) {
        variants.append(QString::fromStdString(name));
        if (name == config.activeVariant) {
            for (const auto& [variable, expression] : values) {
                overrides.insert(QString::fromStdString(variable), QString::fromStdString(expression));
            }
        }
    }
    return {{"next_id", operations.size() + 1}, {"operations", operations}, {"variables", variables},
        {"variants", variants}, {"active_variant", QString::fromStdString(config.activeVariant)}, {"active_overrides", overrides}};
}

static QJsonObject validateArguments(const QString& name, const QJsonObject& args)
{
    for (const auto item : definitions()) {
        const auto definition = item.toObject();
        if (definition.value("name") != name) { continue; }
        const auto schema = definition.value("inputSchema").toObject();
        if (name == "apply_operations") {
            const auto operations = args.value("operations").toArray();
            if (args.size() != 1 || operations.isEmpty() || operations.size() > 32) { reject("Supply 1 to 32 operations."); }
            const auto rule = schema.value("properties").toObject().value("operations").toObject().value("items").toObject();
            int index = 0;
            for (const auto action : operations) {
                if (!valid(action, rule)) { reject(QStringLiteral("Operation %1 does not match its input schema.").arg(index)); }
                ++index;
            }
        } else if (!valid(args, schema)) {
            reject(QStringLiteral("Arguments for %1 do not match its input schema.").arg(name));
        }
        return schema;
    }
    reject(QStringLiteral("Unknown tool: %1").arg(name));
}

QJsonObject ModelTools::apply(cad::Document& model, const QJsonObject& args)
{
    validateArguments("apply_operations", args);
    auto working = model.workingCopy();
    QJsonArray applied;
    int index = 0;
    for (const auto operation : args.value("operations").toArray()) {
        const auto definition = operation.toObject();
        const auto label = definition.value("op").toString();
        QString failure;
        try {
            const auto priorRevision = working.revision();
            const int id = perform(working, definition);
            for (const auto& entry : working.objects()) {
                const auto* previous = model.find(entry.id);
                if (entry.status == cad::Status::Failed && (!previous || previous->status != cad::Status::Failed
                    || previous->error != entry.error || entry.id == id)) {
                    reject(QStringLiteral("Object #%1: %2").arg(entry.id).arg(QString::fromStdString(entry.error)));
                }
            }
            if (working.revision() != priorRevision) {
                QJsonObject change{{"op", label}};
                if (id > 0) { change.insert("id", id); }
                if (label == "set_variable") { change.insert("variable", definition.value("name")); }
                applied.append(change);
            }
            working.clearHistory();
        } catch (const Standard_Failure& error) {
            failure = error.GetMessageString() ? QString::fromUtf8(error.GetMessageString()) : QStringLiteral("CAD error");
        } catch (const std::exception& error) {
            failure = QString::fromUtf8(error.what());
        }
        if (!failure.isNull()) { reject(QStringLiteral("Operation %1 (%2): %3. Batch rolled back.").arg(index).arg(label, failure)); }
        ++index;
    }
    model = std::move(working);
    return {{"changes", applied}, {"next_id", static_cast<qint64>(model.objects().size() + 1)}};
}

QImage ModelTools::preview(const cad::Document& model, int id)
{
    const auto draft = drawing(model, id);
    const auto size = draw::draftSize(draft);
    constexpr double scale = 4;
    QImage image((size * scale).toSize(), QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.scale(scale, scale);
    draw::paintDraft(painter, draft);
    painter.end();
    return image;
}

QJsonObject ModelTools::call(const QString& name, const QJsonObject& args)
{
    if (name == "apply_operations") {
        const auto result = apply(model_, args);
        changes_ = result.value("changes").toArray();
        return result;
    }
    validateArguments(name, args);
    const auto filename = args.value("path").toString();
    if (name == "new_model" || name == "open_model") {
        QString source;
        cad::Document next;
        if (name == "open_model") {
            source = path(filename, "graph3d", true);
            next = io::openProject(source);
            for (const auto& entry : next.objects()) {
                if (const auto* link = std::get_if<cad::LinkedComponent>(&entry.parameters)) {
                    const auto canonical = QFileInfo(QString::fromStdString(link->sourcePath)).canonicalFilePath();
                    if (canonical.isEmpty() || !within(canonical, workspace_)) {
                        reject("The model contains a linked component outside the workspace or with a missing source.");
                    }
                }
            }
        }
        source_ = std::move(source);
        model_ = std::move(next);
        changes_ = {};
        return inspection();
    }
    if (name == "inspect_model") { return inspection(); }
    if (name == "save_model") {
        const auto destination = path(filename, "graph3d", false);
        QTemporaryDir staging(QFileInfo(destination).absolutePath() + "/.graph3d-mcp-XXXXXX");
        if (!staging.isValid()) { reject("Could not stage the project file."); }
        const auto staged = staging.filePath("model.graph3d");
        io::writeFile(staged, io::encodeProject(model_, destination));
        if (!QFile::rename(staged, destination)) { reject("Could not publish the new project file."); }
        return {{"path", filename}, {"changes", changes_}};
    }
    const int id = args.value("body").toInt();
    const auto& shape = body(model_, id);
    if (name == "planar_faces") {
        QJsonArray faces;
        for (const auto& face : geom::planarFaces(shape)) {
            faces.append(QJsonObject{{"point_mm", pointJson(face.center)}, {"outward", pointJson(face.outward)}});
        }
        return {{"body", id}, {"faces", faces}};
    }
    if (name == "measure_body") {
        Bnd_Box bounds;
        BRepBndLib::AddOptimal(shape, bounds, false, false);
        TopTools_IndexedMapOfShape solids;
        TopExp::MapShapes(shape, TopAbs_SOLID, solids);
        double x0, y0, z0, x1, y1, z1;
        bounds.Get(x0, y0, z0, x1, y1, z1);
        return {{"body", id}, {"solid_count", solids.Extent()}, {"min_mm", QJsonArray{x0, y0, z0}},
            {"max_mm", QJsonArray{x1, y1, z1}}, {"size_mm", QJsonArray{x1 - x0, y1 - y0, z1 - z0}},
            {"volume_mm3", model_.measure(id).geometric.volumeMm3}};
    }
    if (name == "preview_body") {
        auto image = preview(model_, id);
        QBuffer buffer;
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) { reject("Could not encode the preview."); }
        return {{"body", id}, {"mimeType", "image/png"}, {"image", QString::fromLatin1(buffer.data().toBase64())}};
    }
    const bool step = args.value("format") == "step";
    const auto extension = step ? (filename.endsWith(".stp", Qt::CaseInsensitive) ? "stp" : "step") : "pdf";
    const auto destination = path(filename, extension, false);
    QTemporaryDir staging(QFileInfo(destination).absolutePath() + "/.graph3d-mcp-XXXXXX");
    if (!staging.isValid()) { reject("Could not stage the export."); }
    const auto staged = staging.filePath(QStringLiteral("export.") + extension);
    if (step) {
        cad::Document output;
        output.addImported("Graph3D body", shape);
        io::exportVisible(staged, output, io::ExchangeFormat::Step);
    } else {
        draw::exportDraftPdf(staged, drawing(model_, id));
    }
    if (!QFile::rename(staged, destination)) { reject("Could not publish the new export."); }
    return {{"path", filename}, {"body", id}};
}

}  // namespace graph3d::mcp
