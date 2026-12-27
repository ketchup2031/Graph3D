#include "io/ProjectIO.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

void check(bool condition, const char* message)
{
    if (!condition) { throw std::runtime_error(message); }
}

class Client {
public:
    Client(const QString& program, const QString& workspace)
    {
        process_.start(program, {"--workspace", workspace});
        check(process_.waitForStarted(10000), "Could not start graph3d-mcp");
        const auto init = request("initialize", {{"protocolVersion", "2025-11-25"},
            {"clientInfo", QJsonObject{{"name", "test"}, {"version", "1"}}}, {"capabilities", QJsonObject{}}});
        check(init.value("protocolVersion") == "2025-11-25", "Protocol negotiation failed");
        send({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}});
    }

    QJsonObject request(const QString& method, const QJsonObject& params = {})
    {
        send({{"jsonrpc", "2.0"}, {"id", ++id_}, {"method", method}, {"params", params}});
        QElapsedTimer timer;
        timer.start();
        while (!process_.canReadLine() && timer.elapsed() < 20000) {
            if (!process_.waitForReadyRead(20000 - static_cast<int>(timer.elapsed()))) { break; }
        }
        if (!process_.canReadLine()) {
            throw std::runtime_error("MCP reply timed out: " + process_.readAllStandardError().toStdString());
        }
        const auto line = process_.readLine();
        const auto result = QJsonDocument::fromJson(line).object();
        if (result.value("id").toInt() != id_ || !result.value("result").isObject()) {
            throw std::runtime_error("Invalid MCP response: " + line.toStdString());
        }
        return result.value("result").toObject();
    }

    QJsonObject call(const QString& tool, const QJsonObject& args = {}, bool expectFailure = false)
    {
        const auto result = request("tools/call", {{"name", tool}, {"arguments", args}});
        if (result.value("isError").toBool() != expectFailure) {
            throw std::runtime_error(tool.toStdString() + ": " + QJsonDocument(result).toJson().toStdString());
        }
        return result.contains("structuredContent") ? result.value("structuredContent").toObject() : result;
    }

    void stop()
    {
        process_.closeWriteChannel();
        check(process_.waitForFinished(5000) && process_.exitStatus() == QProcess::NormalExit && process_.exitCode() == 0,
              "MCP server did not stop cleanly at EOF");
    }

private:
    void send(const QJsonObject& message)
    {
        const auto frame = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
        check(process_.write(frame) == frame.size() && process_.waitForBytesWritten(5000), "Could not send request");
    }
    QProcess process_;
    int id_ = 0;
};

QJsonObject circle(double x, double y, double radius)
{
    return {{"type", "circle"}, {"center", QJsonArray{x, y}}, {"radius_mm", radius}};
}

void scenario(const QString& program)
{
    QTemporaryDir directory;
    check(directory.isValid(), "Could not create workspace");
    Client client(program, directory.path());
    check(client.request("tools/list").value("tools").toArray().size() == 9, "Missing Graph3D tools");
    client.call("new_model");
    client.call("apply_operations", {{"operations", QJsonArray{
        QJsonObject{{"op", "sketch"}, {"plane", "XY"}, {"entities", QJsonArray{
            circle(0, 0, 50), circle(0, 0, 20), circle(35, 0, 5), circle(0, 35, 5), circle(-35, 0, 5), circle(0, -35, 5)}}},
        QJsonObject{{"op", "extrude"}, {"sketch", 1}, {"distance_mm", 15}}
    }}});
    const auto measure = [&](double volume, double height) {
        const auto measured = client.call("measure_body", {{"body", 2}});
        const auto size = measured.value("size_mm").toArray();
        check(measured.value("solid_count") == 1 && std::abs(measured.value("volume_mm3").toDouble() - volume) < 0.01,
              "Unexpected flange volume or number of solids");
        check(std::abs(size[0].toDouble() - 100) < 1.e-6 && std::abs(size[1].toDouble() - 100) < 1.e-6
            && std::abs(size[2].toDouble() - height) < 1.e-6, "Unexpected flange dimensions");
    };
    measure(94247.7796, 15);
    check(client.call("planar_faces", {{"body", 2}}).value("faces").toArray().size() == 2, "Bad planar face list");
    client.call("apply_operations", {{"operations", QJsonArray{
        QJsonObject{{"op", "edit_extrude"}, {"id", 2}, {"distance_mm", 25}},
        QJsonObject{{"op", "hole"}, {"body", 2}, {"center_mm", QJsonArray{23, 0, 25}}, {"outward", QJsonArray{0, 0, 1}},
                    {"diameter_mm", 200}}
    }}}, true);
    measure(94247.7796, 15);
    client.call("apply_operations", {{"operations", QJsonArray{
        QJsonObject{{"op", "edit_extrude"}, {"id", 2}, {"distance_mm", 20}}, QJsonObject{{"op", "rebuild"}}
    }}});
    measure(125663.7061, 20);
    const auto preview = client.call("preview_body", {{"body", 2}}).value("content").toArray().first().toObject();
    check(preview.value("type") == "image" && QByteArray::fromBase64(preview.value("data").toString().toLatin1()).startsWith("\x89PNG"),
          "MCP preview is not a PNG image");
    client.call("save_model", {{"path", "../escaped.graph3d"}}, true);
    client.call("save_model", {{"path", "flange.graph3d"}});
    client.call("save_model", {{"path", "flange.graph3d"}}, true);
    client.call("export_body", {{"body", 2}, {"path", "flange.step"}, {"format", "step"}});
    client.call("export_body", {{"body", 2}, {"path", "flange.pdf"}, {"format", "pdf"}});
    for (const auto& pair : {std::pair{"flange.step", "ISO-10303-21"}, std::pair{"flange.pdf", "%PDF-"}}) {
        QFile file(directory.filePath(pair.first));
        check(file.open(QIODevice::ReadOnly) && file.peek(50).startsWith(pair.second), "Export format is incorrect");
    }
    const auto document = graph3d::io::openProject(directory.filePath("flange.graph3d"));
    check(document.find(1) && std::get<graph3d::geometry::Sketch>(document.find(1)->parameters).entities.size() == 6,
          "Saved model lost its editable sketch");
    client.call("new_model");
    client.call("open_model", {{"path", "flange.graph3d"}});
    measure(125663.7061, 20);
    client.call("new_model");
    client.call("apply_operations", {{"operations", QJsonArray{
        QJsonObject{{"op", "sketch"}, {"plane", "XY"}, {"entities", QJsonArray{circle(0,0,50), circle(0,0,20)}}},
        QJsonObject{{"op", "extrude"}, {"sketch", 1}, {"distance_mm", 15}},
        QJsonObject{{"op", "hole"}, {"body", 2}, {"center_mm", QJsonArray{35,0,15}},
                    {"outward", QJsonArray{0,0,1}}, {"diameter_mm", 10}},
        QJsonObject{{"op", "circular_pattern"}, {"seed", 3}, {"count", 4}, {"axis", "Z"},
                    {"origin_mm", QJsonArray{0,0,0}}, {"angle_deg", 360}}
    }}});
    const auto checkPattern = [&](int count, double volume) {
        const auto row = client.call("inspect_model").value("operations").toArray().last().toObject();
        check(row.value("operation") == "circular_pattern" && row.value("count") == count && row.value("seed") == 3,
              "MCP did not report the circular pattern");
        const auto report = client.call("measure_body", {{"body", 4}});
        check(report.value("solid_count") == 1 && std::abs(report.value("volume_mm3").toDouble() - volume) < 0.01,
              "MCP circular pattern geometry mismatch");
    };
    checkPattern(4, 94247.7796);
    client.call("export_body", {{"body", 4}, {"path", "flange.stl"}, {"format", "stl"}});
    check(QFileInfo(directory.filePath("flange.stl")).size() > 84, "MCP STL is missing or empty");
    client.call("export_body", {{"body", 4}, {"path", "flange.stl"}, {"format", "stl"}}, true);
    const auto stats = client.call("measure_body", {{"body", 4}});
    check(stats.value("area_mm2").toDouble() > 0 && stats.value("mass_kg").isNull()
        && stats.value("centroid_mm").toArray().size() == 3, "MCP properties incomplete");
    auto change = QJsonObject{{"op", "edit_circular_pattern"}, {"id", 4}, {"count", 6}, {"axis", "Z"},
        {"origin_mm", QJsonArray{0,0,0}}, {"angle_deg", -360}};
    client.call("apply_operations", {{"operations", QJsonArray{change}}});
    checkPattern(6, 91891.5851);
    change["angle_deg"] = 0;
    client.call("apply_operations", {{"operations", QJsonArray{
        QJsonObject{{"op", "edit_extrude"}, {"id", 2}, {"distance_mm", 20}}, change}}}, true);
    checkPattern(6, 91891.5851);
    client.stop();
}

}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        scenario(app.arguments().at(1));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
