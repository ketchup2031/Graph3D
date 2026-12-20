#include "gui/AiChatDock.h"
#include "io/ProjectIO.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>

#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {

namespace cad = graph3d::document;
using graph3d::AiChatDock;

void check(bool predicate, const char* message)
{
    if (!predicate) { throw std::runtime_error(message); }
}

bool until(const std::function<bool()>& condition)
{
    QElapsedTimer timer;
    timer.start();
    do {
        QApplication::processEvents();
        if (condition()) { return true; }
        QThread::msleep(5);
    } while (timer.elapsed() < 15000);
    return false;
}

class MockApi : public QTcpServer
{
public:
    MockApi()
    {
        check(listen(QHostAddress::LocalHost), "Could not listen on loopback");
        connect(this, &QTcpServer::newConnection, this, [this] {
            auto* client = nextPendingConnection();
            connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
            connect(client, &QTcpSocket::readyRead, this, [this, client, data = QByteArray{}]() mutable {
                data += client->readAll();
                const auto headerEnd = data.indexOf("\r\n\r\n");
                if (headerEnd < 0) { return; }
                int length = data.startsWith("GET ") ? 0 : -1;
                for (const auto& line : data.first(headerEnd).split('\n')) {
                    if (line.toLower().startsWith("content-length:")) { length = line.sliced(15).trimmed().toInt(); }
                }
                if (length < 0 || data.size() < headerEnd + 4 + length) { return; }
                authenticated = data.first(headerEnd).contains("Bearer local-test-key");
                lastRoute = data.first(headerEnd).split('\n').value(0).trimmed();
                ++requests;
                lastRequest = QJsonDocument::fromJson(data.sliced(headerEnd + 4, length)).object();
                const auto json = QJsonDocument(response).toJson(QJsonDocument::Compact);
                client->write(QByteArray("HTTP/1.1 ") + responseStatus
                    + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                    + QByteArray::number(json.size()) + "\r\n\r\n" + json);
                client->disconnectFromHost();
            });
        });
    }

    QUrl address() const { return QUrl(QStringLiteral("http://127.0.0.1:%1/v1/responses").arg(serverPort())); }

    void plan(const QString& tool, const QJsonObject& args)
    {
        response = {{"status", "completed"}, {"output", QJsonArray{QJsonObject{
            {"type", "function_call"}, {"name", tool},
            {"arguments", QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact))}}}}};
    }

    QJsonObject response, lastRequest;
    QByteArray responseStatus = "200 OK";
    QByteArray lastRoute;
    int requests = 0;
    bool authenticated = false;
};

QJsonObject circle(double x, double y, double radius)
{
    return {{"type", "circle"}, {"center", QJsonArray{x, y}}, {"radius_mm", radius}};
}

double volume(const cad::Document& model)
{
    const auto& shape = model.find(2)->shape;
    TopExp_Explorer solids(shape, TopAbs_SOLID);
    check(solids.More(), "Body is not a solid");
    solids.Next();
    check(!solids.More(), "Body has more than one solid");
    GProp_GProps mass;
    BRepGProp::VolumeProperties(shape, mass);
    return mass.Mass();
}

void scenario(const QString& variantsFile)
{
    QTemporaryDir directory;
    check(directory.isValid(), "Could not create temporary export folder");
    MockApi api;
    cad::Document model;
    QString path;
    AiChatDock dock(nullptr, [&] {
        return AiChatDock::Context{{path, {}, model.workingCopy()}, model.find(2) ? 2 : 0, true};
    }, [&](const cad::Document& prepared, std::uint64_t revision, int) {
        return model.applyPrepared(prepared, revision);
    }, [&] { return directory.path(); }, api.address());
    dock.resize(430, 700);
    dock.show();
    auto* key = dock.findChild<QLineEdit*>("aiApiKey");
    auto* models = dock.findChild<QComboBox*>("aiModel");
    auto* load = dock.findChild<QPushButton*>("aiLoadModels");
    auto* prompt = dock.findChild<QPlainTextEdit*>("aiPrompt");
    auto* send = dock.findChild<QPushButton*>("aiSend");
    auto* apply = dock.findChild<QPushButton*>("aiApply");
    auto* discard = dock.findChild<QPushButton*>("aiDiscard");
    auto* transcript = dock.findChild<QPlainTextEdit*>("aiTranscript");
    auto* image = dock.findChild<QLabel*>("aiPreview");
    auto* status = dock.findChild<QLabel*>("aiStatus");
    key->setText("agt_codex_test_placeholder");
    load->click();
    check(status->text().contains("Codex token") && api.requests == 0, "A Codex token was sent to the OpenAI API");
    key->setText("local-test-key");
    api.responseStatus = "401 Unauthorized";
    api.response = {{"error", QJsonObject{{"code", "invalid_api_key"}, {"message", "local-test-key"}}}};
    load->click();
    check(until([&] { return status->text().contains("401"); }) && !status->text().contains("local-test-key"),
          "The key error is missing or reveals the supplied credential");
    api.responseStatus = "200 OK";
    api.response = {{"data", QJsonArray{QJsonObject{{"id", "gpt-4.1-mini"}},
        QJsonObject{{"id", "gpt-4o-realtime-preview"}}, QJsonObject{{"id", "text-embedding-3-small"}},
        QJsonObject{{"id", "gpt-5.2"}}, QJsonObject{{"id", "gpt-5.2"}}}}};
    load->click();
    check(until([&] { return models->count() == 2; }) && api.authenticated
        && api.lastRoute.startsWith("GET /v1/models "), "Model discovery did not load the filtered, authenticated list");
    key->setText("other-local-test-key");
    check(models->count() == 0, "Models from the previous key were reused");
    key->setText("local-test-key");
    load->click();
    check(until([&] { return models->count() == 2; }), "The list did not reload");
    models->setCurrentText("gpt-5.2");
    const auto ask = [&](const QString& question) {
        prompt->setPlainText(question);
        check(send->isEnabled(), "Chat Send was disabled unexpectedly");
        send->click();
    };
    api.plan("apply_operations", {{"operations", QJsonArray{
        QJsonObject{{"op", "sketch"}, {"plane", "XY"}, {"entities", QJsonArray{
            circle(0, 0, 50), circle(0, 0, 20), circle(35, 0, 5), circle(0, 35, 5), circle(-35, 0, 5), circle(0, -35, 5)}}},
        QJsonObject{{"op", "extrude"}, {"sketch", 1}, {"distance_mm", 15}}
    }}});
    ask("Build a five-hole flange");
    check(until([&] { return apply->isVisible() && !image->pixmap().isNull(); }), "No rendered proposal appeared");
    check(api.authenticated && api.lastRequest.value("tools").toArray().size() == 2, "Request did not advertise tools or send authorization");
    check(api.lastRoute.startsWith("POST /v1/responses ") && api.lastRequest.value("model") == "gpt-5.2",
          "The selected model was not sent with the message");
    check(api.lastRequest.value("store") == false && model.objects().empty(), "Preview modified the live model");
    discard->click();
    check(!apply->isVisible() && model.objects().empty(), "Discard changed the live model");
    ask("Build the same flange");
    check(until([&] { return apply->isVisible(); }), "The second proposal did not appear");
    apply->click();
    check(model.objects().size() == 2 && std::abs(volume(model) - 30000 * std::numbers::pi) < .001,
          "Apply did not create an editable flange");
    check(model.undo() && model.objects().empty() && !model.canUndo(), "Undo did not revert the complete batch");
    check(model.redo() && model.objects().size() == 2, "Redo did not restore the batch");

    const auto saved = directory.filePath("editable-flange.graph3d");
    graph3d::io::saveProject(saved, model);
    path = saved;
    model = graph3d::io::openProject(saved);
    dock.invalidate();
    api.plan("apply_operations", {{"operations", QJsonArray{
        QJsonObject{{"op", "edit_extrude"}, {"id", 2}, {"distance_mm", 20}}}}});
    ask("Set thickness to 20 mm");
    check(until([&] { return apply->isVisible(); }), "Edit proposal did not appear");
    check(transcript->toPlainText().contains("15 → 20") && std::abs(volume(model) - 30000 * std::numbers::pi) < .001,
          "The pending edit did not show the old and new values");
    apply->click();
    check(std::abs(volume(model) - 40000 * std::numbers::pi) < .001 && model.undo()
        && std::abs(volume(model) - 30000 * std::numbers::pi) < .001, "Edit did not apply and undo atomically");

    ask("Try the thickness change again");
    check(until([&] { return apply->isVisible(); }), "Stale edit proposal did not appear");
    model.editExtrude(2, 18);
    dock.updateAvailability(true, model.revision());
    check(!apply->isVisible() && std::abs(volume(model) - 36000 * std::numbers::pi) < .001,
          "A stale proposal changed a newer model");

    path = variantsFile;
    model = graph3d::io::openProject(path);
    dock.invalidate();
    api.plan("export_variants", {{"variants", QJsonArray{}}, {"body", 2}});
    ask("Export STEP and PDF for all variants");
    check(until([&] { return apply->isVisible(); }), "Export proposal did not appear");
    check(QDir(directory.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty(), "Preview wrote files");
    apply->click();
    for (const auto& folder : {"001-Large", "002-Medium", "003-Small"}) {
        QFile pdf(directory.filePath(QStringLiteral("%1/drawing.pdf").arg(folder)));
        QFile step(directory.filePath(QStringLiteral("%1/model.step").arg(folder)));
        check(pdf.open(QIODevice::ReadOnly) && pdf.read(5) == "%PDF-" &&
            step.open(QIODevice::ReadOnly) && step.read(13) == "ISO-10303-21;", "Missing export pair");
    }
    check(status->text().contains("3") && model.configuration().activeVariant == "Small", "Export modified the open model or missed a variant");

    api.plan("apply_operations", {{"operations", QJsonArray{QJsonObject{
        {"op", "set_variable"}, {"name", "outer"}, {"value", 32}, {"active_variant_only", true}}}}});
    ask("Set the outside diameter of the current variant to 32 mm");
    check(until([&] { return apply->isVisible(); }), "No proposal to change the driving variable appeared");
    apply->click();
    check(model.configuration().variants.at("Small").at("outer") == "32"
        && model.configuration().variants.at("Medium").at("outer") == "35"
        && model.undo() && model.configuration().variants.at("Small").at("outer") == "30",
        "The formula-driven variant edit affected a different variant or was not undoable");

    api.plan("export_variants", {{"variants", QJsonArray{}}, {"path", directory.path()}});
    ask("Save files");
    check(until([&] { return status->text().contains("allowed"); }) && !apply->isVisible(),
          "An API reply was able to choose a file path");
}

}  // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("Graph3D");
    QCoreApplication::setApplicationName("Graph3DAiChatTest");
    try {
        if (app.arguments().contains("--verify-packaged-tls")) {
            check(QSslSocket::supportsSsl(), "The packaged Qt installation has no working TLS backend");
        }
        scenario(app.arguments().at(1));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
