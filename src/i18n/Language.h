#pragma once

#include <QJsonObject>
#include <QTranslator>

namespace graph3d {

inline constexpr auto languageContext = "graph3d::InterfaceLanguage";
bool supportedLanguage(const QString& code);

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

QString currentLanguage();
bool translatedInterface();

}  // namespace graph3d
