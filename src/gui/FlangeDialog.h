#pragma once

#include "document/Document.h"

#include <optional>

class QWidget;

namespace graph3d {

std::optional<document::Document> requestFlange(QWidget* parent);

}  // namespace graph3d
