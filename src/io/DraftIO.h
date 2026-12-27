#pragma once

#include "drawing/Draft.h"

namespace graph3d::io {

drawing::Draft openDraft(const QString& path, QByteArray* revision = nullptr);
void saveDraft(const QString& path, const drawing::Draft& draft, QByteArray* revision = nullptr);

}  // namespace graph3d::io
