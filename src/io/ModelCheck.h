#pragma once

#include "io/ModelViewsIO.h"

#include <QStringList>

namespace graph3d::io {

// Measurements use mm, mm², mm³ and kg. Unknown mass is JSON null.
QJsonObject bodyReport(const document::Document& model, int bodyId);
QJsonObject checkModel(const ModelSource& source, QStringList variants, bool includeBase, int bodyId = 0);
QJsonObject checkStepTransfer(const QJsonObject& expected, const QString& stepPath);
QStringList variantSelection(const document::Document& model, QStringList names, bool includeBase);

}  // namespace graph3d::io
