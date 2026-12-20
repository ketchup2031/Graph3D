#include "mcp/ModelTools.h"

#include <Standard_Failure.hxx>

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>

#include <cstdio>
#include <iostream>

#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif

namespace {

QJsonObject response(const QJsonValue& id, const QString& key, const QJsonObject& value)
{
    return {{"jsonrpc", "2.0"}, {"id", id}, {key, value}};
}

QJsonObject error(const QJsonValue& id, int code, const QString& message)
{
    return response(id, "error", {{"code", code}, {"message", message}});
}

QJsonObject toolResult(const QJsonObject& data, bool failed = false)
{
    if (data.contains("image")) {
        return {{"content", QJsonArray{QJsonObject{{"type", "image"}, {"mimeType", data.value("mimeType")},
                                                  {"data", data.value("image")}}}}};
    }
    return {{"isError", failed}, {"structuredContent", data},
            {"content", QJsonArray{QJsonObject{{"type", "text"},
                {"text", QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact))}}}}};
}

class Session {
public:
    explicit Session(const QString& workspace) : tools_(workspace) {}

    QJsonObject handle(const QByteArray& line)
    {
        QJsonParseError parseError;
        const auto json = QJsonDocument::fromJson(line, &parseError);
        if (parseError.error != QJsonParseError::NoError) { return error(QJsonValue::Null, -32700, "Invalid JSON"); }
        const auto request = json.object();
        const auto id = request.value("id");
        const auto validId = id.isString() || id.isDouble();
        const auto method = request.value("method");
        const auto params = request.value("params");
        if (!json.isObject() || request.value("jsonrpc") != "2.0" || !method.isString()
            || (!id.isUndefined() && !validId)) {
            return error(validId ? id : QJsonValue(QJsonValue::Null), -32600, "Invalid request");
        }
        if (id.isUndefined()) {
            if (method == "notifications/initialized" && negotiated_) { initialized_ = true; }
            return {};
        }
        if (!params.isUndefined() && !params.isObject()) { return error(id, -32602, "Expected an object for params"); }
        const auto parameters = params.toObject();
        if (method == "initialize") {
            if (negotiated_ || !parameters.value("protocolVersion").isString()
                || !parameters.value("clientInfo").isObject() || !parameters.value("capabilities").isObject()) {
                return error(id, -32602, "Invalid initialize parameters");
            }
            negotiated_ = true;
            const auto requested = parameters.value("protocolVersion").toString();
            const auto version = QStringList{"2024-11-05", "2025-03-26", "2025-06-18", "2025-11-25"}.contains(requested)
                ? requested : QStringLiteral("2025-11-25");
            return response(id, "result", {{"protocolVersion", version},
                {"capabilities", QJsonObject{{"tools", QJsonObject{}}}},
                {"serverInfo", QJsonObject{{"name", "Graph3D"}, {"version", GRAPH3D_VERSION}}},
                {"instructions", "Use millimetres. Inspect the active document before editing. "
                 "Batch related edits with apply_operations, then review the changes before saving to a new file."}});
        }
        if (method == "ping") { return response(id, "result", {}); }
        if (!initialized_) { return error(id, -32000, "Complete MCP initialization first"); }
        if (method == "tools/list") { return response(id, "result", {{"tools", tools_.list()}}); }
        if (method == "tools/call") {
            const auto name = parameters.value("name");
            const auto arguments = parameters.value("arguments");
            if (!name.isString() || (!arguments.isUndefined() && !arguments.isObject())) {
                return error(id, -32602, "Expected a tool name and an arguments object");
            }
            try {
                return response(id, "result", toolResult(tools_.call(name.toString(), arguments.toObject())));
            } catch (const Standard_Failure& failure) {
                const auto* message = failure.GetMessageString();
                return response(id, "result", toolResult({{"error", message && *message
                    ? QString::fromUtf8(message) : QStringLiteral("Open CASCADE failed")}}, true));
            } catch (const std::exception& failure) {
                return response(id, "result", toolResult({{"error", QString::fromUtf8(failure.what())}}, true));
            }
        }
        return error(id, -32601, "Method not found");
    }

private:
    graph3d::mcp::ModelTools tools_;
    bool negotiated_ = false;
    bool initialized_ = false;
};

}  // namespace

int main(int argc, char** argv)
{
    if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--version") {
        std::cout << "graph3d-mcp " << GRAPH3D_VERSION << '\n';
        return 0;
    }
    if (argc != 3 || QString::fromLocal8Bit(argv[1]) != "--workspace") {
        std::cerr << "Usage: graph3d-mcp --workspace DIRECTORY\n";
        return 2;
    }
    // OCCT translators can print progress on stdout. Reserve the original
    // descriptor for protocol frames before loading Qt or any CAD code.
#ifdef Q_OS_WIN
    const int protocol = _dup(_fileno(stdout));
    if (protocol < 0 || _dup2(_fileno(stderr), _fileno(stdout)) != 0) { return 2; }
#else
    const int protocol = dup(STDOUT_FILENO);
    if (protocol < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0) { return 2; }
#endif
    QFile input, output;
    if (!input.open(stdin, QIODevice::ReadOnly) ||
        !output.open(protocol, QIODevice::WriteOnly | QIODevice::Unbuffered, QFileDevice::AutoCloseHandle)) {
        return 2;
    }
    qputenv("QT_QPA_PLATFORM", "offscreen");
    const QGuiApplication app(argc, argv);
    try {
        Session session(app.arguments().at(2));
        constexpr qint64 maxFrame = 1024 * 1024;
        while (true) {
            const auto line = input.readLine(maxFrame + 2);
            if (line.isEmpty()) { break; }
            if (line.size() > maxFrame) {
                std::cerr << "MCP input exceeded 1 MiB.\n";
                return 2;
            }
            const auto reply = session.handle(line);
            if (!reply.isEmpty()) {
                const auto frame = QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n';
                if (output.write(frame) != frame.size()) { return 2; }
            }
        }
    } catch (const std::exception& failure) {
        std::cerr << failure.what() << '\n';
        return 2;
    }
}
