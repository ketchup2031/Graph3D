#include "document/Document.h"

#include "geometry/Primitives.h"
#include "geometry/SketchConstraints.h"

#include <BRepCheck_Analyzer.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <BRep_Builder.hxx>
#include <Poly_Triangulation.hxx>
#include <TopoDS_Face.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace graph3d::document {
Parameters applyBindings(const Parameters&, const Expressions&, const FormulaValues&);
void validateConfiguration(const Configuration&, const std::vector<Object>&);
namespace {

template<class... Functions>
struct Visit : Functions... { using Functions::operator()...; };

std::vector<ObjectId> inputs(const Parameters& parameters)
{
    return std::visit(Visit{
        [](const Assembly& p) {
            std::vector<ObjectId> ids;
            ids.reserve(p.components.size());
            for (const auto& component : p.components) {
                ids.push_back(component.body);
            }
            return ids;
        },
        [](const geometry::Sketch& p) {
            return p.support ? std::vector{p.support->body} : p.datumPlane ? std::vector{p.datumPlane} : std::vector<ObjectId>{};
        },
        [](const Extrude& p) { return std::vector{p.profile}; },
        [](const Revolve& p) { return p.datumAxis ? std::vector{p.profile, p.datumAxis} : std::vector{p.profile}; },
        [](const Sweep& p) { return p.pathSketch ? std::vector{p.profile, p.pathSketch} : std::vector{p.profile}; },
        [](const Loft& p) { return p.profiles; },
        [](const Surface& p) { return p.sources; },
        [](const Annotation3d& p) { return std::vector{p.body}; },
        [](const Shell& p) { return std::vector{p.body}; },
        [](const DraftAngle& p) { return std::vector{p.body}; },
        [](const Boolean& p) { return std::vector{p.first, p.second}; },
        [](const Hole& p) { return std::vector{p.body}; },
        [](const EdgeTreatment& p) { return std::vector{p.body}; },
        [](const Transform& p) { return std::vector{p.body}; },
        [](const FeaturePattern& p) { return p.path ? std::vector{p.seed, p.path} : std::vector{p.seed}; },
        [](const MoveFace& p) { return std::vector{p.body}; },
        [](const RemoveBlend& p) { return std::vector{p.body}; },
        [](const auto&) { return std::vector<ObjectId>{}; }
    }, parameters);
}

const Object& objectAt(const std::vector<Object>& state, ObjectId id)
{
    if (id < 1 || static_cast<std::size_t>(id) > state.size()) {
        throw std::invalid_argument("The requested object does not exist.");
    }
    return state[id - 1];
}

void requireBody(const Object& object)
{
    if (!isBody(object.parameters)) {
        throw std::invalid_argument("Select a solid body.");
    }
}

const geometry::Sketch& requireSketch(const Object& object)
{
    const auto* sketch = std::get_if<geometry::Sketch>(&object.parameters);
    if (!sketch) {
        throw std::invalid_argument("Select a finished sketch.");
    }
    return *sketch;
}

geometry::SketchContext resolveContext(const std::vector<Object>& state, const geometry::Sketch& sketch)
{
    if (sketch.datumPlane) {
        if (sketch.support) {
            throw std::invalid_argument("A sketch can use only one support.");
        }
        const auto& datum = objectAt(state, sketch.datumPlane);
        const auto* plane = std::get_if<geometry::DatumPlane>(&datum.parameters);
        if (!plane || datum.status != Status::Ready) {
            throw std::invalid_argument("Select a valid construction plane.");
        }
        return {geometry::datumFrame(*plane), {}};
    }
    if (!sketch.support) {
        return geometry::sketchContext(sketch);
    }
    const auto& body = objectAt(state, sketch.support->body);
    requireBody(body);
    if (body.status != Status::Ready) {
        throw std::invalid_argument("The sketch support body has an error.");
    }
    return geometry::sketchContext(sketch, body.shape);
}

void validateAdvancedInputs(const std::vector<Object>& state, const Parameters& parameters, ObjectId id)
{
    const auto prior = [&](ObjectId source) -> const Object& {
        if (source >= id) {
            throw std::invalid_argument("An input must precede its operation.");
        }
        return objectAt(state, source);
    };
    const auto validateAxis = [&](ObjectId source) {
        if (source && !std::holds_alternative<geometry::DatumAxis>(prior(source).parameters)) {
            throw std::invalid_argument("Select a construction axis.");
        }
    };
    std::visit(Visit{
        [&](const geometry::Sketch& p) {
            if (p.datumPlane && (p.support || !std::holds_alternative<geometry::DatumPlane>(prior(p.datumPlane).parameters))) {
                throw std::invalid_argument("Select a valid construction plane.");
            }
            if (p.support) {
                requireBody(prior(p.support->body));
            }
        },
        [&](const Revolve& p) { validateAxis(p.datumAxis); },
        [&](const Sweep& p) {
            if (requireSketch(prior(p.profile)).trajectory) {
                throw std::invalid_argument("Select a closed profile sketch.");
            }
            if (p.pathSketch && (!p.path.empty() || !requireSketch(prior(p.pathSketch)).trajectory)) {
                throw std::invalid_argument("Select a finished path sketch.");
            }
        },
        [&](const Loft& p) {
            if (p.profiles.size() < 2 || p.profiles.size() > 32) {
                throw std::invalid_argument("Select two to 32 ordered loft sections.");
            }
            std::set<ObjectId> ids;
            for (auto profile : p.profiles) {
                if (requireSketch(prior(profile)).trajectory) {
                    throw std::invalid_argument("Select a closed profile sketch.");
                }
                if (!ids.insert(profile).second) {
                    throw std::invalid_argument("Select each loft section once.");
                }
            }
        },
        [&](const Shell& p) { requireBody(prior(p.body)); },
        [&](const Surface& p) {
            for (const auto source : p.sources) {
                const auto& input = prior(source);
                if (!(isSurface(input.parameters) || std::holds_alternative<geometry::SpatialCurve>(input.parameters)
                    || std::holds_alternative<geometry::Sketch>(input.parameters))) {
                    throw std::invalid_argument("Select a curve, sketch or free surface as an input.");
                }
            }
        },
        [&](const Annotation3d& p) {
            const auto& input = prior(p.body);
            requireBody(input);
            if (p.kind == AnnotationKind::Diameter && !std::holds_alternative<Hole>(input.parameters)) {
                throw std::invalid_argument("Select a hole feature for a diameter annotation.");
            }
            if (p.first < 1 || p.second < 1 || p.text.size() > 160) {
                throw std::invalid_argument("Invalid 3D annotation.");
            }
        },
        [&](const DraftAngle& p) { requireBody(prior(p.body)); },
        [&](const FeaturePattern& p) {
            if (!featureBase(prior(p.seed).parameters)) { throw std::invalid_argument("Select an individual operation as the pattern seed."); }
            if ((p.circular && (p.path || p.step != geometry::Point3{})) || (p.reverse && !p.path)) {
                throw std::invalid_argument("Select just one operation pattern mode.");
            }
            if (p.path && (!requireSketch(prior(p.path)).trajectory || p.step != geometry::Point3{})) {
                throw std::invalid_argument("Select a finished trajectory sketch.");
            }
        },
        [&](const MoveFace& p) { requireBody(prior(p.body)); },
        [&](const RemoveBlend& p) { requireBody(prior(p.body)); },
        [](const auto&) {}
    }, parameters);
}

std::vector<geometry::PlacedBody> placedBodies(const std::vector<Object>& state, const Assembly& assembly)
{
    std::vector<geometry::PlacedBody> bodies;
    bodies.reserve(assembly.components.size());
    for (const auto& component : assembly.components) {
        bodies.push_back({objectAt(state, component.body).shape, component.placement, component.fixed,
            component.simplified, component.context});
    }
    return bodies;
}

TopoDS_Shape evaluate(const std::vector<Object>& state, const Parameters& parameters, TopoDS_Shape& preview,
                      const Configuration& config, const FormulaValues& values)
{
    return std::visit(Visit{
        [](const Primitive& p) -> TopoDS_Shape { return geometry::makePrimitive(p.kind, p.x, p.y); },
        [](const geometry::Fastener& p) { return geometry::makeFastener(p); },
        [](const geometry::SheetMetal& p) { return geometry::makeSheetMetal(p); },
        [](const geometry::SpatialCurve& p) { return geometry::makeSpatialCurve(p); },
        [&state](const Surface& p) {
            std::vector<TopoDS_Shape> shapes;
            for (const auto id : p.sources) { shapes.push_back(objectAt(state, id).shape); }
            return geometry::buildSurface(p.kind, shapes, p.distance, p.index);
        },
        [](const ImportedSurface& p) {
            if (p.sourceShape.IsNull() || (!TopExp_Explorer(p.sourceShape, TopAbs_FACE).More()
                && !TopExp_Explorer(p.sourceShape, TopAbs_EDGE).More())
                || TopExp_Explorer(p.sourceShape, TopAbs_SOLID).More() || !BRepCheck_Analyzer(p.sourceShape).IsValid()) {
                throw std::invalid_argument("Invalid imported curve or free surface.");
            }
            return p.sourceShape;
        },
        [](const Annotation3d&) -> TopoDS_Shape { return {}; },
        [](const ImportedMesh& p) -> TopoDS_Shape {
            if (p.vertices.empty() || p.vertices.size()%3 || p.vertices.size()>1500000)
                throw std::invalid_argument("Invalid or oversized mesh.");
            const auto count=static_cast<int>(p.vertices.size());
            Handle(Poly_Triangulation) mesh=new Poly_Triangulation(count,count/3,false);
            for(int i=0;i<count;++i){
                const auto& v=p.vertices[i];
                if(!std::ranges::all_of(v,[](double x){return std::isfinite(x) && std::abs(x)<=1.e9;}))
                    throw std::invalid_argument("Invalid mesh coordinates.");
                mesh->SetNode(i+1,gp_Pnt(v[0],v[1],v[2]));
            }
            for(int i=0;i<count;i+=3) mesh->SetTriangle(i/3+1,Poly_Triangle(i+1,i+2,i+3));
            TopoDS_Face face;
            BRep_Builder{}.MakeFace(face,mesh);
            return face;
        },
        [&state](const geometry::Sketch& p) -> TopoDS_Shape {
            const auto context = resolveContext(state, p);
            if (p.trajectory) {
                return geometry::makeTrajectory(p, context);
            }
            return geometry::makeProfile(p, context);
        },
        [&state](const Extrude& p) {
            const auto& profile = objectAt(state, p.profile);
            return geometry::extrude(TopoDS::Face(profile.shape), resolveContext(state, requireSketch(profile)).frame, p.distance);
        },
        [&state](const Revolve& p) {
            const auto& profile = objectAt(state, p.profile);
            auto frame = resolveContext(state, requireSketch(profile)).frame;
            if (p.datumAxis) {
                frame = geometry::rotationFrame(std::get<geometry::DatumAxis>(objectAt(state, p.datumAxis).parameters), frame);
                return geometry::revolve(TopoDS::Face(profile.shape), frame, geometry::Axis::U, 0, p.angle);
            }
            return geometry::revolve(TopoDS::Face(profile.shape), frame, p.axis, p.offset, p.angle);
        },
        [&state](const Boolean& p) {
            return geometry::booleanResult(objectAt(state, p.first).shape,
                                           objectAt(state, p.second).shape, p.operation);
        },
        [&state](const Hole& p) {
            return geometry::drillHole(objectAt(state, p.body).shape, p.face, p.size);
        },
        [&state](const EdgeTreatment& p) {
            auto edges = p.additionalEdges;
            edges.insert(edges.begin(), p.edge);
            return geometry::treatEdges(objectAt(state, p.body).shape, edges, p.kind, p.size, p.followTangency, p.endRadius);
        },
        [&state, &config, &values](const FeaturePattern& p) {
            const auto& seed = objectAt(state, p.seed);
            const auto& base = objectAt(state, featureBase(seed.parameters));
            const auto placements = featurePlacements(p, p.path ? objectAt(state, p.path).shape : TopoDS_Shape{});
            if (p.circular && std::holds_alternative<Hole>(seed.parameters)) {
                // Re-drill each copy. A translated volume would allow partial holes at
                // the perimeter and would stop short on a thicker region of the part.
                const auto binding = config.bindings.find(seed.id);
                const auto definition = binding == config.bindings.end() ? std::get<Hole>(seed.parameters)
                    : std::get<Hole>(applyBindings(seed.parameters, binding->second, values));
                const auto& c = definition.face.center;
                const auto& n = definition.face.outward;
                auto result = seed.shape;
                for (const auto& placement : placements) {
                    const auto point = gp_Pnt(c[0], c[1], c[2]).Transformed(placement);
                    const auto normal = gp_Vec(n[0], n[1], n[2]).Transformed(placement);
                    result = geometry::drillHole(result,
                        {{point.X(), point.Y(), point.Z()}, {normal.X(), normal.Y(), normal.Z()}}, definition.size);
                }
                return result;
            }
            return geometry::patternFeature(base.shape, seed.shape, placements);
        },
        [&state](const MoveFace& p) { return geometry::movePlanarFace(objectAt(state, p.body).shape, p.face, p.distance); },
        [&state](const RemoveBlend& p) { return geometry::removeBlend(objectAt(state, p.body).shape, p.face); },
        [&state](const Transform& p) {
            return geometry::transformBody(objectAt(state, p.body).shape, p.parameters);
        },
        [&state, &preview](const Assembly& p) {
            return geometry::makeAssembly(placedBodies(state, p), p.mates, p.driveAngle, &preview);
        },
        [](const LinkedComponent& p) {
            if (p.snapshot.IsNull() || !TopExp_Explorer(p.snapshot, TopAbs_SOLID).More()
                || !BRepCheck_Analyzer(p.snapshot).IsValid()) {
                throw std::invalid_argument("The linked component has no valid saved geometry.");
            }
            return p.snapshot;
        },
        [](const geometry::DatumPlane& p) { return geometry::datumOutline(p); },
        [](const geometry::DatumAxis& p) { return geometry::datumOutline(p); },
        [&state](const Sweep& p) {
            const auto& sketch = objectAt(state, p.profile);
            const auto frame = resolveContext(state, requireSketch(sketch)).frame;
            if (p.pathSketch) {
                const auto& route = objectAt(state, p.pathSketch);
                return geometry::sweepProfile(TopoDS::Face(sketch.shape), frame, TopoDS::Wire(route.shape), p.reversePath);
            }
            return geometry::sweepProfile(TopoDS::Face(sketch.shape), frame, p.path);
        },
        [&state](const Loft& p) {
            std::vector<TopoDS_Face> sections;
            for (const auto id : p.profiles) {
                sections.push_back(TopoDS::Face(objectAt(state, id).shape));
            }
            return geometry::loftProfiles(sections, p.ruled);
        },
        [&state](const Shell& p) { return geometry::shellBody(objectAt(state, p.body).shape, p.openings, p.thickness); },
        [&state](const DraftAngle& p) { return geometry::draftBody(objectAt(state, p.body).shape, p.neutral, p.walls, p.degrees); },
        [](const Imported& imported) {
            if (imported.sourceShape.IsNull() || !TopExp_Explorer(imported.sourceShape, TopAbs_SOLID).More()
                || !BRepCheck_Analyzer(imported.sourceShape).IsValid()) {
                throw std::invalid_argument("The imported geometry is not a valid solid.");
            }
            return imported.sourceShape;
        }
    }, parameters);
}

}  // namespace

std::vector<gp_Trsf> featurePlacements(const FeaturePattern& pattern, const TopoDS_Shape& path)
{
    if (pattern.count < 2 || pattern.count > geometry::maxArrayInstances) {
        throw std::invalid_argument("Use 2 to 100 pattern instances.");
    }
    if (pattern.circular) {
        return geometry::circularPlacements(*pattern.circular, pattern.count);
    }
    std::vector<geometry::Point3> offsets;
    if (pattern.path) {
        if (path.IsNull() || path.ShapeType() != TopAbs_WIRE) {
            throw std::invalid_argument("Select a finished trajectory sketch.");
        }
        offsets = geometry::pathArrayOffsets(TopoDS::Wire(path), pattern.count, pattern.reverse);
    } else {
        const auto& step = pattern.step;
        for (int i = 1; i < pattern.count; ++i) { offsets.push_back({i*step[0], i*step[1], i*step[2]}); }
    }
    std::vector<gp_Trsf> placements;
    placements.reserve(offsets.size());
    for (const auto& offset : offsets) {
        const auto distance = std::hypot(offset[0], offset[1], offset[2]);
        if (!std::isfinite(distance) || distance <= 1.e-6) {
            throw std::invalid_argument("Enter a nonzero pattern step.");
        }
        placements.emplace_back().SetTranslation(gp_Vec(offset[0], offset[1], offset[2]));
    }
    return placements;
}

bool isBody(const Parameters& parameters)
{
    return !std::holds_alternative<geometry::Sketch>(parameters)
        && !std::holds_alternative<geometry::DatumPlane>(parameters)
        && !std::holds_alternative<geometry::DatumAxis>(parameters)
        && !std::holds_alternative<ImportedMesh>(parameters)
        && !std::holds_alternative<geometry::SpatialCurve>(parameters)
        && !std::holds_alternative<Annotation3d>(parameters)
        && !isSurface(parameters);
}

bool isSurface(const Parameters& parameters)
{
    if (const auto* surface = std::get_if<Surface>(&parameters)) {
        return surface->kind != geometry::SurfaceKind::Solid;
    }
    return std::holds_alternative<ImportedSurface>(parameters);
}

bool isAdvanced(const Parameters& parameters)
{
    return std::holds_alternative<geometry::DatumPlane>(parameters) || std::holds_alternative<geometry::DatumAxis>(parameters)
        || std::holds_alternative<Sweep>(parameters) || std::holds_alternative<Loft>(parameters)
        || std::holds_alternative<Shell>(parameters) || std::holds_alternative<DraftAngle>(parameters)
        || std::holds_alternative<FeaturePattern>(parameters) || std::holds_alternative<MoveFace>(parameters)
        || std::holds_alternative<RemoveBlend>(parameters) || std::holds_alternative<geometry::SpatialCurve>(parameters)
        || std::holds_alternative<Surface>(parameters);
}

ObjectId featureBase(const Parameters& parameters)
{
    return std::visit([](const auto& p) -> ObjectId {
        using T = std::decay_t<decltype(p)>;
        if constexpr (std::is_same_v<T, Hole> || std::is_same_v<T, EdgeTreatment>
            || std::is_same_v<T, MoveFace> || std::is_same_v<T, RemoveBlend>
            || std::is_same_v<T, Shell> || std::is_same_v<T, DraftAngle>) { return p.body; }
        else if constexpr (std::is_same_v<T, Boolean>) { return p.first; }
        return 0;
    }, parameters);
}

ObjectId Document::addPrimitive(geometry::Primitive kind)
{
    constexpr double spacing = 140;
    constexpr std::size_t columns = 5;
    const auto index = objects_.size();
    return append(Primitive{kind, spacing * static_cast<double>(index % columns),
                                  spacing * static_cast<double>(index / columns)});
}

ObjectId Document::addSketch(geometry::Sketch sketch)
{
    if (sketch.support) {
        requireBody(objectAt(objects_, sketch.support->body));
    }
    return append(std::move(sketch));
}

geometry::SketchContext Document::sketchContext(const geometry::Sketch& sketch) const
{
    return resolveContext(objects_, sketch);
}

bool Document::editSketch(ObjectId id, geometry::Sketch sketch)
{
    const auto& original = requireSketch(objectAt(objects_, id));
    if (original == sketch) {
        return false;
    }
    if (configuration_.bindings.contains(id)) {
        for (std::size_t i = 0; i < original.constraints.size(); ++i) {
            if (!configuration_.bindings.at(id).contains("dimension." + std::to_string(i + 1))) { continue; }
            if (i >= sketch.constraints.size() || original.constraints[i].kind != sketch.constraints[i].kind
                || original.constraints[i].first != sketch.constraints[i].first
                || original.constraints[i].second != sketch.constraints[i].second) {
                throw std::invalid_argument("Remove the formula before changing its sketch dimension.");
            }
        }
    }
    validateAdvancedInputs(objects_, Parameters(sketch), id);
    if (sketch.support) {
        if (sketch.support->body >= id) {
            throw std::invalid_argument("A sketch support must precede the sketch.");
        }
        requireBody(objectAt(objects_, sketch.support->body));
    }
    auto next = objects_;
    next[id - 1].parameters = std::move(sketch);
    rebuild(next, id - 1);
    if (next[id - 1].status != Status::Ready) {
        throw std::invalid_argument(next[id - 1].error);
    }
    commit(std::move(next));
    return true;
}

ObjectId Document::addExtrude(ObjectId profile, double distance)
{
    if (requireSketch(objectAt(objects_, profile)).trajectory) {
        throw std::invalid_argument("Select a closed profile sketch.");
    }
    return append(Extrude{profile, distance});
}

ObjectId Document::addRevolve(ObjectId profile, geometry::Axis axis, double offset, double angle, ObjectId datumAxis)
{
    if (requireSketch(objectAt(objects_, profile)).trajectory) {
        throw std::invalid_argument("Select a closed profile sketch.");
    }
    return append(Revolve{profile, axis, offset, angle, datumAxis});
}

ObjectId Document::addBoolean(ObjectId first, ObjectId second, geometry::BooleanOperation operation)
{
    if (first == second) {
        throw std::invalid_argument("Choose two different bodies.");
    }
    for (const auto id : {first, second}) {
        if (!isBody(objectAt(objects_, id).parameters)) {
            throw std::invalid_argument("Choose bodies rather than sketches.");
        }
    }
    return append(Boolean{first, second, operation});
}

ObjectId Document::addImported(std::string name, TopoDS_Shape shape)
{
    return append(Imported{std::move(name), std::move(shape)});
}

ObjectId Document::addImportedMesh(ImportedMesh mesh) { return append(std::move(mesh)); }

ObjectId Document::importTree(const std::vector<ExchangeNode>& roots)
{
    if(roots.empty()) throw std::invalid_argument("No transferable solid roots.");
    Document candidate;
    candidate.objects_=objects_;
    candidate.configuration_=configuration_;
    const auto hasFreeGeometry = [](auto&& self, const ExchangeNode& node, int depth) -> bool {
        if (depth > 24) { throw std::invalid_argument("Imported assembly exceeds the model limits."); }
        if (node.children.empty()) {
            return node.shape.IsNull() || !TopExp_Explorer(node.shape, TopAbs_SOLID).More();
        }
        return std::ranges::any_of(node.children, [&](const auto& child) { return self(self, child, depth + 1); });
    };
    const auto add=[&](auto&& self,const ExchangeNode& node,int depth)->ObjectId {
        if(depth>24 || candidate.objects_.size()>=10000) throw std::invalid_argument("Imported assembly exceeds the model limits.");
        ObjectId id;
        if (!node.children.empty() && hasFreeGeometry(hasFreeGeometry, node, depth)) {
            ObjectId last = 0;
            for (const auto& child : node.children) { last = self(self, child, depth + 1); }
            return last;
        }
        if(node.children.size()>=2){
            Assembly assembly;
            for(const auto& child:node.children) assembly.components.push_back({self(self,child,depth+1),{}});
            id=candidate.addAssembly(std::move(assembly));
        } else if(node.children.size()==1) {
            const auto child=self(self,node.children.front(),depth+1);
            id=candidate.addAssembly({{{child,{}}}});
        } else if (TopExp_Explorer(node.shape, TopAbs_SOLID).More()) {
            id = candidate.addImported(node.properties.name, node.shape);
        } else {
            id = candidate.append(ImportedSurface{node.properties.name, node.shape});
            candidate.objects_[id - 1].properties = node.properties;
        }
        if (isBody(candidate.find(id)->parameters)) { candidate.setPartProperties(id,node.properties); }
        candidate.clearHistory();
        return id;
    };
    ObjectId id=0;
    for(const auto& root:roots) id=add(add,root,0);
    commit(std::move(candidate.objects_));
    return id;
}

ObjectId Document::addHole(ObjectId body, geometry::FaceReference face, geometry::HoleSize size)
{
    requireBody(objectAt(objects_, body));
    return append(Hole{body, face, size});
}

ObjectId Document::addEdgeTreatment(ObjectId body, geometry::EdgeReference edge,
                                    geometry::EdgeTreatmentKind kind, double size)
{
    requireBody(objectAt(objects_, body));
    return append(EdgeTreatment{body, edge, kind, size});
}

ObjectId Document::addEdgeTreatment(ObjectId body, std::vector<geometry::EdgeReference> edges,
                                    geometry::EdgeTreatmentKind kind, double size)
{
    requireBody(objectAt(objects_, body));
    if (edges.empty() || edges.size() > 64) {
        throw std::invalid_argument("Select between one and 64 edges.");
    }
    return append(EdgeTreatment{body, edges.front(), kind, size, {edges.begin() + 1, edges.end()}});
}

ObjectId Document::addAdvanced(Parameters parameters)
{
    if (!isAdvanced(parameters)) {
        throw std::invalid_argument("Choose an advanced modeling operation.");
    }
    return append(std::move(parameters));
}

ObjectId Document::addEdgeTreatment(EdgeTreatment treatment)
{
    requireBody(objectAt(objects_, treatment.body));
    return append(std::move(treatment));
}

bool Document::editAdvanced(ObjectId id, Parameters parameters)
{
    const auto& before = objectAt(objects_, id).parameters;
    if (!isAdvanced(parameters) || before.index() != parameters.index()) {
        throw std::invalid_argument("Choose the matching advanced modeling operation.");
    }
    if (std::visit([&](const auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, geometry::DatumPlane> || std::is_same_v<T, geometry::DatumAxis>
            || std::is_same_v<T, Sweep> || std::is_same_v<T, Loft> || std::is_same_v<T, Shell>
            || std::is_same_v<T, DraftAngle> || std::is_same_v<T, FeaturePattern>
            || std::is_same_v<T, MoveFace> || std::is_same_v<T, RemoveBlend>
            || std::is_same_v<T, geometry::SpatialCurve> || std::is_same_v<T, Surface>) {
            return value == std::get<T>(before);
        }
        return false;
    }, parameters)) {
        return false;
    }
    // Keep the operation's dependencies and visibility rules stable while editing it.
    const auto currentInputs = inputs(parameters);
    const auto oldInputs = inputs(before);
    const auto* newPattern = std::get_if<FeaturePattern>(&parameters);
    if (newPattern ? newPattern->seed != std::get<FeaturePattern>(before).seed
        : !std::is_permutation(currentInputs.begin(), currentInputs.end(), oldInputs.begin(), oldInputs.end())) {
        throw std::invalid_argument("Edit the parameters of the original inputs.");
    }
    validateAdvancedInputs(objects_, parameters, id);
    auto next = objects_;
    if (newPattern && newPattern->path) { next[newPattern->path - 1].visible = false; }
    next[id - 1].parameters = std::move(parameters);
    rebuild(next, id - 1);
    commit(std::move(next));
    return true;
}

bool Document::setDensity(ObjectId id, std::optional<double> density)
{
    const auto& object = objectAt(objects_, id);
    requireBody(object);
    if (density && (!std::isfinite(*density) || *density <= 0 || *density > 1.e9)) {
        throw std::invalid_argument("Enter a positive material density.");
    }
    if (object.densityKgM3 == density) {
        return false;
    }
    auto next = objects_;
    next[id - 1].densityKgM3 = density;
    commit(std::move(next));
    return true;
}

ObjectId Document::addTransform(ObjectId body, geometry::BodyTransform parameters)
{
    requireBody(objectAt(objects_, body));
    return append(Transform{body, std::move(parameters)});
}

ObjectId Document::addAssembly(Assembly assembly)
{
    for (const auto& component : assembly.components) {
        requireBody(objectAt(objects_, component.body));
    }
    return append(std::move(assembly));
}

ObjectId Document::addFastener(geometry::Fastener item)
{
    return append(item);
}

ObjectId Document::addSheetMetal(geometry::SheetMetal sheet) { return append(std::move(sheet)); }

bool Document::editSheetMetal(ObjectId id, geometry::SheetMetal sheet)
{
    const auto* prior = std::get_if<geometry::SheetMetal>(&objectAt(objects_, id).parameters);
    if (!prior) { throw std::invalid_argument("Select a sheet metal part."); }
    if (*prior == sheet) { return false; }
    auto next = objects_;
    next[id-1].parameters = std::move(sheet);
    rebuild(next,id-1);
    if (next[id-1].status != Status::Ready) { throw std::invalid_argument(next[id-1].error); }
    commit(std::move(next));
    return true;
}

bool Document::editFastener(ObjectId id, geometry::Fastener item)
{
    const auto* prior = std::get_if<geometry::Fastener>(&objectAt(objects_, id).parameters);
    if (!prior) { throw std::invalid_argument("Select a catalog fastener."); }
    if (*prior == item) { return false; }
    geometry::fastenerSize(item);
    auto next = objects_;
    next[id - 1].parameters = item;
    rebuild(next, id - 1);
    if (next[id - 1].status != Status::Ready) { throw std::invalid_argument(next[id - 1].error); }
    commit(std::move(next));
    return true;
}

ObjectId Document::addLinkedComponent(LinkedComponent component)
{
    return append(std::move(component));
}

bool Document::refreshLinkedComponents(std::vector<std::pair<ObjectId, LinkedComponent>> components)
{
    auto next = objects_;
    std::size_t first = next.size();
    std::vector<std::size_t> changed;
    for (auto& [id, incoming] : components) {
        const auto* before = std::get_if<LinkedComponent>(&objectAt(objects_, id).parameters);
        if (!before) {
            throw std::invalid_argument("Select a linked component.");
        }
        if (before->sourcePath == incoming.sourcePath && before->sourceObject == incoming.sourceObject
            && before->digest == incoming.digest && before->record == incoming.record) {
            continue;
        }
        const auto index = static_cast<std::size_t>(id - 1);
        first = std::min(first, index);
        changed.push_back(index);
        next[index].parameters = std::move(incoming);
    }
    if (first == next.size()) {
        return false;
    }
    // Rebuild once so simultaneous updates are evaluated against all new snapshots.
    rebuild(next, first, true);
    for (const auto index : changed) {
        if (next[index].status != Status::Ready) {
            throw std::invalid_argument(next[index].error);
        }
    }
    commit(std::move(next));
    return true;
}

bool Document::setPartProperties(ObjectId id, PartProperties properties)
{
    const auto& object = objectAt(objects_, id);
    requireBody(object);
    if(properties.color && !std::ranges::all_of(*properties.color,[](double c){return std::isfinite(c)&&c>=0&&c<=1;}))
        throw std::invalid_argument("Invalid component color.");
    if (std::ranges::any_of(std::array{&properties.designation, &properties.name, &properties.material, &properties.note},
        [](const auto* value) { return value->size() > 4000; })) {
        throw std::invalid_argument("Invalid component properties.");
    }
    if (object.properties == properties) {
        return false;
    }
    auto next = objects_;
    next[id - 1].properties = std::move(properties);
    commit(std::move(next));
    return true;
}

ComponentRecord Document::componentRecord(ObjectId id) const
{
    const auto& object = objectAt(objects_, id);
    ComponentRecord record;
    if (const auto* standard = std::get_if<geometry::Fastener>(&object.parameters)) {
        record.standard = true;
        record.identity = "catalog:" + geometry::fastenerDesignation(*standard);
        record.properties.designation = geometry::fastenerDesignation(*standard);
        record.properties.name = standard->kind == geometry::FastenerKind::Bolt ? "Hex bolt"
            : standard->kind == geometry::FastenerKind::Nut ? "Hex nut" : "Flat washer";
        record.properties.material = "Steel";
        if (standard->kind != geometry::FastenerKind::Washer) {
            record.properties.note = "M" + std::to_string(standard->diameter);
        }
    }
    if (const auto* linked = std::get_if<LinkedComponent>(&object.parameters)) {
        record = linked->record;
    }
    auto parent = featureBase(object.parameters);
    if (const auto* pattern = std::get_if<FeaturePattern>(&object.parameters)) { parent = pattern->seed; }
    if (const auto* transform = std::get_if<Transform>(&object.parameters)) { parent = transform->body; }
    if (parent != 0) {
        const auto inherited = componentRecord(parent);
        if (inherited.children.empty()) {
            if (object.properties.material.empty()) { record.properties.material = inherited.properties.material; }
            record.densityKgM3 = inherited.densityKgM3;
        }
    }
    for (auto field : {&PartProperties::name, &PartProperties::designation, &PartProperties::material, &PartProperties::note}) {
        if (!(object.properties.*field).empty()) {
            record.properties.*field = object.properties.*field;
        }
    }
    if (object.properties.color) { record.properties.color = object.properties.color; }
    if (object.densityKgM3) {
        record.densityKgM3 = object.densityKgM3;
    }
    if (const auto* assembly = std::get_if<Assembly>(&object.parameters)) {
        for (const auto& component : assembly->components) {
            record.children.push_back(componentRecord(component.body));
        }
    }
    return record;
}

geometry::AssemblySolution Document::assemblySolution(const Assembly& assembly) const
{
    return geometry::solveAssembly(placedBodies(objects_, assembly), assembly.mates, assembly.driveAngle);
}

std::vector<MotionInterference> Document::scanAssembly(const Assembly& assembly, double start, double end, int samples) const
{
    if (samples < 2 || samples > 50 || !std::isfinite(start) || !std::isfinite(end)
        || std::abs(start) > geometry::maxComponentOffset || std::abs(end) > geometry::maxComponentOffset) {
        throw std::invalid_argument("Use 2 to 50 positions and finite angles within ±1,000,000 degrees.");
    }
    if (std::ranges::none_of(assembly.mates, [](const auto& mate) { return mate.mode == geometry::MateMode::Screw; })) {
        throw std::invalid_argument("Add a screw drive before checking motion.");
    }
    const auto bodies = placedBodies(objects_, assembly);
    std::vector<MotionInterference> result;
    result.reserve(samples);
    for (int i = 0; i < samples; ++i) {
        const auto requested = std::lerp(start, end, static_cast<double>(i) / (samples - 1));
        const auto state = geometry::solveAssembly(bodies, assembly.mates, requested);
        if (!state.error.empty()) { throw std::invalid_argument(state.error); }
        auto collisions = result.empty() || result.back().solvedAngle != state.driveAngle
            ? geometry::checkInterference(geometry::makeAssembly(bodies, assembly.mates, requested))
            : result.back().pairs;
        result.push_back({requested, state.driveAngle, state.screwTravel, std::move(collisions)});
    }
    return result;
}

Document Document::fromDefinitions(std::vector<Definition> definitions, Configuration configuration)
{
    Document document;
    auto& records = document.objects_;
    records.reserve(definitions.size());
    for (auto& definition : definitions) {
        const auto id = static_cast<ObjectId>(records.size() + 1);
        const auto& parameters = definition.parameters;
        validateAdvancedInputs(records, parameters, id);
        if (definition.densityKgM3 && (!isBody(parameters) || !std::isfinite(*definition.densityKgM3)
            || *definition.densityKgM3 <= 0 || *definition.densityKgM3 > 1.e9)) {
            throw std::invalid_argument("Invalid saved material density.");
        }
        const auto requirePrior = [&records](ObjectId source) -> const Object& {
            return objectAt(records, source);
        };
        if (const auto* sketch = std::get_if<geometry::Sketch>(&parameters)) {
            geometry::validateSketchConstraints(*sketch);
            if (sketch->support) {
                requireBody(requirePrior(sketch->support->body));
            }
        } else if (const auto* extrusion = std::get_if<Extrude>(&parameters)) {
            requireSketch(requirePrior(extrusion->profile));
        } else if (const auto* revolution = std::get_if<Revolve>(&parameters)) {
            requireSketch(requirePrior(revolution->profile));
        } else if (const auto* hole = std::get_if<Hole>(&parameters)) {
            requireBody(requirePrior(hole->body));
        } else if (const auto* edge = std::get_if<EdgeTreatment>(&parameters)) {
            requireBody(requirePrior(edge->body));
        } else if (const auto* transform = std::get_if<Transform>(&parameters)) {
            requireBody(requirePrior(transform->body));
        } else if (const auto* assembly = std::get_if<Assembly>(&parameters)) {
            for (const auto& component : assembly->components) {
                requireBody(requirePrior(component.body));
            }
        } else if (const auto* boolean = std::get_if<Boolean>(&parameters)) {
            if (boolean->first == boolean->second
                || !isBody(requirePrior(boolean->first).parameters)
                || !isBody(requirePrior(boolean->second).parameters)) {
                throw std::invalid_argument("Invalid references in a boolean operation.");
            }
        }
        records.push_back({id, std::move(definition.parameters), {}, Status::Ready, {}, definition.visible, definition.densityKgM3, std::move(definition.properties)});
    }
    validateConfiguration(configuration, records);
    document.configuration_ = std::move(configuration);
    document.rebuild(records, 0, true);
    for (const auto& object : records) {
        if (object.status != Status::Ready
            && (std::holds_alternative<Primitive>(object.parameters)
                || (std::holds_alternative<geometry::Sketch>(object.parameters)
                    && !std::get<geometry::Sketch>(object.parameters).support && !std::get<geometry::Sketch>(object.parameters).datumPlane)
                || std::holds_alternative<Imported>(object.parameters)
                || std::holds_alternative<ImportedSurface>(object.parameters))) {
            throw std::invalid_argument("Object #" + std::to_string(object.id) + ": " + object.error);
        }
    }
    return document;
}

ObjectId Document::append(Parameters parameters)
{
    auto next = objects_;
    const auto id = static_cast<ObjectId>(next.size() + 1);
    validateAdvancedInputs(objects_, parameters, id);
    next.push_back({id, std::move(parameters), {}, Status::Ready, {}, true});
    rebuild(next, next.size() - 1);
    if (next.back().status != Status::Ready) {
        throw std::invalid_argument(next.back().error);
    }
    if (isBody(next.back().parameters)
        || (std::holds_alternative<Surface>(next.back().parameters)
            && std::get<Surface>(next.back().parameters).kind != geometry::SurfaceKind::Patch
            && std::get<Surface>(next.back().parameters).kind != geometry::SurfaceKind::OpenEdges)) {
        for (const auto input : inputs(next.back().parameters)) {
            if (!std::holds_alternative<geometry::DatumAxis>(next[input - 1].parameters)) {
                next[input - 1].visible = false;
            }
        }
    }
    commit(std::move(next));
    return id;
}

bool Document::editExtrude(ObjectId id, double distance)
{
    const auto* operation = std::get_if<Extrude>(&objectAt(objects_, id).parameters);
    if (!operation) {
        throw std::invalid_argument("Select an Extrude operation.");
    }
    if (operation->distance == distance) {
        return false;
    }
    auto next = objects_;
    std::get<Extrude>(next[id - 1].parameters).distance = distance;
    rebuild(next, id - 1);
    commit(std::move(next));
    return true;
}

bool Document::editRevolve(ObjectId id, geometry::Axis axis, double offset, double angle, std::optional<ObjectId> datumAxis)
{
    const auto* operation = std::get_if<Revolve>(&objectAt(objects_, id).parameters);
    if (!operation) {
        throw std::invalid_argument("Select a Revolve operation.");
    }
    const auto reference = datumAxis.value_or(operation->datumAxis);
    if (operation->axis == axis && operation->offset == offset && operation->angle == angle && reference == operation->datumAxis) {
        return false;
    }
    auto next = objects_;
    next[id - 1].parameters = Revolve{operation->profile, axis, offset, angle, reference};
    validateAdvancedInputs(objects_, next[id - 1].parameters, id);
    rebuild(next, id - 1);
    commit(std::move(next));
    return true;
}

bool Document::editHole(ObjectId id, geometry::HoleSize size)
{
    const auto* operation = std::get_if<Hole>(&objectAt(objects_, id).parameters);
    if (!operation) {
        throw std::invalid_argument("Select a Hole operation.");
    }
    if (operation->size == size) {
        return false;
    }
    auto next = objects_;
    std::get<Hole>(next[id - 1].parameters).size = size;
    rebuild(next, id - 1);
    commit(std::move(next));
    return true;
}

bool Document::reattachPlanarSupport(ObjectId id, geometry::FaceReference face)
{
    objectAt(objects_, id);
    auto next = objects_;
    auto& parameters = next[id - 1].parameters;
    if (auto* hole = std::get_if<Hole>(&parameters)) {
        if (hole->face == face) { return false; }
        geometry::resolveExactPlanarFace(objectAt(objects_, hole->body).shape, face);
        hole->face = face;
    } else if (auto* sketch = std::get_if<geometry::Sketch>(&parameters); sketch && sketch->support) {
        if (sketch->support->face == face) { return false; }
        geometry::resolveExactPlanarFace(objectAt(objects_, sketch->support->body).shape, face);
        sketch->support->face = face;
    } else {
        throw std::invalid_argument("Select a hole or a sketch with a planar support.");
    }
    rebuild(next, id - 1);
    if (next[id - 1].status != Status::Ready) { throw std::invalid_argument(next[id - 1].error); }
    commit(std::move(next));
    return true;
}

bool Document::reattachTreatmentEdges(ObjectId id, std::vector<geometry::EdgeReference> edges)
{
    const auto* prior = std::get_if<EdgeTreatment>(&objectAt(objects_, id).parameters);
    if (!prior || edges.empty() || edges.size() > 64) {
        throw std::invalid_argument("Select 1 to 64 replacement edges for a chamfer or fillet.");
    }
    auto next = objects_;
    auto& treatment = std::get<EdgeTreatment>(next[id - 1].parameters);
    treatment.edge = edges.front();
    treatment.additionalEdges.assign(edges.begin() + 1, edges.end());
    if (treatment == *prior) { return false; }
    rebuild(next, id - 1);
    if (next[id - 1].status != Status::Ready) { throw std::invalid_argument(next[id - 1].error); }
    commit(std::move(next));
    return true;
}

const Object* Document::firstFailedOperation() const
{
    const auto found = std::ranges::find_if(objects_, [](const Object& object) { return object.status == Status::Failed; });
    return found == objects_.end() ? nullptr : &*found;
}

void Document::rebuildAll()
{
    if (objects_.empty()) { return; }
    auto next = objects_;
    rebuild(next, 0, true);
    commit(std::move(next));
}

bool Document::applyPrepared(Document prepared, std::uint64_t expectedRevision)
{
    if (revision_ != expectedRevision || prepared.revision_ == expectedRevision) { return false; }
    commit(std::move(prepared.objects_));
    configuration_ = std::move(prepared.configuration_);
    return true;
}

Document Document::workingCopy() const
{
    Document copy;
    copy.objects_ = objects_;
    copy.configuration_ = configuration_;
    copy.revision_ = revision_;
    copy.nextRevision_ = nextRevision_;
    return copy;
}

bool Document::editEdgeTreatment(ObjectId id, double size)
{
    const auto* operation = std::get_if<EdgeTreatment>(&objectAt(objects_, id).parameters);
    if (!operation) {
        throw std::invalid_argument("Select a Chamfer or Fillet operation.");
    }
    auto treatment = *operation;
    treatment.size = size;
    return editEdgeTreatment(id, std::move(treatment));
}

bool Document::editEdgeTreatment(ObjectId id, EdgeTreatment treatment)
{
    const auto* operation = std::get_if<EdgeTreatment>(&objectAt(objects_, id).parameters);
    if (!operation || operation->body != treatment.body || operation->kind != treatment.kind) {
        throw std::invalid_argument("Select a matching edge treatment.");
    }
    if (*operation == treatment) {
        return false;
    }
    auto next = objects_;
    next[id - 1].parameters = std::move(treatment);
    rebuild(next, id - 1);
    commit(std::move(next));
    return true;
}

bool Document::editTransform(ObjectId id, geometry::BodyTransform parameters)
{
    const auto* operation = std::get_if<Transform>(&objectAt(objects_, id).parameters);
    if (!operation || operation->parameters.index() != parameters.index()) {
        throw std::invalid_argument("Select a matching array or mirror operation.");
    }
    if (operation->parameters == parameters) {
        return false;
    }
    auto next = objects_;
    std::get<Transform>(next[id - 1].parameters).parameters = std::move(parameters);
    rebuild(next, id - 1);
    commit(std::move(next));
    return true;
}

bool Document::editAssembly(ObjectId id, Assembly assembly)
{
    const auto* existing = std::get_if<Assembly>(&objectAt(objects_, id).parameters);
    if (!existing) {
        throw std::invalid_argument("Select an assembly.");
    }
    if (assembly.components.empty()
        || assembly.components.size() > geometry::maxAssemblyComponents) {
        throw std::invalid_argument("An assembly needs 2 to 100 components.");
    }
    for (const auto& component : assembly.components) {
        if (component.body >= id) {
            throw std::invalid_argument("An input must precede its operation.");
        }
        requireBody(objectAt(objects_, component.body));
    }
    if (existing->components == assembly.components && existing->mates == assembly.mates && existing->driveAngle == assembly.driveAngle) {
        return false;
    }
    auto next = objects_;
    for (const auto& component : assembly.components) {
        if (std::ranges::none_of(existing->components, [&](const auto& prior) { return prior.body == component.body; })) {
            next[component.body - 1].visible = false;
        }
    }
    next[id - 1].parameters = std::move(assembly);
    rebuild(next, id - 1);
    commit(std::move(next));
    return true;
}

void Document::rebuild(State& state, std::size_t first, bool all)
    const
{
    // An editable feature must not silently lose a bound field when its mode
    // changes. Such a document could be saved but would fail to open again.
    if (first < state.size()) {
        const auto id = state[first].id;
        if (const auto fields = configuration_.bindings.find(id); fields != configuration_.bindings.end()) {
            const auto available = formulaFields(state[first].parameters);
            for (const auto& [key, expression] : fields->second) {
                if (std::ranges::find(available, key) == available.end()) {
                    throw std::invalid_argument("Remove the formula before changing this operation type.");
                }
            }
        }
    }
    rebuildConfigured(state, first, all, configuration_, &objects_);
}

void Document::rebuildConfigured(State& state, std::size_t first, bool all, const Configuration& config, const State* previous)
{
    if (state.empty()) {
        return;
    }
    std::vector<bool> changed(state.size(), all);
    const auto formulaValues = config.bindings.empty() ? FormulaValues{} : resolveFormulas(config);
    changed[first] = true;
    for (std::size_t i = first; i < state.size(); ++i) {
        auto& object = state[i];
        const auto source = inputs(object.parameters);
        for (const auto id : source) {
            if (changed[id - 1]) {
                changed[i] = true;
            }
        }
        if (!changed[i]) {
            continue;
        }
        object.shape.Nullify();
        object.preview.Nullify();
        object.status = Status::Ready;
        object.error.clear();
        for (const auto id : source) {
            if (state[id - 1].status != Status::Ready) {
                object.status = Status::Blocked;
                object.error = "Input #" + std::to_string(id) + " has an error. Fix it to rebuild this operation.";
                break;
            }
        }
        if (object.status == Status::Blocked) {
            continue;
        }
        try {
            auto parameters = object.parameters;
            if (previous && i < previous->size()) {
                const auto& prior = (*previous)[i];
                // Only rebase when the support was rebuilt by this edit and the
                // operation still points at the same old reference.
                const auto sourceChanged = [&](ObjectId body) {
                    return changed[body - 1] && (*previous)[body - 1].status == Status::Ready
                        && !state[body - 1].shape.IsSame((*previous)[body - 1].shape);
                };
                const auto rebaseFace = [&](ObjectId body, const auto& face) {
                    return geometry::rebasePlanarReference((*previous)[body - 1].shape, state[body - 1].shape, face);
                };
                if (auto* hole = std::get_if<Hole>(&parameters)) {
                    const auto* old = std::get_if<Hole>(&prior.parameters);
                    if (old && old->body == hole->body && old->face == hole->face && sourceChanged(hole->body)) {
                        const auto fields = config.bindings.find(object.id);
                        const bool positioned = fields != config.bindings.end() && (fields->second.contains("centerX")
                            || fields->second.contains("centerY") || fields->second.contains("centerZ"));
                        if (positioned) {
                            // Diameter and bolt circle can change together. Test the requested point on the
                            // rebuilt plane before trying to project the old, possibly out-of-bounds point.
                            const auto target = std::get<Hole>(applyBindings(parameters, fields->second, formulaValues));
                            try {
                                geometry::resolveExactPlanarFace(state[hole->body - 1].shape, target.face);
                            } catch (const std::invalid_argument&) {
                                hole->face = rebaseFace(hole->body, hole->face);
                            }
                        } else {
                            hole->face = rebaseFace(hole->body, hole->face);
                        }
                    }
                } else if (auto* treatment = std::get_if<EdgeTreatment>(&parameters)) {
                    const auto* old = std::get_if<EdgeTreatment>(&prior.parameters);
                    if (old && old->body == treatment->body && old->edge == treatment->edge
                        && old->additionalEdges == treatment->additionalEdges && sourceChanged(treatment->body)) {
                        const auto rebase = [&](const auto& edge) {
                            return geometry::rebaseEdgeReference((*previous)[treatment->body - 1].shape,
                                                                  state[treatment->body - 1].shape, edge);
                        };
                        treatment->edge = rebase(treatment->edge);
                        for (auto& edge : treatment->additionalEdges) { edge = rebase(edge); }
                    }
                }
            }
            if (const auto binding = config.bindings.find(object.id); binding != config.bindings.end()) {
                object.shape = evaluate(state, applyBindings(parameters, binding->second, formulaValues), object.preview, config, formulaValues);
            } else {
                object.shape = evaluate(state, parameters, object.preview, config, formulaValues);
            }
            object.parameters = std::move(parameters);
        } catch (const Standard_Failure& error) {
            object.status = Status::Failed;
            const auto* message = error.GetMessageString();
            object.error = message && *message ? message : "Open CASCADE could not build this object.";
        } catch (const std::exception& error) {
            object.status = Status::Failed;
            object.error = error.what();
        }
    }
}

bool Document::setVisible(ObjectId id, bool visible)
{
    if (objectAt(objects_, id).visible == visible) {
        return false;
    }
    auto next = objects_;
    next[id - 1].visible = visible;
    commit(std::move(next));
    return true;
}

bool Document::clear()
{
    if (objects_.empty() && configuration_ == Configuration{}) {
        return false;
    }
    commit({});
    configuration_ = {};
    return true;
}

void Document::commit(State next)
{
    undo_.push_back({std::move(objects_), revision_, configuration_});
    objects_ = std::move(next);
    revision_ = nextRevision_++;
    redo_.clear();
}

bool Document::undo()
{
    if (!canUndo()) {
        return false;
    }
    redo_.push_back({std::move(objects_), revision_, std::move(configuration_)});
    revision_ = undo_.back().revision;
    objects_ = std::move(undo_.back().objects);
    configuration_ = std::move(undo_.back().configuration);
    undo_.pop_back();
    return true;
}

bool Document::redo()
{
    if (!canRedo()) {
        return false;
    }
    undo_.push_back({std::move(objects_), revision_, std::move(configuration_)});
    revision_ = redo_.back().revision;
    objects_ = std::move(redo_.back().objects);
    configuration_ = std::move(redo_.back().configuration);
    redo_.pop_back();
    return true;
}

void Document::clearHistory()
{
    undo_.clear();
    redo_.clear();
}

bool Document::setConfiguration(Configuration configuration)
{
    if (configuration_ == configuration) { return false; }
    validateConfiguration(configuration, objects_);
    const auto validateGeometry = [&](const Configuration& candidate) {
        auto built = objects_;
        rebuildConfigured(built, 0, true, candidate, &objects_);
        for (const auto& object : built) {
            if (object.status == Status::Failed && (candidate.bindings.contains(object.id)
                || objects_[object.id - 1].status == Status::Ready)) {
                const auto variant = candidate.activeVariant.empty() ? "" : candidate.activeVariant + " / ";
                throw std::invalid_argument(variant + "Object #" + std::to_string(object.id) + ": " + object.error);
            }
        }
        return built;
    };
    // Verify every new or edited execution before recording a family. Switching an
    // existing variant rebuilds just that variant.
    auto previousDefinitions = configuration_;
    previousDefinitions.activeVariant = configuration.activeVariant;
    if (previousDefinitions != configuration && !configuration.bindings.empty()) {
        auto candidate = configuration;
        if (!candidate.activeVariant.empty()) {
            candidate.activeVariant.clear();
            validateGeometry(candidate);
        }
        for (const auto& [label, overrides] : configuration.variants) {
            if (label == configuration.activeVariant) { continue; }
            candidate.activeVariant = label;
            validateGeometry(candidate);
        }
    }
    auto next = validateGeometry(configuration);
    commit(std::move(next));
    configuration_ = std::move(configuration);
    return true;
}

bool Document::selectVariant(std::string name)
{
    auto configuration = configuration_;
    configuration.activeVariant = std::move(name);
    return setConfiguration(std::move(configuration));
}

Parameters Document::effectiveParameters(ObjectId id) const
{
    const auto& object = objectAt(objects_, id);
    const auto binding = configuration_.bindings.find(id);
    return binding == configuration_.bindings.end() ? object.parameters
        : applyBindings(object.parameters, binding->second, resolveFormulas(configuration_));
}

const Object* Document::find(ObjectId id) const
{
    if (id < 1 || static_cast<std::size_t>(id) > objects_.size()) {
        return nullptr;
    }
    return &objects_[id - 1];
}

}  // namespace graph3d::document
