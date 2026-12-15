#include "SequencePanel.h"
#include "SnapshotPanel.h"
#include "StepInspector.h"
#include <QApplication>
#include <QTabBar>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUndoStack>
#include <cstdio>

// The value chosen in the library is edited in the inspector: its Value tab holds the editor, which comes forward when a value is
// picked and gives way to the timing when another row of the library is chosen; a step has no Value tab
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL inspector_value_ui: %s\n", why); } };

    Engine engine;
    engine.setFadesManual(true);
    const quint64 layer = engine.layerId(engine.addLayer(QStringLiteral("Facade")));
    engine.setParameter(layer, QStringLiteral("opacity"), 0.8);
    Engine::Snapshot cue;
    cue.name = QStringLiteral("Cue");
    cue.layers = engine.captureLayers(true);
    cue.composition = engine.captureComposition();
    const quint64 cueId = engine.snapshot(engine.addSnapshot(cue)).id;
    Sequencer::Sequence sequence;
    sequence.name = ss(QStringLiteral("Show"));
    sequence.steps.resize(1);
    sequence.steps[0].snapshot = cueId;
    engine.sequencer().setCurrent(engine.sequencer().add(sequence));

    QUndoStack undo;
    SequenceWindow list(&engine, nullptr, &undo);
    StepInspector inspector(&engine, &list);
    SnapshotPanel panel(&engine, &undo);
    // As the main window wires them
    inspector.setValuePanels(panel.valuesPanel());
    QObject::connect(&panel, &SnapshotPanel::valueSelected, &inspector, &StepInspector::showValue);
    QObject::connect(&panel, &SnapshotPanel::contentSelected, &inspector, &StepInspector::showContent);
    QObject::connect(&inspector, &StepInspector::valuesRequested, &panel, &SnapshotPanel::revealValue);
    inspector.resize(520, 700);
    inspector.show();
    panel.resize(900, 600);
    panel.show();
    app.processEvents();

    auto *tabs = inspector.findChild<QTabBar *>("stepInspectorTabs");
    check(tabs && tabs->count() == 2, "the inspector has a second tab");
    check(panel.valuesPanel() && inspector.isAncestorOf(panel.valuesPanel()), "the sheet of values is in the inspector (no pane for the editor)");

    // A step: its timing first, and a Content tab (inspect, edit, diff)
    inspector.showStep();
    app.processEvents();
    check(tabs && tabs->currentIndex() == 0, "a step opens on its timing");

    // A row of the library: its timing; a value of it: the Value tab
    auto *library = panel.listPanel()->findChild<QTreeWidget *>("snapshotList");
    auto *values = inspector.findChild<QTreeWidget *>("snapshotValues"); // the sheet is in the inspector
    check(library && values, "the library and its values");
    if (!library || !values) return 1;
    for (QTreeWidgetItemIterator it(library); *it; ++it)
        if ((*it)->data(0, Qt::UserRole + 6).toULongLong() == cueId) library->setCurrentItem(*it);
    app.processEvents();
    check(tabs->isTabVisible(1) && tabs->currentIndex() == 1 && tabs->tabText(1) == "Value", "a row of the library opens on its values (Value tab)");
    tabs->setCurrentIndex(0); // the timing, when asked for
    QTreeWidgetItem *opacity = nullptr;
    for (QTreeWidgetItemIterator it(values); *it; ++it)
        if ((*it)->toolTip(0) == "opacity") opacity = *it;
    check(opacity != nullptr, "the snapshot lists its opacity");
    if (opacity) {
        values->setCurrentItem(opacity);
        app.processEvents();
        check(tabs->currentIndex() == 1, "a value chosen brings the Value tab (from the timing too)");
        check(!panel.detailPanel(), "choosing a value opens nothing under it");
        emit values->itemPressed(opacity, 2); // its Time
        app.processEvents();
        check(panel.detailPanel() && values->isAncestorOf(panel.detailPanel()) && panel.detailPanel()->isVisibleTo(&inspector), "its Time pressed: the timing panel, opened under the row in the sheet");
    }
    // Another row of the library: back to its timing
    for (QTreeWidgetItemIterator it(library); *it; ++it)
        if ((*it)->data(0, Qt::UserRole + 6).toULongLong() == cueId) {
            library->setCurrentItem(nullptr);
            library->setCurrentItem(*it);
        }
    app.processEvents();
    check(tabs->currentIndex() == 1, "another row of the library: its values");

    // A step that recalls it asks for its content: the library chooses it
    {
        library->setCurrentItem(nullptr);
        app.processEvents();
        panel.selectContent(false, cueId);
        app.processEvents();
        QTreeWidgetItem *now = library->currentItem();
        check(now && now->data(0, Qt::UserRole + 6).toULongLong() == cueId, "selectContent chooses the snapshot in the list");
    }
    // A line of the timing, double-clicked: the values it stands for, in the sheet
    {
        tabs->setCurrentIndex(0);
        app.processEvents();
        auto *lanes = inspector.findChild<QTreeWidget *>("stepInspectorLanes");
        check(lanes != nullptr, "the timing lanes");
        QTreeWidgetItem *line = nullptr;
        if (lanes)
            for (QTreeWidgetItemIterator it(lanes); *it; ++it)
                if ((*it)->data(0, Qt::UserRole + 1).toInt() == 2 && (*it)->data(0, Qt::UserRole + 3).toString().startsWith("layer:") &&
                    (*it)->toolTip(0).split(", ").value(0) == "opacity")
                    line = *it;
        check(line != nullptr, "a line of the timing of a layer holds the opacity");
        if (line) {
            emit lanes->itemDoubleClicked(line, 0);
            app.processEvents();
            check(tabs->currentIndex() == 1, "a double-click on a line of the timing opens the values");
            QTreeWidgetItem *now = values->currentItem();
            check(now && now->toolTip(0) == "opacity", "with that value chosen in the sheet");
        }
    }
    if (!failures) std::printf("inspector_value_ui: ok\n");
    return failures ? 1 : 0;
}
