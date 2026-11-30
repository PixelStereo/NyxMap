// A snapshot holds every timeline: its definition and its transport. Recalled, a timeline that was playing plays again.
#include "EngineInternal.h"

#include <cstdio>

int main(int, char **)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL snapshot_timelines: %s\n", why); } };
    Engine e;
    e.setFadesManual(true);
    const int layer = e.addLayer("Media");
    e.layer(layer)->type = SourceType::Text; // state tests do not allocate GPU sources
    const quint64 layerId = e.layerId(layer);

    Animation timeline;
    timeline.name = "Sweep";
    timeline.duration = 4;
    AnimTrack track;
    track.layer = layerId;
    track.param = "opacity";
    track.keys = {AnimKey{0, 0, 0}, AnimKey{1, 1, 0}};
    timeline.tracks = {track};
    const int index = e.addAnimation(timeline);
    const quint64 id = e.animation(index).id;

    e.controlAnimation(id, AnimAction::Play);
    check(e.animation(index).state == AnimState::Playing, "the timeline plays");

    Engine::Snapshot snap;
    snap.name = "Playing";
    snap.timelines = e.captureTimelines();
    check(snap.timelines.size() == 1, "the snapshot holds the timeline");
    const int shot = e.addSnapshot(snap);

    e.controlAnimation(id, AnimAction::Stop);
    check(e.animation(index).state == AnimState::Stopped, "stopped before the recall");

    e.recallSnapshot(shot);
    check(e.animation(e.indexOfAnimation(id)).state == AnimState::Playing, "recalled: the timeline plays again");

    if (failures) std::printf("snapshot_timelines: %d check(s) failed\n", failures);
    else std::printf("snapshot_timelines: ok\n");
    return failures ? 1 : 0;
}
