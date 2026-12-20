#pragma once

#include <QKeySequence>
#include <QList>

class QAction;
class QSettings;

namespace graph3d {

enum class Shortcut {
    NewDocument, Open, Save, SaveAs, Close, Quit, Preferences, Undo, Redo,
    Fit, Cancel, DeleteSelection, Front, Top, Right, Isometric, Grid, Axes,
    SketchXY, EditSketch, Extrude, Revolve, Hole, Chamfer, Fillet, CreateDrawing, ExportStep, AI,
    Select, Line, Rectangle, Circle, Arc, Spline, ExportPdf, UpdateDrawing, AddRow, RefreshSpecification,
};

enum ShortcutScope { HomeScope = 1, ModelScope = 2, SketchScope = 4, DraftScope = 8, SpecScope = 16 };

struct ShortcutDefinition {
    Shortcut command;
    const char* id;
    const char* label;
    int scopes;
    QList<QKeySequence> defaults;
};

using ShortcutProfile = QList<QList<QKeySequence>>;

const QList<ShortcutDefinition>& shortcutDefinitions();
ShortcutProfile loadShortcuts(const QSettings& settings);
void storeShortcuts(QSettings& settings, const ShortcutProfile& profile);
bool reservedShortcut(const QKeySequence& sequence);
bool shortcutsConflict(const QList<QKeySequence>& left, const QList<QKeySequence>& right);
void bindShortcut(QAction* action, Shortcut command);
QString mouseControlsText();

}  // namespace graph3d
