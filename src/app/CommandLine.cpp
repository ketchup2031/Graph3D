#include "io/BatchExport.h"
#include "i18n/Language.h"
#include "io/ConsoleOutput.h"
#include "io/ExchangeReport.h"
#include "io/ModelCheck.h"

#include <Standard_Failure.hxx>

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QJsonDocument>

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

bool print(QFile& output, const QJsonObject& report)
{
    const auto json = QJsonDocument(report).toJson();
    return output.write(json) == json.size();
}

}  // namespace

int main(int argc, char** argv)
{
    if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--version") {
        std::cout << "graph3d-cli " << GRAPH3D_VERSION << '\n';
        return 0;
    }

    QFile output;
    if (!graph3d::io::reserveConsoleOutput(output)) { return 1; }
    qputenv("QT_QPA_PLATFORM", "offscreen");
    const QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName("graph3d-cli");
    QCoreApplication::setApplicationVersion(GRAPH3D_VERSION);
    QCommandLineParser parser;
    parser.setApplicationDescription("Graph3D batch export and CAD exchange checks. Reports are JSON on stdout.");
    parser.addPositionalArgument("command", "check, batch-export, exchange-export, or compare.");
    const auto help = parser.addHelpOption();
    const auto version = parser.addVersionOption();
    const QCommandLineOption input("input", "Input Graph3D project or drawing.", "path");
    const QCommandLineOption destination({"o", "output"}, "Output folder for batch-export, file for exchange-export.", "path");
    const QCommandLineOption variant("variant", "Variant name. Repeat to select more than one.", "name");
    const QCommandLineOption base("base", "Include the base model. By itself, export only the base model.");
    const QCommandLineOption body("body", "ID of the solid or assembly to export.", "id");
    const QCommandLineOption allSheets("all-sheets", "Export all sheets to DXF.");
    const QCommandLineOption reference("reference", "Reference STEP, DXF or DWG file.", "path");
    const QCommandLineOption received("received", "Returned STEP, DXF or DWG file.", "path");
    const QCommandLineOption tolerance("tolerance", "Absolute linear tolerance in millimetres.", "mm", "0.01");
    const QCommandLineOption stl("stl", "Include a binary STL mesh in each exported set.");
    const QCommandLineOption drawing("drawing", "Include an editable drawing linked to the source variant.");
    const QCommandLineOption language("language", "Drawing caption language (en, ru, de, es).", "code", "en");
    const QCommandLineOption verify("verify-step", "Read STEP back and check solid count, bounds and volume before publishing.");
    parser.addOptions({input, destination, variant, base, body, allSheets, reference, received, tolerance, stl, drawing, verify, language});

    try {
        if (!parser.parse(app.arguments())) { throw std::invalid_argument(parser.errorText().toStdString()); }
        if (parser.isSet(help) || parser.isSet(version)) {
            const auto text = parser.isSet(help) ? parser.helpText().toUtf8()
                : QByteArray("graph3d-cli " GRAPH3D_VERSION "\n");
            return output.write(text) == text.size() ? 0 : 1;
        }
        const auto positional = parser.positionalArguments();
        if (positional.size() != 1) { throw std::invalid_argument("Choose a command. Run graph3d-cli --help."); }
        const auto command = positional.front();
        QJsonObject result;
        int status = 0;
        const auto rejectOptions = [&](std::initializer_list<QCommandLineOption> options) {
            for (const auto& option : options) {
                if (parser.isSet(option)) {
                    throw std::invalid_argument(QStringLiteral("--%1 is not used by %2.").arg(option.names().last(), command).toStdString());
                }
            }
        };
        if (command != "batch-export") { rejectOptions({stl, drawing, verify, language}); }
        const auto languageCode = parser.value(language);
        if (!graph3d::supportedLanguage(languageCode)) {
            throw std::invalid_argument("Use --language with en, ru, de or es.");
        }
        graph3d::InterfaceLanguage translator(languageCode);
        if (languageCode != "en" && translator.isEmpty()) { throw std::runtime_error("Drawing language unavailable."); }
        if (command == "batch-export" || command == "check") {
            rejectOptions({allSheets, reference, received, tolerance});
            if (parser.value(input).isEmpty()) { throw std::invalid_argument("Provide --input with a Graph3D project."); }
            if (command == "check") { rejectOptions({destination}); }
            else if (parser.value(destination).isEmpty()) { throw std::invalid_argument("batch-export needs --output."); }
            bool validBody = false;
            const auto id = parser.isSet(body) ? parser.value(body).toInt(&validBody) : 0;
            if (parser.isSet(body) && (!validBody || id <= 0)) { throw std::invalid_argument("Body ID must be a positive integer."); }
            const auto source = graph3d::io::openModelSource(parser.value(input));
            if (command == "check") {
                result = graph3d::io::checkModel(source, parser.values(variant), parser.isSet(base), id);
            } else {
                result = graph3d::io::exportVariants(source, parser.value(destination), parser.values(variant),
                    parser.isSet(base), id, {parser.isSet(stl), parser.isSet(drawing), parser.isSet(verify)});
            }
            if (command == "batch-export") { result.insert("language", languageCode); }
            status = result.value("failed").toInt() ? 2 : 0;
        } else if (command == "exchange-export") {
            rejectOptions({variant, base, body, reference, received, tolerance});
            if (parser.value(input).isEmpty() || parser.value(destination).isEmpty()) {
                throw std::invalid_argument("exchange-export needs --input and --output.");
            }
            result = graph3d::io::exportForExchange(parser.value(input), parser.value(destination), parser.isSet(allSheets));
        } else if (command == "compare") {
            rejectOptions({input, destination, variant, base, body, allSheets});
            if (parser.value(reference).isEmpty() || parser.value(received).isEmpty()) {
                throw std::invalid_argument("compare needs --reference and --received.");
            }
            bool valid = false;
            const auto mm = parser.value(tolerance).toDouble(&valid);
            if (!valid || !std::isfinite(mm) || mm < 1.e-6 || mm > 10) {
                throw std::invalid_argument("Tolerance must be between 0.000001 and 10 mm.");
            }
            result = graph3d::io::compareExchange(parser.value(reference), parser.value(received), mm);
            status = result.value("status") == "match" ? 0 : 2;
        } else {
            throw std::invalid_argument("Unknown command. Run graph3d-cli --help.");
        }
        result.insert("command", command);
        return print(output, result) ? status : 1;
    } catch (const Standard_Failure& error) {
        print(output, {{"status", "error"}, {"error", QString::fromUtf8(error.GetMessageString()
            ? error.GetMessageString() : "Open CASCADE failure")}});
    } catch (const std::exception& error) {
        print(output, {{"status", "error"}, {"error", QString::fromUtf8(error.what())}});
    }
    return 1;
}
