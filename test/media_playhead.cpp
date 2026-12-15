// Where a media plays, read back: Source › Playhead (s) and Source › Progress (in point 0, out point 1) are values an
// Internal interaction follows — here a layer's Position X following a video — read-only and never saved.
// Standalone CTest area: nyxmap_tests --area media_playhead.
#include "EngineInternal.h"
#include "TimecodeClock.h"

#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <cstdio>

int runMediaPlayheadTests(Engine &e, const QString &root)
{
    int failures = 0;
    auto check = [&](bool ok, const char *what) {
        if (ok) return;
        std::printf("FAIL media_playhead: %s\n", what);
        ++failures;
    };
    auto near = [](double a, double b) { return std::abs(a - b) < 0.05; };
    e.newProject();
    e.setFadesManual(true);
    const int vi = e.addLayer(QStringLiteral("Video"));
    QString err;
    if (!e.setLayerVideo(vi, root + "/media/h264.mp4", &err)) {
        check(false, "open test video (sh test/make_media.sh)");
        e.setFadesManual(false);
        return failures;
    }
    const quint64 video = e.layerId(vi);
    check(e.setParameter(video, QStringLiteral("play"), false), "pause the video");
    double d = 0;
    {
        Engine::Lock lk(&e.mutex());
        d = e.layer(vi)->duration();
    }
    check(d > 2, "the test video lasts more than 2 s");
    auto value = [&](const char *path) { // as an Internal interaction reads it (not a stored value)
        Engine::Lock lk(&e.mutex());
        const Parameter *p = e.layer(e.indexOfId(video))->parameter(QString::fromLatin1(path));
        return p ? pxs::convert::toVariant(p->value()).toDouble() : -1.0;
    };

    // Listed for Internal interactions: readable numbers, not written, not animated
    bool listed = false;
    for (const ParamInfo &p : e.parameters(video))
        if (p.path == QLatin1String("playhead") || p.path == QLatin1String("progress")) {
            check((p.access & ParamInfo::Read) && !(p.access & ParamInfo::Write) && !p.animatable && p.isNumber(),
                  "playhead and progress are read-only numbers");
            listed = true;
        }
    check(listed, "a video lists its playhead and its progress");
    ParamInfo info;
    check(e.parameterInfo(video, QStringLiteral("playhead"), &info) && near(info.max, d), "the playhead ranges over the media");

    e.seekLayer(vi, 1.0);
    check(near(value("playhead"), 1.0), "the playhead reads where the video is");
    check(near(value("progress"), 1.0 / d), "the progress is the share of the media played");
    check(!e.setParameter(video, QStringLiteral("playhead"), 0.0) && near(value("playhead"), 1.0), "the playhead is not written");

    // Within the in / out points
    check(e.setParameter(video, QStringLiteral("in"), 0.5) && e.setParameter(video, QStringLiteral("out"), 1.5), "set in and out");
    e.seekLayer(vi, 1.0);
    check(near(value("progress"), 0.5), "the progress runs from the in point to the out point");
    check(e.parameterInfo(video, QStringLiteral("playhead"), &info) && near(info.min, 0.5) && near(info.max, 1.5),
          "the playhead's range is the played one (an Internal interaction's source range starts from it)");

    // A layer's Position X follows the video's progress
    const int ti = e.addLayer(QStringLiteral("Follower"));
    e.layer(ti)->type = SourceType::Text; // no GPU source needed
    const quint64 follower = e.layerId(ti);
    Interaction link = Interaction::made(InteractionSource::Internal);
    link.sourceHolder = video;
    link.sourcePath = ss(QStringLiteral("progress"));
    link.filters = {InteractionStage::remap(0, 1, 100, 300)};
    link.holder = follower;
    link.path = ss(QStringLiteral("position/x"));
    link.takeover = Takeover::Jump;
    e.addInteraction(link);
    e.renderFrame();
    auto x = [&] { return e.parameterValue(follower, QStringLiteral("position/x")).toDouble(); };
    check(std::abs(x() - 200) < 1, "Position X follows the progress (half way)");
    e.seekLayer(e.indexOfId(video), 1.25); // the follower added above it moved its index
    e.renderFrame();
    check(std::abs(x() - 250) < 1, "Position X moves with the playhead");

    // Never saved with the layer
    const QJsonObject values = e.layerJson(vi).value(QStringLiteral("params")).toObject();
    check(!values.contains(QStringLiteral("playhead")) && !values.contains(QStringLiteral("progress")), "not saved with the layer");


    // Source › Time: a value that says where it plays. Close and moving as it plays, the media runs on; else it goes there
    {
        e.setFrameStepForTest(0.02);
        const quint64 id = video;
        check(e.setParameter(id, QStringLiteral("in"), 0.0) && e.setParameter(id, QStringLiteral("out"), -1.0), "the whole video again");
        check(e.setParameter(id, QStringLiteral("play"), true), "play the video");
        auto at = [&] {
            Engine::Lock lk(&e.mutex());
            return e.layer(e.indexOfId(id))->position();
        };
        auto jumps = [&] {
            Engine::Lock lk(&e.mutex());
            return e.layer(e.indexOfId(id))->chase.jumps;
        };
        ParamInfo timeInfo;
        check(e.parameterInfo(id, QStringLiteral("time"), &timeInfo) && timeInfo.animatable && (timeInfo.access & ParamInfo::Write) &&
                  (timeInfo.access & ParamInfo::Read),
              "Source › Time is a value a curve can drive, and it can be read");
        e.seekLayer(e.indexOfId(id), 0.5);
        e.renderFrame();
        // Locked: the target moves as the media plays (1x): after the first frame it is not put right again
        double target = 0.5;
        e.setParameter(id, QStringLiteral("time"), target);
        e.renderFrame();
        const int before = jumps();
        for (int k = 0; k < 60; ++k) {
            target += 0.02;
            e.setParameter(id, QStringLiteral("time"), target);
            e.renderFrame();
        }
        check(jumps() - before <= 1, "a target that moves as the media plays leaves it running");
        check(std::abs(at() - target) < 0.1, "and the media is where it says");
        // A jump: once
        const int beforeJump = jumps();
        target += 1.0;
        for (int k = 0; k < 3; ++k) {
            e.setParameter(id, QStringLiteral("time"), target);
            e.renderFrame();
            target += 0.02;
        }
        check(jumps() - beforeJump == 1, "a jump of the target repositions once");
        // A target that stands still (or runs another way): a scrub, the media is where it says every frame
        for (int k = 0; k < 40; ++k) {
            target = 0.4 + 0.3 * std::sin(k * 0.3); // not 1x
            e.setParameter(id, QStringLiteral("time"), target);
            e.renderFrame();
        }
        check(std::abs(at() - target) < 0.02, "a scrub puts the media on the target at each frame");
        // No longer written: it plays on from where it is, on its own clock
        const double stopped = at();
        for (int k = 0; k < 60; ++k) e.renderFrame();
        check(at() > stopped + 0.3, "not driven any more, it plays on");
        // An interaction writes what changes only: a source that stands still holds the media where it said
        const double span = d;
        Interaction hold = Interaction::made(InteractionSource::Internal);
        hold.sourceHolder = follower;
        hold.sourcePath = ss(QStringLiteral("opacity"));
        hold.filters = {InteractionStage::remap(0, 1, 0, span)};
        hold.holder = id;
        hold.path = ss(QStringLiteral("time"));
        hold.takeover = Takeover::Jump;
        const std::vector<Interaction> listBefore = e.interactions();
        e.addInteraction(hold);
        check(e.setParameter(follower, QStringLiteral("opacity"), 0.25), "the source moves");
        for (int k = 0; k < 90; ++k) e.renderFrame();
        check(std::abs(at() - 0.25 * span) < 0.1, "a source that stands still holds the media where it is told, though it plays");
        check(e.setParameter(follower, QStringLiteral("opacity"), 0.75), "the source moves again");
        for (int k = 0; k < 90; ++k) e.renderFrame();
        check(std::abs(at() - 0.75 * span) < 0.1, "and it goes there");
        e.setInteractions(listBefore);
        const double released = at();
        for (int k = 0; k < 60; ++k) e.renderFrame();
        check(at() != released, "the interaction removed, it plays on");
        // Never saved
        check(!e.layerJson(e.indexOfId(id)).value(QStringLiteral("params")).toObject().contains(QStringLiteral("time")), "Source › Time is not saved");
        e.setFrameStepForTest(0);
    }

    // A media that follows a Timecode: at its first frame when the clock reads `start`
    {
        e.setFrameStepForTest(0.02);
        const int ti2 = e.addLayer(QStringLiteral("Clock"));
        TimecodeSettings ts;
        ts.internal = TimecodeSettings::Internal::FreeRun;
        check(e.setLayerTimecode(ti2, ts), "a free-run Timecode");
        const quint64 clock = e.layerId(ti2);
        check(e.setParameter(clock, QStringLiteral("tc/play"), false), "stopped");
        check(e.setParameter(clock, QStringLiteral("tc/position"), 10.0), "at 10 s");
        const quint64 id = video;
        auto at = [&] {
            Engine::Lock lk(&e.mutex());
            return e.layer(e.indexOfId(id))->position();
        };
        e.renderFrame();
        {
            Engine::Lock lk(&e.mutex());
            const Parameter *p = e.layer(e.indexOfId(clock))->parameter(QStringLiteral("tc/time"));
            check(p && std::abs(pxs::convert::toVariant(p->value()).toDouble() - 10.0) < 0.05, "Timecode › Time reads what the clock shows");
        }
        e.setInteractions(e.withTimecodeFollow(e.interactions(), id, clock, 8.0));
        const auto followed = e.timecodeFollowed(id);
        check(followed && followed->timecode == clock && std::abs(followed->start - 8.0) < 1e-9, "the media says what it follows");
        for (int k = 0; k < 10; ++k) e.renderFrame();
        check(std::abs(at() - 2.0) < 0.1, "at 10 s of the clock, 2 s into the media that starts at 8 s");
        check(e.setParameter(clock, QStringLiteral("tc/position"), 9.0), "the clock goes back");
        for (int k = 0; k < 10; ++k) e.renderFrame();
        check(std::abs(at() - 1.0) < 0.1, "and the media with it");
        check(e.setParameter(clock, QStringLiteral("tc/position"), 3.0), "before the start");
        for (int k = 0; k < 10; ++k) e.renderFrame();
        check(at() < 0.1, "the media holds its first frame");
        check(e.setParameter(clock, QStringLiteral("tc/position"), 5000.0), "long after the end");
        for (int k = 0; k < 10; ++k) e.renderFrame();
        check(at() > d - 0.1, "and its last");
        e.setInteractions(e.withTimecodeFollow(e.interactions(), id, 0, 0));
        check(!e.timecodeFollowed(id), "and no more");
        e.setFrameStepForTest(0);
    }

    e.setFadesManual(false);
    if (!failures) std::printf("media_playhead: OK\n");
    return failures;
}
