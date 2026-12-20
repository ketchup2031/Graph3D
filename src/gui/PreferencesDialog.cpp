#include "gui/PreferencesDialog.h"

#include "gui/InterfaceLanguage.h"
#include "gui/Shortcuts.h"
#include "gui/UserPreferences.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyle>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

namespace graph3d {
namespace {

QString shortcutLabel(int row)
{
    return QCoreApplication::translate("Shortcuts", shortcutDefinitions()[row].label);
}

QString keyLabels(const QList<QKeySequence>& keys)
{
    QStringList names;
    for (const auto& key : keys) {
        names.append(key.toString(QKeySequence::NativeText));
    }
    return names.join(QStringLiteral(" / "));
}

class PreferencesDialog final : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(PreferencesDialog)

public:
    explicit PreferencesDialog(QWidget& parent);

private:
    QWidget* generalPage();
    QWidget* shortcutsPage();
    void updateShortcuts(const QString& warning = {});
    void filterShortcuts(const QString& filter);
    void accept() override;

    ShortcutProfile profile_;
    QCheckBox* dark_{};
    QComboBox* language_{};
    QCheckBox* modelGrid_{};
    QCheckBox* axes_{};
    QCheckBox* drawingGrid_{};
    QSpinBox* recoveryDelay_{};
    QTableWidget* table_{};
    QLabel* shortcutStatus_{};
    QKeySequenceEdit* capture_{};
    QPushButton* clear_{};
    QPushButton* reset_{};
    QPushButton* save_{};
    bool hasConflicts_{};
};

PreferencesDialog::PreferencesDialog(QWidget& parent)
    : QDialog(&parent), profile_(loadShortcuts(userSettings()))
{
    setObjectName(QStringLiteral("preferencesDialog"));
    setWindowTitle(tr("Preferences"));
    resize(760, 560);
    auto* layout = new QVBoxLayout(this);
    auto* tabs = new QTabWidget(this);
    tabs->setObjectName(QStringLiteral("preferencesTabs"));
    tabs->addTab(generalPage(), tr("General"));
    tabs->addTab(shortcutsPage(), tr("Keyboard shortcuts"));
    layout->addWidget(tabs);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    save_ = buttons->button(QDialogButtonBox::Ok);
    save_->setText(tr("Apply settings"));
    connect(buttons, &QDialogButtonBox::accepted, this, &PreferencesDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    table_->selectRow(0);
    updateShortcuts();
}

QWidget* PreferencesDialog::generalPage()
{
    const auto defaults = workspaceDefaults();
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);

    auto* appearance = new QGroupBox(tr("Appearance"), page);
    auto* form = new QFormLayout(appearance);
    dark_ = new QCheckBox(tr("Dark theme"), appearance);
    dark_->setObjectName(QStringLiteral("preferencesDarkTheme"));
    dark_->setChecked(darkThemeEnabled());
    form->addRow(dark_);
    language_ = new QComboBox(appearance);
    language_->setObjectName(QStringLiteral("preferencesLanguage"));
    addLanguageChoices(*language_);
    form->addRow(tr("Language"), language_);
    form->addRow(new QLabel(tr("Language changes take effect after restarting Graph3D."), appearance));
    layout->addWidget(appearance);

    auto* workspace = new QGroupBox(tr("New document views"), page);
    auto* views = new QVBoxLayout(workspace);
    modelGrid_ = new QCheckBox(tr("Show grid in 3D views"), workspace);
    modelGrid_->setObjectName(QStringLiteral("preferencesModelGrid"));
    modelGrid_->setChecked(defaults.modelGrid);
    axes_ = new QCheckBox(tr("Show orientation axes in 3D views"), workspace);
    axes_->setObjectName(QStringLiteral("preferencesAxes"));
    axes_->setChecked(defaults.modelAxes);
    drawingGrid_ = new QCheckBox(tr("Show grid in drawings"), workspace);
    drawingGrid_->setObjectName(QStringLiteral("preferencesDrawingGrid"));
    drawingGrid_->setChecked(defaults.drawingGrid);
    views->addWidget(modelGrid_);
    views->addWidget(axes_);
    views->addWidget(drawingGrid_);
    layout->addWidget(workspace);

    auto* recovery = new QGroupBox(tr("Document recovery"), page);
    auto* recoveryForm = new QFormLayout(recovery);
    recoveryDelay_ = new QSpinBox(recovery);
    recoveryDelay_->setObjectName(QStringLiteral("preferencesRecoveryDelay"));
    recoveryDelay_->setRange(1, 300);
    recoveryDelay_->setValue(defaults.recoveryDelay);
    recoveryForm->addRow(tr("Delay before writing a recovery copy (seconds)"), recoveryDelay_);
    layout->addWidget(recovery);
    layout->addStretch();
    return page;
}

QWidget* PreferencesDialog::shortcutsPage()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    auto* filter = new QLineEdit(page);
    filter->setObjectName(QStringLiteral("shortcutSearch"));
    filter->setAccessibleName(tr("Search shortcuts"));
    filter->setPlaceholderText(tr("Search shortcuts"));
    filter->setClearButtonEnabled(true);
    layout->addWidget(filter);

    const auto& definitions = shortcutDefinitions();
    table_ = new QTableWidget(static_cast<int>(definitions.size()), 4, page);
    table_->setObjectName(QStringLiteral("shortcutTable"));
    table_->setHorizontalHeaderLabels({tr("Command"), tr("Editor"), tr("Shortcut"), tr("Default")});
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int column : {1, 2, 3}) {
        table_->horizontalHeader()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    }
    for (int row = 0; row < table_->rowCount(); ++row) {
        const auto& definition = definitions[row];
        QStringList scopes;
        if (definition.scopes & HomeScope) { scopes.append(tr("Start page")); }
        if (definition.scopes & ModelScope) { scopes.append(tr("3D")); }
        if (definition.scopes & SketchScope) { scopes.append(tr("Sketch")); }
        if (definition.scopes & DraftScope) { scopes.append(tr("Drawing")); }
        if (definition.scopes & SpecScope) { scopes.append(tr("Specification")); }
        auto* label = new QTableWidgetItem(shortcutLabel(row));
        label->setData(Qt::UserRole, QString::fromLatin1(definition.id));
        label->setToolTip(label->text());
        table_->setItem(row, 0, label);
        const bool inAllDocuments = definition.scopes == (ModelScope | SketchScope | DraftScope | SpecScope);
        const auto scopeLabel = inAllDocuments ? tr("All documents")
            : scopes.size() == 5 ? tr("Everywhere") : scopes.join(QStringLiteral(", "));
        table_->setItem(row, 1, new QTableWidgetItem(scopeLabel));
        table_->setItem(row, 2, new QTableWidgetItem);
        table_->setItem(row, 3, new QTableWidgetItem(keyLabels(definition.defaults)));
    }
    layout->addWidget(table_, 1);

    auto* controls = new QHBoxLayout;
    capture_ = new QKeySequenceEdit(page);
    capture_->setObjectName(QStringLiteral("shortcutCapture"));
    capture_->setAccessibleName(tr("New shortcut"));
    capture_->setMaximumSequenceLength(1);
    controls->addWidget(capture_, 1);
    clear_ = new QPushButton(tr("Clear shortcut"), page);
    clear_->setObjectName(QStringLiteral("clearShortcut"));
    controls->addWidget(clear_);
    reset_ = new QPushButton(tr("Reset selected"), page);
    reset_->setObjectName(QStringLiteral("resetShortcut"));
    controls->addWidget(reset_);
    auto* resetAll = new QPushButton(tr("Reset all"), page);
    resetAll->setObjectName(QStringLiteral("resetAllShortcuts"));
    controls->addWidget(resetAll);
    for (auto* button : {clear_, reset_, resetAll}) { button->setAutoDefault(false); }
    layout->addLayout(controls);
    shortcutStatus_ = new QLabel(page);
    shortcutStatus_->setObjectName(QStringLiteral("shortcutStatus"));
    shortcutStatus_->setWordWrap(true);
    shortcutStatus_->setTextFormat(Qt::PlainText);
    layout->addWidget(shortcutStatus_);

    connect(filter, &QLineEdit::textChanged, this, &PreferencesDialog::filterShortcuts);
    connect(table_, &QTableWidget::currentCellChanged, this, [this] {
        const QSignalBlocker block(capture_);
        capture_->clear();
        updateShortcuts();
    });
    connect(capture_, &QKeySequenceEdit::editingFinished, this, [this] {
        const auto key = capture_->keySequence();
        const int row = table_->currentRow();
        if (row < 0 || key.isEmpty()) { return; }
        const QSignalBlocker block(capture_);
        capture_->clear();
        if (reservedShortcut(key)) {
            updateShortcuts(tr("This shortcut is reserved for navigation or completing a tool."));
            return;
        }
        profile_[row] = {key};
        updateShortcuts();
    });
    connect(clear_, &QPushButton::clicked, this, [this] {
        profile_[table_->currentRow()].clear();
        updateShortcuts();
    });
    connect(reset_, &QPushButton::clicked, this, [this] {
        const int row = table_->currentRow();
        profile_[row] = shortcutDefinitions()[row].defaults;
        updateShortcuts();
    });
    connect(resetAll, &QPushButton::clicked, this, [this] {
        for (int row = 0; row < table_->rowCount(); ++row) {
            profile_[row] = shortcutDefinitions()[row].defaults;
        }
        updateShortcuts();
    });
    return page;
}

void PreferencesDialog::updateShortcuts(const QString& warning)
{
    const auto& definitions = shortcutDefinitions();
    QStringList firstConflict;
    for (int row = 0; row < table_->rowCount(); ++row) {
        QStringList conflicting;
        for (int other = 0; other < table_->rowCount(); ++other) {
            if (other != row && (definitions[row].scopes & definitions[other].scopes)
                && shortcutsConflict(profile_[row], profile_[other])) {
                conflicting.append(shortcutLabel(other));
            }
        }
        auto* item = table_->item(row, 2);
        item->setText(profile_[row].isEmpty() ? QStringLiteral("—") : keyLabels(profile_[row]));
        item->setIcon(conflicting.isEmpty() ? QIcon{} : style()->standardIcon(QStyle::SP_MessageBoxWarning));
        item->setToolTip(conflicting.isEmpty() ? QString{} : tr("Conflicts with %1").arg(conflicting.join(QStringLiteral(", "))));
        if (!conflicting.isEmpty() && firstConflict.isEmpty()) {
            firstConflict = {shortcutLabel(row), conflicting.front()};
        }
    }
    const int row = table_->currentRow();
    const bool selected = row >= 0 && !table_->isRowHidden(row);
    capture_->setEnabled(selected);
    clear_->setEnabled(selected && !profile_[row].isEmpty());
    reset_->setEnabled(selected && profile_[row] != definitions[row].defaults);
    hasConflicts_ = !firstConflict.isEmpty();
    save_->setEnabled(!hasConflicts_);
    if (hasConflicts_) {
        shortcutStatus_->setText(tr("Resolve the conflict between “%1” and “%2” before applying.")
            .arg(firstConflict[0], firstConflict[1]));
    } else {
        shortcutStatus_->setText(warning.isEmpty()
            ? tr("Select a command, click the shortcut field and press a key combination.") : warning);
    }
}

void PreferencesDialog::filterShortcuts(const QString& filter)
{
    int firstVisible = -1;
    for (int row = 0; row < table_->rowCount(); ++row) {
        const bool match = table_->item(row, 0)->text().contains(filter.trimmed(), Qt::CaseInsensitive)
            || table_->item(row, 1)->text().contains(filter.trimmed(), Qt::CaseInsensitive)
            || table_->item(row, 2)->text().contains(filter.trimmed(), Qt::CaseInsensitive);
        table_->setRowHidden(row, !match);
        if (match && firstVisible < 0) { firstVisible = row; }
    }
    if (table_->currentRow() < 0 || table_->isRowHidden(table_->currentRow())) {
        table_->setCurrentCell(firstVisible, firstVisible < 0 ? -1 : 0);
    }
    updateShortcuts();
}

void PreferencesDialog::accept()
{
    if (hasConflicts_) { return; }
    auto settings = userSettings();
    const bool themeChanged = dark_->isChecked() != darkThemeEnabled();
    const bool shortcutsChanged = profile_ != loadShortcuts(settings);
    const auto language = language_->currentData().toString();
    const bool restart = language != preferredLanguage() && language != currentLanguage();
    settings.setValue(QStringLiteral("appearance/darkTheme"), dark_->isChecked());
    storePreferredLanguage(settings, language);
    storeWorkspaceDefaults(settings, {modelGrid_->isChecked(), axes_->isChecked(),
                                      drawingGrid_->isChecked(), recoveryDelay_->value()});
    storeShortcuts(settings, profile_);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        QMessageBox::warning(this, windowTitle(), tr("Could not save your settings."));
        return;
    }
    if (themeChanged) {
        applyTheme(dark_->isChecked());
        emit preferenceEvents().themeChanged(dark_->isChecked());
    }
    if (shortcutsChanged) {
        emit preferenceEvents().shortcutsChanged();
    }
    if (restart) {
        QMessageBox::information(this, tr("Language settings"), tr("Restart Graph3D to apply the language change."));
    }
    QDialog::accept();
}

}  // namespace

void addPreferencesAction(QMenu& menu, QWidget& owner)
{
    auto* action = menu.addAction(QCoreApplication::translate("Shortcuts", "Preferences…"), &owner, [&owner] {
        PreferencesDialog(owner).exec();
    });
    action->setObjectName(QStringLiteral("preferences"));
    bindShortcut(action, Shortcut::Preferences);
}

}  // namespace graph3d
