#include "io/DraftIO.h"
#include "io/DxfIO.h"
#include "io/Exchange.h"
#include "io/FileIO.h"
#include "io/ProjectIO.h"
#include "io/ModelCheck.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <Standard_Failure.hxx>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

namespace io = graph3d::io;
namespace doc = graph3d::document;
namespace draw = graph3d::drawing;
namespace geom = graph3d::geometry;

void check(bool value, const char* message)
{
    if (!value) { throw std::runtime_error(message); }
}

QJsonObject run(const QString& program, const QStringList& arguments, int code)
{
    QProcess process;
    process.start(program, arguments);
    check(process.waitForStarted(5000), "Could not start graph3d-cli");
    if (!process.waitForFinished(45000)) {
        process.kill();
        process.waitForFinished(1000);
        throw std::runtime_error("graph3d-cli timed out");
    }
    const auto output = process.readAllStandardOutput();
    const auto json = QJsonDocument::fromJson(output);
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != code || !json.isObject()) {
        throw std::runtime_error("Unexpected CLI result " + std::to_string(process.exitCode()) + ": "
            + output.toStdString() + process.readAllStandardError().toStdString());
    }
    return json.object();
}

bool finding(const QJsonObject& report, const QString& code)
{
    for (const auto entry : report.value("findings").toArray()) {
        if (entry.toObject().value("code") == code) { return true; }
    }
    return false;
}

void batch(const QString& cli, const QString& source, const QDir& output)
{
    const auto original = io::readFile(source);
    const auto health = run(cli, {"check", "--input", source}, 0);
    check(health.value("checked") == 3 && health.value("failed") == 0, "family check did not run all variants");
    for (const auto& entry : health.value("variants").toArray()) {
        const auto data = entry.toObject().value("bodies").toArray().at(0).toObject();
        check(data.value("solid_count") == 1 && data.value("mass_kg").isNull()
            && data.value("volume_mm3").toDouble() > 0 && data.value("area_mm2").toDouble() > 0,
            "invalid computed dimensions or unknown density reported as zero");
    }
    const auto mixed = run(cli, {"check", "--input", source, "--variant", "Missing", "--variant", "Small",
        "--variant", "Small", "--base"}, 2);
    check(mixed.value("checked") == 3 && mixed.value("failed") == 1, "invalid, repeated or base variant selection");
    check(run(cli, {"check", "--input", source, "--body", "1"}, 2).value("failed") == 3, "accepted a sketch as a solid");
    check(run(cli, {"check", "--input", source, "--stl"}, 1).value("status") == "error", "accepted invalid options");
    const auto extended = run(cli, {"batch-export", "--input", source, "--output", output.filePath("extended"),
        "--variant", "Large", "--drawing", "--stl", "--verify-step", "--language", "ru"}, 0);
    check(extended.value("language") == "ru", "localized export did not use the requested catalog");
    check(run(cli, {"batch-export", "--input", source, "--output", output.filePath("bad-lang"),
        "--language", "../unsupported"}, 1).value("status") == "error", "accepted an unknown language");
    const auto row = extended.value("variants").toArray().at(0).toObject();
    check(row.value("step_check").toObject().value("status") == "ok", "STEP was not read back");
    check(!io::readStl(row.value("stl").toString()).vertices.empty(), "batch mesh was empty");
    const auto editable = io::openDraft(row.value("drawing").toString());
    check(editable.modelViews && editable.modelViews->variant == QString("Large")
        && QFileInfo(editable.modelViews->sourcePath) == QFileInfo(source), "published drawing lost the pinned source");
    auto changed = row.value("source_geometry").toObject();
    changed.insert("volume_mm3", changed.value("volume_mm3").toDouble() + 10);
    bool rejected = false;
    try { io::checkStepTransfer(changed, row.value("step").toString()); }
    catch (const std::exception&) { rejected = true; }
    check(rejected, "STEP verification accepted a changed volume");
    const auto path = output.filePath("batch");
    const auto args = QStringList{"batch-export", "--input", source, "--output", path};
    const auto report = run(cli, args, 0);
    check(report.value("exported") == 3 && report.value("failed") == 0, "Three variants did not export");
    const auto variants = report.value("variants").toArray();
    for (int i = 0; i < variants.size(); ++i) {
        const auto row = variants[i].toObject();
        const auto id = row.value("variant").toString();
        const double diameter = id == "Small" ? 30 : id == "Medium" ? 35 : id == "Large" ? 40 : 0;
        const auto shape = io::readStep(row.value("step").toString());
        Bnd_Box box;
        BRepBndLib::AddOptimal(shape, box, false, false);
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        check(diameter > 0 && std::abs(x1 - x0 - diameter) < 1.e-5 && std::abs(z1 - z0 - 8) < 1.e-5,
              "STEP variant geometry has incorrect dimensions");
        check(io::readFile(row.value("pdf").toString()).startsWith("%PDF-"), "Missing drawing PDF");
    }
    check(run(cli, args, 2).value("failed") == 3, "Batch overwrote an existing result");
    const auto partialPath = output.filePath("partial");
    const auto partial = run(cli, {"batch-export", "--input", source, "--output", partialPath,
        "--variant", "Missing", "--variant", "Small", "--body", "2"}, 2);
    check(partial.value("exported") == 1 && partial.value("failed") == 1, "Failure blocked a valid later variant");
    check(QDir(partialPath).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot) == QStringList{"002-Small"},
          "A failed variant left an incomplete output");
    check(io::readFile(source) == original, "Batch export changed the source project");
}

void exchange(const QString& cli, const QDir& output)
{
    const auto legacy = output.filePath("legacy-russian.dxf");
    io::writeFile(legacy, "0\nSECTION\n2\nHEADER\n9\n$DWGCODEPAGE\n3\nANSI_1251\n9\n$INSUNITS\n70\n4\n0\nENDSEC\n"
        "0\nSECTION\n2\nENTITIES\n0\nTEXT\n8\n" "\xca\xee\xed\xf2\xf3\xf0" "\n10\n30\n20\n-40\n40\n4\n1\n"
        "\xd0\xe0\xe7\xec\xe5\xf0" "\n0\nENDSEC\n0\nEOF\n");
    const auto russian = io::importDxf(legacy);
    check(russian.drawing.items.front().text == QStringLiteral("Размер")
        && russian.drawing.layers.at(russian.drawing.items.front().layer).name == QStringLiteral("Контур"),
        "Legacy Windows-1251 notes or layers were corrupted");

    const auto save = [&](const QString& name, double hole) {
        doc::Document model;
        const auto id = model.addExtrude(model.addSketch({geom::Plane::XY, {
            geom::Rectangle{{0, 0}, {100, 70}}, geom::Circle{{hole, 35}, 5}}}), 15);
        model.setPartProperties(id, {"CHECK-01", "Control plate"});
        const auto project = output.filePath(name + ".graph3d");
        const auto step = output.filePath(name + ".step");
        io::saveProject(project, model);
        check(run(cli, {"exchange-export", "--input", project, "--output", step}, 0).value("status") == "exported",
              "The control STEP did not export");
        return step;
    };
    const auto original = save("control-plate", 30);
    for (const auto& suffix : {QStringLiteral("stl"), QStringLiteral("igs")}) {
        const auto target = output.filePath("control-plate." + suffix);
        const auto args = QStringList{"exchange-export", "--input", output.filePath("control-plate.graph3d"), "--output", target};
        check(run(cli, args, 0).value("status") == "exported", "extended exchange export failed");
        if (suffix == "stl") { check(!io::readStl(target).vertices.empty(), "cannot read exported STL"); }
        else { check(!io::readIges(target).IsNull(), "cannot read exported IGES"); }
        check(run(cli, args, 1).value("status") == "error", "overwrote an exchange file");
    }
    const auto altered = save("moved-hole", 55);
    const auto compare = [&](const QString& a, const QString& b, int exit) {
        return run(cli, {"compare", "--reference", a, "--received", b}, exit);
    };
    check(compare(original, original, 0).value("status") == "match", "The STEP did not match itself");
    check(finding(compare(original, altered, 2), "step.solid_geometry"),
          "The STEP report missed an altered hole with the same bounding box and volume");

    draw::Draft drawing;
    drawing.title = "Control plate";
    drawing.layers = {{"0"}, {"CONTOUR"}, {"DIMENSIONS"}, {"CENTERS"}};
    drawing.items = {
        {draw::DraftKind::Rectangle, {30, 30}, {130, 100}},
        {draw::DraftKind::Circle, {60, 65}, {65, 65}},
        {draw::DraftKind::Horizontal, {30, 100}, {130, 100}, {80, 120}},
        {draw::DraftKind::Diameter, {60, 65}, {65, 65}, {80, 77}},
        {draw::DraftKind::Line, {48, 65}, {72, 65}},
    };
    for (std::size_t i = 0; i < drawing.items.size(); ++i) {
        drawing.items[i].layer = i < 2 ? 1 : i < 4 ? 2 : 3;
        drawing.items[i].id = QUuid::createUuid();
    }
    drawing.items.back().stroke = draw::DraftStroke::Center;
    const auto draft = output.filePath("control-plate.g3draw");
    const auto dxf = output.filePath("control-plate.dxf");
    io::saveDraft(draft, drawing);
    check(run(cli, {"exchange-export", "--input", draft, "--output", dxf}, 0).value("losses").toObject().isEmpty(),
          "The control drawing did not transfer to DXF");
    check(compare(dxf, dxf, 0).value("status") == "match", "The DXF did not match itself");
    if (qEnvironmentVariableIsSet("GRAPH3D_LIBREDWG_DIR")) {
        const auto dwg = output.filePath("control-plate.dwg");
        run(cli, {"exchange-export", "--input", draft, "--output", dwg}, 0);
        check(compare(dwg, dxf, 0).value("status") == "match", "DXF to DWG changed the benchmark drawing");
    }

    drawing.paper.eskd = true;
    drawing.paper.portrait = true;
    drawing.paper.requirements = "Finish edges";
    drawing.items[2].text = "CHANGE";
    drawing.items.pop_back();
    drawing.layers[3].name = "RENAMED";
    drawing.items[1].b += QPointF(1, 0);
    const auto changedDraft = output.filePath("changed.g3draw");
    const auto changed = output.filePath("changed.dxf");
    io::saveDraft(changedDraft, drawing);
    const auto losses = run(cli, {"exchange-export", "--input", changedDraft, "--output", changed}, 0).value("losses").toObject();
    check(losses.value("Sheet frame and title block") == 1 && losses.value("Technical requirements") == 1,
          "The DXF export report missed paper formatting losses");
    const auto report = compare(dxf, changed, 2);
    check(finding(report, "drawing.layers") && finding(report, "drawing.geometry_or_dimension_references")
        && finding(report, "drawing.layer_style_or_dimension_text"), "The drawing report missed changes");
}

}  // namespace

int main(int argc, char** argv)
{
    const QCoreApplication app(argc, argv);
    QTemporaryDir temporary;
    try {
        const auto args = app.arguments();
        const QDir output(args.size() > 3 ? args[3] : temporary.path());
        check(output.exists(), "The test output folder does not exist");
        batch(args.at(1), args.at(2), output);
        exchange(args.at(1), output);
    } catch (const Standard_Failure& error) {
        std::cerr << error.GetMessageString() << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
