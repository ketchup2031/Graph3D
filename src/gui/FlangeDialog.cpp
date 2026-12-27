#include "gui/FlangeDialog.h"

#include "document/Flange.h"
#include "gui/InterfaceLanguage.h"

#include <Standard_Failure.hxx>

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace graph3d {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("FlangeDialog", text); }

class FlangePreview final : public QWidget {
public:
    using QWidget::QWidget;
    document::FlangeDimensions dimensions;
    bool valid = true;

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto& d = dimensions;
        const double scale = (std::min(width(), height()) - 32.) /
            std::max({d.outer, d.pitchDiameter + d.holeDiameter, d.bore});
        const auto radius = d.outer * scale / 2;
        const auto pitch = d.pitchDiameter * scale / 2;
        const auto hole = d.holeDiameter * scale / 2;
        const auto bore = d.bore * scale / 2;
        const auto ink = valid ? palette().color(QPalette::Highlight)
            : QColor(palette().color(QPalette::Window).lightness() > 130 ? "#b62931" : "#ff9196");
        QColor fill = ink;
        fill.setAlpha(48);
        painter.translate(width()/2., height()/2.);
        QPainterPath profile;
        profile.addEllipse(QPointF{}, radius, radius);
        profile.addEllipse(QPointF{}, bore, bore);
        for (int i = 0; i < d.count; ++i) {
            const auto angle = i * 2 * std::numbers::pi / d.count;
            profile.addEllipse(QPointF(std::cos(angle) * pitch, -std::sin(angle) * pitch), hole, hole);
        }
        painter.setPen(QPen(ink, 1.8));
        painter.setBrush(fill);
        painter.drawPath(profile);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(palette().color(QPalette::Mid), 1, Qt::DashDotLine));
        painter.drawEllipse(QPointF{}, pitch, pitch);
        painter.drawLine(QPointF(-radius - 8, 0), QPointF(radius + 8, 0));
        painter.drawLine(QPointF(0, -radius - 8), QPointF(0, radius + 8));
    }
};

}  // namespace

std::optional<document::Document> requestFlange(QWidget* parent)
{
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("flangeDialog"));
    dialog.setWindowTitle(tr("Parametric flange"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* panes = new QHBoxLayout;
    layout->addLayout(panes, 1);
    auto* form = new QFormLayout;
    panes->addLayout(form);
    const auto length = [&](const char* name, const QString& label, double value) {
        auto* field = new QDoubleSpinBox(&dialog);
        field->setObjectName(QString::fromLatin1(name));
        field->setDecimals(3);
        field->setRange(.01, 100000);
        field->setSuffix(tr(" mm"));
        field->setValue(value);
        field->setKeyboardTracking(false);
        form->addRow(label, field);
        return field;
    };
    const document::FlangeDimensions defaults;
    auto* outer = length("flangeOuter", tr("Outside diameter"), defaults.outer);
    auto* bore = length("flangeBore", tr("Bore diameter"), defaults.bore);
    auto* thickness = length("flangeThickness", tr("Thickness"), defaults.thickness);
    auto* pitch = length("flangePitch", tr("Bolt circle diameter"), defaults.pitchDiameter);
    auto* diameter = length("flangeHole", tr("Mounting hole diameter"), defaults.holeDiameter);
    auto* count = new QSpinBox(&dialog);
    count->setObjectName(QStringLiteral("flangeCount"));
    count->setRange(2, geometry::maxArrayInstances);
    count->setValue(defaults.count);
    form->addRow(tr("Mounting holes"), count);
    auto* material = new QComboBox(&dialog);
    material->setObjectName(QStringLiteral("flangeMaterial"));
    const auto catalog = document::materialCatalog();
    for (const auto& entry : catalog) { material->addItem(tr(entry.name)); }
    form->addRow(tr("Material"), material);
    auto* preview = new FlangePreview(&dialog);
    preview->setObjectName(QStringLiteral("flangePreview"));
    preview->setAccessibleName(tr("Top view of the flange"));
    preview->setMinimumSize(250, 250);
    panes->addWidget(preview, 1);
    auto* values = new QLabel(&dialog);
    values->setObjectName(QStringLiteral("flangeCheck"));
    values->setWordWrap(true);
    values->setMinimumHeight(values->fontMetrics().height() * 3);
    values->setTextFormat(Qt::PlainText);
    values->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(values);
    auto* hint = new QLabel(tr("Edit the six dimensions later in Model → Variables and variants."), &dialog);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto* build = buttons->button(QDialogButtonBox::Ok);
    build->setText(tr("Create flange"));
    layout->addWidget(buttons);
    const auto dimensions = [=] {
        return document::FlangeDimensions{outer->value(), bore->value(), thickness->value(), pitch->value(),
            diameter->value(), count->value()};
    };
    const auto update = [=] {
        preview->dimensions = dimensions();
        try {
            const auto metrics = document::flangeMetrics(preview->dimensions);
            const auto mass = metrics.volumeMm3 * catalog[material->currentIndex()].densityKgM3 / 1.e9;
            const QLocale locale;
            values->setText(tr("Angular spacing %1°. Minimum web %2 mm.\nVolume %3 mm³. Calculated mass %4 kg.")
                .arg(locale.toString(metrics.angularPitch, 'g', 6), locale.toString(metrics.minimumWebMm, 'g', 6),
                    locale.toString(metrics.volumeMm3, 'f', 2), locale.toString(mass, 'g', 6)));
            preview->valid = true;
        } catch (const std::exception& error) {
            values->setText(localizedDiagnostic(error.what()));
            preview->valid = false;
        }
        build->setEnabled(preview->valid);
        preview->update();
    };
    for (auto* editor : {outer, bore, thickness, pitch, diameter}) {
        QObject::connect(editor, &QDoubleSpinBox::valueChanged, &dialog, update);
    }
    QObject::connect(count, &QSpinBox::valueChanged, &dialog, update);
    QObject::connect(material, &QComboBox::currentIndexChanged, &dialog, update);
    update();
    std::optional<document::Document> result;
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        struct Busy {
            Busy() { QApplication::setOverrideCursor(Qt::WaitCursor); }
            ~Busy() { QApplication::restoreOverrideCursor(); }
        } busy;
        try {
            auto prepared = document::makeFlange(dimensions(), catalog[material->currentIndex()].name);
            const auto id = prepared.objects().back().id;
            auto properties = prepared.find(id)->properties;
            properties.name = tr("Mounting flange").toStdString();
            prepared.setPartProperties(id, std::move(properties));
            prepared.clearHistory();
            result = std::move(prepared);
            dialog.accept();
        } catch (const std::exception& error) {
            values->setText(localizedDiagnostic(error.what()));
        } catch (const Standard_Failure& error) {
            values->setText(localizedDiagnostic(error.GetMessageString()));
        }
    });
    dialog.resize(710, 405);
    dialog.exec();
    return result;
}

}  // namespace graph3d
