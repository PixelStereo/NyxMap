// An interaction's filters in its settings, as a layer's effects: added from "+ Filter", each on or off, moved,
// removed, a Math filter's operation chosen, a Curve's editor shown — each one undo step. No Invert any more.
#include "Engine.h"
#include "AnimEditor.h"
#include "InteractionPanel.h"
#include "InteractionOutput.h"
#include <QJsonArray>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QListWidget>
#include <QMimeData>
#include <QPushButton>
#include <Fields.h>
#include <QEventLoop>
#include <QElapsedTimer>
#include <functional>
#include "TimelinePanel.h"
#include "TimelineActivity.h"
#include <QPushButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTabBar>
#include "PresetEditor.h"
#include "Widgets.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QInputDialog>
#include <QTimer>
#include <QMenu>
#include <QPointer>
#include <QMouseEvent>
#include <QProgressBar>
#include <QTreeWidget>
#include <QLabel>
#include <QToolButton>
#include <QUndoStack>
#include <cstdio>

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication app(argc, argv);
    theme::applyToApplication(app);
    Engine engine;
    QUndoStack undo;
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL interaction_filters_ui: %s\n", why); } };
    PresetEditor presets(&engine, &undo); // as in the application: it watches the values shown
    InteractionPanel panel(&engine, &undo);
    panel.resize(720, 1400);
    panel.show();
    panel.learnFor(0, "opacity", InteractionSource::Osc);
    auto settle = [&] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        app.processEvents();
    };
    settle();
    auto filters = [&] { return engine.interactions().back().filters; };
    std::function<QAction *(QMenu *, const QString &)> find = [&](QMenu *menu, const QString &text) -> QAction * {
        for (QAction *a : menu->actions()) {
            if (a->text() == text && !a->menu()) return a;
            if (a->menu())
                if (QAction *found = find(a->menu(), text)) return found;
        }
        return nullptr;
    };
    auto add = [&](const char *kind) {
        auto *editor = panel.findChild<pxs::filterview::FilterEditor *>("filters"); // the target's (the shared ones have their own)
        auto *button = editor ? editor->findChild<QPushButton *>("addFilter") : nullptr;
        if (!button || !button->menu()) return false;
        if (QAction *a = find(button->menu(), QLatin1String(kind))) {
            a->trigger();
            settle();
            return true;
        }
        return false;
    };

    bool invert = false;
    for (auto *box : panel.findChildren<QCheckBox *>()) invert = invert || box->text() == "Invert";
    check(!invert, "no Invert: a filter does it");
    check(filters().empty() && panel.findChild<QPushButton *>("addFilter"), "none at first, Add filter offered");

    check(add("Math") && add("Clamp"), "add Math, then Clamp");
    check(filters().size() == 2 && filters()[0].kind == InteractionFilter::Math && filters()[1].kind == InteractionFilter::Clamp,
          "in the order they were added");
    if (auto *op = panel.findChild<QComboBox *>("filterOp0")) {
        op->setCurrentIndex(int(MathOp::OneMinus));
        emit op->activated(int(MathOp::OneMinus));
        settle();
        { QElapsedTimer t; t.start(); while (t.elapsed() < 80) app.processEvents(QEventLoop::AllEvents, 10); } // its card is made again
    }
    check(filters()[0].op == MathOp::OneMinus, "Math › 1 − x");
    check(!panel.findChild<QWidget *>("filter0a"), "1 − x has no value to set");
    auto *rename = panel.findChild<QLabel *>("filterName0");
    check(rename != nullptr, "a filter has a name label");
    if (rename) {
        QTimer::singleShot(0, &panel, [] {
            if (auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
                dialog->setTextValue("Invert signal");
                dialog->accept();
            }
        });
        QWidget *card = rename->parentWidget();
        while (card && card->objectName() != "filterCard") card = card->parentWidget();
        const QPoint at = rename->mapTo(card, rename->rect().center());
        QMouseEvent doubleClick(QEvent::MouseButtonDblClick, at, card->mapToGlobal(at),
                                Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(card, &doubleClick);
        settle();
        const auto *label = panel.findChild<QLabel *>("filterName0");
        check(filters()[0].enabled && filters()[0].name == "Invert signal" && label && label->text().contains("Invert signal (Math)"),
              "renaming shows both purpose and type");
        undo.undo();
        settle();
        check(filters()[0].name.isEmpty() && filters()[0].op == MathOp::OneMinus, "renaming undoes without changing settings");
    }
    // A card dragged by its handle and dropped below the other one (the drag itself needs a window system: its events are sent)
    auto dragCard = [&](int from, bool toEnd) {
        auto *editor = panel.findChild<pxs::filterview::FilterEditor *>("filters");
        auto *list = editor ? editor->findChild<QListWidget *>() : nullptr;
        if (!list) return;
        QMimeData mime;
        mime.setData("application/x-pxs-filter", QByteArray::number(from));
        const QPoint where(list->viewport()->width() / 2, toEnd ? list->viewport()->height() - 2 : 2);
        QDragEnterEvent enter(where, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(list->viewport(), &enter);
        QDragMoveEvent move(where, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(list->viewport(), &move);
        QDropEvent drop(where, Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(list->viewport(), &drop);
        { QElapsedTimer t; t.start(); while (t.elapsed() < 80) app.processEvents(QEventLoop::AllEvents, 10); }
        settle();
    };
    dragCard(1, false);
    check(filters()[0].kind == InteractionFilter::Clamp && filters()[1].kind == InteractionFilter::Math, "Clamp dragged before Math");
    undo.undo();
    settle();
    check(filters()[0].kind == InteractionFilter::Math, "the move undoes");
    if (auto *on = panel.findChild<QCheckBox *>("filterOn0")) on->setChecked(false);
    settle();
    check(!filters()[0].enabled, "a filter switched off");
    if (auto *remove = panel.findChild<QToolButton *>("removeFilter1")) remove->click();
    { QElapsedTimer t; t.start(); while (t.elapsed() < 80) app.processEvents(QEventLoop::AllEvents, 10); }
    settle();
    check(filters().size() == 1 && filters()[0].kind == InteractionFilter::Math, "Clamp removed");
    undo.undo();
    settle();
    check(filters().size() == 2, "the removal undoes");
    check(panel.findChild<pxs::filterview::FilterEditor *>("filters") != nullptr, "the filters in pxs's editor");

    DmxOutput dmx;
    dmx.id = 1;
    dmx.name = "Stage lights";
    engine.devices().setDmxOutputs({dmx});
    engine.addMidiOutput("Stage MIDI");
    auto *targetPicker = panel.findChild<QToolButton *>("interactionTargetParameter");
    check(targetPicker && targetPicker->menu(), "the target picker offers a menu");
    if (targetPicker && targetPicker->menu()) {
        auto *menu = targetPicker->menu();
        emit menu->aboutToShow();
        const auto submenu = [menu](const QString &name) -> QMenu * {
            for (auto *action : menu->actions())
                if (action->text() == name && action->menu()) return action->menu();
            return nullptr;
        };
        auto *dmxMenu = submenu("DMX");
        auto *midiMenu = submenu("MIDI");
        check(submenu("Devices") && submenu("OSC") && dmxMenu && midiMenu,
              "Devices, OSC, DMX and MIDI are at the root of the target menu");
        const auto hasOutput = [](QMenu *outputMenu, const QString &name) {
            if (!outputMenu) return false;
            for (auto *action : outputMenu->actions())
                if (action->text() == name && action->isEnabled()) return true;
            return false;
        };
        check(hasOutput(dmxMenu, "Stage lights") && hasOutput(midiMenu, "Stage MIDI"),
              "DMX and MIDI menus show the outputs configured in Composition");
    }

    // The targets are a tab bar (the shared chooser): one tab per target, a right-click on a tab adds one
    auto *chooser = panel.findChild<QWidget *>("interactionTargetTabs");
    auto *tabs = chooser ? chooser->findChild<QTabBar *>("targetTabs") : nullptr;
    check(tabs && tabs->count() == 1 && tabs->tabText(0) == "Target 1", "Target 1 exists by default");
    check(panel.findChild<pxs::filterview::FilterEditor *>("sharedFilters"), "shared filters have their own editor");
    if (tabs) {
        QTimer::singleShot(0, &panel, [&] {
            if (auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (auto *action : menu->actions())
                    if (action->menu())
                        for (auto *inner : action->menu()->actions())
                            if (inner->text() == "Add Target") { inner->trigger(); break; }
                menu->close();
            }
        });
        tabs->customContextMenuRequested(tabs->tabRect(0).center());
        settle();
        chooser = panel.findChild<QWidget *>("interactionTargetTabs");
        tabs = chooser ? chooser->findChild<QTabBar *>("targetTabs") : nullptr;
        check(tabs && tabs->count() == 2 && tabs->currentIndex() == 1, "right-click adds and opens Target 2");
        undo.undo();
        settle();
    }
    // Switching protocols preserves the complete mapping and remains undoable.
    auto changeSource = [&](InteractionSource kind) {
        auto *button = panel.findChild<QToolButton *>("interactionSource");
        if (!button || !button->menu()) return false;
        for (auto *action : button->menu()->actions()) {
            if (action->text() == interactionSourceName(kind)) {
                action->trigger();
                settle();
                return true;
            }
        }
        return false;
    };
    const auto original = engine.interactions().back();
    check(changeSource(InteractionSource::Keyboard), "OSC can become keyboard");
    check(changeSource(InteractionSource::Osc), "keyboard can become OSC");
    const auto changed = engine.interactions().back();
    check(changed.id == original.id && changed.layer == original.layer && changed.param == original.param &&
              changed.filters.size() == original.filters.size() && changed.filters[0].kind == original.filters[0].kind,
          "source switch preserves identity, destination and filters");
    undo.undo();
    settle();
    check(engine.interactions().back().source == InteractionSource::Keyboard, "source switch undoes");
    undo.redo();
    settle();
    check(engine.interactions().back().source == InteractionSource::Osc, "source switch redoes");

    // Any value: a filter's setting (a number field, no slider and no bounds)
    if (auto *clampMax = panel.findChild<SliderField *>("filter1b")) { // typed in its number
        if (auto *typed = clampMax->findChild<QDoubleSpinBox *>()) {
            typed->setValue(250);
            emit typed->editingFinished();
        }
    }
    settle();
    check(filters()[1].kind == InteractionFilter::Clamp && filters()[1].b == 250, "a setting beyond its usual range");
    bool ranges = false, toggle = false; // a range is a Remap, a toggle a Toggle: no fields of their own
    for (auto *l : panel.findChildren<QLabel *>()) ranges = ranges || (l->isVisible() && (l->text() == "Source range" || l->text() == "Target range"));
    for (auto *box : panel.findChildren<QCheckBox *>()) toggle = toggle || (box->isVisible() && box->text() == "Toggle");
    check(!ranges && !toggle, "no ranges nor toggle of their own: filters");


    check(add("Curve") && filters().size() == 3 && panel.findChild<CurveLane *>("filterCurve2"), "a Curve, with its editor");
    {
        int shown = 0;
        for (auto *bar : panel.findChildren<QProgressBar *>("signalValue"))
            if (bar->isVisibleTo(&panel)) ++shown;
        check(shown >= 2, "a bar for what comes into the filters and one for what goes out");
    }
    if (auto *list = panel.findChild<QTreeWidget *>()) check(list->columnCount() == 3, "no Value column in the list");
    // A Remap from +: from what the source gives (OSC: 0..1) to what the target takes (the composition's opacity: 0..1)
    check(add("Remap") && filters().size() == 4 && filters()[3].kind == InteractionFilter::Remap && filters()[3].a == 0 &&
              filters()[3].b == 1 && filters()[3].c == 0 && filters()[3].d == 1,
          "a Remap starts from the source's range to the target's");
    check(panel.findChild<QWidget *>("filter3d") != nullptr, "its four ends as numbers");
    {
        auto list = filters();
        list.pop_back();
        Interaction g = engine.interactions().back();
        g.filters = list;
        engine.setInteraction(g);
        settle();
    }
    // Drawn on: a key where it is clicked, then moved by a drag
    auto mouse = [&](QWidget *w, QEvent::Type type, QPointF pos, Qt::MouseButtons buttons) {
        QMouseEvent ev(type, pos, w->mapToGlobal(pos.toPoint()), Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(w, &ev);
    };
    if (auto *lane = panel.findChild<CurveLane *>("filterCurve2")) {
        const QPointF mid(lane->width() * 0.5, lane->height() * 0.2);
        mouse(lane, QEvent::MouseButtonPress, mid, Qt::LeftButton);
        mouse(lane, QEvent::MouseButtonRelease, mid, Qt::NoButton);
        settle();
        check(filters()[2].curve.keys.size() == 3, "a click on the curve adds a key");
        lane = panel.findChild<CurveLane *>("filterCurve2");
        const auto before = filters()[2].curve.keys;
        if (lane && before.size() == 3) {
            const QPointF from(lane->width() * 0.5, lane->height() * 0.2), to(lane->width() * 0.5, lane->height() * 0.7);
            mouse(lane, QEvent::MouseButtonPress, from, Qt::LeftButton);
            for (int k = 1; k <= 5; ++k) mouse(lane, QEvent::MouseMove, from + (to - from) * (k / 5.0), Qt::LeftButton);
            mouse(lane, QEvent::MouseButtonRelease, to, Qt::NoButton);
            settle();
            const auto after = filters()[2].curve.keys;
            check(after.size() == 3 && after[1].v < before[1].v - 0.2, "a key dragged down");
        }
    }

    // A curve with keys a thousandth from its ends (as drawn in a show to cut at the end of a video): its top right
    // key dragged. Each move is an edit, the list is made again: the curve dragged stays the one under the mouse
    {
        Interaction g = engine.interactions().back();
        InteractionStage c = InteractionStage::made(InteractionFilter::Curve);
        c.curve.keys = {AnimKey{0, 0, 0}, AnimKey{0.001, 0.995, 3}, AnimKey{0.999, 1.005, 3}, AnimKey{1, 0, 3}};
        g.filters = {c};
        engine.setInteraction(g);
        settle();
        auto *lane = panel.findChild<CurveLane *>("filterCurve0");
        check(lane != nullptr, "its curve shown");
        if (lane) {
            // Where the key at 0.999 (1.005) is: hovering it names it (its time and value), nothing is edited
            QPointF at(-1, -1);
            for (int y = 1; y < lane->height() / 2 && at.x() < 0; ++y)
                for (int x = lane->width() - 1; x > lane->width() / 2 && at.x() < 0; --x) {
                    mouse(lane, QEvent::MouseMove, QPointF(x, y), Qt::NoButton);
                    const QString tip = lane->toolTip();
                    if (tip.contains(QStringLiteral("Drag: move")) && tip.contains(QStringLiteral("→ 1.0"))) at = QPointF(x, y);
                }
            check(at.x() >= 0, "its key can be taken");
            const QPointer<CurveLane> held(lane);
            mouse(lane, QEvent::MouseButtonPress, at, Qt::LeftButton);
            for (int k = 1; k <= 5; ++k) mouse(lane, QEvent::MouseMove, at + QPointF(-30 * k, 10 * k), Qt::LeftButton);
            check(held && held->isVisible(), "the curve dragged is not replaced while it is dragged");
            mouse(lane, QEvent::MouseButtonRelease, at + QPointF(-150, 50), Qt::NoButton);
            settle();
            const auto keys = filters()[0].curve.keys;
            check(keys.size() == 4 && keys[2].t < 0.9 && keys[2].v < 0.9, "its key moved where it was dragged");
        }
    }

    if (argc > 1) panel.grab().save(QString::fromLocal8Bit(argv[1]));
    std::printf("interaction_filters_ui: %d failures\n", failures);

    {
        Animation a; a.name = "Fold test";
        const int index = engine.addAnimation(a);
        TimelineWindow timelines(&engine, &undo);
        timelines.selectTimeline(engine.animation(index).id);
        auto *fold = timelines.editor()->findChild<QPushButton *>("timelineFold");
        auto *pages = timelines.findChild<QStackedWidget *>("timelineWorkspace");
        check(fold && pages, "timeline fold control exists");
        if (fold && pages) {
            fold->click();
            check(pages->currentWidget() != timelines.editor(), "individual timeline folds");
            auto *expand = pages->currentWidget()->findChild<QPushButton *>("timelineExpand");
            check(expand != nullptr, "folded timeline can expand");
            if (expand) expand->click();
            check(pages->currentWidget() == timelines.editor(), "timeline expands without replacement");
            auto *all = timelines.listPanel()->findChild<QPushButton *>("timelinesOverview");
            all->click();
            auto *activity = qobject_cast<TimelineActivity *>(pages->currentWidget());
            check(activity && !activity->rows().empty(), "fold all retains timeline overview");
        }
    }
    {
        Engine routing;
        const QString name = QStringLiteral("Offline OSCQuery fixture");
        // An OSCQuery server found before, and its device (on endpoint 7), as the application saved them
        const QJsonObject endpoint{{"id", 7}, {"direction", "out"}, {"kind", "oscquery"}, {"name", name},
                                   {"host", "127.0.0.1"}, {"port", 12345}};
        const QJsonObject device{{"id", 42}, {"kind", "oscquery"}, {"name", name},
                                 {"patches", QJsonArray{QJsonObject{{"endpoint", 7}, {"universe", 1}, {"start", 1}}}}};
        routing.devices().fromJson(QJsonObject{{"ids", QJsonObject{{"oscquery:" + name, 42}}},
                                               {"remembered_endpoints", QJsonArray{endpoint}},
                                               {"remembered_devices", QJsonArray{device}}});
        check(routing.devices().find(42) && routing.devices().all().empty(),
              "an absent OSCQuery device without mappings stays hidden");

        Interaction interaction;
        interaction.param = InteractionOutput{QStringLiteral("device"), QStringLiteral("42"),
                                              QStringLiteral("/level"), {}}.path();
        const auto id = routing.addInteraction(interaction);
        settle();
        check(routing.devices().all().size() == 1 && !routing.devices().online(42),
              "adding a mapping keeps its absent OSCQuery device visible before saving");

        routing.removeInteraction(id);
        settle();
        check(routing.devices().all().empty(),
              "removing the last mapping hides the absent OSCQuery device before saving");
    }
    return failures ? 1 : 0;
}
