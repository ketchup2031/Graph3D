#pragma once

#include "document/Document.h"

#include <QStringList>

namespace graph3d::io {

// Write a new folder containing the project, nested sources and any selected
// drawings or specifications. Return the path of the copied project.
QString savePortableAssembly(const document::Document& model, const QString& owner,
                             const QString& destination, const QStringList& documents = {});

}  // namespace graph3d::io
