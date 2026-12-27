#include "gui/InterfaceLanguage.h"

#include "gui/UserPreferences.h"

#include <QActionGroup>
#include <QComboBox>
#include <QCoreApplication>
#include <QMenu>
#include <QMessageBox>
#include <QRegularExpression>

#include <algorithm>
#include <array>

namespace graph3d {
namespace {

constexpr auto languageKey = "appearance/language";
struct Language { const char* code; const char* label; const char* action; };
constexpr std::array languages{
    Language{"en", "English", "languageEnglish"},
    Language{"ru", "Русский", "languageRussian"},
    Language{"de", "Deutsch", "languageGerman"},
    Language{"es", "Español", "languageSpanish"}
};

QString supportedCode(const QString& code)
{
    return supportedLanguage(code) ? code : QStringLiteral("en");
}

}  // namespace

QString preferredLanguage()
{
    return supportedCode(userSettings().value(QLatin1String(languageKey)).toString());
}

void setPreferredLanguage(const QString& code)
{
    auto settings = userSettings();
    storePreferredLanguage(settings, code);
}

void storePreferredLanguage(QSettings& settings, const QString& code)
{
    settings.setValue(QLatin1String(languageKey), supportedCode(code));
}

void addLanguageChoices(QComboBox& combo)
{
    for (const auto& language : languages) {
        combo.addItem(QString::fromUtf8(language.label), QString::fromLatin1(language.code));
    }
    combo.setCurrentIndex(combo.findData(preferredLanguage()));
}

void addLanguageChoices(QMenu& menu, QWidget& owner)
{
    auto* group = new QActionGroup(&menu);
    for (const auto& language : languages) {
        const auto code = QString::fromLatin1(language.code);
        auto* choice = menu.addAction(QString::fromUtf8(language.label));
        choice->setObjectName(QString::fromLatin1(language.action));
        choice->setCheckable(true);
        choice->setData(code);
        group->addAction(choice);
        choice->setChecked(code == preferredLanguage());
        QObject::connect(choice, &QAction::triggered, &owner, [code, &owner] {
            if (code == preferredLanguage()) { return; }
            setPreferredLanguage(code);
            if (code != currentLanguage()) {
                QMessageBox::information(&owner, QCoreApplication::translate(languageContext, "Language settings"),
                    QCoreApplication::translate(languageContext, "Restart Graph3D to apply the language change."));
            }
        });
    }
    QObject::connect(&menu, &QMenu::aboutToShow, group, [group] {
        const auto selected = preferredLanguage();
        for (auto* choice : group->actions()) { choice->setChecked(choice->data().toString() == selected); }
    });
}

QString localizedDiagnostic(const char* source)
{
    if (!source || !*source) {
        return {};
    }
    const auto translated = QCoreApplication::translate("Diagnostic", source);
    if (!translatedInterface()) {
        return translated;
    }
    for (const auto* prefix : {"Cyclic variable dependency: ", "Unknown variable: "}) {
        if (const auto position = translated.indexOf(QString::fromLatin1(prefix)); position >= 0) {
            const auto start = QString::fromLatin1(prefix);
            const auto key = (start + "%1").toUtf8();
            return translated.left(position) + QCoreApplication::translate("Diagnostic", key.constData())
                .arg(translated.mid(position + start.size()));
        }
    }
    static const QRegularExpression dependency(QStringLiteral(
        R"(^Input #(\d+) has an error\. Fix it to rebuild this operation\.$)"));
    if (const auto error = dependency.match(translated); error.hasMatch()) {
        return QCoreApplication::translate("Diagnostic", "Input #%1 has an error. Fix it to rebuild this operation.")
            .arg(error.captured(1));
    }
    static const QRegularExpression mate(QStringLiteral(R"(^Mate #(\d+): (.+)$)"));
    if (const auto error = mate.match(translated); error.hasMatch()) {
        const auto details = error.captured(2).toUtf8();
        return QCoreApplication::translate("Diagnostic", "Mate #%1: %2")
            .arg(error.captured(1), QCoreApplication::translate("Diagnostic", details.constData()));
    }
    static const QRegularExpression component(QStringLiteral(R"(^Component #(\d+): (.+)$)"));
    if (const auto match = component.match(translated); match.hasMatch()) {
        const auto details = match.captured(2).toUtf8();
        return QCoreApplication::translate("Diagnostic", "Component #%1: %2")
            .arg(match.captured(1), localizedDiagnostic(details.constData()));
    }
    const auto contextPrefix = QStringLiteral("Contextual reference or edit failed: ");
    if (translated.startsWith(contextPrefix)) {
        const auto details = translated.mid(contextPrefix.size()).toUtf8();
        return QCoreApplication::translate("Diagnostic", "Contextual reference or edit failed: %1")
            .arg(QCoreApplication::translate("Diagnostic", details.constData()));
    }
    static const QRegularExpression object(QStringLiteral(R"(^Object #(\d+): (.+)$)"));
    if (const auto error = object.match(translated); error.hasMatch()) {
        const auto details = error.captured(2).toUtf8();
        return QCoreApplication::translate("Diagnostic", "Object #%1: %2")
            .arg(error.captured(1), QCoreApplication::translate("Diagnostic", details.constData()));
    }
    return translated;
}

}  // namespace graph3d
