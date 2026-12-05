#include "ColorPicker.h"
#include "Widgets.h"

#include <QApplication>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QLabel>
#include <QSettings>
#include <QStackedLayout>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>
#include <cstdio>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir directory;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    app.setOrganizationName("NyxMapTests");
    app.setApplicationName("ColorPicker");
    theme::applyToApplication(app);
    int failures = 0;
    auto check = [&](bool ok, const char *reason) {
        if (!ok) { ++failures; std::printf("FAIL color_picker_ui: %s\n", reason); }
    };
    auto near = [](double a, double b) { return std::abs(a - b) < .015; };
    check(ColorPicker::defaultView() == ColorPicker::HSL, "fresh settings default to HSL");
    QSettings().setValue("ui/colorPickerMode/first", int(ColorPicker::Wheel));
    ColorPicker first, second, following;
    first.setSettingsKey("ui/colorPickerMode/first");
    second.setSettingsKey("ui/colorPickerMode/second");
    following.setSettingsKey("ui/colorPickerMode/following");
    check(first.view() == ColorPicker::HSL && second.view() == ColorPicker::HSL,
          "every unchosen location follows the global preference");
    check(!QSettings().contains("ui/colorPickerMode/firstView"), "opening does not create a local override");
    first.setView(ColorPicker::RGB);
    second.setView(ColorPicker::Palette);
    ColorPicker::setDefaultView(ColorPicker::HSV);
    check(first.view() == ColorPicker::RGB && second.view() == ColorPicker::Palette,
          "global changes preserve independent explicit choices");
    check(following.view() == ColorPicker::HSV, "already open unchosen pickers follow global changes");
    ColorPicker restoredFirst, restoredSecond;
    restoredFirst.setSettingsKey("ui/colorPickerMode/first");
    restoredSecond.setSettingsKey("ui/colorPickerMode/second");
    check(restoredFirst.view() == ColorPicker::RGB && restoredSecond.view() == ColorPicker::Palette,
          "recreating an inspector restores each location separately");
    QSettings().setValue("ui/colorPickerMode/invalidView", 999);
    ColorPicker invalid;
    invalid.setSettingsKey("ui/colorPickerMode/invalid");
    check(invalid.view() == ColorPicker::HSV, "invalid local preferences fall back to the global default");
    ColorPicker::setDefaultView(ColorPicker::HSL);
    following.setColor(QColor::fromHslF(1.0f / 3.0f, 1.0f, .5f, .4f));
    int edits = 0;
    QObject::connect(&following, &ColorPicker::colorEdited, &following, [&](const QColor &) { ++edits; });
    const QColor original = following.color();
    for (ColorPicker::View view : {ColorPicker::RGB, ColorPicker::HSV, ColorPicker::Wheel, ColorPicker::Palette, ColorPicker::HSL})
        following.setView(view);
    check(edits == 0 && following.color() == original, "view changes preserve exact RGBA without emitting edits");
    // The wheel has its own alpha slider. Read only the active numeric page.
    auto *pages = following.findChild<QStackedLayout *>();
    auto *page = pages ? pages->currentWidget() : nullptr;
    auto *channels = page ? qobject_cast<QGridLayout *>(page->layout()) : nullptr;
    auto field = [&](int row) -> SliderField * {
        auto *item = channels ? channels->itemAtPosition(row, 1) : nullptr;
        return item ? qobject_cast<SliderField *>(item->widget()) : nullptr;
    };
    QString channelLabels;
    for (int row = 0; row < 4; ++row) {
        auto *item = channels ? channels->itemAtPosition(row, 0) : nullptr;
        auto *label = item ? qobject_cast<QLabel *>(item->widget()) : nullptr;
        if (label) channelLabels += label->text();
    }
    check(channelLabels == QStringLiteral("HSLA"), "the active HSL page labels its four channels");
    check(field(0) && field(1) && field(2) &&
              near(field(0)->value(), 120) && near(field(1)->value(), 100) && near(field(2)->value(), 50),
          "HSL displays hue, saturation percent and lightness percent");
    check(field(3) && near(field(3)->value(), 40), "HSL displays alpha as a percentage");
    auto edit = [&](int channel, double value) {
        auto *slider = field(channel);
        auto *spin = slider ? slider->findChild<QDoubleSpinBox *>() : nullptr;
        check(spin != nullptr, "HSL channel has an editable numeric value");
        if (spin) spin->setValue(value);
    };
    edit(1, 25);
    check(near(following.color().hslSaturationF(), .25) && near(following.color().lightnessF(), .5)
              && near(following.color().alphaF(), .4) && edits == 1,
          "editing HSL updates color once and preserves alpha");
    following.setColor(Qt::white);
    edit(0, 240); edit(1, 100); edit(2, 50);
    check(following.color().blue() > 250 && following.color().red() < 3 && following.color().green() < 3,
          "HSL remembers hue and saturation chosen on white when lightness is lowered");
    ColorPicker opaque(false);
    opaque.setColor(QColor(12, 34, 56, 40));
    check(opaque.color().alpha() == 255, "non-alpha picker stays opaque");

    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        check(dialog != nullptr, "shared color dialog opens");
        if (!dialog) return;
        auto *picker = dialog->findChild<ColorPicker *>();
        check(picker && picker->view() == ColorPicker::HSL, "dialog uses the same global default");
        if (picker) picker->setView(ColorPicker::Wheel);
        dialog->reject();
    });
    check(!ColorPicker::getColor(Qt::red, nullptr, "Cancel test", "ui/colorPickerMode/dialog").isValid(),
          "Cancel leaves the original color unchanged");
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto *picker = dialog->findChild<ColorPicker *>();
        check(picker && picker->view() == ColorPicker::Wheel, "dialog location remembers its view after reopening");
        if (picker) picker->setColor(Qt::blue);
        dialog->accept();
    });
    check(ColorPicker::getColor(Qt::red, nullptr, "Accept test", "ui/colorPickerMode/dialog") == QColor(Qt::blue),
          "Accept returns the selected color");
    if (argc > 1) {
        QWidget window;
        auto *layout = new QVBoxLayout(&window);
        auto *picker = new ColorPicker;
        picker->setColor(QColor(70, 155, 210, 190));
        layout->addWidget(picker);
        window.resize(380, window.sizeHint().height());
        window.show(); app.processEvents();
        check(window.grab().save(QString::fromLocal8Bit(argv[1])), "save HSL capture");
    }
    return failures ? 1 : 0;
}
