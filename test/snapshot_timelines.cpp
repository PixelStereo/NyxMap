// A snapshot holds every timeline: its definition and its transport. Recalled, a timeline that was playing plays again;
// one left out is left alone, a delayed one plays once its delay is over.
#include "EngineInternal.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonObject>
#include <cstdio>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv); // a delayed recall waits on the event loop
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
    pxanim::Track track;
    track.layer = layerId;
    track.param = "opacity";
    track.keys = {pxtime::Key{0, 0, 0}, pxtime::Key{1, 1, 0}};
    timeline.tracks = {track};
    const int index = e.addAnimation(timeline);
    const quint64 id = e.animation(index).id;

    e.controlAnimation(id, pxtime::Action::Play);
    check(e.animation(index).state == pxtime::State::Playing, "the timeline plays");

    const Engine::Snapshot snap = e.captureSnapshot(); // as the sequencer's New Snapshot Step stores it
    check(snap.name == QStringLiteral("Snapshot 1"), "named after its number");
    check(snap.timelines.size() == 1, "the snapshot holds the timeline");
    const int shot = e.addSnapshot(snap);

    e.controlAnimation(id, pxtime::Action::Stop);
    check(e.animation(index).state == pxtime::State::Stopped, "stopped before the recall");

    e.recallSnapshot(shot);
    check(e.animation(e.indexOfAnimation(id)).state == pxtime::State::Playing, "recalled: the timeline plays again");

    // Left out: the recall leaves the timeline as it is
    auto edited = [&](const char *key, const QJsonValue &value) {
        Engine::Snapshot m = e.snapshot(shot);
        QJsonObject t = m.timelines.at(0).toObject();
        t[QLatin1String(key)] = value;
        m.timelines[0] = t;
        e.setSnapshot(shot, m);
    };
    edited("included", false);
    e.controlAnimation(id, pxtime::Action::Stop);
    e.recallSnapshot(shot);
    check(e.animation(e.indexOfAnimation(id)).state == pxtime::State::Stopped, "left out: not played by the recall");

    // Delayed: it plays only once its delay is over
    edited("included", true);
    edited("delay", 0.2);
    e.recallSnapshot(shot);
    check(e.animation(e.indexOfAnimation(id)).state == pxtime::State::Stopped, "delayed: not played at once");
    QElapsedTimer wait;
    wait.start();
    while (wait.elapsed() < 600) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    check(e.animation(e.indexOfAnimation(id)).state == pxtime::State::Playing, "delayed: played after its delay");

    if (failures) std::printf("snapshot_timelines: %d check(s) failed\n", failures);
    else std::printf("snapshot_timelines: ok\n");
    return failures ? 1 : 0;
}
