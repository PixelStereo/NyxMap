#include "Engine.h"
#include <pxs/Convert.h>
#include "StoredContent.h"
#include <QGuiApplication>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <cmath>
#include <iostream>
#include <stdexcept>

// The sequences as the sequencer's document writes them
static QJsonArray sequencesJson(Engine &engine)
{
    return pxs::convert::jsonObjectFromText(engine.sequencer().toJson()).value("sequences").toArray();
}
static void check(bool ok, const char *why)
{
    if (!ok)
        throw std::runtime_error(why);
}
static bool near(double a, double b) { return std::abs(a - b) < 1e-5; }
int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    Engine engine;
    QString error;
    if (!engine.initialize(&error)) {
        std::cerr << error.toStdString();
        return 1;
    }
    engine.setFadesManual(true);
    try {
        using namespace StoredContent;
        const int layer = engine.addLayer("First");
        const auto id = engine.layerId(layer);
        const int other = engine.addLayer("Other");
        const auto otherId = engine.layerId(other);
        check(engine.setLayerText(engine.indexOfId(id)) && engine.setLayerText(engine.indexOfId(otherId)),
              "text fixtures");
        engine.setParameter(id, "enable", true);
        engine.setParameter(otherId, "enable", true);
        engine.setParameter(id, "opacity", .25);
        engine.setParameter(id, "rotation", .35);
        Engine::Snapshot original;
        original.fade = 0;
        original.layers = engine.captureLayers();
        original.composition = engine.captureComposition();
        const std::vector<Selection> opacity{{Owner::Layer, QString::number(id), {"params", "opacity"}}};
        auto rows = original.layers;
        for (int i = 0; i < rows.size(); ++i)
            if (rows[i].toObject().value("id").toString() == QString::number(id)) {
                auto row = rows[i].toObject();
                row["timing"] = QJsonObject{{"opacity", 2}, {"color", 3}};
                row["delay"] = QJsonObject{{"opacity", .4}};
                row["easing"] = QJsonObject{{"opacity", "linear"}};
                rows[i] = row;
            }
        original.layers = rows;
        auto fragment = select(original, opacity);
        check(fragment.layers.size() == 1, "only selected owner copied");
        const auto stored = fragment.layers[0].toObject();
        check(stored.value("params").toObject().size() == 1 && !stored.contains("source"),
              "partial clipboard does not capture source or other parameters");
        check(stored.value("timing").toObject().size() == 1, "only applicable timing copied");
        Engine::Snapshot decoded;
        check(decode(encode(fragment), &decoded) && decoded.layers == fragment.layers, "typed clipboard roundtrip");
        check(!decode("{}", &decoded), "unrelated clipboard rejected");
        auto preset = toPreset(fragment);
        check(preset.values.size() == 1 && preset.values[0].layer == id && near(preset.values[0].time, 2) &&
                  near(preset.values[0].delay, .4) && preset.values[0].easing == "linear",
              "snapshot to preset keeps timing, delay and easing");
        auto from = fromPreset(preset);
        check(from.layers[0].toObject().value("params").toObject().value("opacity").toDouble() == .25,
              "preset to snapshot keeps stored value");
        auto visibility = toPreset(select(original, {{Owner::Layer, QString::number(id), {"enable"}}}));
        check(visibility.values.size() == 1 && visibility.values[0].time == 0, "copied visibility is an explicit cut");
        const int visibilityIndex = engine.addPreset(visibility);
        engine.setParameter(id, "enable", false);
        engine.recallPreset(visibilityIndex);
        check(engine.layer(engine.indexOfId(id))->enabled, "copied preset visibility applies");
        auto delayedVisibility = engine.preset(visibilityIndex);
        delayedVisibility.values[0].value = false;
        delayedVisibility.values[0].delay = .2;
        engine.setPreset(visibilityIndex, delayedVisibility);
        engine.recallPreset(visibilityIndex);
        check(engine.layer(engine.indexOfId(id))->enabled, "delayed visibility waits");
        engine.advanceFades(.2);
        check(!engine.layer(engine.indexOfId(id))->enabled, "delayed visibility dispatches");
        engine.setParameter(id, "enable", true);
        auto reduced = original;
        remove(reduced, opacity);
        check(reduced.layers == original.layers, "a single value cannot be taken out of a snapshot (that is a preset's job)");
        remove(reduced, {{Owner::Layer, QString::number(id), {"source"}},
                         {Owner::Layer, QString::number(id), {"fx"}},
                         {Owner::Layer, QString::number(otherId), {"params", "opacity"}}});
        check(reduced.layers == original.layers, "nor its source, its effects or any other part of a layer");
        // A whole layer can: the snapshot is the scene without it, and the recall switches it off
        remove(reduced, {{Owner::Layer, QString::number(otherId), {}}});
        check(reduced.layers.size() == original.layers.size() - 1, "a whole layer is taken out");
        const int snap = engine.addSnapshot(reduced);
        engine.setParameter(id, "opacity", .8);
        engine.setParameter(id, "rotation", .9);
        engine.setParameter(otherId, "opacity", .7);
        engine.recallSnapshot(snap);
        engine.advanceFades(3); // the opacity has its own time (2 s) and delay (0.4 s)
        check(near(engine.parameterValue(id, "opacity").toDouble(), .25), "every value of a held layer is recalled");
        check(near(engine.parameterValue(id, "rotation").toDouble(), .35), "rotation too");
        check(!engine.layer(engine.indexOfId(otherId))->enabled, "the layer taken out is switched off by the recall");
        QTemporaryDir directory;
        const auto path = directory.filePath("snapshot.nyxmap");
        check(engine.saveProject(path, {}, &error), "save the snapshot");
        check(engine.loadProject(path, nullptr, &error), "load the snapshot");
        bool kept = false, gone = true;
        for (const auto &v : engine.snapshot(0).layers) {
            if (v.toObject().value("id").toString() == QString::number(id)) kept = v.toObject().contains("source");
            if (v.toObject().value("id").toString() == QString::number(otherId)) gone = false;
        }
        check(kept && gone, "project load keeps what the snapshot holds and not what was taken out");
        // A few pasted values of a layer the snapshot lacks: completed with the show, or left out
        Engine::Snapshot empty;
        merge(empty, fragment);
        check(empty.layers.isEmpty(), "a few values of what a snapshot lacks, with no show to complete them: left out");
        Engine::Snapshot live;
        live.layers = engine.captureLayers();
        merge(empty, fragment, &live);
        const auto whole = empty.layers.size() == 1 ? empty.layers[0].toObject() : QJsonObject();
        check(whole.contains("source") && !whole.contains("_partial") && whole.value("params").toObject().size() > 1,
              "completed with the show, whole, with no mark of a fragment");
        // Group dispatch: same GO, longest static duration, continuation after group.
        engine.newProject();
        engine.setFadesManual(true);
        Engine::Snapshot a, b, c;
        a.fade = .2;
        b.fade = .5;
        c.fade = 0;
        const int ai = engine.addSnapshot(a), bi = engine.addSnapshot(b), ci = engine.addSnapshot(c);
        const auto aid = engine.snapshot(ai).id, bid = engine.snapshot(bi).id, cid = engine.snapshot(ci).id;
        // Composition makes these non-empty recalls and gives them a measurable duration.
        for (int i : {ai, bi, ci}) {
            auto s = engine.snapshot(i);
            s.composition = {{"opacity", i == ai ? .2 : i == bi ? .5 : .9}};
            engine.setSnapshot(i, s);
        }
        Sequencer::Step first, second, last, group;
        first.snapshot = aid;
        second.snapshot = bid;
        last.snapshot = cid;
        group.actions = {first, second};
        group.preWait = .1;
        group.next = Sequencer::Continue::AutoFollow;
        group.postWait = .1;
        Sequencer::Sequence sequence;
        sequence.steps = {group, last};
        const int qi = engine.sequencer().add(sequence);
        engine.sequencer().setCurrent(qi);
        int fired = 0;
        auto connection = QObject::connect(&engine, &Engine::snapshotRecalled, [&](int) { ++fired; });
        engine.sequencer().go();
        check(fired == 0, "group respects common pre-wait");
        engine.sequencer().advance(.1);
        check(fired == 2 && engine.sequencer().position() == 0, "all group actions dispatched on one GO");
        engine.sequencer().advance(.49);
        check(engine.sequencer().position() == 0, "auto-follow waits for longest grouped action");
        engine.sequencer().advance(.12);
        check(engine.sequencer().position() == 1 && fired == 3, "group auto-follow reaches next cue once");
        // Each step of a group has its waits: its Pre after the group's, its Post counted before AUTO goes on
        {
            Sequencer::Step early = first, late = second, delayed;
            late.preWait = .3;
            late.postWait = .2;
            delayed.actions = {early, late};
            delayed.preWait = .1;
            delayed.next = Sequencer::Continue::AutoFollow;
            Sequencer::Sequence withWaits;
            withWaits.steps = {delayed, last};
            const int wi = engine.sequencer().add(withWaits);
            engine.sequencer().setCurrent(wi);
            const double length = engine.sequencer().stepDuration(engine.sequencer().sequence(wi).steps[0]);
            fired = 0;
            engine.sequencer().go();
            engine.sequencer().advance(.1);
            check(fired == 1, "a step of a group without a pre-wait goes on the group's GO");
            engine.sequencer().advance(.29);
            check(fired == 1, "the other waits its own pre-wait");
            engine.sequencer().advance(.02);
            check(fired == 2, "then goes");
            check(engine.sequencer().positionOf(wi) == 0 && engine.sequencer().running(), "AUTO waits for the last step, its post-wait too");
            engine.sequencer().advance(length - .3 - .05);
            check(engine.sequencer().positionOf(wi) == 0, "not before its post-wait is over");
            engine.sequencer().advance(.1);
            check(engine.sequencer().positionOf(wi) == 1 && fired == 3, "then the next step");
            const auto savedGroup = sequencesJson(engine).at(wi).toObject().value("steps").toArray().at(0).toObject();
            const auto children = savedGroup.value("steps").toArray();
            check(children.size() == 2, "group contains both nested steps");
            const auto saved = children.at(1).toObject();
            check(saved.value("pre_wait").toDouble() == .3 && saved.value("post_wait").toDouble() == .2, "a step's waits in a group are saved");
            const auto restored = pxs::core::sequence::stepFromJson(pxs::convert::toJsonText(savedGroup));
            check(restored && restored->actions.size() == 2 && near(restored->actions[1].preWait, .3) &&
                  near(restored->actions[1].postWait, .2), "group waits read back");
            // STOP drops a step of a group still in its pre-wait
            engine.sequencer().setPosition(-1);
            fired = 0;
            engine.sequencer().go();
            engine.sequencer().advance(.2);
            check(fired == 1, "the first has gone");
            engine.sequencer().stop();
            engine.sequencer().advance(1);
            check(fired == 1 && !engine.sequencer().running(), "STOP drops the one still waiting");
            engine.sequencer().remove(wi);
            engine.sequencer().setCurrent(qi);
            fired = 0;
        }
        const std::string document = engine.sequencer().toJson();
        const QJsonArray json = sequencesJson(engine);
        check(json[qi].toObject().value("steps").toArray()[0].toObject().value("steps").toArray().size() == 2,
              "groups serialized");
        check(engine.sequencer().fromJson(document, qi), "read the sequence document");
        check(engine.sequencer().sequence(qi).steps[0].actions.size() == 2, "groups load");
        auto edit = engine.sequencer().sequence(qi);
        edit.editMode = true;
        engine.sequencer().setSequence(qi, edit);
        engine.sequencer().setPosition(-1);
        fired = 0;
        engine.sequencer().go();
        check(fired == 2, "edit mode manual GO auditions entire group immediately");
        engine.sequencer().advance(10);
        check(engine.sequencer().position() == 0 && fired == 2, "edit mode suppresses auto-follow");
        check(sequencesJson(engine)[qi].toObject().value("edit_mode").toBool(), "edit mode saved");
        const int clockLayer = engine.addLayer("Clock");
        engine.layer(clockLayer)->type = SourceType::Text;
        const auto clockId = engine.layerId(clockLayer);
        engine.setParameter(clockId, "opacity", 0.0);
        Sequencer::Sequence clocked;
        clocked.name = "Clocked";
        clocked.clockLayer = clockId;
        clocked.clockParam = "opacity";
        first.at = .2;
        second.at = .5;
        clocked.steps = {first, second};
        const int clockIndex = engine.sequencer().add(clocked);
        engine.renderFrame();
        clocked = engine.sequencer().sequence(clockIndex);
        clocked.editMode = true;
        engine.sequencer().setSequence(clockIndex, clocked);
        engine.setParameter(clockId, "opacity", .3);
        engine.renderFrame();
        check(engine.sequencer().positionOf(clockIndex) == -1, "muted timecode does not trigger cues");
        clocked.editMode = false;
        engine.sequencer().setSequence(clockIndex, clocked);
        engine.renderFrame();
        check(engine.sequencer().positionOf(clockIndex) == -1, "unmute does not chase crossed cues");
        engine.setParameter(clockId, "opacity", .6);
        engine.renderFrame();
        check(engine.sequencer().positionOf(clockIndex) == 1, "future timecode cues resume normally");
        Animation animation;
        animation.duration = 1;
        animation.loop = pxtime::Loop::Once;
        const int animationIndex = engine.addAnimation(animation);
        const auto animationId = engine.animation(animationIndex).id;
        Sequencer::Step play;
        play.timeline = animationId;
        Sequencer::Step timed;
        timed.actions = {first, play};
        timed.next = Sequencer::Continue::AutoFollow;
        Sequencer::Sequence timedSequence;
        timedSequence.steps = {timed, last};
        const int timedIndex = engine.sequencer().add(timedSequence);
        engine.sequencer().setCurrent(timedIndex);
        engine.sequencer().go();
        engine.advanceFades(.3);
        engine.sequencer().advance(.3);
        check(engine.sequencer().positionOf(timedIndex) == 0, "group waits for finite timeline");
        engine.controlAnimation(animationId, pxtime::Action::Speed, 0);
        engine.advanceFades(.5);
        engine.sequencer().advance(.5);
        check(engine.sequencer().positionOf(timedIndex) == 0, "frozen group timeline holds auto-follow");
        engine.controlAnimation(animationId, pxtime::Action::Speed, 2);
        engine.advanceFades(.34);
        engine.sequencer().advance(.34);
        check(engine.sequencer().positionOf(timedIndex) == 0, "group tracks actual resumed playback");
        engine.advanceFades(.02);
        engine.sequencer().advance(.02);
        check(engine.sequencer().positionOf(timedIndex) == 1, "group continues once timeline completes");
        QObject::disconnect(connection);

        QFile legacy(directory.filePath("legacy-cues.nyxmap"));
        check(legacy.open(QIODevice::WriteOnly), "create legacy project");
        legacy.write(R"({"app":"NyxMap","format_version":1,"layers":[],
            "timing_profiles":[{"id":"7","name":"Hit","seconds":0.5}],
            "sequences":[{"name":"Old show","timecode":{"layer":"3","param":"opacity"},
            "steps":[{"continue":"auto_follow","actions":[{"snapshot":"42","profile":"7"},{"preset":"12"}]},
                     {"timeline":"8","action":"seek","time":1.5}]}]})");
        legacy.close();
        check(engine.loadProject(legacy.fileName(), nullptr, &error), "load legacy cues");
        const auto &old = engine.sequencer().sequence(0);
        check(old.clockLayer == 3 && old.clockParam == "opacity" && old.steps.size() == 2 &&
              old.steps[0].next == Sequencer::Continue::AutoFollow && old.steps[0].actions.size() == 2 &&
              old.steps[0].actions[0].snapshot == 42 && old.steps[0].actions[0].fade.profile == 7 &&
              old.steps[0].actions[1].preset == 12 && old.steps[1].timeline == 8 && near(old.steps[1].seekTime, 1.5),
              "legacy groups, clock, targets and timing survive conversion");
        check(engine.sequencer().profiles().size() == 1 && engine.sequencer().profiles()[0].id == 7,
              "legacy timing profiles join the sequence document");
        engine.shutdown();
        std::cout << "Stored-content transfer, deletion, partial recall, project persistence, action groups and edit "
                     "mode passed\n";
        return 0;
    } catch (const std::exception &e) {
        engine.shutdown();
        std::cerr << e.what() << '\n';
        return 1;
    }
}
