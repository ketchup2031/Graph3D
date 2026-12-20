#include "io/PortableAssembly.h"

#include "io/DraftIO.h"
#include "io/FileIO.h"
#include "io/LinkedComponents.h"
#include "io/ProjectIO.h"
#include "io/SpecificationIO.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>

#include <algorithm>
#include <map>
#include <variant>

namespace graph3d::io {
namespace {

using Contents = std::variant<document::Document, drawing::Draft, drawing::SpecificationDocument>;

QString absolutePath(const QString& path)
{
    const QFileInfo file(path);
    const auto canonical = file.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? file.absoluteFilePath() : canonical);
}

QString identity(const QString& path)
{
    const auto key = absolutePath(path);
#ifdef Q_OS_WIN
    return key.toCaseFolded();
#else
    return key;
#endif
}

bool childPath(const QString& relative)
{
    return relative != ".." && !relative.startsWith("../") && !QDir::isAbsolutePath(relative);
}

struct Member {
    QString original, relative;
    Contents contents;
    bool written = false;
};

class Package {
public:
    Package(const document::Document& model, const QString& owner)
        : root_(identity(owner))
    {
        files_.emplace(root_, Member{absolutePath(owner), {}, model});
        discoverLinks(model);
    }

    QString write(const QString& destination, const QStringList& documents)
    {
        for (const auto& file : documents) { discover(file); }
        assignPaths();
        const QFileInfo target(destination);
        auto parent = target.absoluteDir();
        if (!parent.exists() || target.exists() || target.isSymLink() || target.fileName().isEmpty()) {
            fileError(QStringLiteral("Choose a new assembly package folder inside an existing directory."));
        }
        QTemporaryDir temporary(parent.filePath(".graph3d-package-XXXXXX"));
        if (!temporary.isValid()) { fileError(QStringLiteral("Could not stage the assembly package.")); }
        staging_ = QDir(temporary.path());
        for (const auto& [key, file] : files_) {
            if (!staging_.mkpath(QFileInfo(staging_.filePath(file.relative)).absolutePath())) {
                fileError(QStringLiteral("Could not create a package subfolder."));
            }
        }
        for (const auto& [key, file] : files_) {
            if (std::holds_alternative<document::Document>(file.contents)) { writeModel(key, 0); }
        }
        // Drawings link back to specifications, so write specifications first.
        for (const auto& [key, file] : files_) {
            if (const auto* spec = std::get_if<drawing::SpecificationDocument>(&file.contents)) {
                writeSpecification(file, *spec);
            }
        }
        for (const auto& [key, file] : files_) {
            if (const auto* draft = std::get_if<drawing::Draft>(&file.contents)) { writeDrawing(file, *draft); }
        }
        if (!parent.rename(QFileInfo(temporary.path()).fileName(), target.fileName())) {
            fileError(QStringLiteral("Could not move the package into its final folder."));
        }
        return QDir(target.absoluteFilePath()).filePath(files_.at(root_).relative);
    }

private:
    void discover(const QString& path, int depth = 0)
    {
        if (path.isEmpty()) { return; }
        const auto key = identity(path);
        if (files_.contains(key)) { return; }
        const auto full = absolutePath(path);
        const QFileInfo file(full);
        const auto ext = file.suffix().toLower();
        if (!file.isFile()) { fileError(QStringLiteral("Package source is missing: %1").arg(path)); }
        remaining_ -= file.size();
        if (files_.size() >= 128 || depth >= 16 || remaining_ < 0) {
            fileError(QStringLiteral("The portable assembly exceeds the linked file limit."));
        }
        if (ext == "graph3d") {
            const auto& member = files_.emplace(key, Member{full, {}, openProject(full)}).first->second;
            discoverLinks(std::get<document::Document>(member.contents), depth + 1);
        } else if (ext == "g3spec") {
            const auto& member = files_.emplace(key, Member{full, {}, openSpecification(full)}).first->second;
            const auto& spec = std::get<drawing::SpecificationDocument>(member.contents);
            discover(spec.sourcePath, depth + 1);
            discover(spec.drawingPath, depth + 1);
        } else if (ext == "g3draw") {
            const auto& member = files_.emplace(key, Member{full, {}, openDraft(full)}).first->second;
            const auto& draft = std::get<drawing::Draft>(member.contents);
            const auto sheet = [&](const drawing::Draft& current) {
                if (!current.modelViews) { return; }
                discover(current.modelViews->sourcePath, depth + 1);
                discover(current.modelViews->specificationPath, depth + 1);
            };
            sheet(draft);
            for (const auto& extra : draft.additionalSheets) { sheet(extra); }
        } else {
            fileError(QStringLiteral("Unsupported file in the assembly package: %1").arg(path));
        }
    }

    void discoverLinks(const document::Document& model, int depth = 0)
    {
        for (const auto& entry : model.objects()) {
            if (const auto* link = std::get_if<document::LinkedComponent>(&entry.parameters)) {
                discover(QString::fromStdString(link->sourcePath), depth);
            }
        }
    }

    void assignPaths()
    {
        struct Volume { QDir common; std::vector<Member*> members; };
        std::vector<Volume> volumes{{QFileInfo(files_.at(root_).original).absoluteDir(), {}}};
        for (auto& [key, file] : files_) {
            auto group = std::ranges::find_if(volumes, [&](const auto& v) {
                return !QDir::isAbsolutePath(v.common.relativeFilePath(file.original));
            });
            if (group == volumes.end()) {
                volumes.push_back({QFileInfo(file.original).absoluteDir(), {&file}});
            } else {
                while (!childPath(group->common.relativeFilePath(file.original))) {
                    if (!group->common.cdUp()) { fileError(QStringLiteral("Could not resolve assembly paths.")); }
                }
                group->members.push_back(&file);
            }
        }
        for (std::size_t i = 0; i < volumes.size(); ++i) {
            for (auto* file : volumes[i].members) {
                const auto relative = volumes[i].common.relativeFilePath(file->original);
                file->relative = volumes.size() == 1 ? relative : QStringLiteral("volume-%1/%2").arg(i + 1).arg(relative);
            }
        }
    }

    QString stage(const QString& source) const
    {
        return source.isEmpty() ? QString{} : staging_.filePath(files_.at(identity(source)).relative);
    }

    void writeModel(const QString& key, int depth)
    {
        auto& member = files_.at(key);
        if (member.written) { return; }
        if (depth >= 16 || active_.contains(key)) {
            fileError(QStringLiteral("Circular or excessively deep component reference: %1").arg(member.original));
        }
        active_.insert(key);
        const auto destination = staging_.filePath(member.relative);
        const auto& original = std::get<document::Document>(member.contents);
        auto model = original;
        model.clearHistory();
        std::vector<std::pair<document::ObjectId, document::LinkedComponent>> replacements;
        for (const auto& entry : original.objects()) {
            if (const auto* link = std::get_if<document::LinkedComponent>(&entry.parameters)) {
                const auto source = QString::fromStdString(link->sourcePath);
                writeModel(identity(source), depth + 1);
                replacements.emplace_back(entry.id, readLinkedComponent(stage(source), link->sourceObject, destination));
            }
        }
        model.refreshLinkedComponents(std::move(replacements));
        auto& keys = positionKeys_[key];
        for (const auto& entry : original.objects()) {
            const auto& copied = *model.find(entry.id);
            if (entry.status == document::Status::Ready && copied.status != document::Status::Ready) {
                fileError(QStringLiteral("Updating %1 broke operation #%2: %3").arg(member.original).arg(entry.id)
                    .arg(QString::fromStdString(copied.error)));
            }
            if (std::holds_alternative<document::LinkedComponent>(entry.parameters)) {
                keys.emplace(portableComponentIdentity(entry, member.original), portableComponentIdentity(copied, destination));
            }
        }
        saveProject(destination, model);
        member.written = true;
        active_.remove(key);
    }

    void remap(const QString& model, int assembly, auto& rows, std::map<QString, int>& history) const
    {
        if (model.isEmpty()) { return; }
        auto owner = identity(model);
        const auto& document = std::get<document::Document>(files_.at(owner).contents);
        if (const auto* object = document.find(assembly)) {
            if (const auto* link = std::get_if<document::LinkedComponent>(&object->parameters)) {
                owner = identity(QString::fromStdString(link->sourcePath));
            }
        }
        const auto& keys = positionKeys_.at(owner);
        const auto mapped = [&](const QString& key) {
            const auto it = keys.find(key);
            return it == keys.end() ? key : it->second;
        };
        std::map<QString, int> updated;
        for (const auto& [key, value] : history) {
            if (!updated.emplace(mapped(key), value).second) {
                fileError(QStringLiteral("Two specification positions refer to the same component after relocation."));
            }
        }
        history = std::move(updated);
        for (auto& row : rows) { row.key = mapped(row.key); }
    }

    void writeSpecification(const Member& file, drawing::SpecificationDocument spec) const
    {
        remap(spec.sourcePath, spec.assemblyId, spec.rows, spec.history);
        spec.sourcePath = stage(spec.sourcePath);
        spec.drawingPath = stage(spec.drawingPath);
        if (!spec.sourcePath.isEmpty()) { drawing::mergeSpecification(spec, *readSpecificationAssembly(spec)); }
        saveSpecification(staging_.filePath(file.relative), spec);
    }

    void writeDrawing(const Member& file, drawing::Draft draft) const
    {
        const auto update = [&](drawing::Draft& sheet) {
            if (!sheet.modelViews) { return; }
            auto& views = *sheet.modelViews;
            if (views.assembly && !views.sourcePath.isEmpty()) {
                auto table = std::make_shared<drawing::AssemblyDrawing>(*views.assembly);
                remap(views.sourcePath, views.bodyId, table->rows, table->positionHistory);
                views.assembly = std::move(table);
            }
            views.sourcePath = stage(views.sourcePath);
            views.specificationPath = stage(views.specificationPath);
            if (!views.sourcePath.isEmpty()) {
                views = buildModelViews(openModelSource(views.sourcePath), views.bodyId, drawing::sectionSettings(views),
                                        drawing::draftSize(sheet), &views);
            }
            if (!views.specificationPath.isEmpty()) { attachSpecification(views, views.specificationPath); }
        };
        update(draft);
        for (auto& sheet : draft.additionalSheets) { update(sheet); }
        saveDraft(staging_.filePath(file.relative), draft);
    }

    QString root_;
    QDir staging_;
    std::map<QString, Member> files_;
    std::map<QString, std::map<QString, QString>> positionKeys_;
    QSet<QString> active_;
    qint64 remaining_ = 256 * 1024 * 1024;
};

}  // namespace

QString savePortableAssembly(const document::Document& model, const QString& owner,
                             const QString& destination, const QStringList& documents)
{
    if (owner.isEmpty()) { fileError(QStringLiteral("Save the assembly project before copying it.")); }
    return Package(model, owner).write(destination, documents);
}

}  // namespace graph3d::io
