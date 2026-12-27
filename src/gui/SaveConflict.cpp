#include "gui/SaveConflict.h"

#include "io/ModelViewsIO.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>

#include <exception>

namespace graph3d {
namespace {
QString tr(const char* text) { return QCoreApplication::translate("SaveConflict", text); }
}

QByteArray fileRevision(const QString& path)
{
    if (path.isEmpty()) { return {}; }
    try {
        return io::currentModelDigest(path);
    } catch (const std::exception&) {
        // Treat unreadable or oversized files as conflicts, never as an empty document.
        return {};
    }
}

SaveDecision checkBeforeSave(QWidget* owner, const QString& target,
                             const QString& openedPath, const QByteArray& openedRevision)
{
    if (openedPath.isEmpty() || (target != openedPath && QFileInfo(target) != QFileInfo(openedPath))) {
        return SaveDecision::Write;
    }
    const auto revision = fileRevision(target);
    if (!revision.isEmpty() && revision == openedRevision) { return SaveDecision::Write; }

    const QFileInfo info(target);
    const bool removed = !info.exists() && !info.isSymLink();
    QMessageBox box(owner);
    box.setObjectName(QStringLiteral("externalSaveConflict"));
    box.setWindowTitle(tr("File changed on disk"));
    box.setIcon(QMessageBox::Warning);
    box.setTextFormat(Qt::PlainText);
    box.setText((removed ? tr("The file %1 was removed after you opened it.")
        : revision.isEmpty() ? tr("Cannot verify the current contents of %1.")
        : tr("Another program changed %1 after you opened it.")).arg(info.absoluteFilePath()));
    box.setInformativeText(tr("Save a copy to keep both versions."));
    box.setStandardButtons(QMessageBox::Cancel);
    auto* saveAs = box.addButton(tr("Save copy"), QMessageBox::AcceptRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.setEscapeButton(QMessageBox::Cancel);
    if (removed || !revision.isEmpty()) {
        auto* write = box.addButton(removed ? tr("Create again") : tr("Overwrite"), QMessageBox::DestructiveRole);
        write->setObjectName(QStringLiteral("confirmExternalOverwrite"));
    }
    box.exec();
    if (box.clickedButton() == saveAs) { return SaveDecision::SaveAs; }
    if (box.clickedButton() && box.buttonRole(box.clickedButton()) == QMessageBox::DestructiveRole) {
        return SaveDecision::Write;
    }
    return SaveDecision::Cancel;
}

}  // namespace graph3d
