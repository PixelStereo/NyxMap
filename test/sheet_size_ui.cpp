#include "Engine.h"
#include "PresetEditor.h"
#include "SnapshotPanel.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUndoStack>
#include <cstdio>

// A snapshot of many layers: its sheet opens, and is filtered, in a time a user does not feel (a guard against a slowness that grows with
// the size, not a benchmark: the limits are wide)
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    Engine engine;
    engine.setFadesManual(true);
    for (int i = 0; i < 80; ++i) engine.addLayer(QStringLiteral("Layer %1").arg(i + 1));
    QUndoStack undo;
    PresetEditor editor(&engine, &undo);
    SnapshotPanel panel(&engine, &undo);
    panel.resize(1100, 700);
    panel.show();
    app.processEvents();
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL sheet_size_ui: %s\n", why); } };
    Engine::Snapshot big;
    big.name = "Big";
    big.layers = engine.captureLayers();
    big.composition = engine.captureComposition();
    engine.addSnapshot(big);
    app.processEvents();
    auto *library = panel.listPanel()->findChild<QTreeWidget *>("snapshotList");
    auto *values = panel.valuesPanel()->findChild<QTreeWidget *>("snapshotValues");
    if (!library || !values) return 1;

    QElapsedTimer clock;
    clock.start();
    library->setCurrentItem(library->topLevelItem(0));
    app.processEvents();
    const qint64 open = clock.elapsed();
    int rows = 0;
    for (QTreeWidgetItemIterator it(values); *it; ++it) ++rows;
    clock.restart();
    values->expandAll();
    app.processEvents();
    const qint64 expand = clock.elapsed();
    int all = 0;
    for (QTreeWidgetItemIterator it(values); *it; ++it) ++all;
    std::printf("sheet_size_ui: %d layers: opened in %lld ms (%d rows), all open in %lld ms (%d rows)\n", 80, (long long)open, rows, (long long)expand, all);
    check(open < 5000, "a snapshot of 80 layers opens in a few seconds at most");
    check(expand < 8000, "and opens all its rows in a few seconds at most");
    if (!failures) std::printf("sheet_size_ui: ok\n");
    return failures ? 1 : 0;
}
