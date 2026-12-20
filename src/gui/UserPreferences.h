#pragma once

#include <QSettings>

namespace graph3d {

class PreferenceEvents final : public QObject {
    Q_OBJECT

signals:
    void themeChanged(bool dark);
    void shortcutsChanged();
};

struct WorkspaceDefaults {
    bool modelGrid = true;
    bool modelAxes = true;
    bool drawingGrid = true;
    int recoveryDelay = 1;
};

QSettings userSettings();
PreferenceEvents& preferenceEvents();
bool darkThemeEnabled();
void setDarkThemeEnabled(bool dark);
void applyTheme(bool dark);
WorkspaceDefaults workspaceDefaults();
void storeWorkspaceDefaults(QSettings& settings, const WorkspaceDefaults& defaults);

}  // namespace graph3d
