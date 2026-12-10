#include "Engine.h"
#include "PresetEditor.h"
#include "SnapshotPanel.h"
#include "StoredContent.h"
#include <QDialog>
#include <QTableWidget>
#include <QApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QShortcut>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUndoStack>
#include <cstdio>
#include <functional>

// The sheet of what a snapshot or a preset holds says how it stands against the show: it matches, or this many values differ (orange);
// Update all / Update selected store the show in them; Changed only shows just those; and who uses it
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    Engine engine;
    engine.setFadesManual(true);
    const quint64 layer = engine.layerId(engine.addLayer("Surface"));
    engine.setParameter(layer, "opacity", .25);
    engine.setParameter(layer, "rotation", .5);
    QUndoStack undo;
    PresetEditor editor(&engine, &undo);
    SnapshotPanel panel(&engine, &undo);
    panel.resize(1100, 700);
    panel.show();
    app.processEvents();
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL values_status_ui: %s\n", why); } };
    // The status is read by a timer: wait for what is expected, up to a second and a half
    auto until = [&](const std::function<bool()> &condition) {
        QElapsedTimer clock;
        clock.start();
        while (!condition() && clock.elapsed() < 1500) app.processEvents(QEventLoop::AllEvents, 20);
        return condition();
    };

    Engine::Snapshot cue;
    cue.name = "Cue";
    cue.layers = engine.captureLayers();
    cue.composition = engine.captureComposition();
    const quint64 cueId = engine.snapshot(engine.addSnapshot(cue)).id;
    Engine::Preset preset;
    preset.name = "Look";
    preset.values.push_back(engine.presetValue(layer, "opacity"));
    preset.values.push_back(engine.presetValue(layer, "rotation"));
    const quint64 presetId = engine.preset(engine.addPreset(preset)).id;
    app.processEvents();

    auto *library = panel.listPanel()->findChild<QTreeWidget *>("snapshotList");
    auto *status = panel.valuesPanel()->findChild<QLabel *>("valuesStatusLabel");
    auto *usage = panel.valuesPanel()->findChild<QLabel *>("valuesUsage");
    auto *all = panel.valuesPanel()->findChild<QPushButton *>("valuesUpdateAll");
    auto *selectedButton = panel.valuesPanel()->findChild<QPushButton *>("valuesUpdateSelected");
    auto *only = panel.valuesPanel()->findChild<QPushButton *>("valuesChangedOnly");
    auto *snapshotValues = panel.valuesPanel()->findChild<QTreeWidget *>("snapshotValues");
    auto *presetValues = panel.valuesPanel()->findChild<QTreeWidget *>("presetValues");
    check(library && status && usage && all && selectedButton && only && snapshotValues && presetValues, "the status and the sheet");
    if (!(library && status && all && selectedButton && only && snapshotValues && presetValues)) return 1;
    auto choose = [&](int role, quint64 id) {
        for (QTreeWidgetItemIterator it(library); *it; ++it)
            if ((*it)->data(0, role).toULongLong() == id) library->setCurrentItem(*it);
        app.processEvents();
    };
    auto visibleLeaves = [&](QTreeWidget *tree) {
        int n = 0;
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            if ((*it)->childCount() == 0 && !(*it)->isHidden() && ((*it)->data(0, Qt::UserRole + 1).isValid() || (*it)->data(0, Qt::UserRole + 3).isValid())) ++n;
        return n;
    };

    // A snapshot that matches the show
    choose(Qt::UserRole + 6, cueId);
    check(until([&] { return status->text().contains("Matches the show"); }), "a snapshot as the show is: it matches");
    // The show moves on
    engine.setParameter(layer, "opacity", .8);
    check(until([&] { return status->text().contains("1 value(s) differ"); }), "a value changed in the show: one differs");
    // Only that one
    check(visibleLeaves(snapshotValues) > 1, "all the values are listed");
    only->click();
    app.processEvents();
    check(until([&] { return visibleLeaves(snapshotValues) == 1; }), "Changed only: the one value");
    only->click();
    app.processEvents();
    check(visibleLeaves(snapshotValues) > 1, "and all are back");
    // Update all: the show in the snapshot
    all->click();
    app.processEvents();
    check(until([&] { return status->text().contains("Matches the show"); }), "Update all: it matches again");
    undo.undo();
    check(until([&] { return status->text().contains("1 value(s) differ"); }), "and it is undone");
    undo.redo();

    // The same for a preset; Update selected
    choose(Qt::UserRole + 8, presetId);
    check(until([&] { return status->text().contains("Matches the show") || status->text().contains("differ"); }), "a preset has its status");
    engine.setParameter(layer, "rotation", .9);
    // (its opacity, stored at .25, was already not the show's: .8)
    check(until([&] { return status->text().contains("2 value(s) differ"); }), "a preset: two values differ from the show");
    QTreeWidgetItem *row = nullptr;
    for (QTreeWidgetItemIterator it(presetValues); *it; ++it)
        if ((*it)->data(0, Qt::UserRole + 3).toString() == "rotation") row = *it;
    check(row != nullptr, "the preset lists its rotation");
    if (row) {
        presetValues->setCurrentItem(row);
        app.processEvents();
        selectedButton->click();
        app.processEvents();
        check(std::abs(engine.preset(engine.indexOfPreset(presetId)).values[1].value.toDouble() - .9) < 1e-6, "Update selected: that value takes the show's");
        check(until([&] { return status->text().contains("1 value(s) differ"); }), "the other one still differs");
        all->click();
        app.processEvents();
        check(until([&] { return status->text().contains("Matches the show"); }), "Update all: it matches");
    }
    // Who uses it
    check(!usage->isVisibleTo(&panel) || usage->text().isEmpty() || !usage->text().contains("Used in"), "a preset no step recalls: no usage note");
    // The filter: the values whose name or address holds what is typed
    {
        auto *filter = panel.valuesPanel()->findChild<QLineEdit *>("valuesFilter");
        check(filter != nullptr, "the sheet has a filter");
        if (filter) {
            choose(Qt::UserRole + 6, cueId);
            const int all = visibleLeaves(snapshotValues);
            filter->setText("ROTATION"); // whatever the case
            app.processEvents();
            const int found = visibleLeaves(snapshotValues);
            check(found >= 1 && found < all, "the filter keeps the values that match, whatever the case");
            filter->setText("no such value");
            app.processEvents();
            check(visibleLeaves(snapshotValues) == 0, "and none when nothing does");
            filter->clear();
            app.processEvents();
            check(visibleLeaves(snapshotValues) == all, "emptied, all are back");
        }
    }
    // Return in the sheet: the value chosen takes the focus, in its row
    {
        choose(Qt::UserRole + 6, cueId);
        QTreeWidgetItem *opacityRow = nullptr;
        for (QTreeWidgetItemIterator it(snapshotValues); *it; ++it)
            if ((*it)->toolTip(0) == "opacity") opacityRow = *it;
        check(opacityRow != nullptr, "the snapshot lists its opacity");
        if (opacityRow) {
            snapshotValues->setCurrentItem(opacityRow);
            app.processEvents();
            QKeyEvent ask(QEvent::ShortcutOverride, Qt::Key_Return, Qt::NoModifier);
            ask.ignore();
            QApplication::sendEvent(snapshotValues, &ask);
            QKeyEvent down(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(snapshotValues, &down);
            QWidget *cell = snapshotValues->itemWidget(opacityRow, 1);
            QWidget *next = panel.window()->focusWidget();
            check(ask.isAccepted() && cell && next && cell->isAncestorOf(next), "Return in the sheet: the value in the row takes the focus");
            // Esc in the editor: back to the sheet
            QShortcut *back = nullptr;
            for (QShortcut *s : cell ? cell->findChildren<QShortcut *>(QString(), Qt::FindDirectChildrenOnly) : QList<QShortcut *>())
                if (s->key() == QKeySequence(Qt::Key_Escape)) back = s;
            check(back != nullptr, "the editor has an Esc");
            if (back) {
                emit back->activated();
                check(panel.window()->focusWidget() == snapshotValues, "Esc in the editor gives the focus back to the sheet");
            }
        }
    }
    // The values that differ between two contents
    {
        Engine::Preset a, b;
        a.values.push_back({layer, "opacity", .25, -1, QString(), 0});
        a.values.push_back({layer, "rotation", .5, -1, QString(), 0});
        b.values.push_back({layer, "opacity", .8, -1, QString(), 0});   // another value
        b.values.push_back({layer, "scale", 1.0, -1, QString(), 0});    // one only b holds
        const auto d = StoredContent::differences(a, b);
        int changed = 0, onlyA = 0, onlyB = 0;
        for (const auto &x : d) {
            if (x.inFirst && x.inSecond) ++changed;
            else if (x.inFirst) ++onlyA;
            else ++onlyB;
        }
        check(d.size() == 3 && changed == 1 && onlyA == 1 && onlyB == 1, "differences: a value that differs, one only the first holds, one only the second");
        check(StoredContent::differences(a, a).empty(), "none between a content and itself");
    }
    // Compare…: the one selected (the preset) with a snapshot, in a window
    choose(Qt::UserRole + 8, presetId);
    if (QDialog *comparison = panel.showComparison(false, cueId)) {
        auto *table = comparison->findChild<QTableWidget *>("comparisonTable");
        auto *summary = comparison->findChild<QLabel *>("comparisonSummary");
        check(table && table->rowCount() > 0 && summary && summary->text().contains("differ"), "the comparison lists the values that differ");
        check(comparison->windowTitle().contains("Look") && comparison->windowTitle().contains("Cue"), "and says which two");
        comparison->close();
    } else {
        check(false, "a comparison opens");
    }
    if (!failures) std::printf("values_status_ui: ok\n");
    return failures ? 1 : 0;
}
