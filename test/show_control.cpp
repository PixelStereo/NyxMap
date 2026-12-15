#include "Engine.h"
#include "Osc.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <thread>
#include <QCoreApplication>

int runShowControlTests(Engine &e)
{
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL show_control: %s\n", why); } };
    e.newProject(); e.setFadesManual(true);
    OscServer server(&e);
    auto get = [&](const QString &path) {
        int status = 0;
        const auto reply = QJsonDocument::fromJson(server.httpGet(path + "?VALUE", &status)).object();
        check(status == 200, "OSCQuery endpoint exists");
        return QJsonDocument::fromJson(reply.value("VALUE").toArray().at(0).toString().toUtf8()).object();
    };
    const auto initialSequences = get("/show/catalog").value("sequences").toArray();
    check(initialSequences.size() == 1 &&
          initialSequences[0].toObject().value("name").toString() == "Sequence 1" &&
          initialSequences[0].toObject().value("cues").toArray().isEmpty(),
          "new project exposes its default empty sequence");
    const quint64 layer = e.layerId(e.addLayer("Control target"));
    e.setParameter(layer, "opacity", .2);
    const QString layerPath = QStringLiteral("/show/layer/by-id/%1").arg(layer);
    const auto layerCatalog = get("/show/catalog").value("layers").toArray();
    const auto selectedLayer = std::find_if(layerCatalog.cbegin(), layerCatalog.cend(), [layer](const QJsonValue &entry) {
        return entry.toObject().value("id").toString() == QString::number(layer);
    });
    check(layerCatalog.size() == e.layerCount() && selectedLayer != layerCatalog.cend() &&
          selectedLayer->toObject().value("path").toString() == layerPath, "layer catalog publishes stable IDs and editor paths, including viewports");
    int layerStatus = 0;
    auto layerTree = QJsonDocument::fromJson(server.httpGet(layerPath, &layerStatus)).object();
    check(layerStatus == 200 && layerTree.value("CONTENTS").toObject().value("id").toObject().value("VALUE").toArray()[0].toString() == QString::number(layer),
          "stable layer subtree includes its identity and typed parameters");
    // A reset is writing the DEFAULT_VALUE a node announces: there is no reset address
    const auto opacityMetadata = layerTree.value("CONTENTS").toObject().value("opacity").toObject();
    const auto opacityDefaults = opacityMetadata.value("DEFAULT_VALUE").toArray();
    check(opacityDefaults.size() == 1 && opacityDefaults[0].toDouble() == 1 && !opacityMetadata.contains("NYXMAP_RESET") &&
          !layerTree.value("CONTENTS").toObject().value("opacity").toObject().value("CONTENTS").toObject().contains("reset"),
          "parameter defaults are published independently of their current values, with no reset address");
    e.setParameter(layer, "opacity", .2);
    check(server.handleMessage({ss(layerPath + "/opacity"), "f", {opacityDefaults[0].toDouble()}}) &&
          e.parameterValue(layer, "opacity").toDouble() == 1, "writing the default value resets");
    // A tab is a node: the spatial, color and source parameters are under it, each a value that may hold its own nodes
    const auto top = layerTree.value("CONTENTS").toObject();
    const auto spatial = top.value("spatial").toObject().value("CONTENTS").toObject();
    const auto color = top.value("color").toObject().value("CONTENTS").toObject();
    check(spatial.contains("position") && spatial.contains("size") && spatial.contains("rotation") && !top.contains("position") &&
              color.contains("tint") && color.contains("add") && color.contains("enable") && !top.contains("tint"),
          "the layer parameters are under the node of their tab");
    const auto tint = color.value("tint").toObject();
    check(tint.value("TYPE").toString() == "f" && tint.contains("VALUE") &&
              tint.value("CONTENTS").toObject().contains("enable"),
          "a value holds its enable switch: color/tint is a parameter and a node");
    e.setParameter(layer, "position/x", 100); e.setParameter(layer, "position/y", 200);
    e.setCompositionSize(QSize(1280, 720));
    int sizeStatus = 0;
    const auto liveSize = QJsonDocument::fromJson(server.httpGet(layerPath + "/spatial/size", &sizeStatus)).object()
                              .value("DEFAULT_VALUE").toArray();
    check(liveSize.size() == 2 && liveSize[0].toDouble() == 1280 && liveSize[1].toDouble() == 720 &&
              server.handleMessage({ss(layerPath + "/spatial/size"), "ff", {liveSize[0].toDouble(), liveSize[1].toDouble()}}) &&
              e.parameterValue(layer, "size/x").toDouble() == 1280 && e.parameterValue(layer, "size/y").toDouble() == 720,
          "a tuple's default follows the current composition, read live, and writing it resets");
    e.setParameter(layer, "add/r", .3); e.setParameter(layer, "add/g", .4); e.setParameter(layer, "add/b", .5);
    const auto addDefaults = QJsonDocument::fromJson(server.httpGet(layerPath + "/color/add", &sizeStatus)).object()
                                 .value("DEFAULT_VALUE").toArray();
    check(addDefaults.size() == 3 &&
              server.handleMessage({ss(layerPath + "/color/add"), "fff", {addDefaults[0].toDouble(), addDefaults[1].toDouble(), addDefaults[2].toDouble()}}) &&
              e.parameterValue(layer, "add/g").toDouble() == 0,
          "color reset restores its native channels");
    {
        // What every pxs tree must have: TYPE, ACCESS, VALUE, and for a numeric parameter its RANGE and DEFAULT_VALUE
        OscNamespace ns(&e);
        ns.refresh();
        const QStringList problems = ns.problems();
        for (const QString &p : problems.mid(0, 40)) qWarning("namespace: %s", qPrintable(p));
        check(problems.isEmpty(), "the namespace has what every pxs tree must have");
    }
    e.layer(e.indexOfId(layer))->name = "Renamed target";
    const quint64 replacement = e.layerId(e.addLayer("Control target", 0));
    e.setParameter(replacement, "opacity", .9);
    check(server.handleMessage({ss(layerPath + "/opacity"), "f", {.4}}) &&
          std::abs(e.parameterValue(layer, "opacity").toDouble() - .4) < 1e-6 &&
          std::abs(e.parameterValue(replacement, "opacity").toDouble() - .9) < 1e-6,
          "stable layer writes survive renaming and insertion without targeting the new name owner");
    check(server.handleMessage({ss(layerPath + "/locked"), "T", {true}}) &&
          !server.handleMessage({ss(layerPath + "/opacity"), "f", {.8}}) &&
          !server.handleMessage({ss(layerPath + "/opacity"), "f", {1}}), "stable editor and reset obey layer locking");
    check(server.handleMessage({ss(layerPath + "/locked"), "F", {false}}), "stable editor can unlock its selected layer");
    e.setParameter(layer, "opacity", .2);
    Engine::Snapshot snapshot; snapshot.name = "Same name"; snapshot.layers = e.captureLayers(); snapshot.fade = 0;
    const int si = e.addSnapshot(snapshot); const quint64 sid = e.snapshot(si).id;
    Engine::Preset preset; preset.name = "Live preset"; preset.values.push_back({layer, "opacity", .7, 0, QString()});
    const int pi = e.addPreset(preset); const quint64 pid = e.preset(pi).id;
    Animation timeline; timeline.name = "Fade"; timeline.duration = 2; timeline.loop = pxtime::Loop::Once;
    pxanim::Track track; track.holder = layer; track.path = "opacity"; track.keys = {{0, 0, 0}, {2, 1, 0}};
    timeline.tracks = {track}; const int ti = e.addAnimation(timeline); const quint64 tid = e.animation(ti).id;
    Sequencer::Sequence sequence; sequence.name = "Main";
    Sequencer::Step first, second; first.snapshot = sid; first.description = "Intro"; first.preWait = 1;
    second.preset = pid; second.description = "Then the look"; sequence.steps = {first, second};
    const int qi = e.sequencer().add(sequence); const quint64 qid = e.sequencer().sequenceId(qi);
    e.sequencer().setCurrent(qi);
    const quint64 cueId = e.sequencer().sequence(qi).steps[1].runtimeId;
    auto data = get("/show/catalog");
    check(data.value("version").toInt() == 1 && data.value("snapshots").toArray()[0].toObject().value("id").toString() == QString::number(sid),
          "catalog IDs are strings and schema is versioned");
    const auto sequences = data.value("sequences").toArray();
    const auto mainEntry = std::find_if(sequences.cbegin(), sequences.cend(), [qid](const QJsonValue &entry) {
        return entry.toObject().value("id").toString() == QString::number(qid);
    });
    QJsonArray cues;
    if (mainEntry != sequences.cend()) cues = mainEntry->toObject().value("cues").toArray();
    check(mainEntry != sequences.cend() && cues.size() == 2 &&
          cues[0].toObject().value("description") == "Intro" && !cues[0].toObject().contains("text") &&
          cues[1].toObject().value("target_type") == "preset" &&
          cues[1].toObject().value("id").toString() == QString::number(cueId),
          "catalog lists Main's cue metadata by stable sequence identity");
    const QString snapshotPath = QStringLiteral("/snapshot/by-id/%1/recall").arg(sid);
    e.addSnapshot(snapshot, 0); // identical labels still change the structure identity
    e.setParameter(layer, "opacity", .9);
    check(server.handleMessage({ss(snapshotPath), "", {}}) && std::abs(e.parameterValue(layer, "opacity").toDouble() - .2) < 1e-6,
          "stable snapshot address survives insertion with an identical name");
    check(!server.handleMessage({ss(snapshotPath), "i", {0}}), "trigger releases do not recall a second time");
    check(server.handleMessage({ss(QStringLiteral("/preset/by-id/%1/recall").arg(pid)), "", {}}) &&
          std::abs(e.parameterValue(layer, "opacity").toDouble() - .7) < 1e-6, "stable preset recall applies the requested preset");
    const QString sequencePath = QStringLiteral("/sequence/by-id/%1").arg(qid);
    const QString oldSignature = OscNamespace(&e).signature();
    auto edited = e.sequencer().sequence(e.sequencer().indexOfSequence(qid));
    std::reverse(edited.steps.begin(), edited.steps.end()); edited.steps[0].description = "Moved preset cue";
    e.sequencer().setSequence(e.sequencer().indexOfSequence(qid), edited);
    check(OscNamespace(&e).signature() != oldSignature, "cue edits invalidate the OSCQuery catalog");
    check(server.handleMessage({ss(sequencePath + "/cue/go"), "s", {std::to_string(cueId)}}) && e.sequencer().position() == 0,
          "cue-ID commands follow a cue after reordering");
    e.sequencer().add(Sequencer::Sequence{}, 0);
    check(server.handleMessage({ss(sequencePath + "/select"), "", {}}) &&
          e.sequencer().indexOfSequence(qid) >= 0 &&
          e.sequencer().current() == e.sequencer().indexOfSequence(qid),
          "sequence selection follows identity after insertion before it");
    check(server.handleMessage({ss(sequencePath + "/go"), "", {}}), "stable GO advances the selected sequence");
    data = get("/show/state");
    const auto values = data.value("values").toObject();
    check(values.value("/sequence/id").toString() == QString::number(qid) && values.value("/sequence/cue/current/number").toInt() == 2 &&
          values.value("/sequence/cue/current/phase") == "pre-wait", "live state includes cue roles and timing phases");
    check(server.handleMessage({ss(sequencePath + "/stop"), "", {}}) && !e.sequencer().running(), "stable STOP cancels pending waits");
    const QString timelinePath = QStringLiteral("/timeline/by-id/%1").arg(tid);
    check(server.handleMessage({ss(timelinePath + "/play"), "", {}}), "stable timeline transport starts playback");
    e.advanceFades(.5);
    const auto playing = get("/show/state").value("timelines").toArray()[0].toObject();
    check(playing.value("state") == "playing" && std::abs(playing.value("position").toDouble() - .5) < 1e-6 &&
          std::abs(playing.value("remaining").toDouble() - 1.5) < 1e-6, "timeline feedback reports position, duration and remaining time");
    e.removeAnimation(e.indexOfAnimation(tid));
    check(!server.handleMessage({ss(timelinePath + "/play"), "", {}}), "removed timeline IDs are refused");
    e.removeSnapshot(e.indexOfSnapshot(sid));
    check(!server.handleMessage({ss(snapshotPath), "", {}}), "removed snapshot IDs cannot launch another snapshot");
    e.removeLayer(e.indexOfId(layer));
    check(!server.handleMessage({ss(layerPath + "/opacity"), "f", {.1}}) &&
          std::abs(e.parameterValue(replacement, "opacity").toDouble() - .9) < 1e-6,
          "a deleted layer ID cannot write to a surviving layer");
    // Resizing the composition keeps every pixel, from its center; so does what was stored before
    {
        e.newProject();
        const auto near = [](double a, double b) { return std::abs(a - b) < 1e-6; };
        const quint64 id = e.layerId(e.addLayer("Placed"));
        e.setParameter(id, "position/x", 100); e.setParameter(id, "position/y", -50);
        e.setParameter(id, "size/x", 400); e.setParameter(id, "size/y", 200);
        Mask mask = Mask::rectangle(QRectF(0.25, 0.25, 0.5, 0.5)); // -480..480 x -270..270 px
        mask.attach = Mask::Attach::Composition;
        e.setLayerMasks(id, {mask});
        FixturePatch patch;
        Fixture f;
        f.id = 1;
        f.center = {0.75, 0.5};
        f.size = {0.1, 0.1};
        f.path = {{0.5, 0.5}, {0.75, 0.75}};
        patch.fixtures.push_back(f);
        e.setFixturePatch(patch);
        const int stored = e.addSnapshot(e.captureSnapshot());
        const auto placed = [&](int w, int h, const char *why) {
            const Layer *l = e.layer(e.indexOfId(id));
            const Fixture now = e.fixturePatch().fixtures.at(0);
            const QPointF node = l->masks.at(0).nodes.at(0).p;
            check(near(e.parameterValue(id, "position/x").toDouble(), 100) && near(e.parameterValue(id, "position/y").toDouble(), -50) &&
                      near(e.parameterValue(id, "size/x").toDouble(), 400) && near(e.parameterValue(id, "size/y").toDouble(), 200) &&
                      near((l->mapping.position.x() - 0.5) * w, 100) && near(l->mapping.size.height() * h, 200) &&
                      near((node.x() - 0.5) * w, -480) && near((node.y() - 0.5) * h, -270) &&
                      near((now.center.x() - 0.5) * w, 480) && near(now.size.width() * w, 192) &&
                      near((now.path.at(1).x() - 0.5) * w, 480) && near((now.path.at(1).y() - 0.5) * h, 270),
                  why);
        };
        placed(1920, 1080, "placed in pixels from the composition's center");
        e.resizeComposition({3840, 1200});
        placed(3840, 1200, "a resized composition keeps every pixel: layer, its mask, fixture and its path");
        e.setParameter(id, "position/x", 0);
        e.setLayerMasks(id, {});
        e.recallSnapshot(stored, 0);
        e.advanceFades(1);
        placed(3840, 1200, "a snapshot stored at another size recalls to the same pixels");
        const QString path = QDir::temp().filePath("nyxmap_resize_test.nyxmap");
        QString error;
        check(e.saveProject(path, {}, &error), "the resized show is saved");
        e.newProject();
        check(e.loadProject(path, nullptr, &error) && e.compositionSize() == QSize(3840, 1200), "and opened");
        placed(3840, 1200, "a project keeps every pixel");
        QFile::remove(path);
    }
    e.newProject();
    return failures;
}
