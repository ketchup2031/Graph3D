#include "gui/Shortcuts.h"
#include "gui/UserPreferences.h"

#include <QAction>
#include <QCoreApplication>
#include <QVariantMap>

#include <algorithm>

namespace graph3d {
namespace {

constexpr auto profileKey = "shortcuts/custom";

QList<QKeySequence> standard(QKeySequence::StandardKey key, QKeySequence fallback = {})
{
    const auto keys = QKeySequence::keyBindings(key);
    return keys.isEmpty() && !fallback.isEmpty() ? QList{fallback} : keys;
}

QList<QKeySequence> configuredKeys(const ShortcutDefinition& definition, const QVariantMap& custom)
{
    const auto entry = custom.constFind(QLatin1String(definition.id));
    if (entry == custom.cend()) {
        return definition.defaults;
    }
    QList<QKeySequence> keys;
    for (const auto& text : entry->toStringList()) {
        const auto key = QKeySequence::fromString(text, QKeySequence::PortableText);
        if (key.isEmpty() || reservedShortcut(key)) {
            return definition.defaults;
        }
        keys.append(key);
    }
    return keys;
}

const ShortcutDefinition& definitionFor(Shortcut command)
{
    const auto& definitions = shortcutDefinitions();
    return *std::ranges::find(definitions, command, &ShortcutDefinition::command);
}

}  // namespace

const QList<ShortcutDefinition>& shortcutDefinitions()
{
    using enum Shortcut;
    constexpr int all = HomeScope | ModelScope | SketchScope | DraftScope | SpecScope;
    constexpr int documents = all & ~HomeScope;
    constexpr int model = ModelScope | SketchScope;
    constexpr int drawingTools = SketchScope | DraftScope;
    static const QList<ShortcutDefinition> definitions{
        {NewDocument, "new", QT_TRANSLATE_NOOP("Shortcuts", "New document"), all, standard(QKeySequence::New)},
        {Open, "open", QT_TRANSLATE_NOOP("Shortcuts", "Open document…"), all, standard(QKeySequence::Open)},
        {Save, "save", QT_TRANSLATE_NOOP("Shortcuts", "Save"), documents, standard(QKeySequence::Save)},
        {SaveAs, "saveAs", QT_TRANSLATE_NOOP("Shortcuts", "Save as…"), documents, standard(QKeySequence::SaveAs, Qt::CTRL | Qt::SHIFT | Qt::Key_S)},
        {Close, "close", QT_TRANSLATE_NOOP("Shortcuts", "Close document"), documents, standard(QKeySequence::Close)},
        {Quit, "quit", QT_TRANSLATE_NOOP("Shortcuts", "Exit Graph3D"), all, standard(QKeySequence::Quit, Qt::CTRL | Qt::Key_Q)},
        {Preferences, "preferences", QT_TRANSLATE_NOOP("Shortcuts", "Preferences…"), all, {Qt::CTRL | Qt::Key_Comma}},
        {Undo, "undo", QT_TRANSLATE_NOOP("Shortcuts", "Undo"), documents, standard(QKeySequence::Undo)},
        {Redo, "redo", QT_TRANSLATE_NOOP("Shortcuts", "Redo"), ModelScope | DraftScope | SpecScope, standard(QKeySequence::Redo)},
        {Fit, "fit", QT_TRANSLATE_NOOP("Shortcuts", "Fit all / Fit sheet"), ModelScope | DraftScope, {Qt::Key_F}},
        {Cancel, "cancel", QT_TRANSLATE_NOOP("Shortcuts", "Cancel tool / Clear selection"), model | DraftScope, {Qt::Key_Escape}},
        {DeleteSelection, "delete", QT_TRANSLATE_NOOP("Shortcuts", "Delete selected"), drawingTools, standard(QKeySequence::Delete)},
        {Front, "front", QT_TRANSLATE_NOOP("Shortcuts", "Front"), ModelScope, {Qt::ALT | Qt::Key_1}},
        {Top, "top", QT_TRANSLATE_NOOP("Shortcuts", "Top"), ModelScope, {Qt::ALT | Qt::Key_2}},
        {Right, "right", QT_TRANSLATE_NOOP("Shortcuts", "Right"), ModelScope, {Qt::ALT | Qt::Key_3}},
        {Isometric, "isometric", QT_TRANSLATE_NOOP("Shortcuts", "Isometric"), ModelScope, {Qt::ALT | Qt::Key_4}},
        {Grid, "grid", QT_TRANSLATE_NOOP("Shortcuts", "Show grid"), ModelScope | DraftScope, {}},
        {Axes, "axes", QT_TRANSLATE_NOOP("Shortcuts", "Axes"), ModelScope, {}},
        {SketchXY, "sketchXY", QT_TRANSLATE_NOOP("Shortcuts", "New on XY"), ModelScope, {Qt::CTRL | Qt::SHIFT | Qt::Key_K}},
        {EditSketch, "editSketch", QT_TRANSLATE_NOOP("Shortcuts", "Edit sketch"), ModelScope, {}},
        {Extrude, "extrude", QT_TRANSLATE_NOOP("Shortcuts", "Extrude sketch…"), ModelScope, {Qt::CTRL | Qt::SHIFT | Qt::Key_E}},
        {Revolve, "revolve", QT_TRANSLATE_NOOP("Shortcuts", "Revolve sketch…"), ModelScope, {}},
        {Hole, "hole", QT_TRANSLATE_NOOP("Shortcuts", "Hole…"), ModelScope, {}},
        {Chamfer, "chamfer", QT_TRANSLATE_NOOP("Shortcuts", "Chamfer…"), ModelScope, {}},
        {Fillet, "fillet", QT_TRANSLATE_NOOP("Shortcuts", "Fillet…"), ModelScope, {}},
        {CreateDrawing, "createDrawing", QT_TRANSLATE_NOOP("Shortcuts", "Create drawing from selected body…"), ModelScope, {}},
        {ExportStep, "exportStep", QT_TRANSLATE_NOOP("Shortcuts", "Export visible geometry to STEP…"), ModelScope, {}},
        {AI, "assistant", QT_TRANSLATE_NOOP("Shortcuts", "Open AI chat"), HomeScope | model, {Qt::CTRL | Qt::SHIFT | Qt::Key_A}},
        {Select, "select", QT_TRANSLATE_NOOP("Shortcuts", "Select"), drawingTools, {Qt::Key_V}},
        {Line, "line", QT_TRANSLATE_NOOP("Shortcuts", "Line"), drawingTools, {Qt::Key_L}},
        {Rectangle, "rectangle", QT_TRANSLATE_NOOP("Shortcuts", "Rectangle"), drawingTools, {Qt::Key_R}},
        {Circle, "circle", QT_TRANSLATE_NOOP("Shortcuts", "Circle"), drawingTools, {Qt::Key_C}},
        {Arc, "arc", QT_TRANSLATE_NOOP("Shortcuts", "Three-point arc"), drawingTools, {}},
        {Spline, "spline", QT_TRANSLATE_NOOP("Shortcuts", "Spline"), drawingTools, {}},
        {ExportPdf, "exportPdf", QT_TRANSLATE_NOOP("Shortcuts", "Export PDF…"), DraftScope | SpecScope, {Qt::CTRL | Qt::SHIFT | Qt::Key_E}},
        {UpdateDrawing, "updateDrawing", QT_TRANSLATE_NOOP("Shortcuts", "Update from model"), DraftScope, {}},
        {AddRow, "addSpecRow", QT_TRANSLATE_NOOP("Shortcuts", "Add manual row"), SpecScope, {}},
        {RefreshSpecification, "refreshSpec", QT_TRANSLATE_NOOP("Shortcuts", "Refresh from assembly"), SpecScope, {}},
    };
    return definitions;
}

ShortcutProfile loadShortcuts(const QSettings& settings)
{
    const auto overrides = settings.value(QLatin1String(profileKey)).toMap();
    ShortcutProfile profile;
    for (const auto& definition : shortcutDefinitions()) {
        profile.append(configuredKeys(definition, overrides));
    }
    return profile;
}

void storeShortcuts(QSettings& settings, const ShortcutProfile& profile)
{
    QVariantMap overrides;
    const auto& definitions = shortcutDefinitions();
    for (qsizetype i = 0; i < definitions.size(); ++i) {
        if (profile[i] == definitions[i].defaults) {
            continue;
        }
        QStringList values;
        for (const auto& key : profile[i]) {
            values.append(key.toString(QKeySequence::PortableText));
        }
        overrides.insert(QLatin1String(definitions[i].id), values);
    }
    if (overrides.isEmpty()) {
        settings.remove(QLatin1String(profileKey));
    } else {
        settings.setValue(QLatin1String(profileKey), overrides);
    }
}

bool reservedShortcut(const QKeySequence& sequence)
{
    for (qsizetype i = 0; i < sequence.count(); ++i) {
        const auto key = sequence[i].key();
        const auto mods = sequence[i].keyboardModifiers() & ~Qt::KeypadModifier;
        if (key == Qt::Key_unknown || key == Qt::Key_Tab || key == Qt::Key_Backtab
            || ((key == Qt::Key_Return || key == Qt::Key_Enter) && mods == Qt::NoModifier)
            || (key == Qt::Key_F4 && mods == Qt::AltModifier)) {
            return true;
        }
    }
    return false;
}

bool shortcutsConflict(const QList<QKeySequence>& left, const QList<QKeySequence>& right)
{
    return std::ranges::any_of(left, [&](const QKeySequence& a) {
        return std::ranges::any_of(right, [&](const QKeySequence& b) {
            return a.matches(b) != QKeySequence::NoMatch || b.matches(a) != QKeySequence::NoMatch;
        });
    });
}

void bindShortcut(QAction* action, Shortcut command)
{
    const auto& definition = definitionFor(command);
    const auto refresh = [action, &definition] {
        action->setShortcuts(configuredKeys(definition, userSettings().value(QLatin1String(profileKey)).toMap()));
    };
    refresh();
    QObject::connect(&preferenceEvents(), &PreferenceEvents::shortcutsChanged, action, refresh);
}

QString mouseControlsText()
{
    auto text = QCoreApplication::translate("Shortcuts",
        "Left click: select a body\nRight drag: orbit\nMiddle drag: pan\nWheel: zoom");
    const auto keys = configuredKeys(definitionFor(Shortcut::Fit), userSettings().value(QLatin1String(profileKey)).toMap());
    if (!keys.isEmpty()) {
        text += QLatin1Char('\n') + QCoreApplication::translate("Shortcuts", "%1: fit all")
            .arg(keys.front().toString(QKeySequence::NativeText));
    }
    return text;
}

}  // namespace graph3d
