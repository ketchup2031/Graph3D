#pragma once

#include "document/Document.h"

namespace graph3d::document {

struct FlangeDimensions {
    double outer = 100;
    double bore = 40;
    double thickness = 15;
    double pitchDiameter = 70;
    double holeDiameter = 10;
    int count = 4;
};

struct FlangeMetrics {
    double volumeMm3;
    double minimumWebMm;
    double angularPitch;
};

// Exact for a flat disk with a concentric bore and equally spaced through holes.
FlangeMetrics flangeMetrics(const FlangeDimensions& dimensions);
Document makeFlange(const FlangeDimensions& dimensions, std::string_view material);

}  // namespace graph3d::document
