#include "io/BatchExport.h"

#include "drawing/Draft.h"
#include "io/Exchange.h"
#include "io/FileIO.h"

#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QTemporaryDir>

namespace graph3d::io {
namespace {

QString variantFolder(const QString& name)
{
    if (name.isEmpty()) { return QStringLiteral("base"); }
    // Keep folder names portable, even when the variant contains punctuation,
    // path separators or a reserved Windows device name.
    static const QRegularExpression unsuitable(QStringLiteral(R"([^\p{L}\p{N}_-]+)"));
    auto stem = name.normalized(QString::NormalizationForm_C);
    stem.replace(unsuitable, QStringLiteral("-"));
    return stem.left(48);
}

int selectedBody(const document::Document& model, int requested)
{
    const auto solid = [](const document::Object& object) {
        return canProjectBody(object) && TopExp_Explorer(object.shape, TopAbs_SOLID).More();
    };
    if (requested) {
        const auto* object = model.find(requested);
        if (!object || !solid(*object)) {
            fileError(QStringLiteral("Body #%1 is missing, failed, or has no solid.").arg(requested));
        }
        return requested;
    }
    int found = 0;
    for (const auto& object : model.objects()) {
        if (!object.visible || !document::isBody(object.parameters)) { continue; }
        if (object.status != document::Status::Ready) {
            fileError(QStringLiteral("Visible body #%1 failed: %2").arg(object.id).arg(QString::fromStdString(object.error)));
        }
        if (!solid(object)) { continue; }
        if (found) { fileError(QStringLiteral("Several solids are visible. Select one body with --body.")); }
        found = object.id;
    }
    if (!found) { fileError(QStringLiteral("There is no visible solid to export.")); }
    return found;
}

QJsonObject publish(const ModelSource& source, QDir& directory, const QString& variant, const QString& folder, int bodyId)
{
    const auto destination = directory.filePath(folder);
    const QFileInfo target(destination);
    if (target.exists() || target.isSymLink()) {
        fileError(QStringLiteral("Output folder already exists: %1").arg(destination));
    }

    auto configured = source;
    configured.document.selectVariant(variant.toStdString());
    const auto id = selectedBody(configured.document, bodyId);
    auto draft = drawing::newEskdDrawing();
    const auto& properties = configured.document.find(id)->properties;
    const auto name = QString::fromStdString(properties.name);
    draft.title = name.isEmpty() ? QFileInfo(configured.path).completeBaseName() : name;
    if (draft.title.isEmpty()) { draft.title = QStringLiteral("Graph3D"); }
    draft.number = QString::fromStdString(properties.designation);
    if (!variant.isEmpty()) { draft.title += QStringLiteral(" / ") + variant; }
    draft.modelViews = buildModelViews(configured, id, {}, drawing::draftSize(draft), nullptr, variant);

    QTemporaryDir stage(directory.filePath(".graph3d-export-XXXXXX"));
    if (!stage.isValid()) { fileError(QStringLiteral("Could not stage STEP and PDF in the output directory.")); }
    drawing::exportDraftPdf(stage.filePath("drawing.pdf"), draft);
    exportStepBody(stage.filePath("model.step"), configured.document, id);

    if (!directory.rename(QFileInfo(stage.path()).fileName(), folder)) {
        fileError(QStringLiteral("Could not publish both outputs in %1.").arg(destination));
    }
    return {{"variant", variant}, {"body", id}, {"status", "exported"},
            {"step", QDir(destination).filePath("model.step")}, {"pdf", QDir(destination).filePath("drawing.pdf")}};
}

}  // namespace

QJsonObject exportVariants(const ModelSource& source, const QString& path,
                           QStringList variants, bool includeBase, int bodyId)
{
    if (variants.contains(QString{})) { fileError(QStringLiteral("Use --base to export the base model.")); }
    if (variants.isEmpty() && !includeBase) {
        for (const auto& [name, overrides] : source.document.configuration().variants) {
            variants << QString::fromStdString(name);
        }
        includeBase = variants.isEmpty();
    }
    variants.removeDuplicates();
    if (includeBase) { variants.prepend(QString{}); }
    const QFileInfo output(path);
    if (path.isEmpty() || !QDir().mkpath(output.absoluteFilePath()) || !QFileInfo(output.absoluteFilePath()).isDir()) {
        fileError(QStringLiteral("Could not create the output directory."));
    }
    QDir directory(output.absoluteFilePath());
    QJsonArray rows;
    int exported = 0;
    for (const auto& variant : variants) {
        const auto folder = QStringLiteral("%1-%2").arg(rows.size() + 1, 3, 10, QLatin1Char('0')).arg(variantFolder(variant));
        try {
            rows.append(publish(source, directory, variant, folder, bodyId));
            ++exported;
        } catch (const Standard_Failure& error) {
            rows.append(QJsonObject{{"variant", variant}, {"status", "failed"},
                {"error", QString::fromUtf8(error.GetMessageString() ? error.GetMessageString() : "Open CASCADE failure")}});
        } catch (const std::exception& error) {
            rows.append(QJsonObject{{"variant", variant}, {"status", "failed"}, {"error", QString::fromUtf8(error.what())}});
        }
    }
    return {{"input", source.path}, {"exported", exported}, {"failed", rows.size() - exported}, {"variants", rows}};
}

}  // namespace graph3d::io
