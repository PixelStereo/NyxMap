// The timing inspector: the lines of the step the list is on, edited like a user does (the mode, the bulk bar, the orphans), and
// the snapshot of the library with the steps that use it. NYXMAP_TEST_SHOTS=<dir> saves a picture of it.
#include "InspectorWidgets.h"
#include "SequencePanel.h"
#include "StepInspector.h"
#include <QApplication>
#include <QComboBox>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabBar>
#include <QTableWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoStack>
#include <algorithm>
#include <cmath>
#include <cstdio>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName("NyxMapStepInspectorUITest");
    int failures = 0;
    auto check = [&](bool ok, const char *reason) { if (!ok) { ++failures; std::printf("FAIL step_inspector_ui: %s\n", reason); } };

    Engine engine;
    engine.setFadesManual(true);
    const quint64 layer = engine.layerId(engine.addLayer(QStringLiteral("Facade")));
    engine.setParameter(layer, QStringLiteral("opacity"), 0.8);
    Engine::Snapshot storm;
    storm.name = QStringLiteral("Storm");
    storm.fade = 3;
    storm.layers = engine.captureLayers(true);
    for (int k = 0; k < storm.layers.size(); ++k) {
        QJsonObject l = storm.layers[k].toObject();
        l["timing"] = QJsonObject{{"opacity", 5.0}};
        l["delay"] = QJsonObject{{"opacity", 1.0}};
        storm.layers[k] = l;
    }
    const quint64 stormId = engine.snapshot(engine.addSnapshot(storm)).id;

    Sequencer::Sequence sequence;
    sequence.name = ss(QStringLiteral("Act II"));
    sequence.steps.resize(2);
    sequence.steps[0].snapshot = stormId;
    sequence.steps[1].snapshot = stormId;
    engine.sequencer().setCurrent(engine.sequencer().add(sequence));

    QUndoStack undo;
    SequenceWindow list(&engine, nullptr, &undo);
    StepInspector inspector(&engine, &list);
    list.show();
    inspector.resize(540, 560);
    inspector.show();
    auto *steps = list.findChild<QTableWidget *>("sequenceSteps");
    auto *lanes = inspector.findChild<QTreeWidget *>("stepInspectorLanes");
    auto current = [&](int step) { return engine.sequencer().sequence(engine.sequencer().current()).steps[size_t(step)]; };
    auto button = [&](const char *name) { return inspector.findChild<QPushButton *>(name); };
    auto valueItems = [&] {
        QList<QTreeWidgetItem *> out;
        if (!lanes) return out;
        for (int i = 0; i < lanes->topLevelItemCount(); ++i)
            for (int c = 0; c < lanes->topLevelItem(i)->childCount(); ++c) {
                QTreeWidgetItem *cat = lanes->topLevelItem(i)->child(c);
                for (int v = 0; v < cat->childCount(); ++v) out << cat->child(v);
            }
        return out;
    };

    check(steps && lanes, "the list and the lines exist");
    if (!steps || !lanes) return 1;
    steps->setCurrentCell(0, 1);
    QCoreApplication::processEvents();
    check(lanes->topLevelItemCount() >= 1 && !valueItems().isEmpty(), "the step's values are listed, layer by layer and category by category");

    // The opacity line: its own time stored in the snapshot (5 s after 1 s) shows as stored
    QTreeWidgetItem *opacity = nullptr;
    for (QTreeWidgetItem *it : valueItems())
        if (it->data(0, Qt::UserRole + 2).toString().endsWith("/opacity")) opacity = it;
    check(opacity != nullptr, "the opacity line");
    if (opacity) {
        check(std::abs(opacity->data(0, Qt::UserRole + 5).toDouble() - 5) < 1e-6 && std::abs(opacity->data(0, Qt::UserRole + 6).toDouble() - 1) < 1e-6,
              "its stored delay and time");
    }

    // The mode, from the step's card: Scale starts from the snapshot's whole length (6 s: 1 s + 5 s)
    auto *mode = inspector.findChild<SegmentedControl *>("stepTimingModes");
    QToolButton *scale = nullptr;
    if (mode) for (auto *b : mode->findChildren<QToolButton *>()) if (b->text() == "Scale") scale = b;
    check(scale != nullptr, "the mode buttons");
    if (scale) {
        scale->click();
        QCoreApplication::processEvents();
        check(current(0).fade.mode == StepFade::Mode::Scale && std::abs(current(0).fade.seconds - 6) < 1e-6, "Scale: the step's time starts from the whole length");
        check(current(1).fade.isDefault(), "the other step with the same snapshot is left alone");
    }

    // A value selected and cut from the bulk bar
    valueItems().first()->setSelected(true);
    QCoreApplication::processEvents();
    auto *cut = button("stepBulkCut");
    check(cut && !cut->isHidden(), "the bulk bar appears with a selection");
    if (cut) {
        cut->click();
        QCoreApplication::processEvents();
        bool cutRule = false;
        for (const auto &[key, rule] : current(0).fade.rules) cutRule = cutRule || rule.time == 0;
        check(cutRule, "Cut: a rule with no time, on the selected line");
    }
    // Several lines: their delays fanned
    steps->setCurrentCell(1, 1);
    QCoreApplication::processEvents();
    const auto items = valueItems();
    check(items.size() >= 3, "enough lines to fan");
    if (items.size() >= 3) {
        for (int i = 0; i < 3; ++i) items[i]->setSelected(true);
        QCoreApplication::processEvents();
        if (auto *fan = button("stepBulkFan")) fan->click();
        QCoreApplication::processEvents();
        std::vector<double> delays;
        for (const auto &[key, rule] : current(1).fade.rules) delays.push_back(rule.delay);
        std::sort(delays.begin(), delays.end());
        check(delays.size() == 3 && delays.front() == 0 && std::abs(delays.back() - 1.5) < 1e-6, "Fan: the delays spread from 0 to 1.5 s");
    }
    // A value that does not fade is a moment: its anchor is chosen from the bulk bar
    {
        steps->setCurrentCell(1, 1);
        QCoreApplication::processEvents();
        if (lanes) lanes->clearSelection();
        QTreeWidgetItem *moment = nullptr;
        for (QTreeWidgetItem *it : valueItems()) if (it->data(0, Qt::UserRole + 18).toBool()) moment = it; // RMoment
        check(moment != nullptr, "a switch is listed as a moment");
        if (moment) {
            moment->parent()->setExpanded(true);
            moment->setSelected(true);
            QCoreApplication::processEvents();
            auto *end = button("stepBulkAnchor2");
            check(end && !end->isHidden(), "the anchors are offered for a selected moment");
            if (end) {
                end->click();
                QCoreApplication::processEvents();
                bool atEnd = false;
                for (const auto &[key, rule] : current(1).fade.rules) atEnd = atEnd || rule.anchor == 2;
                check(atEnd, "a moment at the end of the step's fade");
            }
        }
    }
    // Reset on the step
    if (auto *reset = button("stepInspectorReset")) {
        reset->click();
        QCoreApplication::processEvents();
        check(current(1).fade.isDefault(), "Reset: the content's own timing again");
    }
    // A rule that matches nothing: told, and cleaned up
    {
        Sequencer::Sequence s = engine.sequencer().sequence(engine.sequencer().current());
        s.steps[1].fade.rules["layer:99999/opacity"].time = 1;
        engine.sequencer().setSequence(engine.sequencer().current(), s);
        list.refresh();
        QCoreApplication::processEvents();
        auto *clean = button("stepCleanUp");
        check(clean && !clean->isHidden(), "a rule that matches nothing is told");
        if (clean) {
            clean->click();
            QCoreApplication::processEvents();
            check(current(1).fade.rules.empty(), "Clean up removes it");
        }
    }
    // Several steps selected: their mode is set together, their lines are left (they differ from one content to another)
    {
        steps->clearSelection();
        steps->selectRow(0);
        steps->selectionModel()->select(steps->model()->index(1, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
        QCoreApplication::processEvents();
        auto *note = inspector.findChild<QLabel *>("stepInspectorMultiNote");
        check(note && !note->isHidden() && lanes->isHidden(), "several steps: their lines give way to a note");
        auto *seg = inspector.findChild<SegmentedControl *>("stepTimingModes");
        QToolButton *uniform = nullptr;
        if (seg) for (auto *b : seg->findChildren<QToolButton *>()) if (b->text() == "Uniform") uniform = b;
        check(uniform != nullptr, "the mode buttons stay");
        if (uniform) {
            uniform->click();
            QCoreApplication::processEvents();
            check(current(0).fade.mode == StepFade::Mode::Uniform && current(1).fade.mode == StepFade::Mode::Uniform, "the mode is set on each selected step");
            check(current(0).fade.seconds >= 0 && current(1).fade.seconds >= 0, "each starts from its own content's time");
        }
        if (auto *reset = button("stepInspectorReset")) {
            reset->click();
            QCoreApplication::processEvents();
            check(current(0).fade.isDefault() && current(1).fade.isDefault(), "Reset clears each selected step");
        }
        steps->clearSelection();
        steps->selectRow(0);
        QCoreApplication::processEvents();
        check(!lanes->isHidden(), "one step again: its lines");
    }
    // A timing profile: chosen from the step's card, a step says only what it changes; Custom copies it into the step
    {
        steps->clearSelection();
        steps->selectRow(0);
        QCoreApplication::processEvents();
        StepFade hit;
        hit.seconds = 0.5;
        hit.mode = StepFade::Mode::Uniform;
        const quint64 hitId = engine.sequencer().addProfile(ss(QStringLiteral("Hit")), hit);
        list.refresh();
        QCoreApplication::processEvents();
        auto *box = inspector.findChild<QComboBox *>("stepInspectorProfile");
        check(box && box->findText("Hit") >= 0, "the profile is offered in the step's card");
        if (box && box->findText("Hit") >= 0) {
            const int at = box->findText("Hit");
            box->setCurrentIndex(at);
            emit box->activated(at);
            QCoreApplication::processEvents();
            check(current(0).fade.profile == hitId && current(0).fade.seconds < 0 && current(0).fade.mode == StepFade::Mode::Follow,
                  "the step uses it, and says nothing of its own");
            const StepFade played = engine.sequencer().resolvedFade(current(0));
            check(played.mode == StepFade::Mode::Uniform && std::abs(played.seconds - 0.5) < 1e-9, "it plays the profile's timing");
            check(std::abs(engine.sequencer().stepDuration(current(0)) - 0.5) < 1e-6, "and lasts as the profile says");
            // Follow chosen over the profile's Uniform: the step's own
            auto *seg = inspector.findChild<SegmentedControl *>("stepTimingModes");
            QToolButton *follow = nullptr;
            if (seg) for (auto *b : seg->findChildren<QToolButton *>()) if (b->text() == "Follow") follow = b;
            if (follow) {
                follow->click();
                QCoreApplication::processEvents();
                check(current(0).fade.modeSet && engine.sequencer().resolvedFade(current(0)).mode == StepFade::Mode::Follow
                          && std::abs(engine.sequencer().resolvedFade(current(0)).seconds - 0.5) < 1e-9, "Follow over a profile's Uniform: its own mode, the profile's time");
            }
            // Custom: its timing becomes the step's own
            box->setCurrentIndex(0);
            emit box->activated(0);
            QCoreApplication::processEvents();
            check(current(0).fade.profile == 0 && std::abs(current(0).fade.seconds - 0.5) < 1e-9, "Custom: the profile's time is copied into the step");
        }
        // The profile's editor: its categories for every layer
        inspector.showProfile(hitId);
        QCoreApplication::processEvents();
        check(lanes->topLevelItemCount() == 1 && lanes->topLevelItem(0)->childCount() >= 5, "the profile's lines: a category each, for every layer");
        lanes->topLevelItem(0)->child(0)->setSelected(true);
        QCoreApplication::processEvents();
        if (auto *cutProfile = button("stepBulkCut")) {
            cutProfile->click();
            QCoreApplication::processEvents();
            const auto saved = engine.sequencer().profiles();
            check(saved.size() == 1 && saved[0].fade.rules.count("*/cat:source") && saved[0].fade.rules.at("*/cat:source").time == 0,
                  "a rule for a category of every layer, saved in the profile");
        }
        undo.undo();
        check(engine.sequencer().profiles()[0].fade.rules.empty(), "undo restores the profile");
        undo.redo();
        // Saved with the project
        const QJsonObject project = engine.projectToJson(QString(), {});
        const auto profiles = project.value("sequences").toObject().value("profiles").toArray();
        check(profiles.size() == 1 && profiles.at(0).toObject().value("id").toString() == QString::number(hitId),
              "the sequence document contains the edited profile");
        if (auto *rename = button("stepInspectorProfileDelete")) {
            rename->click();
            QCoreApplication::processEvents();
            check(engine.sequencer().profiles().empty(), "Delete removes it");
        }
    }
    // The snapshot in the library: the steps that use it
    inspector.showContent(false, stormId);
    QCoreApplication::processEvents();
    // A row of the library opens on its values; the steps that use it are in its timing
    if (auto *tabBar = inspector.findChild<QTabBar *>("stepInspectorTabs")) {
        check(tabBar->currentIndex() == 1, "a row of the library opens on its values");
        tabBar->setCurrentIndex(0);
        QCoreApplication::processEvents();
    }
    auto *usage = inspector.findChild<QListWidget *>("stepUsage");
    check(usage && usage->count() == 2 && !usage->isHidden(), "the library item lists the two steps that use it");
    check(lanes->topLevelItemCount() >= 1, "and its stored timing");

    // From a step to the values of what it recalls
    {
        inspector.showStep();
        steps->setCurrentCell(0, 1);
        QCoreApplication::processEvents();
        bool asked = false, askedPreset = true;
        quint64 askedId = 0;
        auto link = QObject::connect(&inspector, &StepInspector::contentRequested, &inspector, [&](bool preset, quint64 id) {
            asked = true;
            askedPreset = preset;
            askedId = id;
        });
        auto *edit = button("stepUsedIn");
        check(edit && edit->isVisibleTo(&inspector), "a step says what it recalls, one click from it");
        if (edit) edit->click();
        check(asked && !askedPreset && askedId == current(0).snapshot, "and names the snapshot it recalls");
        auto *band = inspector.findChild<QLabel *>("stepBandKind");
        check(band && band->text().startsWith("SNAPSHOT"), "chosen, the library's snapshot has its own band");
        inspector.showStep();
        QObject::disconnect(link);
    }

    // A step's content: what it differs by from the show, from the step before, or from another; and its edition
    {
        inspector.showStep();
        steps->setCurrentCell(1, 1);
        QCoreApplication::processEvents();
        auto *band = inspector.findChild<QLabel *>("stepBandKind");
        check(band && band->text().startsWith("STEP "), "a step has the band of a step");
        auto *tabBar = inspector.findChild<QTabBar *>("stepInspectorTabs");
        check(tabBar && tabBar->isTabVisible(1) && tabBar->tabText(1) == "Content", "a step has a Content tab");
        check(list.currentStep().prevSnapshot == current(0).snapshot && list.currentStep().prevSnapshot != 0, "a step knows the one before it");
        auto *vsText = inspector.findChild<QLabel *>("stepVsText");
        check(vsText && vsText->isVisibleTo(&inspector) && vsText->text().contains("Identical"), "the bar says the step is the show's, whatever the tab");
        // The show moves: the bar counts what differs
        engine.setParameter(layer, QStringLiteral("opacity"), 0.3);
        inspector.refresh();
        check(vsText && vsText->text().contains("differ"), "a value of the show moved: the bar counts it");
        engine.setParameter(layer, QStringLiteral("opacity"), 0.8);
        inspector.refresh();
        if (tabBar) tabBar->setCurrentIndex(1);
        QCoreApplication::processEvents();
        auto *pages = inspector.findChild<QStackedWidget *>("stepContentPages");
        auto *compare = inspector.findChild<SegmentedControl *>("stepCompare");
        auto *tree = inspector.findChild<QTreeWidget *>("stepContentCompare");
        check(pages && compare && compare->isVisibleTo(&inspector) && tree, "the Content tab compares with the show, the step before or another");
        if (pages && compare && tree) {
            check(pages->currentIndex() == 0 && compare->currentIndex() == 0, "it opens on the comparison with the live show");
            auto *only = inspector.findChild<QPushButton *>("stepDiffOnly");
            check(only && only->isChecked(), "only the differences are listed");
            if (only) only->click();
            QCoreApplication::processEvents();
            check(tree->topLevelItemCount() >= 1, "all the values listed when asked");
            if (only) only->click();
            compare->setCurrentIndex(1);
            emit compare->activated(1);
            QCoreApplication::processEvents();
            check(vsText && !vsText->text().isEmpty(), "compared with the step before");
            steps->setCurrentCell(0, 1);
            QCoreApplication::processEvents();
            check(vsText && vsText->text().contains("Nothing before"), "the first step has nothing before it");
            compare->setCurrentIndex(0);
            emit compare->activated(0);
            QCoreApplication::processEvents();
            bool asked = false;
            auto link = QObject::connect(&inspector, &StepInspector::contentEditRequested, &inspector, [&](bool, quint64 id) { asked = id == current(0).snapshot; });
            auto *toggle = inspector.findChild<QPushButton *>("stepEditToggle");
            check(toggle != nullptr, "an Edit button");
            if (toggle) toggle->click();
            QCoreApplication::processEvents();
            auto *banner = inspector.findChild<QFrame *>("stepEditBanner");
            check(pages->currentIndex() == 1 && asked, "Edit shows the sheet of the step's content, the inspector staying on the step");
            check(banner && banner->isVisibleTo(&inspector), "and says that the snapshot itself is being edited");
            auto *note = inspector.findChild<QLabel *>("stepEditNote");
            check(note && note->text().contains("Shared"), "shared with another step: it says so");
            QObject::disconnect(link);
            if (auto *done = inspector.findChild<QPushButton *>("stepEditDone")) done->click();
            QCoreApplication::processEvents();
            check(pages->currentIndex() == 0, "Done is back to the comparison");
        }
        if (tabBar) tabBar->setCurrentIndex(0);
        QCoreApplication::processEvents();
    }

    // A step that shares its snapshot with another: a copy of its own
    {
        inspector.showStep();
        steps->setCurrentCell(0, 1);
        QCoreApplication::processEvents();
        auto *copy = button("stepCopyHere");
        check(copy && copy->isVisibleTo(&inspector), "a step that shares its snapshot offers a copy for itself");
        const int before = engine.snapshotCount();
        const quint64 shared = current(0).snapshot;
        if (copy) copy->click();
        QCoreApplication::processEvents();
        check(engine.snapshotCount() == before + 1, "the copy is in the library");
        check(current(0).snapshot != shared && current(0).snapshot != 0 && current(1).snapshot == shared,
              "this step recalls the copy, the other keeps the original");
        const int at = engine.indexOfSnapshot(current(0).snapshot);
        check(at >= 0 && engine.snapshot(at).name != engine.snapshot(engine.indexOfSnapshot(shared)).name, "the copy has a name of its own");
        check(!button("stepCopyHere")->isVisibleTo(&inspector), "no longer shared: no copy to offer");
        undo.undo();
        QCoreApplication::processEvents();
        check(engine.snapshotCount() == before && current(0).snapshot == shared, "one undo step brings the original back");
        undo.redo();
        QCoreApplication::processEvents();
        check(engine.snapshotCount() == before + 1 && current(0).snapshot != shared, "and redo the copy");
        undo.undo(); // as it was for what follows
        QCoreApplication::processEvents();
    }

    if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty()) {
        inspector.showStep();
        steps->setCurrentCell(0, 1);
        QCoreApplication::processEvents();
        for (QTreeWidgetItem *it : valueItems()) it->parent()->setExpanded(true);
        QCoreApplication::processEvents();
        inspector.grab().save(QString::fromLocal8Bit(shots) + "/step_inspector.png");
        StepFade slow;
        slow.seconds = 12;
        slow.mode = StepFade::Mode::Scale;
        slow.curve = 3;
        slow.rules["*/cat:color"].delay = 1;
        slow.rules["*/cat:color"].time = 6;
        slow.rules["*/cat:spatial"].time = 0;
        const quint64 slowId = engine.sequencer().addProfile(ss(QStringLiteral("Slow build")), slow);
        Sequencer::Sequence s = engine.sequencer().sequence(engine.sequencer().current());
        s.steps[0].fade.profile = slowId;
        s.steps[0].fade.seconds = -1;
        s.steps[0].fade.mode = StepFade::Mode::Follow;
        s.steps[0].fade.modeSet = false;
        s.steps[0].fade.curve = -1;
        s.steps[0].fade.rules.clear();
        engine.sequencer().setSequence(engine.sequencer().current(), s);
        list.refresh();
        QCoreApplication::processEvents();
        for (QTreeWidgetItem *it : valueItems()) it->parent()->setExpanded(false);
        inspector.grab().save(QString::fromLocal8Bit(shots) + "/step_profile.png");
        inspector.showProfile(slowId);
        QCoreApplication::processEvents();
        inspector.grab().save(QString::fromLocal8Bit(shots) + "/profile_editor.png");
    }
    return failures ? 1 : 0;
}
