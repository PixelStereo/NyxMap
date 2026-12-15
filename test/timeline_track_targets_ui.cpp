// A timeline track's destinations and its name: the menu of a track offers the numbers of a layer's FX, including an FX
// added (or removed) once the timeline is made; a track not renamed shows the name of what it drives.
#include "AnimEditor.h"
#include "ParamAnimPanel.h"
#include "EngineInternal.h"
#include "TimelinePanel.h"
#include "Widgets.h"
#include <QApplication>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QUndoStack>
#include <cstdio>

namespace {
QAction *action(QMenu *parent, const QString &label)
{
    if (parent)
        for (auto *item : parent->actions())
            if (item->text() == label) return item;
    return nullptr;
}
QMenu *submenu(QMenu *parent, const QString &label)
{
    auto *item = action(parent, label);
    QMenu *menu = item ? item->menu() : nullptr;
    if (menu) emit menu->aboutToShow(); // filled when it opens
    return menu;
}
// Every entry under a menu, its sub-menus opened
bool holds(QMenu *menu, const QString &label, int depth = 0)
{
    if (!menu || depth > 5) return false;
    for (auto *a : menu->actions()) {
        if (a->text() == label) return true;
        if (a->menu()) {
            emit a->menu()->aboutToShow();
            if (holds(a->menu(), label, depth + 1)) return true;
        }
    }
    return false;
}
} // namespace

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication app(argc, argv);
    theme::applyToApplication(app);
    app.setOrganizationName("NyxMapTests");
    app.setApplicationName("TimelineTrackTargetsUi");
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL timeline_track_targets_ui: %s\n", why); } };
    Engine engine;
    engine.setFadesManual(true);
    const int layer = engine.addLayer("Media");
    engine.layer(layer)->type = SourceType::Text; // state/UI tests do not allocate GPU sources
    engine.layer(layer)->name = "Layer 1";
    const quint64 id = engine.layerId(layer);

    pxanim::Track opacity;
    opacity.holder = id;
    opacity.path = "opacity";
    opacity.keys = {pxtime::Key{0, 1, 3}};
    Animation timeline;
    timeline.name = "Show";
    timeline.duration = 4;
    timeline.tracks = {opacity};
    const quint64 aid = engine.animation(engine.addAnimation(timeline)).id;

    QUndoStack undo;
    TimelineEditor editor(&engine, &undo);
    editor.resize(1100, 300);
    editor.setTimeline(aid);
    editor.show();
    app.processEvents();

    // An FX added once the timeline is made and shown
    const QString root = QStringLiteral(NYXMAP_SOURCE_DIR);
    QString error;
    check(engine.addEffect(layer, root + "/isf/effects/Pixelate.fs", &error) >= 0, "load an FX");
    app.processEvents();

    auto layerMenu = [&] {
        auto *picker = editor.findChild<QPushButton *>("timelineParameter");
        QMenu *menu = picker ? picker->menu() : nullptr;
        if (menu) emit menu->aboutToShow();
        return submenu(submenu(menu, "Layers"), "Layer 1");
    };
    QMenu *offered = layerMenu();
    check(offered != nullptr, "the track's destination menu has the layer");
    check(holds(submenu(offered, "FX"), "Size (px)"), "an FX added after the timeline is offered as a destination");

    // A track not renamed is named after what it drives; renamed, its own name
    auto nameField = [&]() -> QLineEdit * {
        for (auto *edit : editor.findChildren<QLineEdit *>())
            if (edit->accessibleName() == "Track name" && edit->isVisible()) return edit;
        return nullptr;
    };
    QLineEdit *name = nameField();
    check(name && name->text().isEmpty() && name->placeholderText() == "Layer 1 › Opacity", "a track not renamed shows its destination");
    if (name) std::printf("  placeholder: %s\n", qPrintable(name->placeholderText()));

    // Driven to the FX's size from its menu: the name follows
    if (QAction *size = action(submenu(submenu(layerMenu(), "FX"), "Pixelate"), "Size (px)")) size->trigger();
    app.processEvents();
    check(qs(engine.animation(engine.indexOfAnimation(aid)).tracks.front().path).startsWith("fx/"), "the FX's number is chosen");
    name = nameField();
    check(name && name->placeholderText() == "Layer 1 › FX › Pixelate › Size (px)", "the name follows the destination");
    if (name) std::printf("  placeholder: %s\n", qPrintable(name->placeholderText()));

    if (name) {
        name->setText("Pixels");
        emit name->editingFinished();
        app.processEvents();
    }
    check(engine.animation(engine.indexOfAnimation(aid)).tracks.front().name == "Pixels", "a track can be renamed");
    name = nameField();
    check(name && name->text() == "Pixels", "renamed, it shows its own name");

    // The FX removed, another added (the same number of FX): the menu and the rows follow
    engine.removeEffect(layer, 0);
    check(engine.addEffect(layer, root + "/isf/effects/Hue.fs", &error) >= 0, "load another FX");
    app.processEvents();
    offered = layerMenu();
    check(!holds(submenu(offered, "FX"), "Gap"), "a removed FX is no longer offered");
    check(submenu(submenu(offered, "FX"), "Hue") != nullptr, "the FX added instead is offered");

    // A layer's own animation (the Anim tab): its track is named after its number too
    paramanim::animate(&engine, nullptr, id, "rotation", 0);
    ParamAnimEditor card(&engine, nullptr, id, "rotation", AnimEditor::Layout::Stacked);
    card.resize(600, 400);
    card.show();
    app.processEvents();
    QLineEdit *cardName = nullptr;
    for (auto *edit : card.findChildren<QLineEdit *>())
        if (edit->accessibleName() == "Track name") cardName = edit;
    check(cardName && cardName->placeholderText() == "Layer 1 › Spatial › Rotation (°)", "a layer animation is named after its number");
    if (cardName) std::printf("  placeholder: %s\n", qPrintable(cardName->placeholderText()));

    std::printf("timeline_track_targets_ui: %d failures\n", failures);
    return failures ? 1 : 0;
}
