#include "Engine.h"
#include "SnapshotPanel.h"
#include <ColorPicker.h>
#include <Fields.h>
#include <QApplication>
#include <QClipboard>
#include <QEnterEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUndoStack>
#include <cmath>
#include <cstdio>
#include "PxsWidgets.h"

// The values of a snapshot and of a preset are edited in their rows: a number, a color as its square, each edit one step to undo,
// and the row's widget stays while it is edited
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL value_cells_ui: %s\n", why); } };

    Engine engine;
    engine.setFadesManual(true);
    const quint64 layer = engine.layerId(engine.addLayer(QStringLiteral("Facade")));
    engine.setParameter(layer, QStringLiteral("opacity"), 0.8);
    const auto colors = engine.animatableColors(layer);
    check(!colors.empty(), "a layer has a color");
    if (colors.empty()) return 1;
    const QString color = qs(colors.front().path);

    Engine::Snapshot cue;
    cue.name = QStringLiteral("Cue");
    cue.layers = engine.captureLayers(true);
    cue.composition = engine.captureComposition();
    const int si = engine.addSnapshot(cue);
    Engine::Preset look;
    look.name = QStringLiteral("Look");
    look.values.push_back(engine.presetValue(layer, QStringLiteral("opacity")));
    for (const char *channel : {"/r", "/g", "/b"}) look.values.push_back(engine.presetValue(layer, color + channel));
    const int pi = engine.addPreset(look);

    QUndoStack undo;
    SnapshotPanel panel(&engine, &undo);
    panel.resize(1100, 800);
    panel.show();
    app.processEvents();
    auto *library = panel.listPanel()->findChild<QTreeWidget *>("snapshotList");
    auto *snapshot = panel.findChild<QTreeWidget *>("snapshotValues");
    auto *preset = panel.findChild<QTreeWidget *>("presetValues");
    check(library && snapshot && preset, "the list and the two sheets");
    if (!library || !snapshot || !preset) return 1;
    const auto choose = [&](int role, quint64 id) {
        for (QTreeWidgetItemIterator it(library); *it; ++it)
            if ((*it)->data(0, role).toULongLong() == id) library->setCurrentItem(*it);
        app.processEvents();
    };
    const auto settle = [&](QTreeWidget *sheet) {
        sheet->expandAll();
        for (int i = 0; i < 5; ++i) app.processEvents();
    };
    // The first number of the row of an address, brought on screen
    const auto row = [&](QTreeWidget *sheet, const QString &tip) {
        for (QTreeWidgetItemIterator it(sheet); *it; ++it)
            if ((*it)->toolTip(0) == tip) {
                sheet->scrollToItem(*it);
                for (int i = 0; i < 5; ++i) app.processEvents();
                return *it;
            }
        return static_cast<QTreeWidgetItem *>(nullptr);
    };
    const auto widget = [](QTreeWidget *sheet, QTreeWidgetItem *it) { return it ? sheet->itemWidget(it, 1) : nullptr; };
    const auto channel = [&](const QJsonObject &layerState, const char *c) {
        return layerState.value("params").toObject().value(color + c).toDouble();
    };

    choose(Qt::UserRole + 6, engine.snapshot(si).id);
    settle(snapshot);
    {
        QPointer<QWidget> cell = widget(snapshot, row(snapshot, "opacity"));
        auto *field = cell ? cell->findChild<SliderField *>("cellNumber") : nullptr;
        check(field && std::abs(field->value() - field->maximum() * 0.8) < 0.01, "a snapshot's number is in its row");
        const auto stored = [&] { return engine.snapshot(si).layers.at(0).toObject().value("params").toObject().value("opacity").toDouble(); };
        if (field) {
            const int steps = undo.index();
            emit field->editingFinished(field->maximum() * 0.25);
            app.processEvents();
            check(std::abs(stored() - 0.25) < 1e-9 && undo.index() == steps + 1, "edited, one step to undo");
            check(cell != nullptr, "its row's widget stays");
            undo.undo();
            settle(snapshot);
            check(std::abs(stored() - 0.8) < 1e-6, "and undone");
        }
        auto *red = row(snapshot, color + "/r");
        auto *group = red ? red->parent() : nullptr;
        if (group) snapshot->scrollToItem(group);
        for (int i = 0; i < 5; ++i) app.processEvents();
        auto *cellColor = widget(snapshot, group);
        auto *chip = cellColor ? cellColor->findChild<ColorChip *>("cellColor") : nullptr;
        check(chip, "a color is one square");
        if (chip) {
            int steps = undo.index();
            emit chip->colorEdited(QColor(10, 20, 30));
            emit chip->colorEdited(QColor(40, 50, 60));
            check(undo.index() == steps + 1, "a snapshot's color dragged in the picker is one step");
            undo.undo();
            settle(snapshot);
            cellColor = widget(snapshot, row(snapshot, color + "/r")->parent());
            chip = cellColor->findChild<ColorChip *>("cellColor");
            steps = undo.index();
            QGuiApplication::clipboard()->setText(QStringLiteral("#336699"));
            check(chip->paste() && undo.index() == steps + 1, "a color pasted is one step");
            const QJsonObject state = engine.snapshot(si).layers.at(0).toObject();
            check(std::abs(channel(state, "/r") - 0x33 / 255.0) < 1e-4 && std::abs(channel(state, "/b") - 0x99 / 255.0) < 1e-4,
                  "its three channels are written");
        }
    }

    // The timing panel is asked for: Time or Delay, Shift+Return; asked again or Esc, it closes
    {
        auto *opacityRow = row(snapshot, "opacity");
        snapshot->setCurrentItem(opacityRow);
        app.processEvents();
        check(!panel.detailPanel(), "a row chosen opens nothing");
        emit snapshot->itemPressed(opacityRow, 1);
        check(!panel.detailPanel(), "nor does its value");
        emit snapshot->itemPressed(opacityRow, 3);
        check(panel.detailPanel() != nullptr, "its Delay opens the panel");
        emit snapshot->itemPressed(opacityRow, 3);
        check(!panel.detailPanel(), "again: closed");
        const auto key = [&](int code, Qt::KeyboardModifiers modifiers) {
            QKeyEvent ask(QEvent::ShortcutOverride, code, modifiers);
            ask.ignore();
            QApplication::sendEvent(snapshot, &ask);
            QKeyEvent down(QEvent::KeyPress, code, modifiers);
            QApplication::sendEvent(snapshot, &down);
            app.processEvents();
        };
        snapshot->setFocus();
        key(Qt::Key_Return, Qt::ShiftModifier);
        check(panel.detailPanel() != nullptr, "Shift+Return opens it");
        snapshot->setFocus();
        key(Qt::Key_Escape, Qt::NoModifier);
        check(!panel.detailPanel(), "Esc closes it");
    }

    panel.setMode(1);
    app.processEvents();
    choose(Qt::UserRole + 8, engine.preset(pi).id);
    settle(preset);
    {
        QPointer<QWidget> cell = widget(preset, row(preset, "opacity"));
        auto *field = cell ? cell->findChild<SliderField *>("cellNumber") : nullptr;
        check(field, "a preset's number is in its row");
        if (field) {
            const int steps = undo.index();
            emit field->editingFinished(field->maximum() * 0.5);
            app.processEvents();
            check(std::abs(engine.preset(pi).values.front().value.toDouble() - 0.5) < 1e-9 && undo.index() == steps + 1, "edited");
            check(cell != nullptr, "its row's widget stays");
        }
        auto *group = row(preset, color);
        auto *cellColor = widget(preset, group);
        auto *chip = cellColor ? cellColor->findChild<ColorChip *>("cellColor") : nullptr;
        check(chip && group->childCount() == 3, "a preset's channels are one square, over their rows");
        if (chip) {
            int steps = undo.index();
            emit chip->colorEdited(QColor(10, 20, 30));
            emit chip->colorEdited(QColor(40, 50, 60));
            check(undo.index() == steps + 1, "a preset's color dragged in the picker is one step");
            steps = undo.index();
            undo.undo();
            settle(preset);
            cellColor = widget(preset, row(preset, color));
            chip = cellColor->findChild<ColorChip *>("cellColor");
            // The sheet has the focus, the pointer is over the square: the keys are the square's
            preset->setFocus();
            QEnterEvent enter(QPointF(1, 1), QPointF(1, 1), QPointF(1, 1));
            QApplication::sendEvent(chip, &enter);
            QGuiApplication::clipboard()->setText(QStringLiteral("#FF00FF"));
            const QKeyCombination keys = QKeySequence(QKeySequence::Paste)[0];
            QKeyEvent ask(QEvent::ShortcutOverride, keys.key(), keys.keyboardModifiers());
            ask.ignore();
            QApplication::sendEvent(preset, &ask);
            QKeyEvent down(QEvent::KeyPress, keys.key(), keys.keyboardModifiers());
            QApplication::sendEvent(preset, &down);
            check(ask.isAccepted() && chip->color() == QColor(255, 0, 255), "pasted on the square under the pointer");
            QEvent leave(QEvent::Leave);
            QApplication::sendEvent(chip, &leave);
            undo.undo();
            settle(preset);
            cellColor = widget(preset, row(preset, color));
            chip = cellColor->findChild<ColorChip *>("cellColor");
            // A press on a value selects its row, and the value stays where it is
            auto *other = row(preset, color + "/r");
            auto *opacityRow = row(preset, "opacity");
            preset->setCurrentItem(other);
            app.processEvents();
            QPointer<QWidget> held = widget(preset, opacityRow);
            auto *number = held ? held->findChild<SliderField *>("cellNumber") : nullptr;
            if (number) {
                const QPointF at(number->width() / 2., number->height() / 2.);
                QMouseEvent press(QEvent::MouseButtonPress, at, number->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(number, &press);
                QMouseEvent release(QEvent::MouseButtonRelease, at, number->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(number, &release);
                app.processEvents();
            }
            check(number && preset->currentItem() == opacityRow && held, "a value pressed selects its row");
            steps = undo.index();
            QGuiApplication::clipboard()->setText(QStringLiteral("#00FF00"));
            check(chip->paste() && undo.index() == steps + 1, "pasted in one step");
            const Engine::Preset p = engine.preset(pi);
            check(p.values[size_t(p.indexOf(layer, color + "/g"))].value.toDouble() == 1.0, "written into the preset");
        }
    }
    if (const QString out = qEnvironmentVariable("NYXMAP_SHOT"); !out.isEmpty()) {
        preset->scrollToTop();
        for (int i = 0; i < 10; ++i) app.processEvents();
        panel.grab().save(out + "/preset.png");
        panel.setMode(0);
        choose(Qt::UserRole + 6, engine.snapshot(si).id);
        settle(snapshot);
        snapshot->scrollToTop();
        for (int i = 0; i < 10; ++i) app.processEvents();
        panel.grab().save(out + "/snapshot.png");
    }
    if (!failures) std::printf("value_cells_ui: ok\n");
    return failures ? 1 : 0;
}
