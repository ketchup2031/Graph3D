#pragma once

#include "document/Document.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

#include <optional>

namespace graph3d::ai {

struct Reply
{
    QString text;
    QString tool;
    QJsonObject arguments;
};

struct ModelProposal
{
    document::Document prepared;
    QStringList changes;
    QImage preview;
    int previewBody = 0;
};

struct ExportProposal
{
    QStringList variants;
    bool includeBase = false;
    int body = 0;
};

QJsonObject request(const QString& model, const QJsonArray& conversation,
                   const document::Document& snapshot, int selectedId);
Reply parseReply(const QJsonObject& response);
ModelProposal previewEdits(const document::Document& snapshot, const QJsonObject& arguments, int selectedId);
ExportProposal previewExport(const document::Document& snapshot, const QJsonObject& arguments);

}  // namespace graph3d::ai
