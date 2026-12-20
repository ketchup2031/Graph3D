#pragma once

#include "document/Document.h"

#include <QJsonArray>
#include <QJsonObject>

namespace graph3d::mcp {

class ModelTools {
public:
    explicit ModelTools(const QString& workspace);
    static QJsonArray list();
    QJsonObject call(const QString& tool, const QJsonObject& arguments);

private:
    QString path(const QString& name, const QString& extension, bool existing) const;
    QJsonObject inspection() const;

    QString workspace_;
    QString source_;
    document::Document model_;
    QJsonArray changes_;
};

}  // namespace graph3d::mcp
