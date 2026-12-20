#pragma once

#include <QJsonObject>
#include <QTranslator>

class QMenu;
class QComboBox;
class QSettings;
class QWidget;

namespace graph3d {

class InterfaceLanguage final : public QTranslator {
public:
    explicit InterfaceLanguage(const QString& code);
    ~InterfaceLanguage() override;

    bool isEmpty() const override;
    QString translate(const char* context, const char* sourceText,
                      const char* disambiguation = nullptr, int n = -1) const override;

private:
    QString code_;
    QJsonObject catalog_;
};

QString preferredLanguage();
QString currentLanguage();
bool translatedInterface();
void setPreferredLanguage(const QString& code);
void storePreferredLanguage(QSettings& settings, const QString& code);
void addLanguageChoices(QMenu& menu, QWidget& owner);
void addLanguageChoices(QComboBox& combo);
QString localizedDiagnostic(const char* source);

}  // namespace graph3d
