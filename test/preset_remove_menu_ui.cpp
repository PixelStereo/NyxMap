#include "Commands.h"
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

// A value taken out of a preset by the right-click menu of its values: Remove from Preset
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    Engine engine;
    engine.setFadesManual(true);
    const quint64 layer = engine.layerId(engine.addLayer("Surface"));
    QUndoStack undo;
    PresetEditor editor(&engine, &undo);
    SnapshotPanel panel(&engine, &undo);
    panel.resize(1000, 650);
    panel.show();
    app.processEvents();
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL preset_remove_menu_ui: %s\n", why); } };

    Engine::Preset preset;
    preset.name = "Look";
    preset.values.push_back(engine.presetValue(layer, "opacity"));
    preset.values.push_back(engine.presetValue(layer, "rotation"));
    const int pi = engine.addPreset(preset);
    const quint64 presetId = engine.preset(pi).id;
    app.processEvents();
    auto *library = panel.listPanel()->findChild<QTreeWidget *>("snapshotList");
    auto *values = panel.findChild<QTreeWidget *>("presetValues");
    check(library && values, "the list and the values");
    if (!library || !values) return 1;
    for (QTreeWidgetItemIterator it(library); *it; ++it)
        if ((*it)->data(0, Qt::UserRole + 8).toULongLong() == presetId) library->setCurrentItem(*it);
    app.processEvents();
    check(engine.preset(pi).values.size() == 2, "two values to begin with");

    // The row of a value, found by its key (the path), and its menu opened where it is
    auto rowOf = [&](const QString &path) -> QTreeWidgetItem * {
        for (QTreeWidgetItemIterator it(values); *it; ++it)
            if ((*it)->data(0, Qt::UserRole + 3).toString() == path) return *it;
        return nullptr;
    };
    auto removeThroughMenu = [&](const QString &path) {
        QTreeWidgetItem *row = rowOf(path);
        if (!row) return false;
        values->scrollToItem(row);
        const QPoint at = values->visualItemRect(row).center();
        bool done = false;
        QTimer::singleShot(0, [&] { // the menu is open (exec): choose the entry, then close it
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (menu)
                for (QAction *a : menu->actions())
                    if (a->text() == "Remove from Preset") {
                        a->trigger();
                        done = true;
                    }
            if (menu) menu->close();
        });
        emit values->customContextMenuRequested(at);
        return done;
    };
    check(rowOf("opacity") != nullptr, "the value is listed");
    check(removeThroughMenu("opacity"), "the menu has Remove from Preset");
    app.processEvents();
    check(engine.preset(pi).values.size() == 1 && engine.preset(pi).indexOf(layer, "opacity") < 0, "the value is taken out of the preset");
    undo.undo();
    check(engine.preset(pi).values.size() == 2, "and it is undone");

    // The right-click on a parameter of the inspector: the preset selected in the list is the one it removes from
    check(editor.selected() == presetId, "the preset selected in the list is the editor's");
    {
        QMenu menu;
        editor.fillMenu(&menu, layer, {"rotation"});
        QAction *remove = nullptr;
        for (QMenu *sub : menu.findChildren<QMenu *>())
            for (QAction *a : sub->actions())
                if (a->text().startsWith("Remove from Selected Preset")) remove = a;
        check(remove != nullptr, "the parameter's menu offers Remove from Selected Preset");
        if (remove) remove->trigger();
        app.processEvents();
        check(engine.preset(pi).values.size() == 1 && engine.preset(pi).indexOf(layer, "rotation") < 0, "the parameter is taken out of the preset");
        undo.undo();
        check(engine.preset(pi).values.size() == 2, "and it is undone");
    }
    // After the list was rebuilt by an edit (a name, a fade), the same
    {
        cmd::editPresets(&undo, &engine, "Fade", [&](std::vector<Engine::Preset> &all) { all[size_t(pi)].fade = 3; });
        app.processEvents();
        check(editor.selected() == presetId, "the preset stays selected after an edit of it");
        QMenu menu;
        editor.fillMenu(&menu, layer, {"opacity"});
        bool offered = false;
        for (QMenu *sub : menu.findChildren<QMenu *>())
            for (QAction *a : sub->actions())
                if (a->text().startsWith("Remove from Selected Preset")) offered = true;
        check(offered, "Remove from Selected Preset is still offered");
    }
    if (!failures) std::printf("preset_remove_menu_ui: ok\n");
    return failures ? 1 : 0;
}
