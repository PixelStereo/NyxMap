#include "Engine.h"
#include "PresetEditor.h"
#include "SnapshotPanel.h"
#include <QApplication>
#include <QMenu>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUndoStack>
#include <cstdio>

// A single value taken out of a snapshot (right-click, Remove from Snapshot): it is no longer the whole scene, it becomes a
// preset, in its place in the library, the steps that recalled it recalling the preset; one undo step brings it all back
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    Engine engine;
    engine.setFadesManual(true);
    const quint64 layer = engine.layerId(engine.addLayer("Surface"));
    engine.layerId(engine.addLayer("Other"));
    engine.setParameter(layer, "opacity", .25);
    engine.setParameter(layer, "rotation", .5);
    QUndoStack undo;
    PresetEditor editor(&engine, &undo);
    SnapshotPanel panel(&engine, &undo);
    panel.resize(1000, 650);
    panel.show();
    app.processEvents();
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL snapshot_remove_value_ui: %s\n", why); } };

    Engine::Snapshot before;
    before.name = "Cue A";
    before.fade = 2;
    before.layers = engine.captureLayers();
    before.composition = engine.captureComposition();
    Engine::Snapshot other = before;
    other.name = "Cue B";
    engine.addSnapshot(before);
    const quint64 snapshotId = engine.snapshot(0).id;
    engine.addSnapshot(other);
    const quint64 otherId = engine.snapshot(1).id;
    // A step recalls it, another recalls its neighbour
    while (engine.sequencer().count() > 0) engine.sequencer().remove(0);
    Sequencer::Sequence sequence;
    sequence.name = "Show";
    Sequencer::Step first, second;
    first.snapshot = snapshotId;
    second.snapshot = otherId;
    sequence.steps = {first, second};
    engine.sequencer().add(sequence);
    app.processEvents();

    auto *library = panel.listPanel()->findChild<QTreeWidget *>("snapshotList");
    auto *values = panel.findChild<QTreeWidget *>("snapshotValues");
    check(library && values, "the list and the values");
    if (!library || !values) return 1;
    auto snapshotRow = [&]() -> QTreeWidgetItem * {
        for (QTreeWidgetItemIterator it(library); *it; ++it)
            if ((*it)->data(0, Qt::UserRole + 6).toULongLong() == snapshotId) return *it;
        return nullptr;
    };
    library->setCurrentItem(snapshotRow());
    app.processEvents();
    QTreeWidgetItem *rotation = nullptr;
    for (QTreeWidgetItemIterator it(values); *it; ++it)
        if ((*it)->toolTip(0) == "rotation") rotation = *it;
    check(rotation != nullptr, "the snapshot lists its rotation");
    if (!rotation) return 1;
    values->setCurrentItem(rotation);

    // The menu says what it will do, and does it
    bool offered = false, done = false;
    QTimer::singleShot(0, [&] {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (menu)
            for (QAction *a : menu->actions())
                if (a->text().startsWith("Remove from Snapshot")) {
                    offered = a->text().contains("preset") && a->isEnabled();
                    a->trigger();
                    done = true;
                }
        if (menu) menu->close();
    });
    emit values->customContextMenuRequested(values->visualItemRect(rotation).center());
    app.processEvents();
    check(offered && done, "the menu offers Remove from Snapshot, saying it becomes a preset");
    check(engine.snapshotCount() == 1 && engine.snapshot(0).id == otherId, "the snapshot is gone");
    check(engine.presetCount() == 1, "and a preset is there");
    if (engine.presetCount() == 1) {
        const Engine::Preset p = engine.preset(0);
        check(p.name == "Cue A" && std::abs(p.fade - 2) < 1e-9, "with its name and its fade");
        check(p.indexOf(layer, "rotation") < 0 && p.indexOf(layer, "opacity") >= 0, "without the value, with the others");
        // In its place in the library: first, where the snapshot was, before the other one
        const auto tree = engine.libraryTree();
        check(tree.size() == 2 && tree[0].preset == p.id && tree[1].snapshot == otherId, "in its place in the library");
        // The step that recalled it recalls the preset; the other keeps its snapshot
        const auto steps = engine.sequencer().sequence(0).steps;
        check(steps.size() == 2 && steps[0].preset == p.id && steps[0].snapshot == 0 && steps[1].snapshot == otherId && steps[1].preset == 0,
              "its step recalls the preset");
    }
    // One undo step
    undo.undo();
    check(engine.snapshotCount() == 2 && engine.presetCount() == 0 && engine.snapshot(0).id == snapshotId, "undone: the snapshot is back, in its place");
    check(engine.snapshot(0).layers == before.layers, "whole");
    {
        const auto steps = engine.sequencer().sequence(0).steps;
        check(steps.size() == 2 && steps[0].snapshot == snapshotId && steps[0].preset == 0, "and its step recalls it again");
    }
    undo.redo();
    check(engine.snapshotCount() == 1 && engine.presetCount() == 1, "redone");

    // A preset of that name is already there: the new one is numbered, as a duplicate is
    {
        Engine::Preset same;
        same.name = "Cue B";
        engine.addPreset(same);
        for (QTreeWidgetItemIterator it(library); *it; ++it)
            if ((*it)->data(0, Qt::UserRole + 6).toULongLong() == otherId) library->setCurrentItem(*it);
        app.processEvents();
        QTreeWidgetItem *row = nullptr;
        for (QTreeWidgetItemIterator it(values); *it; ++it)
            if ((*it)->toolTip(0) == "rotation") row = *it;
        check(row != nullptr, "the other snapshot lists its rotation");
        if (row) {
            values->setCurrentItem(row);
            QTimer::singleShot(0, [&] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (menu)
                    for (QAction *a : menu->actions())
                        if (a->text().startsWith("Remove from Snapshot")) a->trigger();
                if (menu) menu->close();
            });
            emit values->customContextMenuRequested(values->visualItemRect(row).center());
            app.processEvents();
            QStringList names;
            for (int i = 0; i < engine.presetCount(); ++i) names << engine.preset(i).name;
            check(engine.snapshotCount() == 0 && names.count("Cue B") == 1 && names.contains("Cue B 2"), "the converted one is Cue B 2, the other stays Cue B");
        }
    }

    if (!failures) std::printf("snapshot_remove_value_ui: ok\n");
    return failures ? 1 : 0;
}
