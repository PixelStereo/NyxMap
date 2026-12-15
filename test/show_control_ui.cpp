#include <QAction>
// The Show Control tab: the desk follows the sequence, GO, GO BACK and the stops play it, the cue stack and the libraries launch,
// and it follows what something else plays.
#include "Engine.h"
#include "MainWindow.h"
#include "SequencePanel.h"
#include "ShowControlPanel.h"
#include "TimelineActivity.h"
#include "TimelinePanel.h"
#include <QHeaderView>
#include <QMouseEvent>
#include <QElapsedTimer>
#include <QEventLoop>
#include <functional>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QTabBar>
#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTreeWidget>
#include <QPushButton>
#include <QTabWidget>
#include <cstdio>

int runShowControlUiTests(Engine &engine)
{
    int failures = 0;
    auto check = [&](bool ok, const char *reason) {
        if (!ok) { ++failures; std::printf("FAIL show_control_ui: %s\n", reason); }
    };
    for (const char *name : {"Opening", "Finale"}) {
        Engine::Snapshot snapshot;
        snapshot.name = name;
        engine.addSnapshot(snapshot);
    }
    Engine::Preset preset;
    preset.name = "Warm";
    engine.addPreset(preset);
    Animation timeline;
    timeline.name = "Sweep";
    timeline.duration = 8;
    engine.addAnimation(timeline);
    Sequencer::Sequence sequence;
    sequence.name = "Main";
    for (int k = 0; k < 2; ++k) {
        Sequencer::Step step;
        step.snapshot = engine.snapshot(k).id;
        if (k) step.description = "Bow"; // the second by its description, the first by its target
        sequence.steps.push_back(step);
    }
    auto &sq = engine.sequencer();
    sq.setSequence(0, sequence); // the project's first sequence (Sequence 1), filled
    sq.setCurrent(0);

    ShowControlPanel panel(&engine);
    panel.resize(420, 900);
    panel.show();
    qApp->processEvents();
    panel.refresh();

    auto *tabs = panel.findChild<QTabWidget *>("showControlTabs");
    check(tabs && tabs->count() == 4 && tabs->tabText(0) == "SHOW" && tabs->tabText(3) == "TIMELINES", "its four pages");
    auto *combo = panel.findChild<QComboBox *>("showSequence");
    check(combo && combo->count() == 1 && combo->currentText().contains("Main"), "the selected sequence");
    auto *go = panel.findChild<QPushButton *>("showGo");
    auto *back = panel.findChild<QPushButton *>("showBack");
    auto *current = panel.findChild<QLabel *>("cueLabel_current");
    auto *next = panel.findChild<QLabel *>("cueLabel_next");
    check(go && back && current && next, "GO, GO BACK and the cards");
    if (!go || !back || !current || !next) return failures;
    check(go->isEnabled() && !back->isEnabled(), "before the first GO, GO only");
    check(current->text() == QStringLiteral("—") && next->text().startsWith("1"), "nothing played, the first cue next");

    go->click();
    panel.refresh();
    check(sq.position() == 0, "GO plays the first cue");
    check(current->text().startsWith("1") && next->text().startsWith("2"), "the cards follow it");

    auto *cue2 = panel.findChild<QPushButton *>("cue_2");
    check(cue2 && cue2->text().contains("Bow"), "the cue stack, by its description");
    if (cue2) cue2->click();
    panel.refresh();
    check(sq.position() == 1 && current->text().startsWith("2"), "a cue of the stack plays it");

    back->click();
    panel.refresh();
    check(sq.position() == 0, "GO BACK plays the one before");

    sq.go(); // something else plays the show
    panel.refresh();
    check(current->text().startsWith("2"), "and it follows what something else plays");

    auto *snapshot = panel.findChild<QPushButton *>("snapshot_2");
    auto *warm = panel.findChild<QPushButton *>("preset_1");
    check(snapshot && snapshot->text().contains("Finale") && warm && warm->text().contains("Warm"), "a button per snapshot and preset");
    if (snapshot) snapshot->click();

    const quint64 timelineId = engine.animation(0).id;
    QPushButton *play = nullptr;
    for (auto *b : panel.findChildren<QPushButton *>())
        if (b->text() == "PLAY") play = b;
    check(play != nullptr, "a timeline's transport");
    if (play) play->click();
    std::vector<Engine::AnimationPlayback> playback;
    engine.sampleAnimations(&playback);
    bool playing = false;
    for (const auto &a : playback) playing = playing || (a.id == timelineId && a.state == pxtime::State::Playing);
    check(playing, "PLAY plays the timeline");
    engine.controlAnimation(timelineId, pxtime::Action::Stop);

    // The list follows the project
    Engine::Snapshot later;
    later.name = "Encore";
    engine.addSnapshot(later);
    for (int k = 0; k < 6; ++k) panel.refresh();
    check(panel.findChild<QPushButton *>("snapshot_3") != nullptr, "a new snapshot appears");

    int layers = 0;
    QObject::connect(&panel, &ShowControlPanel::layersRequested, &panel, [&] { ++layers; });
    for (auto *b : panel.findChildren<QPushButton *>())
        if (b->text().startsWith("LAYER CONTROL")) b->click();
    check(layers == 1, "LAYER CONTROL leads to the layers");

    // The desktop keeps sequence editing on the left and opens the show desk in a browser.
    {
        MainWindow window(&engine);
        window.setQuiet(true);
        window.setAutosaveEnabled(false);
        window.show();
        qApp->processEvents();
        // The Sequences are the first tab of the workspace under both columns, across the whole window
        auto *workspaceTabs = window.findChild<QTabBar *>("showWorkspaceTabs");
        auto *bottomPages = window.findChild<QStackedWidget *>("showBottomPages");
        auto *left = window.findChild<QTabWidget *>("workspaceLeftTabs");
        check(workspaceTabs && workspaceTabs->count() == 2 && workspaceTabs->tabText(0) == "Sequences" && bottomPages,
              "Sequences is the first tab of the workspace");
        check(left && left->indexOf(window.findChild<QWidget *>("sequenceEditorScroll")) < 0,
              "the sequence editor is not a tab of the left column");
        check(!window.findChild<ShowControlPanel *>(), "the desktop window leaves Show Control to the browser");
        check(window.findChild<QAction *>("openShowControlWeb"), "the Sequence menu can open the web desk");
        workspaceTabs->setCurrentIndex(0);
        qApp->processEvents();
        check(bottomPages->currentIndex() == 0 && bottomPages->currentWidget()->findChild<SequenceWindow *>(),
              "the sequence editor fills the workspace");
        auto *timingInspector = window.findChild<QWidget *>("showInspectorScroll");
        check(timingInspector && bottomPages->currentWidget()->width() + timingInspector->width() + 12 >= window.width(),
              "the sequence editor and the timing inspector span the whole width of the window");
        auto *columns = window.findChild<QSplitter *>("mainSplit4");
        check(columns && columns->orientation() == Qt::Vertical && columns->widget(1)->findChild<QTabBar *>("showWorkspaceTabs"),
              "the workspace sits under both columns");
        if (auto *interactions = window.findChild<QSplitter *>("interactionSplit")) {
            for (QWidget *w = interactions; w && w != left; w = w->parentWidget())
                if (left->indexOf(w) >= 0) left->setCurrentWidget(w);
            qApp->processEvents();
            interactions->setSizes({0, 1000});
            check(interactions->sizes().value(0) >= 100, "the interaction list cannot collapse");
            interactions->setSizes({180, 540});
        } else {
            check(false, "the interaction splitter is present");
        }
        // The steps with a menu of the sequences on top and their properties under them: no tabs, no Timelines button
        workspaceTabs->setCurrentIndex(0);
        auto *sequences = window.findChild<SequenceWindow *>();
        check(sequences && !sequences->findChild<QTabWidget *>(), "the sequence panel has no tabs");
        if (sequences) {
            auto *menu = sequences->findChild<QComboBox *>("sequenceMenu");
            check(menu && menu->count() == sq.count() && menu->currentText() == sq.sequence(sq.current()).name, "the menu lists the sequences");
            bool timelinesButton = false;
            for (auto *b : sequences->findChildren<QPushButton *>()) timelinesButton = timelinesButton || b->text().startsWith("Timelines");
            check(!timelinesButton, "no Timelines button");
            check(!sequences->findChild<TimelineActivity *>(), "the timelines' view left the panel");
            // Edit mode at hand, the sequence's other properties and the tempo on the same line
            auto *editMode = sequences->findChild<QWidget *>("sequenceEditMode");
            check(editMode && editMode->isVisibleTo(sequences), "Edit mode stays in the panel");
            check(!sequences->findChild<QWidget *>("sequenceSettings") && !sequences->findChild<QWidget *>("sequenceSettingsPopup"), "no settings button");
            for (const char *name : {"sequenceTracking", "sequenceBeats", "sequenceClock", "clockBpm"}) {
                auto *field = sequences->findChild<QWidget *>(name);
                check(field && field->isVisibleTo(sequences), "the sequence's properties are on the toolbar's line");
            }
            check(menu && menu->sizeHint().width() < 260, "the sequence menu is small (20 characters)");
            // GO and GO BACK here too, not taking the focus from the steps
            auto *goHere = sequences->findChild<QPushButton *>("sequenceGo");
            auto *backHere = sequences->findChild<QPushButton *>("sequenceBack");
            check(goHere && backHere && goHere->focusPolicy() == Qt::NoFocus, "GO and GO BACK in the panel");
            // The panel's timer tells the buttons where the sequence is: wait for that, not for a time (a loaded machine is slower)
            auto settle = [](const std::function<bool()> &ready) {
                QElapsedTimer t;
                t.start();
                while (!ready() && t.elapsed() < 5000) qApp->processEvents(QEventLoop::AllEvents, 10);
            };
            if (goHere && backHere) {
                sq.setCurrent(0);
                sq.setPosition(-1);
                qApp->processEvents();
                settle([&] { return goHere->isEnabled(); });
                check(goHere->isEnabled(), "GO has a next step");
                goHere->click();
                check(sq.position() == 0, "GO plays it");
                settle([&] { return goHere->isEnabled(); });
                goHere->click();
                check(sq.position() == 1, "GO plays the next");
                settle([&] { return backHere->isEnabled(); });
                backHere->click();
                check(sq.position() == 0, "GO BACK");
                sq.stopAll();
            }
            // The list follows what plays
            {
                Sequencer::Sequence longOne;
                longOne.name = "Long";
                longOne.steps.resize(60);
                sq.setCurrent(sq.add(longOne));
                qApp->processEvents();
                auto *list = sequences->findChild<QTableWidget *>();
                sq.setPosition(50);
                qApp->processEvents();
                const QRect row = list->visualItemRect(list->item(50, 1));
                check(list->viewport()->rect().contains(row), "the step played scrolls into sight");
                sq.remove(sq.current());
                sq.setCurrent(0);
                qApp->processEvents();
            }
            auto *steps = sequences->findChild<QTableWidget *>();
            auto *tracking = sequences->findChild<QWidget *>("sequenceTracking");
            auto *add = sequences->findChild<QPushButton *>("sequenceNew");
            check(steps && tracking && add, "steps, properties, buttons");
            if (menu && add) {
                const int before = sq.count();
                add->click();
                qApp->processEvents();
                check(sq.count() == before + 1 && menu->count() == before + 1 && menu->currentIndex() == sq.current(), "+ makes a sequence the menu follows");
                menu->lineEdit()->setText("Renamed");
                emit menu->lineEdit()->editingFinished();
                check(sq.sequence(sq.current()).name == "Renamed", "typing in the menu renames it");
                sq.remove(sq.current());
                sq.setCurrent(0);
                qApp->processEvents();
            }
        }
        // When a step plays, in one column: its quantize, or its timecode on a sequence with a clock
        if (sequences) {
            auto *steps = sequences->findChild<QTableWidget *>();
            auto column = [&](const QString &title) {
                for (int c = 0; c < steps->columnCount(); ++c)
                    if (steps->horizontalHeaderItem(c)->text() == title) return c;
                return -1;
            };
            auto *header = steps->horizontalHeader();
            const int target = column("Target");
            if (target >= 0 && header->isVisible()) {
                const int oldWidth = header->sectionSize(target);
                const QPoint start(header->sectionViewportPosition(target) + oldWidth - 1, header->height() / 2);
                auto drag = [&](QEvent::Type type, QPoint position, Qt::MouseButton button, Qt::MouseButtons buttons) {
                    auto *view = header->viewport();
                    QMouseEvent event(type, QPointF(position), QPointF(view->mapToGlobal(position)), button, buttons, Qt::NoModifier);
                    qApp->sendEvent(view, &event);
                };
                drag(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
                drag(QEvent::MouseMove, start + QPoint(12, 0), Qt::NoButton, Qt::LeftButton);
                drag(QEvent::MouseButtonRelease, start + QPoint(12, 0), Qt::LeftButton, Qt::NoButton);
                check(header->sectionSize(target) > oldWidth, "dragging Target's right edge widens Target");
                check(header->length() <= steps->viewport()->width(), "resizing keeps all columns in view");
            } else {
                check(false, "the target header is visible");
            }
            check(column("Comment") < 0, "no comment column");
            const int quantize = column("Quantize"), timecode = column("Timecode");
            check(!steps->isColumnHidden(quantize) && steps->isColumnHidden(timecode), "without a clock: the quantize");
            auto clocked = sq.sequence(sq.current());
            clocked.clockParam = "playhead";
            sq.setSequence(sq.current(), clocked);
            sequences->refresh();
            check(steps->isColumnHidden(quantize) && !steps->isColumnHidden(timecode), "with a clock: the timecode, in its place");
            check(steps->horizontalHeader()->visualIndex(timecode) == steps->horizontalHeader()->visualIndex(quantize) - 1, "the two side by side");
            clocked.clockParam.clear();
            sq.setSequence(sq.current(), clocked);
            sequences->refresh();
        }
        // The library at its narrowest: every button of each bar inside it, no scroll bar under it
        window.resize(1600, 980);
        qApp->processEvents();
        auto *tabsBar = window.findChild<QTabBar *>("showWorkspaceTabs");
        auto *library = window.findChild<QWidget *>("libraryRail");
        auto *librarySplit = window.findChild<QSplitter *>("showLibrarySplit");
        check(tabsBar && library && librarySplit, "the library");
        if (tabsBar && library && librarySplit) {
            auto *pane = window.findChild<QScrollArea *>("showLibraryScroll");
            if (pane && librarySplit->orientation() == Qt::Horizontal) {
                librarySplit->setSizes({0, librarySplit->width()});
                qApp->processEvents();
                check(pane->width() == pane->minimumWidth(), "the library column can shrink to its minimum");
            }
            check(pane && !pane->horizontalScrollBar()->isVisible(), "no scroll bar under the library");
            for (int tab = 0; tab < tabsBar->count(); ++tab) {
                tabsBar->setCurrentIndex(tab);
                qApp->processEvents();
                check(tabsBar->tabRect(tab).right() <= tabsBar->parentWidget()->width(), "the tabs fit the workspace");
                for (auto *b : library->findChildren<QPushButton *>())
                    if (b->isVisible()) {
                        const QRect r(b->mapTo(library, QPoint(0, 0)), b->size());
                        if (!library->rect().contains(r))
                            qWarning() << "Library button outside layout" << tab << b->text() << r << library->rect();
                        check(library->rect().contains(r), "the bar fits the narrowest library");
                    }
                for (auto *list : library->findChildren<QTreeWidget *>())
                    if (list->isVisible()) check(!list->horizontalScrollBar()->isVisible(), "the list has no horizontal scroll bar");
            }
            tabsBar->setCurrentIndex(0);
        }
        // All the timelines folded on a line each, from the Timelines list; the same bar as the others
        auto *timelines = window.findChild<TimelineWindow *>();
        if (timelines) {
            auto *overview = timelines->listPanel()->findChild<QPushButton *>("timelinesOverview");
            auto *workspace = qobject_cast<QStackedWidget *>(timelines->workspace());
            auto *list = timelines->listPanel()->findChild<QTreeWidget *>("timelineList");
            check(overview && workspace && list, "the overview's button, in the list's bar");
            for (const char *name : {"timelineGroup", "timelineNew", "timelineDelete", "timelineDuplicate", "timelinePlay"})
                check(timelines->listPanel()->findChild<QPushButton *>(name) != nullptr, "the timelines' bar");
            if (overview && workspace && list) {
                overview->click();
                auto *activity = qobject_cast<TimelineActivity *>(workspace->currentWidget());
                check(activity != nullptr, "the button shows all the timelines");
                if (activity) {
                    activity->poll();
                    check(int(activity->rows().size()) == engine.animationCount(), "stopped ones too");
                }
                overview->click();
                check(workspace->currentWidget() == timelines->editor(), "and goes back to the editor");
                const int before = list->topLevelItemCount();
                timelines->listPanel()->findChild<QPushButton *>("timelineGroup")->click();
                qApp->processEvents();
                check(list->topLevelItemCount() == before + 1 && !engine.timelineTree().back().snapshot, "a group of timelines");
                timelines->listPanel()->findChild<QPushButton *>("timelineDelete")->click();
                qApp->processEvents();
                check(list->topLevelItemCount() == before && engine.animationCount() == 1, "− takes a selected group away, not a timeline");
            }
        }
    }

    qApp->processEvents();
    if (qEnvironmentVariableIsSet("NYXMAP_SHOW_CONTROL_SHOT")) panel.grab().save(qEnvironmentVariable("NYXMAP_SHOW_CONTROL_SHOT"));
    std::printf("show_control_ui: %d failures\n", failures);
    return failures;
}
