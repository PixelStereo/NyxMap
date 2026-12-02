#include "Commands.h"
#include "Engine.h"
#include "StoredContent.h"
#include <QUndoStack>
#include <cmath>
#include <cstdio>

// A preset holds timelines (definition and transport) and fixture values; both come back at recall, a fixture's in the
// preset's fade, and the stored-content operations (select, remove, merge, conversions) carry the timelines
int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    Engine e;
    e.setFadesManual(true);
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL preset_timelines_fixtures: %s\n", why); } };

    // A timeline in a preset
    Engine::Animation a;
    a.name = "Pulse";
    a.duration = 4;
    const quint64 aid = e.animation(e.addAnimation(a)).id;
    e.controlAnimation(aid, Engine::AnimAction::Play);
    Engine::Preset preset;
    preset.name = "Show";
    preset.fade = 1;
    for (const QJsonValue &t : e.captureTimelines())
        if (t.toObject().value("id").toString() == QString::number(aid)) preset.timelines.append(t);
    check(preset.timelines.size() == 1 && preset.timelines[0].toObject().value("state").toString() == "playing", "the playing timeline is captured");
    const int pi = e.addPreset(preset);
    e.controlAnimation(aid, Engine::AnimAction::Stop);
    check(e.animation(e.indexOfAnimation(aid)).state == Engine::AnimState::Stopped, "stopped before the recall");
    e.recallPreset(pi);
    check(e.animation(e.indexOfAnimation(aid)).state == Engine::AnimState::Playing, "the recall starts the timeline");

    // The stored-content operations
    const std::vector<StoredContent::PresetSelection> pick{{0, QStringLiteral("@timeline/%1").arg(aid)}};
    const Engine::Preset chosen = StoredContent::select(e.preset(pi), pick);
    check(chosen.timelines.size() == 1, "select takes the timeline");
    Engine::Preset copy = e.preset(pi);
    StoredContent::remove(copy, pick);
    check(copy.timelines.isEmpty(), "remove takes it out");
    StoredContent::merge(copy, chosen);
    StoredContent::merge(copy, chosen); // merged twice: one timeline, not two
    check(copy.timelines.size() == 1, "merge adds it once");
    Engine::Snapshot asSnapshot = StoredContent::fromPreset(chosen);
    check(StoredContent::toPreset(asSnapshot).timelines.size() == 1, "a preset goes through a snapshot and back with its timeline");
    Engine::Snapshot decoded;
    check(StoredContent::decode(StoredContent::encode(asSnapshot), &decoded) && decoded.timelines.size() == 1, "the clipboard keeps the timelines");

    // A fixture's values in a preset: faded in the preset's time
    FixturePatch patch = e.fixturePatch();
    Fixture f;
    f.id = 1;
    f.type = patch.types.empty() ? QStringLiteral("rgb") : patch.types.front().id;
    f.universe = 1;
    f.address = 1;
    patch.fixtures.push_back(f);
    e.setFixturePatch(patch);
    const QString path = QStringLiteral("fixture/1/intensity");
    ParamInfo info;
    if (!e.parameterInfo(0, path, &info)) {
        std::printf("preset_timelines_fixtures: fixture parameter missing, fixture part skipped\n");
    } else {
        e.setParameter(0, path, 1.0);
        Engine::Preset dim;
        dim.name = "Dim";
        dim.fade = 1;
        dim.values.push_back({0, path, 0.2, -1, QString(), 0});
        const int di = e.addPreset(dim);
        e.recallPreset(di);
        const double start = e.parameterValue(0, path).toDouble();
        check(start > 0.9, "the fixture's intensity starts from where it is");
        e.advanceFades(0.5);
        const double middle = e.parameterValue(0, path).toDouble();
        check(middle > 0.3 && middle < 0.9, "and goes there in the preset's time");
        e.advanceFades(1.0);
        check(std::abs(e.parameterValue(0, path).toDouble() - 0.2) < 1e-6, "it gets there");
    }

    // A snapshot is the whole scene: the timelines and the fixtures it does not hold are stopped and switched off. A preset
    // holds a few values: its recall leaves the others
    {
        const QString enable = QStringLiteral("fixture/1/enable");
        const bool haveFixture = e.parameterInfo(0, enable, &info);
        auto timelineState = [&] { return e.animation(e.indexOfAnimation(aid)).state; };
        auto start = [&] {
            e.controlAnimation(aid, Engine::AnimAction::Play);
            if (haveFixture) e.setParameter(0, enable, true);
        };
        Engine::Snapshot scene;
        scene.name = "Empty scene";
        scene.fade = 0;
        const int si = e.addSnapshot(scene);
        start();
        e.recallPreset(e.indexOfPreset(e.preset(1).id)); // "Dim": holds a fixture value and no timeline
        check(timelineState() == Engine::AnimState::Playing, "a preset's recall leaves a timeline it does not hold");
        e.recallSnapshot(si);
        check(timelineState() == Engine::AnimState::Stopped, "a snapshot stops the timelines it does not hold");
        if (haveFixture) check(!e.parameterValue(0, enable).toBool(), "and switches off the fixtures it does not hold");
        // Undo brings them back, redo takes them away again
        start();
        QUndoStack undo;
        undo.push(new cmd::RecallSnapshot(&e, si, 0.0));
        check(timelineState() == Engine::AnimState::Stopped, "a recall pushed on the undo stack stops them");
        undo.undo();
        check(timelineState() == Engine::AnimState::Playing, "undo restarts the timeline");
        if (haveFixture) check(e.parameterValue(0, enable).toBool(), "and switches the fixture back on");
        undo.redo();
        check(timelineState() == Engine::AnimState::Stopped, "redo stops it again");
    }
    if (!failures) std::printf("preset_timelines_fixtures: ok\n");
    return failures ? 1 : 0;
}
