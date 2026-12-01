// A step's timing on the snapshot or preset it recalls (StepFade): Follow as before, Scale stretching the stored times and
// delays together, Uniform one time for every value. A cut stays a cut; a specific time is never removed (a group's would
// take over). Deterministic: the fades move by hand.
#include "Engine.h"
#include <QJsonArray>
#include <QJsonObject>
#include <cmath>
#include <cstdio>

int runStepFadeTests(Engine &e)
{
    int failures = 0;
    auto check = [&](bool ok, const char *message) {
        if (!ok) { std::printf("FAIL step_fade: %s\n", message); ++failures; }
    };
    auto near = [](double a, double b) { return std::abs(a - b) < 0.015; };
    auto fadeOf = [](double seconds, StepFade::Mode mode) { StepFade f; f.seconds = seconds; f.mode = mode; return f; };

    // ---- The timing alone (Engine::applyStepFade, snapshotLength)
    Engine::Snapshot m;
    m.fade = 3;
    m.layers.append(QJsonObject{{"id", "1"},
                                {"timing", QJsonObject{{"a", 5.0}, {"b", 0.0}, {"grp", 0.0}, {"grp/x", 2.0}}},
                                {"delay", QJsonObject{{"c", 2.0}}}});
    m.layers.append(QJsonObject{{"id", "2"}, {"viewport", true}, {"timing", QJsonObject{{"a", 50.0}}}}); // not timed
    m.composition = QJsonObject{{"timing", QJsonObject{{"level", 4.0}}}};
    check(near(Engine::snapshotLength(m), 5), "stored length: the longest of fade, own times and delays");

    Engine::Snapshot follow = m;
    Engine::applyStepFade(follow, fadeOf(4, StepFade::Mode::Follow));
    check(near(follow.fade, 4) && follow.layers[0].toObject()["timing"].toObject() == m.layers[0].toObject()["timing"].toObject(),
          "Follow: the step's fade, the own times kept");
    check(near(Engine::snapshotLength(follow), 6), "Follow: a delayed value that follows the fade ends later");

    Engine::Snapshot scaled = m;
    Engine::applyStepFade(scaled, fadeOf(10, StepFade::Mode::Scale));
    const QJsonObject st = scaled.layers[0].toObject()["timing"].toObject();
    check(near(scaled.fade, 6) && near(st["a"].toDouble(), 10) && near(st["grp/x"].toDouble(), 4), "Scale: fade and own times stretched");
    check(st["b"].toDouble() == 0 && st["grp"].toDouble() == 0, "Scale: cuts stay cuts");
    check(near(scaled.layers[0].toObject()["delay"].toObject()["c"].toDouble(), 4), "Scale: delays stretched");
    check(near(scaled.layers[1].toObject()["timing"].toObject()["a"].toDouble(), 50), "Scale: a viewport is not timed");
    check(near(Engine::snapshotLength(scaled), 10), "Scale: the longest ends at the step's time");

    Engine::Snapshot uniform = m;
    Engine::applyStepFade(uniform, fadeOf(2, StepFade::Mode::Uniform));
    const QJsonObject ut = uniform.layers[0].toObject()["timing"].toObject();
    check(near(uniform.fade, 2) && near(ut["a"].toDouble(), 2) && near(ut["grp/x"].toDouble(), 2), "Uniform: one time for every value");
    check(ut["b"].toDouble() == 0 && ut.contains("grp/x"), "Uniform: cuts kept, a specific time not removed (its group is a cut)");
    check(uniform.layers[0].toObject()["delay"].toObject()["c"].toDouble() == 0, "Uniform: no delay");
    check(near(uniform.composition["timing"].toObject()["level"].toDouble(), 2), "Uniform: the composition too");
    check(near(Engine::snapshotLength(uniform), 2), "Uniform: every value ends at the step's time");

    Engine::Snapshot unset = m;
    Engine::applyStepFade(unset, fadeOf(-1, StepFade::Mode::Scale));
    check(near(unset.fade, 3) && unset.layers == m.layers, "no seconds: the snapshot as it is");

    Engine::Preset p;
    p.fade = 1;
    Engine::PresetValue follows, cut, own;
    follows.time = -1, follows.delay = 0.5;
    cut.time = 0;
    own.time = 4, own.delay = 1;
    p.values = {follows, cut, own};
    check(near(Engine::presetLength(p), 5), "preset: stored length");
    Engine::Preset ps = p;
    Engine::applyStepFade(ps, fadeOf(10, StepFade::Mode::Scale));
    check(near(ps.fade, 2) && ps.values[0].time < 0 && near(ps.values[0].delay, 1) && ps.values[1].time == 0
              && near(ps.values[2].time, 8) && near(ps.values[2].delay, 2) && near(Engine::presetLength(ps), 10),
          "preset Scale: fade, own times and delays stretched, cut kept");
    Engine::Preset pu = p;
    Engine::applyStepFade(pu, fadeOf(3, StepFade::Mode::Uniform));
    check(near(pu.fade, 3) && pu.values[1].time == 0 && near(pu.values[2].time, 3) && pu.values[2].delay == 0
              && near(Engine::presetLength(pu), 3), "preset Uniform");

    // ---- A sequence plays it: the recall, the duration and the follow
    e.newProject();
    e.setFadesManual(true);
    const int index = e.addLayer(QStringLiteral("Scaled"));
    const quint64 id = e.layerId(index);
    auto opacity = [&] { return e.parameterValue(id, QStringLiteral("opacity")).toDouble(); };
    e.setParameter(id, QStringLiteral("opacity"), 1.0);
    Engine::Snapshot snap;
    snap.fade = 1;
    snap.layers = e.captureLayers(true);
    for (int k = 0; k < snap.layers.size(); ++k) {
        QJsonObject layer = snap.layers[k].toObject();
        if (layer.value("id").toString().toULongLong() != id) continue;
        layer["timing"] = QJsonObject{{"opacity", 2.0}}; // its own time: the snapshot lasts 2 s
        snap.layers[k] = layer;
    }
    const quint64 snapId = e.snapshot(e.addSnapshot(snap)).id;
    check(near(e.snapshotDuration(snapId), 2), "the snapshot as stored: 2 s");
    check(near(e.snapshotDuration(snapId, 0.5), 2), "an old step's fade (Follow): an own time is kept, as before");

    auto &seq = e.sequencer();
    Sequencer::Step scaledStep;
    scaledStep.snapshot = snapId;
    scaledStep.setFade(fadeOf(4, StepFade::Mode::Scale));
    scaledStep.next = Sequencer::StepContinue::AutoFollow;
    check(near(seq.stepDuration(scaledStep), 4), "Scale: the step lasts its time");
    const Sequencer::Step read = Sequencer::stepFromJson(Sequencer::stepToJson(scaledStep));
    check(read.fade() == scaledStep.fade(), "the step's timing saved and read");
    Sequencer::Step after;
    after.snapshot = snapId;
    Sequencer::Sequence sequence;
    sequence.steps = {scaledStep, after};
    seq.setCurrent(seq.add(sequence));
    e.setParameter(id, QStringLiteral("opacity"), 0.2);
    seq.go();
    e.advanceFades(2);
    check(near(opacity(), 0.6), "Scale: halfway at 2 s of 4 (the stored 2 s, stretched)");
    seq.advance(3.9);
    check(seq.position() == 0, "the follow waits for the scaled duration");
    e.advanceFades(2);
    check(near(opacity(), 1.0), "Scale: there at 4 s");
    seq.advance(0.11);
    check(seq.position() == 1, "and then follows");

    e.setFadesManual(false);
    e.newProject();
    std::printf("%s step_fade: Follow, Scale, Uniform\n", failures ? "FAIL" : "ok  ");
    return failures;
}
