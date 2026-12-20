#include "viewport/Viewport.h"
#include "gui/InterfaceLanguage.h"

#include "document/Document.h"

#include <AIS_InteractiveContext.hxx>
#include <AIS_Shape.hxx>
#include <AIS_ColoredShape.hxx>
#include <AIS_TextLabel.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Circ.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopExp_Explorer.hxx>
#include <BRep_Tool.hxx>
#include <QKeyEvent>
#include <Aspect_DisplayConnection.hxx>
#include <Image_PixMap.hxx>
#include <OpenGl_GraphicDriver.hxx>
#include <Prs3d_Drawer.hxx>
#include <StdSelect_BRepOwner.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Edge.hxx>
#include <Quantity_Color.hxx>
#include <Standard_Failure.hxx>
#include <V3d_View.hxx>
#include <V3d_Viewer.hxx>

#include <QGuiApplication>
#include <QMouseEvent>
#include <QWheelEvent>

#if defined(Q_OS_WIN)
#include <WNT_Window.hxx>
#elif defined(Q_OS_LINUX)
#include <Xw_Window.hxx>
#endif

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace graph3d {
namespace {

Handle(Aspect_Window) nativeWindow(WId id, const Handle(Aspect_DisplayConnection)& display)
{
#if defined(Q_OS_WIN)
    Q_UNUSED(display);
    return new WNT_Window((Aspect_Handle)id);
#elif defined(Q_OS_LINUX)
    if (QGuiApplication::platformName() != QStringLiteral("xcb")) {
        throw std::runtime_error("This build of the 3D viewport requires an X11 (xcb) session.");
    }
    return new Xw_Window(display, static_cast<Aspect_Drawable>(id));
#else
    Q_UNUSED(id);
    Q_UNUSED(display);
    throw std::runtime_error("A native 3D viewport is unavailable on this platform.");
#endif
}

}  // namespace

struct Viewport::Scene {
    Handle(OpenGl_GraphicDriver) driver;
    Handle(V3d_Viewer) viewer;
    Handle(AIS_InteractiveContext) context;
    Handle(V3d_View) view;
    std::vector<Handle(AIS_Shape)> objects;
    std::vector<Handle(AIS_InteractiveObject)> annotations;
    std::vector<bool> simplified;
    QPoint previousMouse;
    int pickId = 0;
    SubshapePick pickMode = SubshapePick::Face;
    bool oldBoundary = false;
    bool ready = false;

    ~Scene()
    {
        if (!view.IsNull()) {
            view->Remove();
        }
    }
};

Viewport::Viewport(QWidget* parent)
    : QWidget(parent), scene_(std::make_unique<Scene>())
{
    setObjectName(QStringLiteral("viewport"));
    setAccessibleName(tr("3D viewport"));
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_PaintOnScreen);
    setAttribute(Qt::WA_NoSystemBackground);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
}

Viewport::~Viewport() = default;

bool Viewport::initialize()
{
    if (scene_->ready) {
        return true;
    }
    return runOperation(tr("Initialize 3D viewport"), [this] {
        auto scene = std::make_unique<Scene>();
        const Handle(Aspect_DisplayConnection) display = new Aspect_DisplayConnection;
        const auto window = nativeWindow(winId(), display);

        scene->driver = new OpenGl_GraphicDriver(display);
        scene->viewer = new V3d_Viewer(scene->driver);
        scene->viewer->SetDefaultLights();
        scene->viewer->SetLightOn();
        scene->viewer->SetRectangularGridValues(0, 0, 20, 20, 0);
        scene->viewer->SetRectangularGridGraphicValues(600, 600, 0);
        if (gridVisible_) {
            scene->viewer->ActivateGrid(Aspect_GT_Rectangular, Aspect_GDM_Lines);
        }
        scene->context = new AIS_InteractiveContext(scene->viewer);
        scene->context->SetDisplayMode(AIS_Shaded, false);
        scene->view = scene->viewer->CreateView();
        scene->view->SetWindow(window);
        scene->view->SetBackgroundColor(Quantity_Color(0.10, 0.13, 0.17, Quantity_TOC_sRGB));
        scene->view->SetProj(V3d_TypeOfOrientation_Zup_AxoRight);
        if (axesVisible_) {
            scene->view->TriedronDisplay(Aspect_TOTP_LEFT_LOWER, Quantity_NOC_WHITE, 0.09, V3d_ZBUFFER);
        }
        scene->view->MustBeResized();
        scene->view->Redraw();
        scene->ready = true;
        scene_ = std::move(scene);
    });
}

bool Viewport::runOperation(const QString& operation, const std::function<void()>& action)
{
    QString reason;
    try {
        action();
        return true;
    } catch (const Standard_Failure& error) {
        reason = localizedDiagnostic(error.GetMessageString());
    } catch (const std::exception& error) {
        reason = localizedDiagnostic(error.what());
    }
    if (reason.isEmpty()) {
        reason = tr("Unknown error");
    }
    emit operationFailed(tr("%1: %2").arg(operation, reason));
    return false;
}

void Viewport::syncDocument(const document::Document& document)
{
    cancelSubshapePick();
    runOperation(tr("Refresh scene"), [this, &document] {
        const auto& records = document.objects();
        while (scene_->objects.size() > records.size()) {
            const auto& object = scene_->objects.back();
            if (!object.IsNull()) {
                scene_->context->Remove(object, false);
            }
            scene_->objects.pop_back();
        }
        scene_->objects.resize(records.size());
        scene_->simplified.resize(records.size());
        for (std::size_t i = 0; i < records.size(); ++i) {
            const auto& record = records[i];
            scene_->simplified[i] = !record.preview.IsNull();
            auto& object = scene_->objects[i];
            if (record.shape.IsNull()) {
                if (!object.IsNull()) {
                    scene_->context->Remove(object, false);
                    object.Nullify();
                }
                continue;
            }
            const auto* surface = std::get_if<document::Surface>(&record.parameters);
            const bool openEdges = surface && surface->kind == geometry::SurfaceKind::OpenEdges;
            const bool wire = !document::isBody(record.parameters)
                && !std::holds_alternative<document::ImportedMesh>(record.parameters)
                && (!document::isSurface(record.parameters) || !TopExp_Explorer(record.shape, TopAbs_FACE).More());
            const auto& displayShape = record.preview.IsNull() ? record.shape : record.preview;
            document::ComponentRecord metadata;
            if (record.preview.IsNull() && (std::holds_alternative<document::Assembly>(record.parameters)
                || std::holds_alternative<document::LinkedComponent>(record.parameters))) {
                metadata = document.componentRecord(record.id);
            }
            const auto hasColor = [](auto&& self, const document::ComponentRecord& component) -> bool {
                return component.properties.color.has_value()
                    || std::ranges::any_of(component.children, [&](const auto& child) { return self(self, child); });
            };
            const bool coloredAssembly = std::ranges::any_of(metadata.children,
                [&](const auto& child) { return hasColor(hasColor, child); });
            if (!object.IsNull() && (coloredAssembly != object->IsKind(STANDARD_TYPE(AIS_ColoredShape)))) {
                scene_->context->Remove(object, false);
                object.Nullify();
            }
            const auto color = record.properties.color
                ? Quantity_Color((*record.properties.color)[0],(*record.properties.color)[1],(*record.properties.color)[2],Quantity_TOC_RGB)
                : openEdges ? Quantity_Color(1.0, 0.44, 0.28, Quantity_TOC_sRGB)
                : std::holds_alternative<geometry::Sketch>(record.parameters)
                ? Quantity_Color(0.35, 0.83, 1.00, Quantity_TOC_sRGB)
                : wire ? Quantity_Color(0.87, 0.65, 0.23, Quantity_TOC_sRGB)
                       : Quantity_Color(0.39, 0.67, 0.82, Quantity_TOC_sRGB);
            if (object.IsNull()) {
                if (coloredAssembly) { object = new AIS_ColoredShape(displayShape); }
                else { object = new AIS_Shape(displayShape); }
                object->SetColor(color);
                object->SetWidth(wire ? 2.0 : 1.0);
            } else if (!object->Shape().IsSame(displayShape)) {
                object->SetShape(displayShape);
                object->SetColor(color);
                object->SetWidth(wire ? 2.0 : 1.0);
                scene_->context->Redisplay(object, false);
            } else {
                Quantity_Color previous;
                object->Color(previous);
                if(previous!=color) scene_->context->SetColor(object,color,false);
            }
            if (coloredAssembly) {
                const auto colored = Handle(AIS_ColoredShape)::DownCast(object);
                if (!colored.IsNull()) {
                    colored->ClearCustomAspects();
                    const auto shade = [&](auto&& self, const TopoDS_Shape& shape,
                                           const document::ComponentRecord& component) -> void {
                        if (component.properties.color) {
                            const auto& rgb = *component.properties.color;
                            colored->SetCustomColor(shape, Quantity_Color(rgb[0], rgb[1], rgb[2], Quantity_TOC_RGB));
                        }
                        std::size_t index = 0;
                        for (TopoDS_Iterator child(shape); child.More() && index < component.children.size(); child.Next()) {
                            self(self, child.Value(), component.children[index++]);
                        }
                    };
                    std::size_t index = 0;
                    for (TopoDS_Iterator child(displayShape); child.More() && index < metadata.children.size(); child.Next()) {
                        shade(shade, child.Value(), metadata.children[index++]);
                    }
                    scene_->context->Redisplay(object, false);
                }
            }
            const bool displayed = scene_->context->IsDisplayed(object);
            if (record.visible && !displayed) {
                scene_->context->Display(object, wire ? AIS_WireFrame : AIS_Shaded, 0, false);
            } else if (!record.visible && displayed) {
                scene_->context->Erase(object, false);
            }
        }
        for (const auto& item : scene_->annotations) { scene_->context->Remove(item, false); }
        scene_->annotations.clear();
        const auto show = [&](const Handle(AIS_InteractiveObject)& item) {
            scene_->context->Display(item, 0, -1, false);
            scene_->annotations.push_back(item);
        };
        for (const auto& record : records) {
            if (!record.visible || !std::holds_alternative<document::Annotation3d>(record.parameters)) { continue; }
            if (!std::ranges::any_of(records, [&](const auto& body) {
                return body.visible && document::isBody(body.parameters) && document.annotationBelongsTo(record.id, body.id);
            })) { continue; }
            const auto data = document.resolveAnnotation(record.id);
            if (!data) { continue; }
            using Kind = document::AnnotationKind;
            const gp_Pnt first(data->first[0], data->first[1], data->first[2]);
            const gp_Pnt second(data->second[0], data->second[1], data->second[2]);
            gp_Pnt textPosition = first.Translated(gp_Vec(12, 8, 12));
            BRep_Builder builder;
            TopoDS_Compound linework;
            builder.MakeCompound(linework);
            const auto line = [&](const gp_Pnt& a, const gp_Pnt& b) {
                builder.Add(linework, BRepBuilderAPI_MakeEdge(a, b).Edge());
            };
            QString text = QString::fromStdString(data->text);
            if (data->kind == Kind::Linear) {
                const gp_Vec axis(first, second);
                gp_Vec offset = axis.Crossed(gp_Vec(0,0,1));
                if (offset.Magnitude() <= 1.e-6) { offset = axis.Crossed(gp_Vec(0,1,0)); }
                offset.Normalize();
                offset *= std::clamp(data->value * .15, 4., 15.);
                const auto a = first.Translated(offset), b = second.Translated(offset);
                line(first, a); line(second, b); line(a, b);
                textPosition = a.Translated(gp_Vec(a, b) * .5);
                text = tr("%1 mm").arg(data->value, 0, 'g', 7);
            } else {
                line(first, textPosition);
                if (data->kind == Kind::Diameter) {
                    const gp_Dir normal(data->normal[0], data->normal[1], data->normal[2]);
                    builder.Add(linework, BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(first, normal), data->value / 2)).Edge());
                    text = QStringLiteral("Ø") + tr("%1 mm").arg(data->value, 0, 'g', 7);
                } else if (data->kind == Kind::Datum) {
                    text = QStringLiteral("[%1]").arg(text);
                } else {
                    text = QStringLiteral("Ra %1").arg(text);
                }
            }
            const Quantity_Color ink(1., .84, .36, Quantity_TOC_sRGB);
            Handle(AIS_Shape) strokes = new AIS_Shape(linework);
            strokes->SetColor(ink);
            strokes->SetWidth(2);
            show(strokes);
            Handle(AIS_TextLabel) caption = new AIS_TextLabel;
            caption->SetText(TCollection_ExtendedString(text.toUtf8().constData(), true));
            caption->SetPosition(textPosition);
            caption->SetColor(ink);
            caption->SetHeight(15);
            show(caption);
        }
        scene_->view->ZFitAll();
        scene_->context->UpdateCurrentViewer();
    });
}

QImage Viewport::renderSnapshot()
{
    QImage output;
    if (!scene_->ready || width() < 1 || height() < 1) {
        return output;
    }
    runOperation(tr("Render 3D view"), [this, &output] {
        Image_PixMap pixels;
        if (!pixels.InitTrash(Image_Format_RGB, width(), height(), width() * 3)
            || !scene_->view->ToPixMap(pixels, width(), height())) {
            throw std::runtime_error("Could not render the offscreen view.");
        }
        const auto format = pixels.Format() == Image_Format_RGB ? QImage::Format_RGB888
                          : pixels.Format() == Image_Format_BGR ? QImage::Format_BGR888
                          : QImage::Format_Invalid;
        if (format == QImage::Format_Invalid) {
            throw std::runtime_error("Unsupported pixel layout for the offscreen view.");
        }
        output = QImage(width(), height(), format);
        if (output.isNull()) {
            throw std::runtime_error("Could not allocate the offscreen image.");
        }
        output.fill(Qt::black);
        for (int row = 0; row < output.height(); ++row) {
            std::memcpy(output.scanLine(row), pixels.Row(row), static_cast<std::size_t>(output.width()) * 3);
        }
    });
    return output;
}

void Viewport::resetCamera()
{
    runOperation(tr("Reset camera"), [this] {
        scene_->view->Reset(false);
        scene_->view->SetProj(V3d_TypeOfOrientation_Zup_AxoRight);
        scene_->view->Redraw();
    });
}

void Viewport::selectObject(int id)
{
    runOperation(tr("Select object"), [this, id] {
        scene_->context->ClearSelected(false);
        if (id > 0 && static_cast<std::size_t>(id) <= scene_->objects.size()) {
            const auto& object = scene_->objects[id - 1];
            if (!object.IsNull() && scene_->context->IsDisplayed(object)) {
                scene_->context->SetSelected(object, false);
            }
        }
        scene_->context->UpdateCurrentViewer();
    });
}

bool Viewport::beginSubshapePick(int id, SubshapePick mode)
{
    cancelSubshapePick();
    const bool started = runOperation(tr("Start selection"), [this, id, mode] {
        if (id < 1 || static_cast<std::size_t>(id) > scene_->objects.size()
            || scene_->objects[id - 1].IsNull()
            || !scene_->context->IsDisplayed(scene_->objects[id - 1])) {
            throw std::invalid_argument("Select a visible body.");
        }
        const auto& object = scene_->objects[id - 1];
        if (scene_->simplified[id - 1]) {
            throw std::invalid_argument("Turn off simplified display to select a face, edge or vertex.");
        }
        scene_->context->ClearSelected(false);
        scene_->context->Deactivate(object);
        scene_->pickId = id;
        scene_->pickMode = mode;
        scene_->oldBoundary = object->Attributes()->FaceBoundaryDraw();
        const bool edges = mode == SubshapePick::Edge || mode == SubshapePick::EdgeSet;
        if (edges) {
            object->Attributes()->SetFaceBoundaryDraw(true);
            scene_->context->Redisplay(object, false);
        }
        const auto type = edges ? TopAbs_EDGE : mode == SubshapePick::Vertex ? TopAbs_VERTEX : TopAbs_FACE;
        scene_->context->Activate(object, AIS_Shape::SelectionMode(type));
        scene_->context->UpdateCurrentViewer();
        setCursor(Qt::CrossCursor);
        setFocus();
    });
    if (!started) {
        cancelSubshapePick();
    }
    return started;
}

void Viewport::endSubshapePick()
{
    if (!scene_->pickId) {
        return;
    }
    const auto& object = scene_->objects[scene_->pickId - 1];
    scene_->pickId = 0;
    unsetCursor();
    scene_->context->ClearDetected(false);
    scene_->context->Deactivate(object);
    scene_->context->ClearSelected(false);
    if (scene_->pickMode == SubshapePick::Edge || scene_->pickMode == SubshapePick::EdgeSet) {
        object->Attributes()->SetFaceBoundaryDraw(scene_->oldBoundary);
        scene_->context->Redisplay(object, false);
    }
    scene_->context->Activate(object, 0);
    scene_->context->UpdateCurrentViewer();
}

void Viewport::cancelSubshapePick()
{
    if (scene_->pickId) {
        runOperation(tr("Cancel selection"), [this] { endSubshapePick(); });
        emit subshapePickCancelled();
    }
}

void Viewport::pickSubshape(const QPoint& point)
{
    const auto id = scene_->pickId;
    const auto owner = Handle(StdSelect_BRepOwner)::DownCast(scene_->context->DetectedOwner());
    if (owner.IsNull() || !owner->HasShape() || scene_->context->DetectedInteractive() != scene_->objects[id - 1]) {
        throw std::invalid_argument("Click the requested geometry on the selected body.");
    }
    auto shape = owner->Shape();
    if (owner->HasLocation()) {
        shape = shape.Located(owner->Location() * shape.Location());
    }
    if (scene_->pickMode == SubshapePick::Vertex && shape.ShapeType() == TopAbs_VERTEX) {
        const auto p = BRep_Tool::Pnt(TopoDS::Vertex(shape));
        emit vertexPicked(id, {p.X(), p.Y(), p.Z()});
    } else if (scene_->pickMode == SubshapePick::Blend && shape.ShapeType() == TopAbs_FACE) {
        const auto reference = geometry::referenceBlend(TopoDS::Face(shape));
        endSubshapePick();
        emit blendPicked(id, reference);
    } else if ((scene_->pickMode == SubshapePick::Face || scene_->pickMode == SubshapePick::SketchFace)
               && shape.ShapeType() == TopAbs_FACE) {
        geometry::Point3 origin;
        geometry::Point3 ray;
        scene_->view->ConvertWithProj(point.x(), point.y(), origin[0], origin[1], origin[2],
                                     ray[0], ray[1], ray[2]);
        const auto reference = geometry::locateHole(TopoDS::Face(shape), origin, ray, scene_->pickMode == SubshapePick::SketchFace);
        endSubshapePick();
        emit facePicked(id, reference);
    } else if ((scene_->pickMode == SubshapePick::Edge || scene_->pickMode == SubshapePick::EdgeSet)
               && shape.ShapeType() == TopAbs_EDGE) {
        const auto reference = geometry::referenceEdge(TopoDS::Edge(shape));
        if (scene_->pickMode == SubshapePick::EdgeSet) {
            scene_->context->AddOrRemoveSelected(owner, true);
        } else {
            endSubshapePick();
        }
        emit edgePicked(id, reference);
    } else {
        throw std::invalid_argument("Click the requested face, edge or vertex.");
    }
}

void Viewport::clearSelection()
{
    if (scene_->pickId) {
        cancelSubshapePick();
        return;
    }
    selectObject(0);
    emit objectSelected(0);
}

void Viewport::fitScene()
{
    runOperation(tr("Fit scene"), [this] {
        scene_->view->FitAll(0.12, false);
        scene_->view->ZFitAll();
        scene_->view->Redraw();
    });
}

void Viewport::setDirection(ViewDirection direction)
{
    runOperation(tr("Change view"), [this, direction] {
        switch (direction) {
        case ViewDirection::Front: scene_->view->SetProj(V3d_TypeOfOrientation_Zup_Front); break;
        case ViewDirection::Top: scene_->view->SetProj(V3d_TypeOfOrientation_Zup_Top); break;
        case ViewDirection::Right: scene_->view->SetProj(V3d_TypeOfOrientation_Zup_Right); break;
        case ViewDirection::Isometric: scene_->view->SetProj(V3d_TypeOfOrientation_Zup_AxoRight); break;
        }
        scene_->view->ZFitAll();
        scene_->view->Redraw();
    });
}

void Viewport::setGridVisible(bool visible)
{
    gridVisible_ = visible;
    if (!scene_->ready) { return; }
    runOperation(tr("Change grid visibility"), [this, visible] {
        if (visible) {
            scene_->viewer->ActivateGrid(Aspect_GT_Rectangular, Aspect_GDM_Lines);
        } else {
            scene_->viewer->DeactivateGrid();
        }
        scene_->view->Redraw();
    });
}

void Viewport::setAxesVisible(bool visible)
{
    axesVisible_ = visible;
    if (!scene_->ready) { return; }
    runOperation(tr("Change axes visibility"), [this, visible] {
        if (visible) {
            scene_->view->TriedronDisplay(Aspect_TOTP_LEFT_LOWER, Quantity_NOC_WHITE, 0.09, V3d_ZBUFFER);
        } else {
            scene_->view->TriedronErase();
        }
        scene_->view->Redraw();
    });
}

QPaintEngine* Viewport::paintEngine() const
{
    return nullptr;
}

void Viewport::paintEvent(QPaintEvent*)
{
    if (scene_->ready && !runOperation(tr("Draw 3D view"), [this] { scene_->view->Redraw(); })) {
        setUpdatesEnabled(false);
    }
}

void Viewport::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (scene_->ready) {
        runOperation(tr("Resize 3D view"), [this] { scene_->view->MustBeResized(); });
    }
}

QPoint Viewport::pixels(const QPointF& logicalPosition) const
{
    return (logicalPosition * devicePixelRatioF()).toPoint();
}

void Viewport::keyPressEvent(QKeyEvent* event)
{
    if (scene_->pickId && scene_->pickMode == SubshapePick::EdgeSet
        && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        event->accept();
        emit edgeSetFinished();
        return;
    }
    QWidget::keyPressEvent(event);
}

void Viewport::mousePressEvent(QMouseEvent* event)
{
    if (!scene_->ready) {
        return;
    }
    const auto point = pixels(event->position());
    scene_->previousMouse = point;
    runOperation(tr("Handle pointer"), [this, event, point] {
        if (event->button() == Qt::RightButton) {
            scene_->view->StartRotation(point.x(), point.y());
        } else if (event->button() == Qt::LeftButton) {
            scene_->context->MoveTo(point.x(), point.y(), scene_->view, false);
            if (scene_->pickId) {
                pickSubshape(point);
                return;
            }
            scene_->context->SelectDetected(AIS_SelectionScheme_Replace);
            scene_->context->UpdateCurrentViewer();
            const auto selected = scene_->context->FirstSelectedObject();
            const auto match = std::find(scene_->objects.begin(), scene_->objects.end(), selected);
            const auto id = selected.IsNull() || match == scene_->objects.end() ? 0
                          : static_cast<int>(match - scene_->objects.begin()) + 1;
            emit objectSelected(id);
        }
    });
}

void Viewport::mouseMoveEvent(QMouseEvent* event)
{
    if (!scene_->ready) {
        return;
    }
    const auto point = pixels(event->position());
    const auto delta = point - scene_->previousMouse;
    scene_->previousMouse = point;
    runOperation(tr("Move pointer"), [this, event, point, delta] {
        if (event->buttons().testFlag(Qt::RightButton)) {
            scene_->view->Rotation(point.x(), point.y());
        } else if (event->buttons().testFlag(Qt::MiddleButton)) {
            scene_->view->Pan(delta.x(), -delta.y());
        } else if (event->buttons() == Qt::NoButton) {
            scene_->context->MoveTo(point.x(), point.y(), scene_->view, true);
        }
    });
}

void Viewport::wheelEvent(QWheelEvent* event)
{
    if (!scene_->ready) {
        return;
    }
    const auto point = pixels(event->position());
    const int zoom = std::clamp(event->angleDelta().y(), -600, 600) / 3;
    if (zoom != 0) {
        runOperation(tr("Zoom"), [this, point, zoom] {
            scene_->view->StartZoomAtPoint(point.x(), point.y());
            scene_->view->ZoomAtPoint(0, 0, zoom, 0);
        });
    }
    event->accept();
}

}  // namespace graph3d
