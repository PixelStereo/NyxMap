// The Controls tab: new controls from the menu, played, moved by something else, shaped, deleted — each edit one undo step.
#include "ControlsPanel.h"
#include "ControlsWeb.h"
#include <QStackedWidget>
#include "PresetEditor.h"
#include "Engine.h"
#include "Widgets.h"
#include <QApplication>
#include <QComboBox>
#include <QMenu>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QSettings>
#include <QCheckBox>
#include <QDialog>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QUndoStack>
#include <algorithm>
#include <cstdio>
#include <pxs/SurfaceWidget.h>
#include <pxs/ui/multi.h>

int runControlsUiTests(Engine &engine)
{
    int failures = 0;
    auto check = [&](bool ok, const char *reason) {
        if (!ok) { ++failures; std::printf("FAIL controls_ui: %s\n", reason); }
    };
    auto pump = [] {
        for (int k = 0; k < 3; ++k) {
            qApp->processEvents();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
    };
    QUndoStack undo;
    PresetEditor presets(&engine, &undo); // the panel's widgets register with it
    ControlsPanel panel(&engine, &undo);
    panel.resize(420, 520);
    panel.show();
    pump();
    check(engine.controls().empty() && panel.findChildren<QWidget *>("controlRow").isEmpty(), "no control yet");
    auto *add = panel.findChild<QToolButton *>("controlsAdd");
    check(add && add->menu() && add->menu()->actions().size() == 11, "a menu of the eleven kinds (a 2D slider, a group, an ADSR, a multi-slider, a multi-point pad and a text too)");
    if (!add) return failures;
    for (int k = 0; k < 5; ++k) {
        add->menu()->actions().at(k)->trigger();
        pump();
    }
    const auto list = engine.controls();
    check(list.size() == 5 && list[0].kind == ShowControl::Kind::Slider && list[1].kind == ShowControl::Kind::Toggle &&
              list[2].kind == ShowControl::Kind::Choice && list[3].kind == ShowControl::Kind::Button && list[4].kind == ShowControl::Kind::Color,
          "one of each kind, in order");
    check(panel.findChildren<QWidget *>("controlRow").size() == 5, "five rows");
    for (const ShowControl &c : list) { // every kind of control can go in a preset: its field and its name are tracked
        auto *field = panel.findChild<QWidget *>(QStringLiteral("control_%1").arg(qs(c.key)));
        check(field && presets.mark(field) >= 0, "a control's field can go in a preset");
    }
    for (QWidget *row : panel.findChildren<QWidget *>("controlRow"))
        check(row->findChild<QLabel *>("controlName") && presets.mark(row->findChild<QLabel *>("controlName")) >= 0,
              "a control's name can go in a preset");
    check(undo.count() == 5, "each is one undo step");
    undo.undo();
    pump();
    check(engine.controls().size() == 4 && panel.findChildren<QWidget *>("controlRow").size() == 4, "undo takes the last one away, and its row");
    undo.redo();
    pump();
    check(engine.controls().size() == 5, "and redo brings it back");

    const auto rows = panel.findChildren<QWidget *>("controlRow");
    if (!rows.isEmpty()) {
        auto *label = rows.front()->findChild<QLabel *>("controlName");
        auto *editor = rows.front()->findChild<QLineEdit *>("controlNameEditor");
        check(label && editor, "there is an inline name editor");
        if (label && editor) {
            QMouseEvent click(QEvent::MouseButtonDblClick, QPointF(5, 5), label->mapToGlobal(QPoint(5, 5)),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(label, &click);
            check(editor->isVisible(), "double-click edits the name in place");
            Interaction binding = Interaction::made(InteractionSource::Internal);
            binding.sourcePath = ss(QStringLiteral("control/") + qs(list[0].key));
            const auto interaction = engine.addInteraction(binding);
            editor->setText("Performance Level");
            emit editor->editingFinished();
            pump();
            check(engine.control(list[0].id)->name == "Performance Level" &&
                      engine.control(list[0].id)->key == "performance_level",
                  "rename regenerates the OSC key");
            check(engine.interactions().back().sourcePath == "control/performance_level", "the interaction follows the renamed control");
            undo.undo();
            pump();
            check(engine.control(list[0].id)->name == list[0].name && engine.control(list[0].id)->key == list[0].key &&
                      engine.interactions().back().sourcePath == binding.sourcePath, "undo restores the name, key and interaction binding");
            engine.removeInteraction(interaction);
        }
    }

    // Played from the panel
    auto *slider = panel.findChild<SliderField *>(QStringLiteral("control_%1").arg(qs(list[0].key)));
    check(slider != nullptr, "the slider has its field");
    if (slider) {
        emit slider->valueEdited(0.75);
        check(std::abs(engine.control(list[0].id)->value - 0.75) < 1e-9, "moving it sets the control");
    }
    auto *button = panel.findChild<QPushButton *>(QStringLiteral("control_%1").arg(qs(list[3].key)));
    if (button) {
        emit button->pressed();
        check(engine.control(list[3].id)->value == 1.0, "a button is 1 while held");
        emit button->released();
        check(engine.control(list[3].id)->value == 0.0, "and 0 when let go");
    } else {
        check(false, "the button has its field");
    }
    auto *selector = panel.findChild<QComboBox *>(QStringLiteral("control_%1").arg(qs(list[2].key)));
    if (selector) {
        selector->setCurrentIndex(2);
        emit selector->activated(2);
        check(engine.control(list[2].id)->value == 2.0, "a selector's choice");
    } else {
        check(false, "the selector has its field");
    }

    // Moved by something else (OSC, an interaction, a timeline): the panel follows
    engine.setControlValue(list[0].id, 0.25);
    panel.refreshValues();
    if (slider) check(std::abs(slider->value() - 0.25) < 1e-9, "the panel shows a value that something else set");

    // Moved in the list, one undo step
    {
        const QJsonArray before = engine.controlsJson();
        engine.moveControl(list[4].id, 0);
        pump();
        check(engine.controls().front().id == list[4].id, "moved");
        engine.setControlsJson(before);
        pump();
        check(engine.controls().front().id == list[0].id, "put back");
    }
    // Removing is undone with its value
    engine.setControlValue(list[0].id, 0.6);
    {
        const QJsonArray before = engine.controlsJson();
        engine.removeControl(list[0].id);
        pump();
        check(engine.controls().size() == 4, "deleted");
        engine.setControlsJson(before);
        pump();
        check(engine.controls().size() == 5 && std::abs(engine.controls().front().value - 0.6) < 1e-9, "restored with its value");
    }
    // The played controls are pxs-core's: the hand reaches the engine, and a value from elsewhere is shown even after a click gave the focus
    {
        const QJsonArray before = engine.controlsJson();
        for (const auto kind : {ShowControl::Kind::Pad, ShowControl::Kind::Multi, ShowControl::Kind::Points})
            panel.findChild<QAction *>(QStringLiteral("controlsAdd%1").arg(int(kind)))->trigger();
        pump();
        const auto all = engine.controls();
        const auto of = [&](size_t fromEnd) { return all[all.size() - fromEnd]; };
        const auto widget = [&](const ShowControl &c) { return panel.findChild<pxs::coreui::SurfaceWidget *>(QStringLiteral("control_%1").arg(qs(c.key))); };
        const auto now = [&](const ShowControl &c) {
            const auto list = engine.controls();
            return *std::find_if(list.begin(), list.end(), [&](const ShowControl &x) { return x.id == c.id; });
        };
        const auto click = [](QWidget *w, QPointF at) {
            QMouseEvent press(QEvent::MouseButtonPress, at, w->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(w, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, at, w->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(w, &release);
            w->setFocus();
        };
        auto *pad = widget(of(3)), *bars = widget(of(2)), *points = widget(of(1));
        check(pad && bars && points, "a pad, bars and points");
        if (pad && bars && points) {
            click(pad, QPointF(pad->width() - 1, pad->height() - 1));
            check(now(of(3)).value == of(3).max && now(of(3)).value2 == of(3).min, "the pad's corner is X at its end, Y at its start");
            click(bars, QPointF(2, 1));
            check(now(of(2)).multi.front() > 0.9 * of(2).max, "a bar goes where it is pressed");
            click(points, QPointF(1, 1));
            const auto placed = now(of(1)).points;
            check(std::any_of(placed.begin(), placed.end(), [&](const auto &q) { return q[0] < 0.1 && q[1] > 0.9; }), "the nearest point comes to the hand");
            engine.setControlPoint(of(3).id, 0.25, 0.75);
            panel.refreshValues();
            const auto &shown = static_cast<pxs::coreui::ControlWidget<pxs::ui::XYPad> *>(pad)->control();
            check(std::abs(shown.x.value() - 0.25) < 1e-6 && std::abs(shown.y.value() - 0.75) < 1e-6, "a value from outside is shown");
        }
        if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty()) {
            for (auto *w : {pad, bars, points}) if (w) w->grab().save(QString::fromLocal8Bit(shots) + "/" + w->objectName() + ".png");
        }
        // Told to go back to its default when let go, a pad swings there; one undo takes the setting back
        if (auto *row = pad ? pad->parentWidget() : nullptr) {
            const ShowControl c = of(3);
            const auto *gear = row->findChild<QToolButton *>();
            QAction *edit = nullptr;
            if (gear && gear->menu())
                for (QAction *a : gear->menu()->actions()) if (a->text().startsWith("Edit")) edit = a;
            check(edit, "a pad can be edited");
            QTimer::singleShot(0, &panel, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                auto *home = dialog ? dialog->findChild<QCheckBox *>("controlHome") : nullptr;
                auto *inertia = dialog ? dialog->findChild<SliderField *>("controlInertia") : nullptr;
                check(home && inertia && !home->isChecked() && !inertia->isEnabled(), "a pad stays where it is let go at first");
                if (home) home->setChecked(true);
                if (inertia) inertia->setValue(50);
                if (dialog) dialog->accept();
            });
            if (edit) edit->trigger();
            pump();
            check(now(c).physics.home && std::abs(pxs::core::physics::inertiaOf(now(c).physics) - 0.5) < 0.01, "the return and its inertia are kept");
            pad = widget(c);
            click(pad, QPointF(pad->width() - 1, pad->height() - 1));
            check(now(c).value == c.max, "let go, it starts from where the hand was");
            for (int i = 0; i < 400 && (now(c).value != c.def || now(c).value2 != c.def); ++i) {
                QThread::msleep(10);
                qApp->processEvents();
            }
            check(now(c).value == c.def && now(c).value2 == c.def, "and it comes back to its default");
            undo.undo();
            check(!now(c).physics.home && !now(c).physics.on(), "undone");
        }
        engine.setControlsJson(before);
        pump();
    }
    // With a browser, the panel shows the remote's page (here a stand-in view) and the rows stay one click away; without, nothing changes
    {
        check(!panel.findChild<QToolButton *>("controlsPageButton")->isVisible(), "without a browser there is no Page button");
        controlsweb::setFactory([](const QString &url) -> QWidget * {
            auto *view = new QLabel(url);
            view->setObjectName("fakeControlsView");
            return view;
        });
        controlsweb::setUrlProvider([] { return QStringLiteral("http://127.0.0.1:1/control?pin=abc"); });
        QSettings().remove("controls/page");
        ControlsPanel withBrowser(&engine, &undo);
        withBrowser.resize(420, 520);
        withBrowser.show();
        pump();
        auto *pageButton = withBrowser.findChild<QToolButton *>("controlsPageButton");
        auto *stack = withBrowser.findChild<QStackedWidget *>();
        auto *view = withBrowser.findChild<QLabel *>("fakeControlsView");
        check(pageButton && pageButton->isVisible() && pageButton->isChecked(), "with a browser the panel is the page at first");
        check(view && view->text().contains("/control?pin=") && stack && stack->currentWidget() == view, "the page is the remote's, at the server's address");
        pageButton->setChecked(false);
        pump();
        check(stack && stack->currentIndex() == 0, "the rows are one click away");
        pageButton->setChecked(true);
        pump();
        check(stack && stack->currentWidget() == view, "and the page comes back");
        QSettings().remove("controls/page");
        controlsweb::setFactory(nullptr);
        controlsweb::setUrlProvider(nullptr);
    }
    if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty()) panel.grab().save(QString::fromLocal8Bit(shots) + "/controls.png");
    return failures;
}
