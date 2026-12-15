// A step's timing on the snapshot or preset it recalls (StepFade): Follow as before, Scale stretching the stored times and
// delays together, Uniform one time for every value. A cut stays a cut; a specific time is never removed (a group's would
// take over). Deterministic: the fades move by hand.
#include "Engine.h"
#include <QJsonArray>
#include <QJsonObject>
#include <cmath>
#include <cstdio>
#include <pxs/Convert.h>

// A step as the sequencer's document writes it, and back
static QJsonObject stepToJsonObject(const Sequencer::Step &step)
{
    return pxs::convert::jsonObjectFromText(pxs::core::sequence::toJson(step));
}
static Sequencer::Step stepFromJsonObject(const QJsonObject &o)
{
    return pxs::core::sequence::stepFromJson(pxs::convert::toJsonText(o)).value_or(Sequencer::Step());
}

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

    // ---- What a step says of some values (StepFade::rules): the nearest to the value wins
    Engine::Snapshot content;
    content.fade = 2;
    content.layers.append(QJsonObject{{"id", "7"},
                                      {"params", QJsonObject{{"opacity", 1.0}, {"position/x", 0.1}, {"position/y", 0.2}, {"tint/r", 0.5},
                                                             {"tint/g", 0.5}, {"tint/b", 0.5}, {"text/content", "hi"}}},
                                      {"timing", QJsonObject{{"position/x", 3.0}}}});
    content.composition = QJsonObject{{"opacity", 0.5}, {"volume", 0.7}};
    StepFade ruled;
    ruled.rules["*/cat:color"].time = 6;                // every layer's colour: 6 s
    ruled.rules["layer:7/cat:color"].delay = 1;         // this layer's colour: from 1 s
    ruled.rules["layer:7/tint/g"].time = 0;             // its green: a cut, over the category's time
    ruled.rules["layer:7/position"].time = 4;           // x and y, over the 3 s stored for x
    ruled.rules["composition/opacity"].curve = 1;       // ease in
    Engine::Snapshot copy = content;
    Engine::applyStepFade(copy, ruled);
    const QJsonObject lt = copy.layers[0].toObject()["timing"].toObject(), ld = copy.layers[0].toObject()["delay"].toObject();
    check(near(lt["tint/r"].toDouble(), 6) && near(lt["tint/b"].toDouble(), 6), "a category of every layer: its values' time");
    check(lt["tint/g"].toDouble() == 0, "a value's own rule wins over its category's (a cut)");
    check(near(ld["tint/r"].toDouble(), 1) && near(ld["tint/g"].toDouble(), 1), "a category of one layer: its delay");
    check(near(lt["position/x"].toDouble(), 4) && near(lt["position/y"].toDouble(), 4), "a group's rule reaches each value, over a time stored for one");
    check(!lt.contains("opacity") && !lt.contains("text/content"), "what has no rule keeps the fade; a text is not timed");
    check(copy.composition["easing"].toObject()["opacity"].toString() == "ease_in", "a curve of the composition's value");
    check(near(Engine::snapshotLength(copy), 7), "the length counts the rules: the colour starts at 1 s and takes 6 s");

    StepFade modeAndRule;
    modeAndRule.seconds = 2;
    modeAndRule.mode = StepFade::Mode::Uniform;
    modeAndRule.rules["layer:7/opacity"].time = 5;
    Engine::Snapshot both = content;
    Engine::applyStepFade(both, modeAndRule);
    check(near(both.layers[0].toObject()["timing"].toObject()["opacity"].toDouble(), 5)
              && near(both.layers[0].toObject()["timing"].toObject()["position/x"].toDouble(), 2),
          "the mode first, then the rules over it");

    StepFade curve;
    curve.curve = 2;
    Engine::Snapshot curved = content;
    Engine::applyStepFade(curved, curve);
    check(curved.layers[0].toObject()["easing"].toObject()["opacity"].toString() == "ease_out", "the step's curve for every value");

    // The lines: what plays, where each number comes from, the rules that no longer match
    const Engine::StepTimingReport report = e.stepTiming(content, ruled);
    auto find = [&](const char *key) -> const Engine::StepTimingRow * {
        for (const auto &r : report.rows) if (r.key == key) return &r;
        return nullptr;
    };
    const auto *position = find("layer:7/position");
    check(position && position->paths.size() == 2 && near(position->time, 4) && position->timeSource == Engine::TimingSource::Value && position->hasRule,
          "the lines: x and y share a row, from their own rule");
    const auto *green = find("layer:7/tint/g"), *red = find("layer:7/tint/r");
    check(green && red && near(green->time, 0) && near(red->time, 6) && red->timeSource == Engine::TimingSource::AllLayers
              && red->delaySource == Engine::TimingSource::LayerCategory && green->hasRule && !red->hasRule,
          "a group a rule splits is shown value by value; each number says where it comes from");
    const auto *plain = find("layer:7/opacity");
    check(plain && plain->follow && plain->timeSource == Engine::TimingSource::Stored && near(plain->time, 2), "a value with no rule follows the fade, as stored");
    const auto *comp = find("composition/opacity");
    check(comp && comp->curve == 1 && comp->curveSource == Engine::TimingSource::Value && comp->category == "values", "the composition's value");
    check(near(report.length, 7) && near(report.fade, 2), "the report's length is what plays");
    StepFade lost = ruled;
    lost.rules["layer:99/opacity"].time = 1;   // no such layer
    lost.rules["layer:7/cat:masks"].time = 1;  // no mask value
    lost.rules["layer:7/cat:color"].time = 2;  // still there
    const auto orphans = e.stepTiming(content, lost).orphans;
    check(orphans.size() == 2 && orphans.contains("layer:99/opacity") && orphans.contains("layer:7/cat:masks"),
          "the rules that match nothing in the content are told");
    check(e.stepTiming(content, ruled).orphans.isEmpty(), "and none for rules that match");

    // Moments: what does not fade is set at its delay, from the start, the middle or the end of the step's fade
    Engine::Snapshot withSwitches = content;
    {
        QJsonObject l = withSwitches.layers[0].toObject();
        QJsonObject params = l["params"].toObject();
        params["blend_mode"] = "screen";
        params["color/enable"] = true;
        l["params"] = params;
        withSwitches.layers[0] = l;
    }
    StepFade moments;
    moments.rules["layer:7/blend_mode"].anchor = 2;     // the end of the fade, then half a second
    moments.rules["layer:7/blend_mode"].offset = 0.5;
    moments.rules["layer:7/cat:color"].anchor = 1;      // its middle
    Engine::Snapshot moved = withSwitches;
    Engine::applyStepFade(moved, moments);
    const QJsonObject md = moved.layers[0].toObject()["delay"].toObject(), mt = moved.layers[0].toObject()["timing"].toObject();
    check(near(md["blend_mode"].toDouble(), 3.5), "a moment at the end of the fade (3 s) plus its offset");
    check(near(md["color/enable"].toDouble(), 1.5), "a moment at the middle of the fade, by its category");
    check(mt["blend_mode"].toDouble() == 0 && !md.contains("text/content"), "a moment takes no time; what has no rule is left as it was");
    check(near(Engine::snapshotLength(moved), 3.5), "the step ends at its last moment, not a fade later");
    const Engine::StepTimingReport momentReport = e.stepTiming(withSwitches, moments);
    const Engine::StepTimingRow *blend = nullptr;
    for (const auto &r : momentReport.rows) if (r.key == "layer:7/blend_mode") blend = &r;
    check(blend && blend->moment && blend->anchor == 2 && near(blend->offset, 0.5) && near(blend->delay, 3.5)
              && blend->delaySource == Engine::TimingSource::Value && blend->hasRule, "the lines: a moment, where it falls and from which rule");
    check(momentReport.orphans.isEmpty() && near(momentReport.length, 3.5), "moments are not orphans; the length counts them");
    Engine::Snapshot untouched = withSwitches;
    Engine::applyStepFade(untouched, StepFade());
    check(!untouched.layers[0].toObject()["delay"].toObject().contains("blend_mode"), "with no rule: set at the start, as before");

    Engine::Preset content2;
    content2.fade = 1;
    Engine::PresetValue a1, a2;
    a1.layer = 7, a1.path = "tint/r", a1.time = -1;
    a2.layer = 7, a2.path = "tint/g", a2.time = -1;
    content2.values = {a1, a2};
    StepFade presetRules;
    presetRules.rules["layer:7/cat:color"].delay = 0.5;
    presetRules.rules["layer:7/tint/g"].time = 0;
    Engine::Preset presetCopy = content2;
    Engine::applyStepFade(presetCopy, presetRules);
    check(near(presetCopy.values[0].delay, 0.5) && near(presetCopy.values[1].delay, 0.5) && presetCopy.values[1].time == 0 && presetCopy.values[0].time < 0,
          "a preset: the same rules");
    check(near(Engine::presetLength(presetCopy), 1.5), "and its length");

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
    {   // A rule on the real layer: the step lasts as long as the rule says, saved and read back
        Sequencer::Step byRule;
        byRule.snapshot = snapId;
        byRule.fade.rules[ss(Engine::layerOwnerKey(id) + "/opacity")].time = 6;
        check(near(seq.stepDuration(byRule), 6), "a rule's time is the step's duration");
        check(stepFromJsonObject(stepToJsonObject(byRule)).fade.rules == byRule.fade.rules, "its rules saved and read");
    }
    Sequencer::Step scaledStep;
    scaledStep.snapshot = snapId;
    StepFade scaledFade = fadeOf(4, StepFade::Mode::Scale);
    scaledFade.modeSet = true; // a mode that is not Follow is always the step's own: that is what reading it back says
    scaledStep.fade = scaledFade;
    scaledStep.next = Sequencer::Continue::AutoFollow;
    check(near(seq.stepDuration(scaledStep), 4), "Scale: the step lasts its time");
    const Sequencer::Step read = stepFromJsonObject(stepToJsonObject(scaledStep));
    check(read.fade == scaledStep.fade, "the step's timing saved and read");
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
