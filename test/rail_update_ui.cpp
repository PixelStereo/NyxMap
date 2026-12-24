#include "Engine.h"
#include <pxs/LibraryRail.h>
#include "SnapshotPanel.h"
#include <QApplication>
#include <QFrame>
#include <QMouseEvent>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>
#include <QUndoStack>
#include <cmath>
#include <cstdio>

// The sequences' rail holds the library's list: a row chosen shows its card (what it is, how far it is from the show, PLAY), the
// distance from the show is counted, Update takes the show as it is now (one undo step), and a double-click asks for a step
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    Engine engine;
    engine.setFadesManual(true);
    const int row = engine.addLayer("Surface");
    const auto layer = engine.layerId(row);
    QUndoStack undo;
    SnapshotPanel panel(&engine, &undo);
    using pxs::sequenceview::LibraryRail;
    LibraryRail rail(engine.sequencer(), [](auto) { return std::vector<LibraryRail::Item>{}; });
    rail.setLibrary(panel.listPanel());
    rail.resize(LibraryRail::kWidth, 600);
    rail.show();
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL rail_update_ui: %s\n", why); } };
    check(rail.minimumWidth() == LibraryRail::kWidth && rail.maximumWidth() == LibraryRail::kWidth, "the rail has one width");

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
    panel.refresh();
    auto storedOpacity = [&] {
        return engine.snapshot(engine.indexOfSnapshot(snapshotId)).layers[0].toObject().value("params").toObject().value("opacity").toDouble();
    };
    auto presetOpacity = [&] { return engine.preset(engine.indexOfPreset(presetId)).values[0].value.toDouble(); };

    // The distance from the show: none while it is as stored, then the values that moved
    check(contentLiveDifferences(&engine, true, presetId) == 0, "the preset is the show's as stored");
    engine.setParameter(layer, "opacity", .8);
    check(contentLiveDifferences(&engine, true, presetId) == 1, "a value moved: one difference");
    check(contentLiveDifferences(&engine, false, snapshotId) >= 1, "the snapshot counts it too");

    // The row carries its own PLAY and Update (no card): a click on PLAY recalls, a click on Update takes the show as it is now
    auto *list = rail.findChild<QTreeWidget *>("snapshotList");
    check(list && !rail.findChild<QFrame *>("librarySelection"), "the list exists and no card sits under it");
    if (!list) return 1;
    auto rowOf = [&](const QString &name) -> QTreeWidgetItem * {
        for (QTreeWidgetItemIterator it(list); *it; ++it)
            if ((*it)->text(1) == name) return *it;
        return nullptr;
    };
    // (the rectangles are the delegate's: PLAY 58 px at the row's right, Update 82 px before it, 6 px apart)
    auto click = [&](QTreeWidgetItem *row, int fromRight) {
        const QRect r = list->visualRect(list->indexFromItem(row, 1));
        const QPoint at(r.right() - fromRight, r.center().y());
        QMouseEvent press(QEvent::MouseButtonPress, at, list->viewport()->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, at, list->viewport()->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(list->viewport(), &press);
        QApplication::sendEvent(list->viewport(), &release);
        QCoreApplication::processEvents();
    };
    const int playX = 35, updateX = 64 + 6 + 41;
    engine.setParameter(layer, "opacity", .8);
    panel.refresh();
    panel.refreshDiffs();
    QTreeWidgetItem *snapshotRow = rowOf("Cue A");
    check(snapshotRow != nullptr, "the snapshot is a row");
    if (!snapshotRow) return 1;
    click(snapshotRow, playX); // PLAY recalls it: the layer goes back to the stored opacity
    engine.advanceFades(10);
    check(std::abs(engine.presetValue(layer, "opacity").value.toDouble() - .25) < 1e-3, "PLAY in the row recalls the snapshot");

    // Update: the snapshot takes the show as it is now (and the preset, from the API); both are undoable
    engine.setParameter(layer, "opacity", .8);
    panel.refreshDiffs();
    snapshotRow = rowOf("Cue A");
    click(snapshotRow, updateX);
    check(std::abs(storedOpacity() - .8) < 1e-6, "Update in the row took the current opacity");
    panel.updateContent(true, presetId);
    check(std::abs(presetOpacity() - .8) < 1e-6, "the preset took the current opacity");
    undo.undo();
    undo.undo();
    check(std::abs(storedOpacity() - .25) < 1e-6 && std::abs(presetOpacity() - .25) < 1e-6, "both updates are undoable");

    // A double-click asks for a step with it (and no longer renames)
    bool asked = false;
    QObject::connect(&panel, &SnapshotPanel::contentActivated, [&](bool isPreset, quint64 id) { asked = !isPreset && id == snapshotId; });
    snapshotRow = rowOf("Cue A"); // (the rows were made again by the updates)
    emit list->itemDoubleClicked(snapshotRow, 1);
    check(asked, "double-click asks for a step with the snapshot");

    if (!failures) std::printf("rail_update_ui: ok\n");
    return failures ? 1 : 0;
}
