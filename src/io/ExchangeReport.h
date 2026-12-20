#pragma once

#include <QJsonObject>

namespace graph3d::io {

QJsonObject exportForExchange(const QString& input, const QString& output, bool allSheets);
QJsonObject compareExchange(const QString& reference, const QString& received, double toleranceMm);

}  // namespace graph3d::io
