#pragma once

#include "io/ModelViewsIO.h"

#include <QStringList>

namespace graph3d::io {

// Each successful execution is published as a folder containing a STEP/PDF pair.
// Empty selection means all named variants or the base model if there are none.
QJsonObject exportVariants(const ModelSource& source, const QString& directory,
                           QStringList variants, bool includeBase, int bodyId = 0);

}  // namespace graph3d::io
