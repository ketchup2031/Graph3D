#pragma once

#include "io/ModelViewsIO.h"

#include <QStringList>

namespace graph3d::io {

struct BatchOptions {
    bool stl = false;
    bool editableDrawing = false;
    bool verifyStep = false;
};

// A variant's entire requested set is published together or not at all.
// Empty selection means all named variants or the base model if there are none.
QJsonObject exportVariants(const ModelSource& source, const QString& directory,
                           QStringList variants, bool includeBase, int bodyId = 0,
                           BatchOptions options = {});

}  // namespace graph3d::io
