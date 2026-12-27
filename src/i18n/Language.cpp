#include "i18n/Language.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>

namespace graph3d {

bool supportedLanguage(const QString& code)
{
    return code == "en" || code == "ru" || code == "de" || code == "es";
}

InterfaceLanguage::InterfaceLanguage(const QString& code) : code_(supportedLanguage(code) ? code : QStringLiteral("en"))
{
    if (code_ == QLatin1String("en")) {
        return;
    }

    QFile catalog(QStringLiteral(":/resources/translations/%1.json").arg(code_));
    if (catalog.open(QIODevice::ReadOnly)) {
        catalog_ = QJsonDocument::fromJson(catalog.readAll()).object();
    }
    if (isEmpty()) {
        qWarning("Could not load the Graph3D catalog for %s.", qPrintable(code_));
        return;
    }
    QCoreApplication::installTranslator(this);
}

InterfaceLanguage::~InterfaceLanguage()
{
    if (!isEmpty()) {
        QCoreApplication::removeTranslator(this);
    }
}

bool InterfaceLanguage::isEmpty() const
{
    return catalog_.isEmpty();
}

QString InterfaceLanguage::translate(const char* context, const char* sourceText, const char*, int) const
{
    if (!sourceText) {
        return {};
    }
    if (qstrcmp(context, languageContext) == 0 && qstrcmp(sourceText, "en") == 0) {
        return code_;
    }
    // A null string lets Qt fall back to the original English text.
    return catalog_.value(QString::fromUtf8(sourceText)).toString();
}

QString currentLanguage()
{
    return QCoreApplication::translate(languageContext, "en");
}

bool translatedInterface()
{
    return currentLanguage() != QLatin1String("en");
}

}  // namespace graph3d
