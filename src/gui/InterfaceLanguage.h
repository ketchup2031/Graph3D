#pragma once

#include "i18n/Language.h"

class QMenu;
class QComboBox;
class QSettings;
class QWidget;

namespace graph3d {

QString preferredLanguage();
void setPreferredLanguage(const QString& code);
void storePreferredLanguage(QSettings& settings, const QString& code);
void addLanguageChoices(QMenu& menu, QWidget& owner);
void addLanguageChoices(QComboBox& combo);
QString localizedDiagnostic(const char* source);

}  // namespace graph3d
