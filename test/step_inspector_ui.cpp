// The timing inspector: the lines of the step the list is on, edited like a user does (the mode, the bulk bar, the orphans), and
// the snapshot of the library with the steps that use it. NYXMAP_TEST_SHOTS=<dir> saves a picture of it.
#include "InspectorWidgets.h"
#include "SequencePanel.h"
#include "StepInspector.h"
#include <QApplication>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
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
    sequence.name = QStringLiteral("Act II");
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
    auto *mode = inspector.findChild<SegmentedControl *>();
    QToolButton *scale = nullptr;
    if (mode) for (auto *b : mode->findChildren<QToolButton *>()) if (b->text() == "Scale") scale = b;
    check(scale != nullptr, "the mode buttons");
    if (scale) {
        scale->click();
        QCoreApplication::processEvents();
        check(current(0).fadeMode == StepFade::Mode::Scale && std::abs(current(0).fadeOverride - 6) < 1e-6, "Scale: the step's time starts from the whole length");
        check(current(1).fade().isDefault(), "the other step with the same snapshot is left alone");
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
        for (const auto &[key, rule] : current(0).fadeRules) cutRule = cutRule || rule.time == 0;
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
        for (const auto &[key, rule] : current(1).fadeRules) delays.push_back(rule.delay);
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
                for (const auto &[key, rule] : current(1).fadeRules) atEnd = atEnd || rule.anchor == 2;
                check(atEnd, "a moment at the end of the step's fade");
            }
        }
    }
    // Reset on the step
    if (auto *reset = button("stepInspectorReset")) {
        reset->click();
        QCoreApplication::processEvents();
        check(current(1).fade().isDefault(), "Reset: the content's own timing again");
    }
    // A rule that matches nothing: told, and cleaned up
    {
        Sequencer::Sequence s = engine.sequencer().sequence(engine.sequencer().current());
        s.steps[1].fadeRules["layer:99999/opacity"].time = 1;
        engine.sequencer().setSequence(engine.sequencer().current(), s);
        list.refresh();
        QCoreApplication::processEvents();
        auto *clean = button("stepCleanUp");
        check(clean && !clean->isHidden(), "a rule that matches nothing is told");
        if (clean) {
            clean->click();
            QCoreApplication::processEvents();
            check(current(1).fadeRules.empty(), "Clean up removes it");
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
        auto *seg = inspector.findChild<SegmentedControl *>();
        QToolButton *uniform = nullptr;
        if (seg) for (auto *b : seg->findChildren<QToolButton *>()) if (b->text() == "Uniform") uniform = b;
        check(uniform != nullptr, "the mode buttons stay");
        if (uniform) {
            uniform->click();
            QCoreApplication::processEvents();
            check(current(0).fadeMode == StepFade::Mode::Uniform && current(1).fadeMode == StepFade::Mode::Uniform, "the mode is set on each selected step");
            check(current(0).fadeOverride >= 0 && current(1).fadeOverride >= 0, "each starts from its own content's time");
        }
        if (auto *reset = button("stepInspectorReset")) {
            reset->click();
            QCoreApplication::processEvents();
            check(current(0).fade().isDefault() && current(1).fade().isDefault(), "Reset clears each selected step");
        }
        steps->clearSelection();
        steps->selectRow(0);
        QCoreApplication::processEvents();
        check(!lanes->isHidden(), "one step again: its lines");
    }
    // The snapshot in the library: the steps that use it
    inspector.showContent(false, stormId);
    QCoreApplication::processEvents();
    auto *usage = inspector.findChild<QListWidget *>("stepUsage");
    check(usage && usage->count() == 2 && !usage->isHidden(), "the library item lists the two steps that use it");
    check(lanes->topLevelItemCount() >= 1, "and its stored timing");

    if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty()) {
        inspector.showStep();
        steps->setCurrentCell(0, 1);
        QCoreApplication::processEvents();
        for (QTreeWidgetItem *it : valueItems()) it->parent()->setExpanded(true);
        QCoreApplication::processEvents();
        inspector.grab().save(QString::fromLocal8Bit(shots) + "/step_inspector.png");
    }
    return failures ? 1 : 0;
}
