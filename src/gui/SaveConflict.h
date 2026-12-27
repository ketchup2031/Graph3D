#pragma once

#include <QByteArray>
#include <QString>

class QWidget;

namespace graph3d {

enum class SaveDecision { Write, SaveAs, Cancel };

QByteArray fileRevision(const QString& path);
SaveDecision checkBeforeSave(QWidget* owner, const QString& target,
                             const QString& openedPath, const QByteArray& openedRevision);

}  // namespace graph3d
