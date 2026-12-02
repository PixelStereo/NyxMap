#include "Engine.h"
#include "LibraryRail.h"
#include "SnapshotPanel.h"
#include <QApplication>
#include <QMenu>
#include <QUndoStack>
#include <cmath>
#include <cstdio>

// Right-click Update in the sequences' rail: a snapshot or a preset takes the show as it is now, as one undo step
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    Engine engine;
    engine.setFadesManual(true);
    const int row = engine.addLayer("Surface");
    const auto layer = engine.layerId(row);
    QUndoStack undo;
    SnapshotPanel panel(&engine, &undo);
    LibraryRail rail(&engine);
    QObject::connect(&rail, &LibraryRail::updateRequested, &panel, &SnapshotPanel::updateContent);
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL rail_update_ui: %s\n", why); } };

    engine.setParameter(layer, "opacity", .25);
    Engine::Snapshot snapshot;
    snapshot.name = "Cue A";
    snapshot.layers = engine.captureLayers();
    snapshot.composition = engine.captureComposition();
    const quint64 snapshotId = engine.snapshot(engine.addSnapshot(snapshot)).id;
    Engine::Preset preset;
    preset.name = "Look";
    preset.values.push_back({layer, "opacity", .25, -1, QString(), 0});
    const quint64 presetId = engine.preset(engine.addPreset(preset)).id;
    auto storedOpacity = [&] {
        return engine.snapshot(engine.indexOfSnapshot(snapshotId)).layers[0].toObject().value("params").toObject().value("opacity").toDouble();
    };
    auto presetOpacity = [&] { return engine.preset(engine.indexOfPreset(presetId)).values[0].value.toDouble(); };

    engine.setParameter(layer, "opacity", .8);
    rail.setKind(LibraryRail::Snapshots); // the library's tab: snapshots and presets together
    for (const auto kind : {LibraryRail::Snapshots, LibraryRail::Presets}) {
        QMenu menu;
        rail.fillMenu(&menu, kind, kind == LibraryRail::Snapshots ? snapshotId : presetId);
        check(menu.actions().size() == 1 && menu.actions()[0]->text().startsWith("Update"), "snapshots and presets have an Update entry");
        if (!menu.actions().isEmpty()) menu.actions()[0]->trigger();
    }
    check(std::abs(storedOpacity() - .8) < 1e-6, "the snapshot took the current opacity");
    check(std::abs(presetOpacity() - .8) < 1e-6, "the preset took the current opacity");
    undo.undo();
    undo.undo();
    check(std::abs(storedOpacity() - .25) < 1e-6 && std::abs(presetOpacity() - .25) < 1e-6, "both updates are undoable");

    rail.setKind(LibraryRail::Timelines);
    QMenu none;
    rail.fillMenu(&none, LibraryRail::Timelines, 1);
    check(none.isEmpty(), "timelines have no Update");
    if (!failures) std::printf("rail_update_ui: ok\n");
    return failures ? 1 : 0;
}
