// Snapshots (cues): snapshots of the layers, recalled with a fade; another source comes in with a transition.
#include "EngineInternal.h"
#include "Osc.h"

#include <QBuffer>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QSettings>
#include <QThread>
#include <QThreadPool>
#include <functional>
#include <set>

// A step's mode on a copy of the content (Engine::applyStepFade)
static void applyStepMode(Engine::Preset &p, const StepFade &fade);
static void applyStepMode(Engine::Snapshot &m, const StepFade &fade);

// Easing curve types for parameter interpolation
enum class EasingCurve { Linear, EaseIn, EaseOut, EaseInOut, EaseInCubic, EaseOutCubic };

QStringList Engine::easingKeys()
{
    return {QStringLiteral("linear"),      QStringLiteral("ease_in"),       QStringLiteral("ease_out"),
            QStringLiteral("ease_in_out"), QStringLiteral("ease_in_cubic"), QStringLiteral("ease_out_cubic")};
}

QStringList Engine::easingNames()
{
    return {QStringLiteral("Linear"),      QStringLiteral("Ease In"),       QStringLiteral("Ease Out"),
            QStringLiteral("Ease In-Out"), QStringLiteral("Ease In Cubic"), QStringLiteral("Ease Out Cubic")};
}

QString Engine::defaultEasing(const QString &timingKey)
{
    return timingKey == QLatin1String("text/content") ? QStringLiteral("linear") : QStringLiteral("ease_in_out");
}

EasingCurve easingCurveFromKey(const QString &k)
{
    const int i = Engine::easingKeys().indexOf(k);
    return i < 0 ? EasingCurve::EaseInOut : EasingCurve(i); // in-out by default
}

// Easing function: applies curve type to normalized time [0..1]
static double applyEasing(double t, EasingCurve curve)
{
    if (t <= 0) return 0;
    if (t >= 1) return 1;
    switch (curve) {
    case EasingCurve::Linear: return t;
    case EasingCurve::EaseIn: return t * t; // quadratic
    case EasingCurve::EaseOut: return t * (2 - t);
    case EasingCurve::EaseInOut: return t * t * (3 - 2 * t); // smoothstep
    case EasingCurve::EaseInCubic: return t * t * t;
    case EasingCurve::EaseOutCubic: return 1 - (1 - t) * (1 - t) * (1 - t);
    }
    return t;
}


// The key of a snapshot's "timing" (or "easing") that gives a value of a layer its time (its easing): its own address,
// or the address of a group it is in ("position" for "position/x", "fx/blur" for all of that effect's values); empty
// when none does (it follows the snapshot's fade, with the default easing)
QString Engine::timingKeyOf(const QJsonObject &timing, const QString &path)
{
    for (QString key = path; !key.isEmpty();) {
        if (timing.contains(key)) return key;
        const int cut = key.lastIndexOf('/');
        if (cut <= 0) break;
        key.truncate(cut);
    }
    return {};
}

static double timeOf(const QJsonObject &timing, const QString &path, double fade)
{
    const QJsonValue v = timing.value(Engine::timingKeyOf(timing, path));
    return v.isDouble() ? std::clamp(v.toDouble(), 0.0, 600.0) : std::max(0.0, fade);
}

static double delayOf(const QJsonObject &delays, const QString &path)
{
    const QJsonValue v = delays.value(Engine::timingKeyOf(delays, path));
    return v.isDouble() ? std::clamp(v.toDouble(), 0.0, 600.0) : 0.0;
}

static EasingCurve easingOf(const QJsonObject &easing, const QString &path)
{
    const QString k = Engine::timingKeyOf(easing, path);
    return easingCurveFromKey(k.isEmpty() ? Engine::defaultEasing(path) : easing.value(k).toString());
}

// One number of a layer on its way to a snapshot's, in its own time
struct FadeTrack {
    QString path;
    ParamInfo::Ramp ramp = ParamInfo::Ramp::Linear;
    double from = 0, to = 0, time = 0;
    EasingCurve curve = EasingCurve::EaseInOut;
};

// A layer on its way to a snapshot's state. Several snapshots can run at once: a new recall takes over only the values
// it holds, the others go on with the snapshot that started them. Its parameters fade each on its own (how, their ramp
// says: a switch, a choice, a text are set at once); its routing in the viewports, its mesh's points and its masks'
// shapes as a whole.
struct Engine::FadeJob {
    quint64 id = 0;
    std::vector<FadeTrack> tracks;
    bool routing = false; // how much of it each viewport shows
    std::map<quint64, float> routeFrom, routeTo;
    double routeTime = 0;
    EasingCurve routeCurve = EasingCurve::EaseInOut;
    bool mesh = false; // its mesh's points (same grid)
    std::vector<QPointF> meshFrom, meshTo;
    double meshTime = 0;
    EasingCurve meshCurve = EasingCurve::EaseInOut;
    bool masks = false; // its masks' points, handles and soft edges (the same shapes: as many masks, as many points)
    std::vector<Mask> masksFrom, masksTo;
    double masksTime = 0;
    EasingCurve masksCurve = EasingCurve::EaseInOut;
    double elapsed = 0;  // its own clock: snapshots started at different times run side by side
    bool hideAtEnd = false; // faded out, then hidden once its opacity got there
    float finalOpacity = 1;
    double hideTime = 0;
    bool opacityReleased = false; // an animation drives its opacity: left where it is when it is hidden

    double longest() const
    {
        double m = hideAtEnd ? hideTime : 0.0;
        for (const FadeTrack &t : tracks) m = std::max(m, t.time);
        if (routing) m = std::max(m, routeTime);
        if (mesh) m = std::max(m, meshTime);
        if (masks) m = std::max(m, masksTime);
        return m;
    }
    bool done() const { return tracks.empty() && !routing && !mesh && !masks && !hideAtEnd; }
    // The values another recall now sets: no longer this one's
    void drop(const QSet<QString> &paths)
    {
        tracks.erase(std::remove_if(tracks.begin(), tracks.end(), [&](const FadeTrack &t) { return paths.contains(t.path); }),
                     tracks.end());
        if (paths.contains(QStringLiteral("viewports"))) routing = false;
        if (paths.contains(QStringLiteral("mesh"))) mesh = false;
        if (paths.contains(QStringLiteral("masks"))) masks = false;
        if (paths.contains(QStringLiteral("opacity"))) hideAtEnd = false;
    }
};

static double mixd(double a, double b, double t) { return a + (b - a) * t; }
static float mixf(float a, float b, double t) { return float(a + (b - a) * t); }

// Progress of a number `elapsed` seconds into its own time: 1 for a cut, eased with given curve otherwise
static double progress(double elapsed, double duration, EasingCurve curve = EasingCurve::EaseInOut)
{
    if (duration <= 0) return 1.0;
    const double t = std::min(1.0, elapsed / duration);
    return applyEasing(t, curve);
}

// Where a track is `elapsed` seconds in: its target once its time is over (an angle: as stored, not a turn more)
static double trackValue(const FadeTrack &t, double elapsed)
{
    if (elapsed >= t.time) return t.to;
    const double k = progress(elapsed, t.time, t.curve);
    if (t.ramp == ParamInfo::Ramp::Angle) { // the shortest way round
        double d = std::fmod(t.to - t.from, 360.0);
        if (d > 180) d -= 360;
        if (d < -180) d += 360;
        return t.from + d * k;
    }
    return mixd(t.from, t.to, k);
}

// Masks that can move from one to the other: as many, each with as many points
static bool masksMorph(const std::vector<Mask> &a, const std::vector<Mask> &b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].nodes.size() != b[i].nodes.size()) return false;
    return true;
}

// Masks `k` of the way from `a` to `b`: the points, their handles and the soft edge move, the rest is `b`'s
static std::vector<Mask> mixMasks(const std::vector<Mask> &a, const std::vector<Mask> &b, double k)
{
    std::vector<Mask> out = b;
    for (size_t i = 0; i < out.size(); ++i) {
        for (size_t n = 0; n < out[i].nodes.size(); ++n) {
            const MaskNode &x = a[i].nodes[n], &y = b[i].nodes[n];
            out[i].nodes[n] = {x.p + (y.p - x.p) * k, x.in + (y.in - x.in) * k, x.out + (y.out - x.out) * k};
        }
        out[i].feather = mixd(a[i].feather, b[i].feather, k);
    }
    return out;
}

// Sets a job's values where it is now; what is over goes (lock held)
static void stepJob(Engine::FadeJob &job, Layer &l)
{
    const double e = job.elapsed;
    for (const FadeTrack &t : job.tracks)
        if (Parameter *p = l.parameter(t.path)) p->setNumber(trackValue(t, e));
    job.tracks.erase(std::remove_if(job.tracks.begin(), job.tracks.end(), [e](const FadeTrack &t) { return e >= t.time; }),
                     job.tracks.end());
    if (job.routing) {
        const double k = progress(e, job.routeTime, job.routeCurve);
        std::map<quint64, float> now;
        auto at = [](const std::map<quint64, float> &m, quint64 v) { // a viewport not in the map shows it fully
            const auto it = m.find(v);
            return it == m.end() ? 1.0f : it->second;
        };
        for (const auto &[v, a] : job.routeFrom) now[v] = 0;
        for (const auto &[v, a] : job.routeTo) now[v] = 0;
        for (auto &[v, a] : now) a = mixf(at(job.routeFrom, v), at(job.routeTo, v), k);
        if (e >= job.routeTime) {
            now = job.routeTo;
            job.routing = false;
        }
        l.viewportOpacity = now;
    }
    if (job.mesh && l.mapping.offsets.size() == job.meshTo.size()) {
        const double k = progress(e, job.meshTime, job.meshCurve);
        for (size_t i = 0; i < job.meshTo.size(); ++i) l.mapping.offsets[i] = job.meshFrom[i] + (job.meshTo[i] - job.meshFrom[i]) * k;
        ++l.mapping.revision;
        if (e >= job.meshTime) job.mesh = false;
    } else {
        job.mesh = false;
    }
    if (job.masks && masksMorph(l.masks, job.masksTo)) {
        l.masks = e >= job.masksTime ? job.masksTo : mixMasks(job.masksFrom, job.masksTo, progress(e, job.masksTime, job.masksCurve));
        ++l.masksRevision;
        if (e >= job.masksTime) job.masks = false;
    } else {
        job.masks = false;
    }
    if (job.hideAtEnd && e >= job.hideTime) {
        l.enabled = false;
        if (!job.opacityReleased)
            if (Parameter *p = l.parameter(QStringLiteral("opacity"))) p->setNumber(job.finalOpacity); // stays as stored
        job.hideAtEnd = false;
    }
}

// A layer's masks on their way to `to`: moved there over their time when they are the same shapes, set at once otherwise
// (lock held)
static void fadeMasks(Engine::FadeJob &job, Layer &l, const std::vector<Mask> &from, const std::vector<Mask> &to,
                      double time, EasingCurve curve)
{
    if (time > 0 && from != to && masksMorph(from, to)) {
        job.masks = true;
        job.masksFrom = from;
        job.masksTo = to;
        job.masksTime = time;
        job.masksCurve = curve;
        l.masks = mixMasks(from, to, 0.0);
    } else {
        l.masks = to;
    }
    ++l.masksRevision;
}

static QStringList effectPaths(const QJsonArray &a)
{
    QStringList p;
    for (const QJsonValue &v : a) p << QDir::cleanPath(v.toObject().value("path").toString());
    return p;
}


// The snapshots (or presets) still running go on: a recall stops their fades only for the values it sets itself (from
// where they are now), and leaves them the others; `all`: every one of that layer's
void Engine::takeOverFades(quint64 id, const QSet<QString> &paths, bool all)
{
    Lock lk(&m_mutex);
    for (auto it = m_fades.begin(); it != m_fades.end();) {
        FadeJob &j = **it;
        if (j.id == id) {
            if (all) j = FadeJob{};
            else j.drop(paths);
        }
        it = j.done() ? m_fades.erase(it) : it + 1;
    }
}

// Values of a layer on their way to a recall's (lock held): its parameters, in their order — the numbers fade (their
// ramp), a text is typed in, the rest is set at once. showing / hiding: its opacity from 0, or to 0 then hidden
void Engine::applyParams(Layer &layer, const QJsonObject &params, const QJsonObject &timing, const QJsonObject &easing,
                         double fade, FadeJob &job, bool showing, bool hiding, bool chain, const QJsonObject &delays)
{
    Layer *l = &layer;
    auto fadeTo = [&](Parameter &p, double from, double to) {
        const ParamInfo info = p.info();
        const double t = timeOf(timing, qs(info.path), fade);
        if (t > 0 && std::abs(to - from) > 1e-12) {
            job.tracks.push_back({qs(info.path), info.ramp, from, to, t, easingOf(easing, qs(info.path))});
            p.setNumber(from);
        } else {
            p.setNumber(to);
        }
    };
        for (Parameter *p : l->parameters()) {
            const auto it = params.constFind(qs(p->path()));
            if (it == params.constEnd() || !p->isStored()) continue;
            const ParamInfo info = p->info();
            const QString &path = qs(info.path);
            const double delay = delayOf(delays, path);
            if (delay > 0) {
                const QString ek = Engine::timingKeyOf(easing, path);
                scheduleRecall(l->id, path, it.value(), timeOf(timing, path, fade),
                               ek.isEmpty() ? QString() : easing.value(ek).toString(), delay, path == "opacity" && showing, path == "opacity" && hiding);
                continue;
            }
            cancelScheduledRecall(l->id, path);
            if (info.ramp == ParamInfo::Ramp::Typed) { // a text typed in over its time
                TextSource &t = l->text;
                const QString target = it.value().toString();
                if (path != "text/content" || target == t.content) {
                    p->setStored(pxs::convert::fromJson(it.value()));
                    continue;
                }
                const double dur = timeOf(timing, path, fade);
                const QString from = t.shown(); // what is on screen now (a recall may interrupt another typing)
                t.content = target;
                t.stopTyping();
                if (dur > 0) {
                    t.typedFrom = from;
                    t.typeDur = dur;
                    t.typeProgress = 0;
                    t.typeCurve = int(easingOf(easing, path));
                }
                continue;
            }
            // A timecode that plays here and plays already goes on: not sent back to where it was when stored. Except to 0: a
            // position of 0 in a snapshot or a preset is a rewind, asked for
            if (path == QLatin1String("tc/position") && params.value("tc/play").toBool(true) && l->tcClock &&
                l->tcClock->playing() && it.value().toDouble() > 1e-9)
                continue;
            // A countdown or a stopwatch likewise: one that runs here and runs already goes on
            if (path == QLatin1String("clock/elapsed") && params.value("clock/play").toBool(false) && l->clockGen &&
                l->clockGen->running())
                continue;
            const bool cut = !p->isNumber() || info.ramp == ParamInfo::Ramp::Cut || (chain && path.startsWith("fx/"));
            if (path == "opacity") {
                const double target = it.value().toDouble(p->number());
                if (hiding) {
                    job.hideAtEnd = true;
                    job.finalOpacity = float(target);
                    job.hideTime = timeOf(timing, path, fade);
                }
                fadeTo(*p, showing ? 0.0 : p->number(), hiding ? 0.0 : target);
                continue;
            }
            if (cut) p->setStored(pxs::convert::fromJson(it.value()));
            else fadeTo(*p, p->number(), it.value().toDouble(p->number()));
        }
        // Its actions (Rewind, Seek To, Start…), after its values: a media rewound once its source and range are set
        for (Parameter *p : l->parameters()) {
            const auto it = params.constFind(qs(p->path()));
            if (it == params.constEnd() || p->isStored() || !p->info().action) continue;
            const double delay = delayOf(delays, qs(p->path()));
            if (delay > 0) scheduleRecall(l->id, qs(p->path()), it.value(), 0, QString(), delay);
            else p->setStored(pxs::convert::fromJson(it.value()));
        }
}

void Engine::cancelScheduledRecall(quint64 layer, const QString &path)
{
    Lock lk(&m_mutex);
    const auto found = m_deferredRecallIndex.find({layer, path});
    if (found == m_deferredRecallIndex.end()) return;
    m_deferredRecall.erase(found->second);
    m_deferredRecallIndex.erase(found);
}

void Engine::scheduleRecall(quint64 layer, const QString &path, const QJsonValue &value, double seconds,
                            const QString &easing, double delay, bool showing, bool hiding)
{
    Lock lk(&m_mutex);
    cancelScheduledRecall(layer, path);
    const double due = m_recallClock + (std::isfinite(delay) ? std::clamp(delay, 0.0, 600.0) : 0.0);
    const double duration = std::isfinite(seconds) ? std::clamp(seconds, 0.0, 600.0) : 0.0;
    auto entry = m_deferredRecall.emplace(due, DeferredRecall{layer, path, value, duration, due, easing, showing, hiding});
    m_deferredRecallIndex[{layer, path}] = entry;
}

// Runs in the same fixed-step show-clock domain as fades/animations. No timers or
// Qt queued UI callbacks: a busy interface cannot postpone a scheduled parameter.
void Engine::stepScheduledRecall(double dt)
{
    m_recallClock += std::max(0.0, dt);
    while (!m_deferredRecall.empty() && m_deferredRecall.begin()->first <= m_recallClock + 1e-9) {
        DeferredRecall value = std::move(m_deferredRecall.begin()->second);
        m_deferredRecallIndex.erase({value.layer, value.path});
        m_deferredRecall.erase(m_deferredRecall.begin());
        QJsonObject timing{{value.path, value.duration}};
        QJsonObject easing;
        if (!value.easing.isEmpty()) easing.insert(value.path, value.easing);
        if (value.layer == 0) {
            if (value.path == QLatin1String("opacity") || value.path == QLatin1String("volume")) {
                QJsonObject c{{"timing", timing}, {"easing", easing}};
                c.insert(value.path, value.value);
                applyComposition(c, 0);
            } else if (value.path.startsWith(QLatin1String("interaction/"))) {
                const quint64 id = value.path.section('/', 1, 1).toULongLong();
                const QString key = value.path.section('/', 2);
                QJsonObject t{{key, value.duration}}, curves;
                if (!value.easing.isEmpty()) curves.insert(key, value.easing);
                applyInteractionValues(id, QJsonObject{{value.path, value.value}}, t, curves, 0);
                interactionValuesTouched();
            } else {
                setParameter(0, value.path, value.value);
            }
            continue;
        }
        const int index = indexOfId(value.layer);
        if (index < 0 || isLocked(index)) continue;
        takeOverFades(value.layer, QSet<QString>{value.path});
        if (Layer *l = layer(index)) {
            if (value.path == "enable") {
                l->enabled = value.value.toBool();
                continue;
            }
            auto job = std::make_shared<FadeJob>();
            job->id = value.layer;
            if (value.showing) l->enabled = true;
            applyParams(*l, QJsonObject{{value.path, value.value}}, timing, easing, value.duration,
                        *job, value.showing, value.hiding, false);
            if (!job->done()) m_fades.push_back(std::move(job));
        }
    }
}

// A preset's recall
// Each layer's values on their way, as a snapshot's are (only these: the other values, the source, the visibility
// are left alone); the composition's level and volume with its own fade, its other values at once
// Its longest time at its own fade: the mesh it moves, and each value's delay and time
double Engine::presetLength(const Preset &p)
{
    const double fade = std::max(0.0, p.fade);
    double duration = p.geometry.isEmpty() ? 0.0 : fade;
    for (auto it = p.categories.begin(); it != p.categories.end(); ++it) {
        const int parts = it.key().section(':', 1).toInt();
        if ((parts & PartSpatial) && !(parts & PartSource) && it.value().toObject().contains("mesh"))
            duration = std::max(duration, fade);
    }
    for (const auto &value : p.values)
        duration = std::max(duration, std::max(0.0, value.delay) + std::max(0.0, value.time < 0 ? fade : value.time));
    return duration;
}

double Engine::presetDuration(quint64 id, double fadeOverride) const
{
    StepFade fade;
    fade.seconds = fadeOverride;
    return presetDuration(id, fade);
}

double Engine::presetDuration(quint64 id, const StepFade &fade) const
{
    Lock lock(&m_mutex);
    const int index = indexOfPreset(id);
    if (index < 0) return 0;
    auto p = preset(index);
    applyStepFade(p, fade);
    return presetLength(p);
}

// A step's timing on a preset (Engine::applyStepFade): a value with a time of 0 is a cut, a negative time follows the fade
void Engine::applyStepFade(Preset &p, const StepFade &fade)
{
    applyStepMode(p, fade);
    applyStepRules(p, fade);
}

static void applyStepMode(Engine::Preset &p, const StepFade &fade)
{
    if (fade.seconds < 0) return;
    const double seconds = std::clamp(fade.seconds, 0.0, 3600.0);
    switch (fade.mode) {
    case StepFade::Mode::Follow:
        p.fade = seconds;
        break;
    case StepFade::Mode::Scale: {
        const double stored = Engine::presetLength(p);
        if (stored <= 0) {
            p.fade = seconds;
            break;
        }
        const double f = seconds / stored;
        p.fade = std::max(0.0, p.fade) * f;
        for (auto &value : p.values) {
            if (value.time > 0) value.time *= f;
            value.delay = std::max(0.0, value.delay) * f;
        }
        break;
    }
    case StepFade::Mode::Uniform:
        p.fade = seconds;
        for (auto &value : p.values) {
            if (value.time > 0) value.time = seconds;
            value.delay = 0;
        }
        break;
    }
}

void Engine::recallPreset(int i, const StepFade &fade)
{
    if (fade.mode == StepFade::Mode::Follow && fade.rules.empty() && fade.curve < 0) {
        recallPreset(i, fade.seconds);
        return;
    }
    Preset p = preset(i);
    if (!p.id) return;
    applyStepFade(p, fade);
    recallPresetCopy(p);
}

void Engine::recallPreset(int i, double fadeOverride)
{
    Preset p = preset(i);
    if (fadeOverride >= 0) p.fade = fadeOverride;
    recallPresetCopy(p);
}

void Engine::recallPresetCopy(Preset p)
{
    if (!p.id) return;
    if (!p.views.isEmpty()) emit viewsRecalled(p.views);
    resumeAfterStop();
    const double fade = std::max(0.0, p.fade);
    if (!p.timelines.isEmpty()) recallTimelines(p.timelines);
    std::map<quint64, QJsonObject> meshes; // the meshes it holds, by layer: moved there below, not set at once
    for (auto it = p.categories.begin(); it != p.categories.end(); ++it) {
        const QStringList key = it.key().split(QLatin1Char(':'));
        if (key.size() != 2) continue;
        const int index = indexOfId(key[0].toULongLong());
        if (index < 0 || isLocked(index)) continue;
        QJsonObject state = it.value().toObject();
        const int parts = key[1].toInt();
        // Structural data applies first. Static values retain their live values until the
        // per-address scheduler below starts their individual delay/fade.
        state["params"] = layerJson(index).value("params");
        // Its mesh fades with the geometry below (a source rebuilt with the layer is set at once, with it)
        if ((parts & PartSpatial) && !(parts & PartSource) && state.contains("mesh")) {
            meshes[key[0].toULongLong()] = state.value("mesh").toObject();
            state.remove("mesh");
        }
        applyLayerParts(index, state, parts);
    }
    for (auto it = p.geometry.begin(); it != p.geometry.end(); ++it) meshes[it.key().toULongLong()] = it.value().toObject();
    // The mesh's points move there over the preset's fade, as a snapshot's do; another grid is set at once
    for (const auto &[id, mesh] : meshes) {
        takeOverFades(id, QSet<QString>{QStringLiteral("mesh")});
        Lock lock(&m_mutex);
        const int index = indexOfId(id);
        Layer *l = layer(index);
        if (!l || isLocked(index) || l->isViewport) continue;
        Mapping target = l->mapping;
        target.setMeshJson(mesh);
        if (fade <= 0 || target.cols != l->mapping.cols || target.rows != l->mapping.rows) {
            l->mapping.setMeshJson(mesh);
            continue;
        }
        l->mapping.meshMode = target.meshMode;
        auto job = std::make_shared<FadeJob>();
        job->id = id;
        job->mesh = true;
        job->meshFrom = l->mapping.offsets;
        job->meshTo = target.offsets;
        job->meshTime = fade;
        job->meshCurve = easingOf(QJsonObject(), QStringLiteral("mesh"));
        m_fades.push_back(std::move(job));
    }
    std::map<quint64, std::vector<const PresetValue *>> byLayer;
    for (const PresetValue &v : p.values)
        if (!v.value.isUndefined() && !v.value.isNull()) byLayer[v.layer].push_back(&v);
    for (const auto &[layerId, values] : byLayer) {
        QJsonObject params, timing, easing, delays;
        for (const PresetValue *v : values) {
            params.insert(v->path, v->value);
            if (v->time >= 0) timing.insert(v->path, v->time);
            if (!v->easing.isEmpty()) easing.insert(v->path, v->easing);
            if (v->delay > 0) delays.insert(v->path, v->delay);
        }
        if (!layerId) { // the composition
            QJsonObject c{{"timing", timing}, {"easing", easing}, {"delay", delays}};
            for (const char *k : {"opacity", "volume"})
                if (params.contains(k)) c.insert(k, params.value(k));
            applyComposition(c, fade);
            // An interaction's values ("interaction/<id>/…"): faded in the preset's time, each one's own if it has one
            std::map<quint64, QJsonObject> byInteraction;
            QJsonObject controls; // the operator's controls: they fade in the preset's time, as any value
            QJsonObject fixtureValues; // a fixture's ("fixture/<id>/intensity"): faded as a snapshot's are
            for (auto it = params.begin(); it != params.end(); ++it) {
                if (it.key().startsWith(QLatin1String("fixture/")) && it.key().count(QLatin1Char('/')) == 2) {
                    fixtureValues.insert(it.key(), it.value());
                    continue;
                }
                if (it.key().startsWith(QLatin1String("interaction/"))) {
                    byInteraction[it.key().section('/', 1, 1).toULongLong()].insert(it.key(), it.value());
                    continue;
                }
                if (it.key().startsWith(QLatin1String("control/"))) {
                    controls.insert(it.key(), it.value());
                    continue;
                }
                if (it.key() == "opacity" || it.key() == "volume") continue;
                const double delay = delayOf(delays, it.key());
                if (delay > 0) scheduleRecall(0, it.key(), it.value(), timeOf(timing, it.key(), fade),
                                              easing.value(it.key()).toString(), delay);
                else {
                    cancelScheduledRecall(0, it.key());
                    setParameter(0, it.key(), it.value());
                }
            }
            if (!controls.isEmpty()) applyStoredValues(QString(), {}, controls, timing, easing, fade, delays);
            if (!fixtureValues.isEmpty()) {
                Lock lk(&m_mutex);
                applyStoredValues(QString(), {}, fixtureValues, timing, easing, fade, delays);
            }
            if (!byInteraction.empty()) {
                {
                    Lock lk(&m_mutex);
                    for (const auto &[id, vals] : byInteraction) {
                        QJsonObject t, ez, de;
                        const QString prefix = QStringLiteral("interaction/%1/").arg(id);
                        for (auto x = vals.begin(); x != vals.end(); ++x) { // their times under their short keys
                            const QString key = x.key().mid(prefix.size());
                            if (timing.contains(x.key())) t.insert(key, timing.value(x.key()));
                            if (easing.contains(x.key())) ez.insert(key, easing.value(x.key()));
                            if (delays.contains(x.key())) de.insert(key, delays.value(x.key()));
                        }
                        applyInteractionValues(id, vals, t, ez, fade, de);
                    }
                }
                interactionValuesTouched();
            }
            continue;
        }
        const int idx = indexOfId(layerId);
        if (idx < 0 || isLocked(idx)) continue; // gone, or locked: left alone
        QSet<QString> owned;
        for (auto it = params.constBegin(); it != params.constEnd(); ++it) owned.insert(it.key());
        // A preset owns only its stored addresses. Stop drivers added since
        // capture before applying those values, preserving any other XY axis.
        {
            Lock lock(&m_mutex);
            auto current = layerAnims(layerId);
            const quint64 savedLayerId = layerId;
            const auto saved = [&, savedLayerId](const QString &path) {
                return std::any_of(p.animations.begin(), p.animations.end(), [&](const Animation &animation) {
                    if (animation.tracks.empty()) return false;
                    const auto &track = animation.tracks.front();
                    return track.holder == savedLayerId && track.drives(ss(path));
                });
            };
            bool changed = false;
            for (Animation &animation : current) {
                if (animation.tracks.empty() || !animation.tracks.front().enabled) continue;
                auto &track = animation.tracks.front();
                const auto missing = [&](const QString &path) {
                    return (owned.contains(path) || owned.contains(qs(track.path))) && !saved(path);
                };
                if (track.isPoint()) {
                    for (auto &axis : track.axes) {
                        if (!axis.enabled || !missing(qs(axis.path))) continue;
                        axis.enabled = false;
                        changed = true;
                    }
                    if (track.drivenPaths().empty()) track.enabled = false;
                } else {
                    const auto paths = track.drivenPaths();
                    if (std::any_of(paths.begin(), paths.end(), [&](const std::string &path) { return missing(qs(path)); })) {
                        track.enabled = false;
                        changed = true;
                    }
                }
            }
            if (changed) setLayerAnims(layerId, current);
        }
        takeOverFades(layerId, owned);
        Lock lk(&m_mutex);
        Layer *l = layer(idx);
        if (!l) continue;
        auto job = std::make_shared<FadeJob>();
        job->id = layerId;
        if (params.contains("enable")) {
            const double delay = delayOf(delays, QStringLiteral("enable"));
            if (delay > 0)
                scheduleRecall(layerId, QStringLiteral("enable"), params.value("enable"), 0, QString(), delay);
            else {
                cancelScheduledRecall(layerId, QStringLiteral("enable"));
                l->enabled = params.value("enable").toBool();
            }
        }
        if (params.contains("solo")) l->solo = params.value("solo").toBool();
        applyParams(*l, params, timing, easing, fade, *job, false, false, false, delays);
        if (!job->done()) m_fades.push_back(std::move(job));
    }
    // Restore the captured modulation definitions after writing static values.
    // Replace the held drivers and any RGB drivers competing for their channels.
    for (const Animation &a : p.animations) {
        if (a.tracks.empty()) continue;
        Lock lock(&m_mutex); // preserve unrelated clocks across the read/replace
        const auto &target = a.tracks.front();
        const quint64 layerId = target.holder;
        const int idx = indexOfId(layerId);
        if (idx < 0 || isLocked(idx)) continue;
        auto current = layerAnims(layerId);
        const auto paths = target.drivenPaths();
        if (!target.isPoint()) for (auto &other : current) {
            if (other.tracks.empty() || !other.tracks.front().isPoint()) continue;
            for (auto &axis : other.tracks.front().axes)
                if (std::find(paths.begin(), paths.end(), axis.path) != paths.end()) axis.enabled = false;
        }
        current.erase(std::remove_if(current.begin(), current.end(), [&](const Animation &other) {
            return !other.tracks.empty() && other.tracks.front().path != target.path &&
                   std::any_of(paths.begin(), paths.end(), [&](const std::string &path) { return other.tracks.front().drives(path); });

        }), current.end());
        const auto same = std::find_if(current.begin(), current.end(), [&](const Animation &other) {
            return !other.tracks.empty() && other.tracks.front().path == target.path;
        });
        if (same == current.end()) current.push_back(a);
        else *same = a;
        setLayerAnims(layerId, current);
    }
    if (!p.interactions.empty()) {
        std::vector<Interaction> current = interactions();
        for (const Interaction &stored : p.interactions) {
            auto found = std::find_if(current.begin(), current.end(), [&](const Interaction &it) { return it.id == stored.id; });
            if (found != current.end()) *found = stored;
            else current.push_back(stored);
        }
        setInteractions(current);
    }
    Lock lk(&m_mutex);
    m_fadeElapsed = 0;
    m_recalledPreset = p.id; // the last recall (a snapshot's recall clears it)
    noteRecallTotal();
}

// ---------------------------------------------------------------------------

int Engine::snapshotCount() const
{
    Lock lk(&m_mutex);
    return int(m_snapshots.size());
}

Engine::Snapshot Engine::snapshot(int i) const
{
    Lock lk(&m_mutex);
    return i >= 0 && i < int(m_snapshots.size()) ? resolveMedia(m_snapshots[size_t(i)]) : Snapshot();
}

int Engine::indexOfSnapshot(quint64 id) const
{
    Lock lk(&m_mutex);
    for (size_t i = 0; i < m_snapshots.size(); ++i)
        if (m_snapshots[i].id == id) return int(i);
    return -1;
}

void Engine::setSnapshot(int i, const Snapshot &m)
{
    {
        Lock lk(&m_mutex);
        if (i < 0 || i >= int(m_snapshots.size())) return;
        const quint64 id = m_snapshots[size_t(i)].id; // it keeps its identity
        m_snapshots[size_t(i)] = linkMedia(m); // its files: named by their Media Bin items
        m_snapshots[size_t(i)].id = id;
    }
    emit snapshotsChanged();
}

Engine::Snapshot Engine::captureSnapshot()
{
    Snapshot m;
    m.name = QStringLiteral("Snapshot %1").arg(snapshotCount() + 1);
    m.layers = captureLayers();
    m.composition = captureComposition();
    m.interactions = captureInteractions();
    m.fixtures = captureFixtures();
    m.timelines = captureTimelines();
    if (QSettings().value(QStringLiteral("snapshots/views"), false).toBool()) m.views = currentViews();
    m.thumbnail = grabOutput().scaled(QSize(224, 126), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return m;
}

int Engine::addSnapshot(const Snapshot &m, int at)
{
    {
        Lock lk(&m_mutex);
        if (at < 0 || at > int(m_snapshots.size())) at = int(m_snapshots.size());
        Snapshot copy = linkMedia(m);
        bool taken = !copy.id;
        for (const Snapshot &o : m_snapshots) taken = taken || o.id == copy.id;
        if (taken) copy.id = m_nextSnapshotId++;
        m_nextSnapshotId = std::max(m_nextSnapshotId, copy.id + 1);
        // In the tree: after the one before it (in its group), first otherwise
        SnapshotNode node;
        node.snapshot = copy.id;
        const quint64 before = at > 0 ? m_snapshots[size_t(at - 1)].id : 0;
        m_snapshots.insert(m_snapshots.begin() + at, copy);
        std::function<bool(std::vector<SnapshotNode> &)> place = [&](std::vector<SnapshotNode> &nodes) {
            for (size_t k = 0; k < nodes.size(); ++k) {
                if (nodes[k].snapshot && nodes[k].snapshot == before) {
                    nodes.insert(nodes.begin() + long(k) + 1, node);
                    return true;
                }
                if (!nodes[k].snapshot && !nodes[k].preset && place(nodes[k].children)) return true;
            }
            return false;
        };
        if (!before || !place(m_libraryTree)) m_libraryTree.insert(m_libraryTree.begin(), node);
        normalizeLibraryTree();
        at = indexOfSnapshot(copy.id);
    }
    emit snapshotsChanged();
    return at;
}

void Engine::removeSnapshot(int i)
{
    {
        Lock lk(&m_mutex);
        if (i < 0 || i >= int(m_snapshots.size())) return;
        m_snapshots.erase(m_snapshots.begin() + i);
        normalizeLibraryTree();
    }
    emit snapshotsChanged();
}

QJsonArray Engine::captureLayers(bool withAnimated) const
{
    Lock lk(&m_mutex);
    QJsonArray a;
    for (int i = 0; i < int(m_layers.size()); ++i) {
        if (m_layers[size_t(i)]->isViewport) continue; // a viewport has one state, not one per snapshot
        QJsonObject o = layerJson(i);
        // A value an animation of the layer drives is not held: the animation (held, with its state) gives it
        if (!withAnimated) {
            QJsonObject params = o.value("params").toObject();
            for (const Animation &an : m_layers[size_t(i)]->anims)
                for (const pxanim::Track &t : an.tracks)
                    for (const auto &path : t.drivenPaths()) params.remove(qs(path));
            o["params"] = params;
        }
        o["included"] = true;
        // A video starts again from its in point on recall: rewind is held by default. It has no live value (an
        // action, not a state), so the default is what a new snapshot holds; an update keeps what the snapshot holds.
        // Not for the undo of a recall (every value as it was), nor for a stream (it has no start to go back to).
        const QJsonObject source = o.value("source").toObject();
        if (!withAnimated && source.value("type").toString() == QLatin1String("video") && !source.value("live").toBool()) {
            QJsonObject params = o.value("params").toObject();
            params[QStringLiteral("rewind")] = true;
            o["params"] = params;
        }
        a.append(o);
    }
    return a;
}

QJsonArray Engine::captureRecallLayers(int snapshotIndex) const
{
    Lock lk(&m_mutex);
    if (snapshotIndex < 0 || snapshotIndex >= int(m_snapshots.size())) return {};
    const QJsonArray &states = m_snapshots[size_t(snapshotIndex)].layers;
    if (states.isEmpty()) return {}; // composition-only and interaction-only recalls don't touch layers

    QSet<quint64> named, included;
    for (const QJsonValue &v : states) {
        const QJsonObject o = v.toObject();
        const quint64 id = o.value(QStringLiteral("id")).toString().toULongLong();
        named.insert(id); // even excluded states protect their layers from hideOthers
        if (o.value(QStringLiteral("included")).toBool(true) && !o.value(QStringLiteral("viewport")).toBool())
            included.insert(id);
    }

    QJsonArray result;
    for (int i = 0; i < int(m_layers.size()); ++i) {
        const Layer &l = *m_layers[size_t(i)];
        if (l.isViewport || isLocked(i)) continue; // recall also skips locked/viewport layers
        const bool touchedByState = included.contains(l.id);
        const bool hiddenByRecall = !named.contains(l.id) && l.enabled;
        if (!touchedByState && !hiddenByRecall) continue;

        // This is an undo, not a snapshot capture: animation-driven values
        // must be preserved exactly as they were just before the cue.
        QJsonObject o = layerJson(i);
        o[QStringLiteral("included")] = true;
        QJsonArray animations = o.value("anims").toArray();
        for (size_t k = 0; k < l.anims.size(); ++k) {
            const Animation &a = l.anims[k];
            if (a.tracks.empty()) continue;
            QJsonObject state = animations[int(k)].toObject(); // reuse the serialized keys from layerJson
            state["_undo_clock"] = a.clock;
            state["_undo_oscillator_offset"] = a.oscillatorOffset;
            state["_undo_reversed"] = a.reversed;
            if (std::isfinite(a.tracks.front().captured)) state["_undo_captured"] = a.tracks.front().captured;
            const auto &rgb = a.tracks.front().capturedRgb;
            if (std::all_of(rgb.begin(), rgb.end(), [](double v) { return std::isfinite(v); }))
                state["_undo_captured_rgb"] = QJsonArray{rgb[0], rgb[1], rgb[2]};
            if (a.tracks.front().isPoint()) {
                QJsonArray xy;
                for (const auto &axis : a.tracks.front().axes)
                    xy.append(std::isfinite(axis.captured) ? QJsonValue(axis.captured) : QJsonValue());
                state["_undo_captured_xy"] = xy;
            }
            animations[int(k)] = state;
        }
        if (!animations.isEmpty()) o["anims"] = animations; // Undo-only metadata, never project/snapshot JSON
        result.append(o);
    }
    for (quint64 id : included)
        if (indexOfId(id) < 0) result.append(QJsonObject{{"id", QString::number(id)}, {"_undo_missing", true}});
    return result;
}

QJsonArray Engine::captureRecallLayersById(quint64 snapshotId) const
{
    Lock lk(&m_mutex);
    return captureRecallLayers(indexOfSnapshot(snapshotId));
}

void Engine::restoreRecallLayers(const QJsonArray &states)
{
    Lock lock(&m_mutex);
    QJsonArray existing;
    for (const QJsonValue &value : states) {
        const QJsonObject state = value.toObject();
        if (!state.value("_undo_missing").toBool()) { existing.append(value); continue; }
        const quint64 id = state.value("id").toString().toULongLong();
        takeOverFades(id, {}, true);
        auto pending = m_deferredRecallIndex.lower_bound({id, QString()});
        while (pending != m_deferredRecallIndex.end() && pending->first.first == id) {
            m_deferredRecall.erase(pending->second);
            pending = m_deferredRecallIndex.erase(pending);
        }
        const int index = indexOfId(id);
        if (index >= 0) removeLayer(index);
    }
    applyLayers(existing, 0);
    for (const QJsonValue &value : states) {
        const QJsonObject state = value.toObject();
        if (!state.value("included").toBool(true)) continue;
        const quint64 id = state.value("id").toString().toULongLong();
        std::vector<Animation> animations;
        for (const QJsonValue &entry : state.value("anims").toArray()) {
            const QJsonObject saved = entry.toObject();
            Animation a = layerAnimFromJson(saved, id);
            if (a.tracks.empty() || a.tracks.front().path.empty()) continue;
            a.state = animStateFromJson(saved);
            a.clock = saved.value("_undo_clock").toDouble(saved.value("clock").toDouble());
            a.oscillatorOffset = saved.value("_undo_oscillator_offset").toDouble();
            a.reversed = saved.value("_undo_reversed").toBool();
            if (saved.contains("_undo_captured")) a.tracks.front().captured = saved.value("_undo_captured").toDouble();
            const auto rgb = saved.value("_undo_captured_rgb").toArray();
            if (rgb.size() == 3) for (int c = 0; c < 3; ++c) a.tracks.front().capturedRgb[c] = rgb[c].toDouble();
            const auto xy = saved.value("_undo_captured_xy").toArray();
            if (xy.size() == 2 && a.tracks.front().isPoint()) for (int c = 0; c < 2; ++c)
                if (xy[c].isDouble()) a.tracks.front().axes[size_t(c)].captured = xy[c].toDouble();
            animations.push_back(std::move(a));
        }
        restoreLayerAnims(id, std::move(animations));
    }
}

// What the recall that was just made lasts: its longest fade, delayed value, transition (lock held)
void Engine::noteRecallTotal()
{
    double total = 0;
    for (const auto &job : m_fades)
        if (job->elapsed <= 0) total = std::max(total, job->longest()); // this recall's, not the older ones
    for (const auto &[id, t] : m_transitions) total = std::max(total, t->duration - t->elapsed);
    if (m_compFade.opacity && m_compFade.opacityElapsed <= 0) total = std::max(total, m_compFade.opacityDur);
    if (m_compFade.volume && m_compFade.volumeElapsed <= 0) total = std::max(total, m_compFade.volumeDur);
    for (const InteractionFade &f : m_interactionFades)
        if (f.elapsed <= 0) total = std::max(total, f.time);
    for (const auto &[due, v] : m_deferredRecall)
        total = std::max(total, std::max(0.0, due - m_recallClock) + v.duration);
    m_recallTotal = total;
}

Engine::RecallProgress Engine::recallProgress() const
{
    Lock lk(&m_mutex);
    RecallProgress r;
    r.snapshot = m_recalledPreset ? 0 : m_recalledSnapshot;
    r.preset = m_recalledPreset;
    r.total = m_recallTotal;
    r.elapsed = m_fades.empty() && m_deferredRecall.empty() && m_transitions.empty() && !m_compFade.opacity && !m_compFade.volume ? m_recallTotal
                                                                                                  : m_fadeElapsed;
    return r;
}

bool Engine::isFading() const
{
    Lock lk(&m_mutex);
    return !m_fades.empty() || !m_deferredRecall.empty();
}

QJsonObject Engine::captureComposition() const
{
    return QJsonObject{{"included", true}, {"opacity", compositionOpacityTarget()}, {"volume", double(audioVolume())}};
}

void Engine::applyComposition(const QJsonObject &c, double fade)
{
    Lock lock(&m_mutex);
    if (c.isEmpty() || !c.value("included").toBool(true)) return;
    const QJsonObject timing = c.value("timing").toObject();
    const QJsonObject delays = c.value("delay").toObject();
    auto time = [&](const QString &key) {
        const QJsonValue v = timing.value(key);
        return v.isDouble() ? std::clamp(v.toDouble(), 0.0, 600.0) : std::max(0.0, fade);
    };
    const QJsonObject easing = c.value("easing").toObject();
    auto curve = [&](const QString &key) { return int(easingOf(easing, key)); };
    bool hasOpacity = c.contains("opacity"), hasVolume = c.contains("volume");
    if (hasOpacity) {
        const double delay = delayOf(delays, QStringLiteral("opacity"));
        if (delay > 0) {
            m_compFade.opacity = false;
            m_compositionOpacityTarget = m_compositionOpacity.load();
            m_compositionOpacitySpeed = 0;
            scheduleRecall(0, QStringLiteral("opacity"), c.value("opacity"), timeOf(timing, QStringLiteral("opacity"), fade),
                           easing.value(QStringLiteral("opacity")).toString(), delay);
            hasOpacity = false;
        } else cancelScheduledRecall(0, QStringLiteral("opacity"));
    }
    if (hasVolume) {
        const double delay = delayOf(delays, QStringLiteral("volume"));
        if (delay > 0) {
            m_compFade.volume = false;
            scheduleRecall(0, QStringLiteral("volume"), c.value("volume"), timeOf(timing, QStringLiteral("volume"), fade),
                           easing.value(QStringLiteral("volume")).toString(), delay);
            hasVolume = false;
        } else cancelScheduledRecall(0, QStringLiteral("volume"));
    }
    const double opacity = std::clamp(c.value("opacity").toDouble(1), 0.0, 1.0);
    const float volume = float(std::clamp(c.value("volume").toDouble(1), 0.0, 2.0));
    const double opacityDur = time(QStringLiteral("opacity")), volumeDur = time(QStringLiteral("volume"));
    if (hasOpacity && opacityDur <= 0) fadeCompositionOpacity(opacity, 0);
    if (hasVolume && volumeDur <= 0) setAudioVolume(volume);
    // A value the snapshot holds stops the fade another snapshot gives it; the other one goes on
    Lock lk(&m_mutex);
    CompositionFade &f = m_compFade;
    if (hasOpacity) {
        f.opacity = opacityDur > 0;
        f.opacityElapsed = 0;
        f.opacityFrom = m_compositionOpacity.load();
        f.opacityTo = opacity;
        f.opacityDur = opacityDur;
        f.opacityCurve = curve(QStringLiteral("opacity"));
    }
    if (hasVolume) {
        f.volume = volumeDur > 0;
        f.volumeElapsed = 0;
        f.volumeFrom = m_audio->volume();
        f.volumeTo = volume;
        f.volumeDur = volumeDur;
        f.volumeCurve = curve(QStringLiteral("volume"));
    }
}

void Engine::stepCompositionFade(double dt)
{
    CompositionFade &f = m_compFade;
    dt = std::max(0.0, dt);
    if (f.opacity) {
        f.opacityElapsed += dt;
        const double p = progress(f.opacityElapsed, f.opacityDur, EasingCurve(f.opacityCurve));
        m_compositionOpacityTarget = mixd(f.opacityFrom, f.opacityTo, p);
        m_compositionOpacitySpeed = 0; // the frame takes it as it is
        if (f.opacityElapsed >= f.opacityDur) f.opacity = false;
    }
    if (f.volume) {
        f.volumeElapsed += dt;
        const double p = progress(f.volumeElapsed, f.volumeDur, EasingCurve(f.volumeCurve));
        m_audio->setVolume(mixf(f.volumeFrom, f.volumeTo, p));
        if (f.volumeElapsed >= f.volumeDur) f.volume = false;
    }
}

void Engine::recallSnapshot(int i, double fadeOverride)
{
    auto copy = snapshot(i);
    if (fadeOverride >= 0) copy.fade = fadeOverride;
    recallSnapshotCopy(copy, i);
}

void Engine::recallSnapshot(int i, const StepFade &fade)
{
    auto copy = snapshot(i);
    applyStepFade(copy, fade);
    recallSnapshotCopy(copy, i);
}

bool Engine::recallSnapshotById(quint64 id, const StepFade &fade)
{
    Snapshot m;
    int i;
    {
        Lock lk(&m_mutex);
        i = indexOfSnapshot(id);
        if (i < 0) return false;
        m = resolveMedia(m_snapshots[size_t(i)]);
    }
    applyStepFade(m, fade);
    recallSnapshotCopy(m, i);
    return true;
}

bool Engine::recallSnapshotById(quint64 id, double fadeOverride)
{
    Snapshot m;
    int i;
    {
        Lock lk(&m_mutex);
        i = indexOfSnapshot(id);
        if (i < 0) return false;
        m = resolveMedia(m_snapshots[size_t(i)]);
    }
    if (fadeOverride >= 0) m.fade = fadeOverride;
    recallSnapshotCopy(m, i);
    return true;
}

void Engine::recallSnapshotCopy(const Snapshot &m, int i)
{
    if (!m.id) return;
    resumeAfterStop();
    journal(QStringLiteral("snapshot_recall"), m.name);
    { // the snapshot recalled last, even one with nothing in it (its progress is then done)
        Lock lk(&m_mutex);
        m_recalledSnapshot = m.id;
        m_recalledPreset = 0;
    }
    if (!m.views.isEmpty()) emit viewsRecalled(m.views);
    recallTimelines(m.timelines, true);
    // A snapshot is the whole scene: the layers it does not hold (none at all, even) are switched off. What holds only a
    // few values is a preset
    applyLayers(m.layers, m.fade, true);
    applyComposition(m.composition, m.fade);
    applyInteractions(m.interactions, m.fade);
    applyFixtures(m.fixtures, m.fade, true);
    {
        Lock lk(&m_mutex);
        m_recalledSnapshot = m.id;
        m_recalledPreset = 0;
        noteRecallTotal();
    }
    emit snapshotRecalled(i);
}

// A layer's animations as a snapshot holds them: their settings and their transport (playing, paused where it was,
// stopped). One that plays now and in the snapshot goes on from where it is, with the snapshot's settings; one the
// snapshot does not have stops, and stays in the layer (lock held)
void Engine::recallLayerAnims(Layer &l, const QJsonArray &stored)
{
    std::vector<Animation> next;
    QHash<QString, QJsonObject> want;
    for (const QJsonValue &v : stored) {
        const QJsonObject o = v.toObject();
        Animation a = layerAnimFromJson(o, l.id);
        if (a.tracks.empty() || a.tracks.front().path.empty() || want.contains(qs(a.tracks.front().path))) continue;
        want.insert(qs(a.tracks.front().path), o);
        next.push_back(a);
    }
    for (const Animation &a : l.anims)
        if (!a.tracks.empty() && !want.contains(qs(a.tracks.front().path))) next.push_back(a);
    assignLayerAnims(l, next);
    for (Animation &a : l.anims) {
        const QString &param = qs(a.tracks.front().path);
        const auto it = want.constFind(param);
        const pxtime::State to = it == want.constEnd() ? pxtime::State::Stopped : animStateFromJson(it.value());
        if (to == a.state && to != pxtime::State::Paused) continue;
        if (to == pxtime::State::Stopped || !a.tracks.front().enabled) {
            controlLocked(&a, pxtime::Action::Stop, 0, a.loop, a.repeat, &l);
        } else if (to == pxtime::State::Playing) {
            controlLocked(&a, pxtime::Action::Play, 0, a.loop, a.repeat, &l); // a paused one goes on
        } else { // paused where the snapshot has it
            controlLocked(&a, pxtime::Action::Pause, 0, a.loop, a.repeat, &l);
            controlLocked(&a, pxtime::Action::Seek, it.value().value("clock").toDouble(0), a.loop, a.repeat, &l);
        }
    }
}

void Engine::applyLayers(const QJsonArray &layers, double fade, bool hideOthers)
{
    fade = std::max(0.0, fade);
    QSet<quint64> named; // the layers the state speaks of (left out or not)
    for (const QJsonValue &v : layers) named.insert(v.toObject().value("id").toString().toULongLong());
    // The snapshots still running go on: this recall stops their fades only for the values it sets itself
    // (from where they are now), and leaves them the others
    auto takeOver = [this](quint64 id, const QSet<QString> &paths, bool all = false) { takeOverFades(id, paths, all); };
    std::vector<std::shared_ptr<FadeJob>> jobs;
    for (const QJsonValue &value : layers) {
        QJsonObject o = value.toObject();
        if (!o.value("included").toBool(true) || o.value("viewport").toBool()) continue;
        const quint64 id = o.value("id").toString().toULongLong();
        const QJsonObject timing = o.value("timing").toObject(), easing = o.value("easing").toObject();
        const QJsonObject delays = o.value("delay").toObject();
        const QJsonObject params = o.value("params").toObject();
        // Source replacement must not install delayed target values as its initial state.
        // Common addresses retain their live value; new-source-only addresses retain the source default.
        auto incomingState = [&](const QJsonObject &live) {
            QJsonObject state = o, initial = params;
            for (auto it = o.begin(); it != o.end(); ++it)
                state[it.key()] = it.value();
            for (auto it = params.begin(); it != params.end(); ++it)
                initial[it.key()] = it.value();
            const QJsonObject previous = live.value("params").toObject();
            for (auto it = params.begin(); it != params.end(); ++it) {
                if (delayOf(delays, it.key()) <= 0)
                    continue;
                if (previous.contains(it.key()))
                    initial.insert(it.key(), previous.value(it.key()));
                else
                    initial.remove(it.key());
            }
            // A cue can replace the source without rewiring the layer's projection.
            if (!live.isEmpty()) {
                for (const QString &key : {QStringLiteral("is_mapping_zone"), QStringLiteral("mapping_zone")}) {
                    if (live.contains(key)) state[key] = live.value(key);
                    else state.remove(key);
                }
            }
            state.insert("params", initial);
            if (delayOf(delays, "opacity") > 0 && params.contains("opacity"))
                state.insert("enable", live.value("enable").toBool(false));
            return state;
        };
        auto scheduleIncoming = [&] {
            Lock lock(&m_mutex);
            for (auto it = params.begin(); it != params.end(); ++it) {
                const double delay = delayOf(delays, it.key());
                if (delay > 0) {
                    const QString ek = timingKeyOf(easing, it.key());
                    const Layer *live = layer(indexOfId(id));
                    const bool visible = o.value("enable").toBool(true);
                    scheduleRecall(id, it.key(), it.value(), timeOf(timing, it.key(), fade), easing.value(ek).toString(), delay,
                                   it.key() == "opacity" && live && visible && !live->enabled,
                                   it.key() == "opacity" && live && !visible && live->enabled);
                } else cancelScheduledRecall(id, it.key());
            }
        };
        // The layer is found by its id in every step below: its index may change between them (another thread may
        // edit the list meanwhile)
        int idx;
        bool locked;
        QJsonObject cur;
        {
            Lock lk(&m_mutex);
            idx = indexOfId(id);
            locked = idx >= 0 && isLocked(idx);
            if (idx >= 0 && !locked) cur = layerJson(idx);
        }
        if (locked) continue; // a locked layer is not changed by a snapshot
        if (idx < 0 && !o.contains("source") && !o.value("group").toBool())
            continue;
        if (idx < 0) { // removed since: recreated at its place in the snapshot's order (its animations as the snapshot has them)
            takeOver(id, {}, true);
            int where = -1;
            {
                Lock lk(&m_mutex);
                int pos = 0;
                while (pos < layers.size() && layers.at(pos).toObject().value("id").toString().toULongLong() != id) ++pos;
                // Right after the nearest layer before it in the snapshot that still exists (the ones before it were already
                // put back); else right before the nearest one after it
                for (int k = pos - 1; k >= 0 && where < 0; --k) {
                    const int found = indexOfId(layers.at(k).toObject().value("id").toString().toULongLong());
                    if (found >= 0) where = found + 1;
                }
                for (int k = pos + 1; k < layers.size() && where < 0; ++k) {
                    const int found = indexOfId(layers.at(k).toObject().value("id").toString().toULongLong());
                    if (found >= 0) where = found;
                }
            }
            const int at = insertLayerJson(where >= 0 ? where : layerCount(), incomingState({}));
            scheduleIncoming();
            Lock lk(&m_mutex);
            if (Layer *l = layer(at))
                if (o.contains("anims"))
                    recallLayerAnims(*l, o.value("anims").toArray());
            continue;
        }
        const QJsonObject curSrc = cur.value("source").toObject(),
                          src = o.contains("source") ? o.value("source").toObject() : curSrc;
        // Material identity is an assignment, not a media reload. Restore it
        // before resolving this layer's parameter handles and fade tracks.
        if (curSrc.value("type") == QLatin1String("model") && src.value("type") == QLatin1String("model") &&
            curSrc.value("material") != src.value("material"))
            setModelMaterial(idx, src.value("material").toString().toULongLong());
        const bool group = o.value("group").toBool(cur.value("group").toBool());
        auto job = std::make_shared<FadeJob>();
        job->id = id;
        // A number on its way from `from` to the snapshot's, in its time; at once when it has none
        auto fadeTo = [&](Parameter &p, double from, double to) {
            const ParamInfo info = p.info();
            const double t = timeOf(timing, qs(info.path), fade);
            if (t > 0 && std::abs(to - from) > 1e-12) {
                job->tracks.push_back({qs(info.path), info.ramp, from, to, t, easingOf(easing, qs(info.path))});
                p.setNumber(from);
            } else {
                p.setNumber(to);
            }
        };
        if (!group && (curSrc.value("type") != src.value("type") || curSrc.value("layer") != src.value("layer") ||
                       curSrc.value("tap") != src.value("tap") || curSrc.value("uri") != src.value("uri") ||
                       curSrc.value("psd_layer") != src.value("psd_layer") || curSrc.value("clock") != src.value("clock") ||
                       curSrc.value("timecode") != src.value("timecode") ||
                       curSrc.value("sequence") != src.value("sequence") || curSrc.value("live") != src.value("live") ||
                       curSrc.value("rtsp_tcp") != src.value("rtsp_tcp") ||
                       (src.value("type") == QLatin1String("tox") && curSrc.value("inputs") != src.value("inputs")) ||
                       QDir::cleanPath(curSrc.value("path").toString()) != QDir::cleanPath(src.value("path").toString()))) {
            // Another media: it comes in with the layer's transition over the source's time (the snapshot's
            // fade unless it has its own), or at once for a cut
            const double t = timeOf(timing, QStringLiteral("file"), fade);
            takeOver(id, {}, true);
            // The layer is made again with its new source: its animations go from where they were to the snapshot's
            // (one that plays in both goes on, not restarted)
            std::vector<Animation> anims;
            {
                Lock lk(&m_mutex);
                Layer *l = layer(indexOfId(id));
                if (!l) continue; // removed meanwhile
                anims = l->anims;
            }
            auto keepAnims = [this, id, &anims, &o] {
                Lock lk(&m_mutex);
                if (Layer *l = layer(indexOfId(id))) {
                    l->anims = anims;
                    if (o.contains("anims"))
                        recallLayerAnims(*l, o.value("anims").toArray());
                }
            };
            if (t <= 0) {
                replaceLayerById(id, incomingState(cur));
                scheduleIncoming();
                keepAnims();
                continue;
            }
            startSourceTransition(id, incomingState(cur), t);
            scheduleIncoming();
            keepAnims();
            // The layer now holds the snapshot's state; where it is, how it looks and its level move there from the
            // outgoing one's over their times, as they would with the same source
            Lock lk(&m_mutex);
            Layer *l = layer(indexOfId(id));
            const auto tr = m_transitions.find(id);
            if (!l || tr == m_transitions.end()) continue;
            Layer &old = *tr->second->from;
            for (Parameter *p : l->parameters()) {
                const QString &path = qs(p->path());
                if (delayOf(delays, path) > 0) continue;
                const bool carried = (partOf(path) & (PartRoi | PartColor | PartSpatial | PartCompositing)) || path == "volume";
                Parameter *q = carried && p->isNumber() && p->info().ramp != ParamInfo::Ramp::Cut ? old.parameter(path) : nullptr;
                if (!q) continue;
                fadeTo(*p, path == "opacity" && !old.enabled ? 0.0 : q->number(), p->number());
            }
            job->routing = true;
            job->routeFrom = old.viewportOpacity;
            job->routeTo = l->viewportOpacity;
            job->routeTime = timeOf(timing, QStringLiteral("viewports"), fade);
            job->routeCurve = easingOf(easing, QStringLiteral("viewports"));
            if (old.mapping.cols == l->mapping.cols && old.mapping.rows == l->mapping.rows) {
                job->mesh = true;
                job->meshFrom = old.mapping.offsets;
                job->meshTo = l->mapping.offsets;
                job->meshTime = timeOf(timing, QStringLiteral("mesh"), fade);
                job->meshCurve = easingOf(easing, QStringLiteral("mesh"));
            }
            fadeMasks(*job, *l, old.masks, l->masks, timeOf(timing, QStringLiteral("masks"), fade), easingOf(easing, QStringLiteral("masks")));
            stepJob(*job, *l);
            if (!job->done()) jobs.push_back(job);
            continue;
        }
        // Another chain of effects: at once, with its values
        const bool chain =
            o.contains("fx") && effectPaths(cur.value("fx").toArray()) != effectPaths(o.value("fx").toArray());
        if (chain) setEffectsJsonById(id, o.value("fx").toArray());

        // The values this state sets: their fades from other snapshots stop here
        QSet<QString> owned;
        for (auto it = params.constBegin(); it != params.constEnd(); ++it) owned.insert(it.key());
        if (o.contains("viewports"))
            owned << QStringLiteral("viewports");
        if (o.contains("enable"))
            owned << QStringLiteral("opacity");
        if (o.contains("mesh")) owned << QStringLiteral("mesh");
        if (o.contains("masks"))
            owned << QStringLiteral("masks");
        takeOver(id, owned);

        Lock lk(&m_mutex);
        Layer *l = layer(indexOfId(id));
        if (!l) continue;
        if (l->type == SourceType::Tox) {
            const ToxSettings saved = ToxSettings::fromJson(src);
            QSet<QString> exposed;
            if (l->toxPlayer) for (const ToxControl &control : l->toxPlayer->controls()) exposed.insert(control.id);
            for (auto it = saved.values.begin(); it != saved.values.end(); ++it)
                if (!exposed.contains(it.key())) l->tox.values[it.key()] = it.value();
            l->applyTox();
        }
        l->name = o.value("name").toString(l->name);
        if (o.contains("anims"))
            recallLayerAnims(*l, o.value("anims").toArray());
        if (!group && o.contains("mask"))
            l->color.maskLayer = o.value("mask").toString().toULongLong();
        if (o.contains("matte"))
            l->matte = LayerMatte::fromJson(o.value("matte").toObject());
        const QJsonArray fx = o.value("fx").toArray();
        for (size_t k = 0; k < l->effects.size() && int(k) < fx.size(); ++k) { // their masks
            const QJsonObject e = fx[int(k)].toObject();
            l->effects[k]->maskLayer = e.value("mask").toString().toULongLong();
            l->effects[k]->maskStage = e.value("mask_stage").toInt(-1);
        }
        // Visibility: shown at once and faded in from 0, or faded out then hidden
        const bool visible = o.value("enable").toBool(l->enabled);
        const bool showing = visible && !l->enabled, hiding = !visible && l->enabled;
        if (showing && !(params.contains("opacity") && delayOf(delays, "opacity") > 0)) l->enabled = true;
        applyParams(*l, params, timing, easing, fade, *job, showing, hiding, chain, delays);
        if (hiding && !params.contains("opacity")) { // no level of its own: faded out from where it is
            job->hideAtEnd = true;
            job->finalOpacity = l->opacity;
            job->hideTime = timeOf(timing, QStringLiteral("opacity"), fade);
            if (Parameter *p = l->parameter(QStringLiteral("opacity"))) fadeTo(*p, p->number(), 0.0);
        }
        // Which viewports it is drawn in: a snapshot can send a layer to another projector
        job->routing = o.contains("viewports");
        job->routeFrom = l->viewportOpacity;
        job->routeTo.clear();
        const QJsonObject vo = o.value("viewports").toObject();
        for (auto v = vo.begin(); v != vo.end(); ++v) job->routeTo[v.key().toULongLong()] = float(std::clamp(v.value().toDouble(1.0), 0.0, 1.0));
        job->routeTime = timeOf(timing, QStringLiteral("viewports"), fade);
        job->routeCurve = easingOf(easing, QStringLiteral("viewports"));
        // The mesh's points: they move there on the same grid, another grid is set at once
        if (o.contains("mesh") && !l->isViewport) {
            Mapping target = l->mapping;
            target.setMeshJson(o.value("mesh").toObject());
            l->mapping.meshMode = target.meshMode;
            if (target.cols == l->mapping.cols && target.rows == l->mapping.rows) {
                job->mesh = true;
                job->meshFrom = l->mapping.offsets;
                job->meshTo = target.offsets;
                job->meshTime = timeOf(timing, QStringLiteral("mesh"), fade);
                job->meshCurve = easingOf(easing, QStringLiteral("mesh"));
            } else {
                l->mapping.setMeshJson(o.value("mesh").toObject());
            }
        }
        // Its masks (none when the snapshot has none): the same shapes move there, others are set at once
        const std::vector<Mask> masksTo = masks::fromJson(o.value("masks").toArray(), m_compSize);
        if (o.contains("masks") && masksTo != l->masks)
            fadeMasks(*job, *l, l->masks, masksTo, timeOf(timing, QStringLiteral("masks"), fade), easingOf(easing, QStringLiteral("masks")));
        // A whole snapshot that holds no masks switches the layer's masks off: they stay, ready to be switched on again, and
        // do not cut the picture of a scene that has none.
        else if (hideOthers && !o.contains("masks")) {
            bool any = false;
            for (Mask &mask : l->masks) {
                any |= mask.enabled;
                mask.enabled = false;
            }
            if (any) ++l->masksRevision;
        }
        stepJob(*job, *l);
        if (!job->done()) jobs.push_back(job);
    }
    fixLayerReferences(); // layers re-created or sources changed: no reference left dangling or looping
    Lock lk(&m_mutex);
    // The layers the snapshot does not know (created since): faded out with the snapshot's fade, then hidden
    if (hideOthers)
        for (auto &lp : m_layers) {
            Layer &l = *lp;
            if (l.isViewport || named.contains(l.id) || !l.enabled || isLocked(indexOfId(l.id))) continue;
            takeOver(l.id, {QStringLiteral("opacity")}); // only its opacity: what other snapshots fade on it goes on
            if (fade <= 0) {
                l.enabled = false;
                continue;
            }
            auto job = std::make_shared<FadeJob>();
            job->id = l.id;
            job->tracks.push_back({QStringLiteral("opacity"), ParamInfo::Ramp::Linear, l.opacity, 0.0, fade, EasingCurve::EaseInOut});
            job->finalOpacity = l.opacity;
            job->hideAtEnd = true;
            job->hideTime = fade;
            jobs.push_back(job);
        }
    for (auto &j : jobs) m_fades.push_back(std::move(j));
    m_fadeElapsed = 0;
}

// Emergency stop for the operator (Escape in any NyxMap window). Stop every pending
// cue before touching the rendered state, to prevent the cue clock from issuing another
// recall after the stop. The UI can be on a different thread from rendering; all
// affected layer/transition/animation state is protected by the engine mutex.
void Engine::stopShowPlayback()
{
    onSequencer([](auto &sq) { sq.stopAll(); });
    Lock lk(&m_mutex);
    m_emergencyHeld = true;
    updateTimeScale();
    // Keep the current picture and numbers rather than fast-forwarding a snapshot.
    m_fades.clear();
    m_deferredRecall.clear();
    m_deferredRecallIndex.clear();
    m_interactionFades.clear();
    m_actionFades.clear();
    m_compFade.opacity = false;
    m_compFade.volume = false;
    m_fadeElapsed = m_recallTotal;
    m_compositionOpacityTarget = m_compositionOpacity.load();
    m_compositionOpacitySpeed = 0; // hold the current fader value
    m_blackTarget = m_blackLevel;  // freeze a running blackout transition
    m_blackSpeed = 0;
    for (Animation &a : m_animations) {
        a.state = pxtime::State::Stopped;
        a.clock = 0;
        a.oscillatorOffset = 0;
        a.reversed = false;
    }
    for (auto &lp : m_layers) {
        Layer &l = *lp;
        for (Animation &a : l.anims) {
            a.state = pxtime::State::Stopped;
            a.clock = 0;
            a.oscillatorOffset = 0;
            a.reversed = false;
        }
        if (l.hasTransport()) l.playing = false;
        if (l.tcClock) l.tcClock->setPlaying(false);
        if (l.toxPlayer) { l.tox.playing = false; l.applyTox(); }
        l.text.writePlaying = false; // a text being written: held where the pen is
        if (l.clockGen) l.clockGen->pause(); // a countdown, a stopwatch: held where they are
        if (l.text.typeDur > 0) {
            l.text.content = l.text.shown();
            l.text.stopTyping();
        }
    }
    // Source transitions in progress end now, as they would at their end: the outgoing source goes, the incoming one is
    // shown alone, at its full level
    for (auto &[id, transition] : m_transitions) endTransition(layer(indexOfId(id)), std::move(transition));
    m_transitions.clear();
    // Cancel filter tails and input events already queued before Escape.
    resetInteractionRuntime();
    // Halt an independent audio blackout/ramp at the current gain, too.
    m_audio->fadeTo(m_audio->fadeLevel(), 0);
}

// Every number moves on its own time, each snapshot on its own clock; a layer that fades out is hidden once its
// opacity got there
void Engine::stepFade(double dt)
{
    dt = std::max(0.0, dt);
    m_fadeElapsed += dt;
    for (auto it = m_fades.begin(); it != m_fades.end();) {
        FadeJob &job = **it;
        job.elapsed += dt;
        Layer *l = nullptr;
        for (auto &x : m_layers)
            if (x->id == job.id) l = x.get();
        if (!l) {
            it = m_fades.erase(it);
            continue;
        }
        stepJob(job, *l);
        it = job.done() ? m_fades.erase(it) : it + 1;
    }
}

// What an animation drives stays as it sets it: the fades leave that value to it
void Engine::releaseFromFades(quint64 layer, const QString &path)
{
    for (const auto &job : m_fades) {
        if (job->id != layer) continue;
        auto &t = job->tracks;
        t.erase(std::remove_if(t.begin(), t.end(), [&](const FadeTrack &x) { return x.path == path; }), t.end());
        if (path == QLatin1String("opacity")) job->opacityReleased = true;
    }
    m_actionFades.erase(std::remove_if(m_actionFades.begin(), m_actionFades.end(),
                                       [&](const ActionFade &f) { return f.layer == layer && f.path == path; }),
                        m_actionFades.end());
}

// Split a coarse tick at each execution deadline. A delayed fade receives only the
// time after its own deadline, so a late frame never adds a frame of drift to every delay.
void Engine::stepShowRecalls(double dt)
{
    dt = std::isfinite(dt) ? std::max(0.0, dt) : 0.0;
    const double end = m_recallClock + dt;
    double remaining = dt;
    auto advance = [&](double delta) {
        stepFade(delta);
        stepInteractionFades(delta);
        stepActionFades(delta);
        stepTransitions(delta);
        stepTypewriters(delta);
        stepCompositionFade(delta);
        stepAnimations(delta);
        m_recallClock += delta;
    };
    while (!m_deferredRecall.empty() && m_deferredRecall.begin()->first <= end + 1e-9) {
        const double slice = std::min(remaining, std::max(0.0, m_deferredRecall.begin()->first - m_recallClock));
        advance(slice);
        remaining = std::max(0.0, remaining - slice);
        stepScheduledRecall(0);
    }
    advance(remaining);
}

// The snapshots and presets on their way, at their end now: their fades, their values still to come after a delay, the
// texts typed, the transitions. The timelines keep their own time (a sequence catching up a jump: Sequencer tracking)
void Engine::finishRecalls()
{
    Lock lk(&m_mutex);
    constexpr double kAll = 1e7;
    auto finish = [&] {
        stepFade(kAll);
        stepInteractionFades(kAll);
        stepActionFades(kAll);
        stepTransitions(kAll);
        stepTypewriters(kAll);
        stepCompositionFade(kAll);
    };
    while (!m_deferredRecall.empty()) {
        m_recallClock = std::max(m_recallClock, m_deferredRecall.begin()->first);
        finish();
        stepScheduledRecall(0);
    }
    finish();
}

void Engine::advanceFades(double dt)
{
    Lock lk(&m_mutex);
    stepShowRecalls(dt);
}

void Engine::stepTypewriters(double dt)
{
    for (auto &lp : m_layers) {
        TextSource &t = lp->text;
        if (t.writePlaying) {
            t.writeProgress = std::min(1.0f, t.writeProgress + float(std::max(0.0, dt) / std::max(0.05f, t.writeDuration)));
            if (t.writeProgress >= 1.0f) t.writePlaying = false;
        }
        if (t.typeDur <= 0) continue;
        t.typeElapsed += std::max(0.0, dt);
        if (t.typeElapsed >= t.typeDur) t.stopTyping();
        else t.typeProgress = applyEasing(t.typeElapsed / t.typeDur, EasingCurve(t.typeCurve));
    }
}

// ---------------------------------------------------------------------------
// Source transitions

void Engine::setDefaultTransition(const QString &path)
{
    Lock lk(&m_mutex);
    m_defaultTransition = path;
}

QString Engine::defaultTransition() const
{
    Lock lk(&m_mutex);
    return m_defaultTransition;
}

bool Engine::isTransitioning(quint64 layer) const
{
    Lock lk(&m_mutex);
    return m_transitions.count(layer) > 0;
}

// The layer keeps its place and its id; the object that held the outgoing source becomes the transition's
// `from` and goes on playing (picture and sound) until the transition is over.
// The incoming layer is made aside (its media opened), then takes the outgoing one's place in one step: no frame is
// drawn without the layer or with it half made.
void Engine::startSourceTransition(quint64 id, const QJsonObject &state, double duration)
{
    {
        Lock lk(&m_mutex);
        const Layer *l = layer(indexOfId(id));
        if (!l || l->isGroup) return;
    }
    std::unique_ptr<Layer> fresh = buildLayer(state, id), old;
    {
        Lock lk(&m_mutex);
        const int index = indexOfId(id);
        if (index >= 0 && !m_layers[size_t(index)]->isGroup) {
            // A transition already running there: its outgoing source goes, what is shown now becomes the outgoing one
            auto it = m_transitions.find(id);
            if (it != m_transitions.end()) {
                retireTransition(std::move(it->second));
                m_transitions.erase(it);
            }
            old = std::move(m_layers[size_t(index)]);
            const quint64 nid = fresh->id;
            m_layers[size_t(index)] = std::move(fresh);
            Layer *now = m_layers[size_t(index)].get();
            loadLayerAnims(*now, state.value("anims").toArray());
            normalizeLocked();
            auto t = std::make_unique<SourceTransition>();
            if (nid != id) { // could not keep its id: no transition, it simply replaces it
                now->transitionGain = 1.0f;
                t->from = std::move(old);
                retireTransition(std::move(t));
            } else {
                // A sound on either side (no picture to mix): the levels cross, no shader; else the layer's transition
                // or the default one
                const bool pictures = now->hasPicture() && old->hasPicture();
                t->shaderPath = !pictures ? QString() : now->transition.isEmpty() ? m_defaultTransition : now->transition;
                t->crossfadeOnly = !pictures;
                t->duration = std::max(1e-3, duration);
                old->transitionGain = 1.0f;
                now->transitionGain = 0.0f;
                t->from = std::move(old);
                m_transitions[id] = std::move(t);
            }
        }
    }
    discardLayer(std::move(fresh)); // its place gone meanwhile
    emit layersChanged();
}

// The outgoing sources go on (clock, sound); a transition whose layer is gone, or that is over, ends
void Engine::stepTransitions(double dt)
{
    for (auto it = m_transitions.begin(); it != m_transitions.end();) {
        SourceTransition &t = *it->second;
        Layer *l = nullptr;
        for (auto &x : m_layers)
            if (x->id == it->first) l = x.get();
        t.elapsed += std::max(0.0, dt);
        if (!l || t.elapsed >= t.duration) {
            endTransition(l, std::move(it->second));
            it = m_transitions.erase(it);
            continue;
        }
        const float p = float(progress(t.elapsed, t.duration));
        l->transitionGain = p;
        t.from->transitionGain = 1.0f - p;
        t.from->enabled = l->enabled; // heard as the layer is
        t.from->parentEnabled = l->parentEnabled;
        ++it;
    }
}

void Engine::endTransition(Layer *l, std::unique_ptr<SourceTransition> t)
{
    if (!t) return;
    if (l) {
        l->transitionGain = 1.0f;
    }
    retireTransition(std::move(t));
}

// Closing a decoder joins its thread: never on the render thread nor under the lock (a frame would wait). The sound
// leaves the mix now, the decoders are closed on a worker, then the render thread releases the rest (releaseRetired).
void Engine::retireTransition(std::unique_ptr<SourceTransition> t)
{
    if (!t) return;
    if (t->from && t->from->audio) m_audio->removeStream(t->from->audio.get());
    auto r = std::make_shared<RetiringTransition>();
    r->t = std::move(t);
    {
        Lock lk(&m_mutex);
        m_retiring.push_back(r);
    }
    QThreadPool::globalInstance()->start([r] {
        if (Layer *from = r->t->from.get()) {
            if (from->video) from->video->close();
            if (from->audio) from->audio->close();
        }
        r->closed = true;
    });
}

void Engine::releaseRetired(bool wait)
{
    for (auto it = m_retiring.begin(); it != m_retiring.end();) {
        RetiringTransition &r = **it;
        if (!r.closed) {
            if (!wait) {
                ++it;
                continue;
            }
            while (!r.closed) QThread::yieldCurrentThread();
        }
        SourceTransition &x = *r.t;
        if (x.from) releaseLayer(*x.from);
        if (x.shader) x.shader->releaseRhi();
        it = m_retiring.erase(it);
    }
}


// ---------------------------------------------------------------------------
// Project file: paths also relative to the project, thumbnail as PNG

QJsonObject Engine::snapshotToJson(const Snapshot &m, const QString &dir) const
{
    QJsonArray layers;
    for (const QJsonValue &v : m.layers) {
        QJsonObject o = v.toObject();
        auto rel = [&](QJsonObject x) {
            const QString p = x.value("path").toString();
            if (!p.isEmpty() && !dir.isEmpty()) x["relative_path"] = QDir(dir).relativeFilePath(p);
            const QString t = x.value("transition").toString();
            if (!t.isEmpty() && !dir.isEmpty()) x["relative_transition"] = QDir(dir).relativeFilePath(t);
            return x;
        };
        if (o.contains("source"))
            o["source"] = rel(o.value("source").toObject());
        QJsonArray fx;
        for (const QJsonValue &e : o.value("fx").toArray()) fx.append(rel(e.toObject()));
        if (o.contains("fx"))
            o["fx"] = fx;
        layers.append(o);
    }
    QJsonObject out{{"id", QString::number(m.id)}, {"name", m.name}, {"fade", m.fade}, {"layers", layers}};
    if (!m.composition.isEmpty()) out["composition"] = m.composition;
    if (!m.interactions.isEmpty()) out["interactions"] = m.interactions;
    if (!m.fixtures.isEmpty()) out["fixtures"] = m.fixtures;
    if (!m.views.isEmpty()) out["views"] = m.views;
    if (!m.timelines.isEmpty()) out["timelines"] = m.timelines;
    if (!m.thumbnail.isNull()) {
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        m.thumbnail.save(&buf, "PNG");
        out["thumbnail"] = QString::fromLatin1(png.toBase64());
    }
    return out;
}

Engine::Snapshot Engine::snapshotFromJson(const QJsonObject &o, const QString &dir) const
{
    Snapshot m;
    m.id = o.value("id").toString().toULongLong(); // addSnapshot gives one when missing or taken
    m.name = o.value("name").toString();
    m.fade = std::clamp(o.value("fade").toDouble(1.0), 0.0, 600.0);
    m.thumbnail.loadFromData(QByteArray::fromBase64(o.value("thumbnail").toString().toLatin1()), "PNG");
    m.composition = o.value("composition").toObject();
    m.interactions = o.value("interactions").toArray();
    m.fixtures = o.value("fixtures").toArray();
    m.views = o.value("views").toObject();
    m.timelines = o.value("timelines").toArray();
    for (const QJsonValue &v : o.value("layers").toArray()) {
        QJsonObject l = v.toObject();
        auto resolve = [&](QJsonObject x) {
            if (x.contains("path")) x["path"] = resolvePath(x, dir);
            x.remove("relative_path");
            const QString t = x.value("transition").toString();
            if (!t.isEmpty()) x["transition"] = resolvePath(
                QJsonObject{{"path", t}, {"relative_path", x.value("relative_transition")}}, dir);
            x.remove("relative_transition");
            return x;
        };
        QJsonObject src = l.value("source").toObject();
        if (src.value("type").toString() != "none") src = resolve(src);
        if (l.contains("source"))
            l["source"] = src;
        QJsonArray fx;
        for (const QJsonValue &e : l.value("fx").toArray()) fx.append(resolve(e.toObject()));
        if (l.contains("fx"))
            l["fx"] = fx;
        m.layers.append(l);
    }
    return m;
}

// The parts of a snapshot that a recall times: its layers (not the viewports), its composition, interactions and fixtures,
// those it includes
template <typename Fn> static void forEachTimed(Engine::Snapshot &m, Fn fn)
{
    for (int i = 0; i < m.layers.size(); ++i) {
        QJsonObject o = m.layers[i].toObject();
        if (!o.value("included").toBool(true) || o.value("viewport").toBool()) continue;
        if (fn(o)) m.layers[i] = o;
    }
    if (!m.composition.isEmpty() && m.composition.value("included").toBool(true)) fn(m.composition);
    for (QJsonArray *list : {&m.interactions, &m.fixtures})
        for (int i = 0; i < list->size(); ++i) {
            QJsonObject o = (*list)[i].toObject();
            if (!o.value("included").toBool(true)) continue;
            if (fn(o)) (*list)[i] = o;
        }
}

// A snapshot's action: its longest time, at its own fade
double Engine::snapshotLength(const Snapshot &snapshot)
{
    Snapshot m = snapshot;
    const double fade = std::max(0.0, m.fade);
    double d = 0;
    forEachTimed(m, [&](QJsonObject &o) {
        const QJsonObject timing = o.value("timing").toObject();
        const QJsonObject delay = o.value("delay").toObject();
        d = std::max(d, fade);
        for (auto it = timing.begin(); it != timing.end(); ++it)
            if (it.value().isDouble())
                d = std::max(d, timeOf(timing, it.key(), fade) + delayOf(delay, it.key()));
        for (auto it = delay.begin(); it != delay.end(); ++it)
            if (it.value().isDouble())
                d = std::max(d, delayOf(delay, it.key()) + timeOf(timing, it.key(), fade));
        return false;
    });
    return d;
}

// A step's timing on a snapshot (Engine::applyStepFade). A time of its own is a number in "timing" (0: a cut); a value
// without one follows the fade. Uniform sets the times of their own rather than removing them: a value would otherwise
// take a group's time (timingKeyOf), a cut among them
void Engine::applyStepFade(Snapshot &m, const StepFade &fade)
{
    applyStepMode(m, fade);
    applyStepRules(m, fade);
}

static void applyStepMode(Engine::Snapshot &m, const StepFade &fade)
{
    if (fade.seconds < 0) return;
    const double seconds = std::clamp(fade.seconds, 0.0, 3600.0);
    if (fade.mode == StepFade::Mode::Follow) {
        m.fade = seconds;
        return;
    }
    double f = 1;
    if (fade.mode == StepFade::Mode::Scale) {
        const double stored = Engine::snapshotLength(m);
        if (stored <= 0) {
            m.fade = seconds;
            return;
        }
        f = seconds / stored;
        m.fade = std::max(0.0, m.fade) * f;
    } else {
        m.fade = seconds;
    }
    const bool scale = fade.mode == StepFade::Mode::Scale;
    forEachTimed(m, [&](QJsonObject &o) {
        QJsonObject timing = o.value("timing").toObject();
        QJsonObject delay = o.value("delay").toObject();
        for (auto it = timing.begin(); it != timing.end(); ++it)
            if (it.value().isDouble()) {
                const double t = std::clamp(it.value().toDouble(), 0.0, 600.0);
                if (t > 0) it.value() = scale ? t * f : seconds;
            }
        for (auto it = delay.begin(); it != delay.end(); ++it)
            if (it.value().isDouble()) it.value() = scale ? std::clamp(it.value().toDouble(), 0.0, 600.0) * f : 0.0;
        if (!timing.isEmpty()) o["timing"] = timing;
        if (!delay.isEmpty()) o["delay"] = delay;
        return true;
    });
}

double Engine::snapshotDuration(quint64 id, double fadeOverride) const
{
    StepFade fade;
    fade.seconds = fadeOverride;
    return snapshotDuration(id, fade);
}

double Engine::snapshotDuration(quint64 id, const StepFade &fade) const
{
    Snapshot m;
    {
        Lock lk(&m_mutex);
        const Snapshot *found = nullptr;
        for (const Snapshot &x : m_snapshots)
            if (x.id == id) found = &x;
        if (!found) return 0;
        m = *found;
    }
    applyStepFade(m, fade);
    return snapshotLength(m);
}

// ---------------------------------------------------------------------------
// The interactions in the snapshots and the presets: their values fade as a layer's

QStringList Engine::interactionKeys()
{
    // What it is first (its source, its target: a recall that makes it again sets them before its values)
    QStringList keys{QStringLiteral("name"),
                     QStringLiteral("source/kind"),
                     QStringLiteral("source/key"),
                     QStringLiteral("source/midi/input"),
                     QStringLiteral("source/midi/channel"),
                     QStringLiteral("source/midi/message"),
                     QStringLiteral("source/midi/number"),
                     QStringLiteral("source/osc/address"),
                     QStringLiteral("source/osc/argument"),
                     QStringLiteral("source/internal"),
                     QStringLiteral("source/audio/input"),
                     QStringLiteral("source/audio/feature"),
                     QStringLiteral("source/audio/low"),
                     QStringLiteral("source/audio/high"),
                     QStringLiteral("source/audio/sensitivity"),
                     QStringLiteral("source/audio/gap"),
                     QStringLiteral("target"),
                     QStringLiteral("color/map_alpha"),
                     QStringLiteral("enable"),
                     QStringLiteral("master"),
                     QStringLiteral("takeover"),
                     QStringLiteral("filters")};
    const auto scalar = keys;
    for (const auto &key : scalar) if (key != QLatin1String("name") && key != QLatin1String("target"))
        keys << QStringLiteral("xy/y/") + key;
    return keys;
}

QStringList Engine::interactionKeys(const Interaction &it)
{
    // Then each filter's values (after "filters", which makes them)
    QStringList keys = interactionKeys();
    for (int axis = 0; axis < (it.xyInputs.empty() ? 1 : 2); ++axis) {
        const Interaction &chain = axis ? it.xyInputs.front() : it;
        const QString prefix = axis ? QStringLiteral("xy/y/") : QString();
        for (size_t k = 0; k < chain.filters.size(); ++k) {
            const QString path = prefix + QStringLiteral("filters/%1/").arg(k + 1);
            keys << path + QStringLiteral("enable");
            for (int which = 0; which < kFilterSettingCount; ++which)
                if (!interactionFilterSetting(chain.filters[k].kind, which).name.isEmpty()) keys << path + QChar('a' + which);
        }
    }
    return keys;
}

QJsonArray Engine::captureInteractions() const
{
    Lock lk(&m_mutex);
    auto *self = const_cast<Engine *>(this);
    QJsonArray out;
    if (!m_interactionGraph.nodes.empty()) out.append(QJsonObject{{"id", QStringLiteral("0")}, {"name", QStringLiteral("Interaction graph")}, {"included", true},
        {"params", QJsonObject{{"graph", QString::fromUtf8(QJsonDocument(interactionGraphToJson(m_interactionGraph)).toJson(QJsonDocument::Compact))}}}});
    for (const Interaction &it : m_interactions) {
        QJsonObject params;
        const QString prefix = QStringLiteral("interaction/%1/").arg(it.id);
        for (const QString &k : interactionKeys(it))
            if (const Parameter *p = self->findParameter(0, prefix + k); p && p->isStored()) params.insert(k, pxs::convert::toJson(p->stored()));
        out.append(QJsonObject{{"id", QString::number(it.id)}, {"name", qs(it.name)}, {"included", true}, {"params", params}});
    }
    return out;
}

void Engine::applyInteractions(const QJsonArray &states, double fade)
{
    {
        Lock lk(&m_mutex);
        // One the snapshot does not hold (made after it) is switched off; one it holds but leaves out stays as is
        QSet<quint64> held;
        for (const QJsonValue &v : states) held.insert(v.toObject().value("id").toString().toULongLong());
        for (Interaction &x : m_interactions)
            if (!held.contains(x.id)) x.enabled = false;
        for (const QJsonValue &v : states) {
            const QJsonObject o = v.toObject();
            if (!o.value("included").toBool(true)) continue;
            if (o.contains("definition")) {
                auto interaction = interactionFromJson(o.value("definition").toObject());
                const auto id = o.value("id").toString().toULongLong();
                interaction.id = id;
                if (!setInteraction(interaction)) {
                    auto definitions = interactions();
                    definitions.push_back(interaction);
                    setInteractions(definitions);
                }
            }
            applyInteractionValues(o.value("id").toString().toULongLong(), o.value("params").toObject(),
                                   o.value("timing").toObject(), o.value("easing").toObject(), fade,
                                   o.value("delay").toObject());
        }
    }
    interactionValuesTouched();
}

void Engine::applyInteractionValues(quint64 id, const QJsonObject &params, const QJsonObject &timing, const QJsonObject &easing,
                                    double fade, const QJsonObject &delays)
{
    if (!id) {
        if (params.contains("graph")) applyStoredValues(QStringLiteral("interaction/0/"), {QStringLiteral("graph")}, params, timing, easing, fade, delays);
        return;
    }
    const QString prefix = QStringLiteral("interaction/%1/").arg(id);
    if (std::none_of(m_interactions.begin(), m_interactions.end(), [id](const Interaction &x) { return x.id == id; })) {
        // Removed since: made again, with its id (what the snapshot or the preset holds of it sets it below)
        Interaction made = Interaction::made(InteractionSource::Keyboard);
        made.id = id;
        m_interactions.push_back(made);
        m_nextInteractionId = std::max(m_nextInteractionId, id + 1);
        m_interactionParamsDirty = true;
        QMetaObject::invokeMethod(this, [this] {
            updateMidiInputs();
            emit interactionsChanged();
        }, Qt::QueuedConnection);
    }
    applyStoredValues(prefix, interactionKeys(), params, timing, easing, fade, delays);
}

void Engine::applyStoredValues(const QString &prefix, const QStringList &order, const QJsonObject &params,
                               const QJsonObject &timing, const QJsonObject &easing, double fade, const QJsonObject &delays)
{
    // In the order of their keys (an interaction: what it is, its source and its target, before its values)
    QStringList keys;
    for (auto it = params.begin(); it != params.end(); ++it)
        keys << (it.key().startsWith(prefix) ? it.key().mid(prefix.size()) : it.key());
    std::stable_sort(keys.begin(), keys.end(), [&](const QString &a, const QString &b) {
        const auto ia = order.indexOf(a), ib = order.indexOf(b);
        return (ia < 0 ? 1000 : ia) < (ib < 0 ? 1000 : ib);
    });
    for (const QString &key : keys) {
        const QJsonValue value = params.contains(key) ? params.value(key) : params.value(prefix + key);
        const QString path = prefix + key;
        Parameter *p = findParameter(0, path);
        if (!p) continue;
        const double delay = delayOf(delays, key);
        if (delay > 0) {
            m_interactionFades.erase(std::remove_if(m_interactionFades.begin(), m_interactionFades.end(),
                [&](const InteractionFade &f) { return f.path == path; }), m_interactionFades.end());
            const QString ek = Engine::timingKeyOf(easing, key);
            scheduleRecall(0, path, value, timeOf(timing, key, fade),
                           ek.isEmpty() ? QString() : easing.value(ek).toString(), delay);
            continue;
        }
        cancelScheduledRecall(0, path);
        // A value given anew: the fade still running on it lets go
        m_interactionFades.erase(std::remove_if(m_interactionFades.begin(), m_interactionFades.end(),
                                                [&](const InteractionFade &f) { return f.path == path; }),
                                 m_interactionFades.end());
        const ParamInfo info = p->info();
        const double t = timeOf(timing, key, fade);
        if (p->isNumber() && info.ramp != ParamInfo::Ramp::Cut && t > 0 && value.isDouble()) {
            InteractionFade f;
            f.path = path;
            f.from = p->number();
            f.to = value.toDouble();
            f.time = t;
            f.curve = int(easingOf(easing, key));
            if (std::abs(f.to - f.from) > 1e-12) m_interactionFades.push_back(f);
            else p->setNumber(f.to);
        } else {
            p->setStored(pxs::convert::fromJson(value));
        }
    }
}

// ---------------------------------------------------------------------------
// The fixtures in the snapshots: their values fade as an interaction's

QStringList Engine::fixtureKeys() { return {QStringLiteral("enable"), QStringLiteral("solo"), QStringLiteral("intensity")}; }

QJsonArray Engine::captureFixtures() const
{
    Lock lk(&m_mutex);
    auto *self = const_cast<Engine *>(this);
    QJsonArray out;
    for (const Fixture &f : m_fixtures.fixtures) {
        QJsonObject params;
        const QString prefix = QStringLiteral("fixture/%1/").arg(f.id);
        QStringList keys = fixtureKeys();
        for (const FixedChannel &fc : fixedChannels(m_fixtures, f)) keys << QStringLiteral("ch%1").arg(fc.channel); // its fixed channels
        for (const QString &k : keys)
            if (const Parameter *p = self->findParameter(0, prefix + k)) params.insert(k, pxs::convert::toJson(p->stored()));
        out.append(QJsonObject{{"id", QString::number(f.id)}, {"name", f.name}, {"included", true}, {"params", params}});
    }
    return out;
}

void Engine::applyFixtures(const QJsonArray &states, double fade, bool disableOthers)
{
    Lock lk(&m_mutex);
    if (disableOthers) {
        QSet<quint64> held;
        for (const QJsonValue &v : states) held.insert(v.toObject().value("id").toString().toULongLong());
        for (const Fixture &f : m_fixtures.fixtures)
            if (!held.contains(f.id))
                if (Parameter *p = findParameter(0, QStringLiteral("fixture/%1/enable").arg(f.id))) p->setStored(pxs::convert::fromJson(false));
    }
    for (const QJsonValue &v : states) {
        const QJsonObject o = v.toObject();
        const quint64 id = o.value("id").toString().toULongLong();
        if (!o.value("included").toBool(true) || !m_fixtures.findFixture(id)) continue;
        QStringList keys = fixtureKeys();
        for (const QString &k : o.value("params").toObject().keys())
            if (k.startsWith(QLatin1String("ch"))) keys << k; // its fixed channels stored
        applyStoredValues(QStringLiteral("fixture/%1/").arg(id), keys, o.value("params").toObject(),
                          o.value("timing").toObject(), o.value("easing").toObject(), fade, o.value("delay").toObject());
    }
}

void Engine::stepInteractionFades(double dt)
{
    if (m_interactionFades.empty()) return;
    for (auto it = m_interactionFades.begin(); it != m_interactionFades.end();) {
        it->elapsed += std::max(0.0, dt);
        Parameter *p = findParameter(0, it->path);
        if (!p) {
            it = m_interactionFades.erase(it);
            continue;
        }
        const double k = progress(it->elapsed, it->time, EasingCurve(it->curve));
        p->setNumber(mixd(it->from, it->to, k));
        it = it->elapsed >= it->time ? m_interactionFades.erase(it) : it + 1;
    }
    interactionValuesTouched();
}

// The numbers Actions take to their values, each on its own time; one that something else moved since the last step
// (it no longer holds what was set here), or that is gone, is let go
void Engine::stepActionFades(double dt)
{
    for (auto f = m_actionFades.begin(); f != m_actionFades.end();) {
        Parameter *p = findParameter(f->layer, f->path);
        if (!p || p->asNumber() != f->last) {
            f = m_actionFades.erase(f);
            continue;
        }
        f->elapsed += std::max(0.0, dt);
        const FadeTrack track{f->path, f->ramp, f->from, f->to, f->time, EasingCurve(std::clamp(f->curve, 0, 5))};
        p->setNumber(trackValue(track, f->elapsed));
        f->last = p->asNumber();
        f = f->elapsed >= f->time ? m_actionFades.erase(f) : f + 1;
    }
}

QString Engine::transitionShader(quint64 layer) const
{
    Lock lk(&m_mutex);
    const auto it = m_transitions.find(layer);
    return it == m_transitions.end() ? QString() : it->second->shaderPath;
}

// Operator concordance: compare only state a recall owns. Running clocks and
// outputs of active animation/interaction drivers are deliberately excluded.
bool Engine::snapshotMatches(quint64 id, QString *reason) const
{
    Lock lock(&m_mutex);
    if (reason) reason->clear();
    const int index = indexOfSnapshot(id);
    auto mismatch = [&](const QString &detail) { if (reason) *reason = detail; return false; };
    if (index < 0) return mismatch(QStringLiteral("Snapshot removed"));
    const Snapshot snapshot = resolveMedia(m_snapshots[size_t(index)]);
    std::set<std::pair<quint64, QString>> driven;
    auto collect = [&](const Animation &animation) {
        if (animation.state == pxtime::State::Stopped) return;
        for (const auto &track : animation.tracks) if (track.enabled)
            for (const auto &path : track.drivenPaths()) driven.insert({track.holder, qs(path)});
    };
    for (const auto &animation : m_animations) collect(animation);
    for (const auto &layer : m_layers) for (const auto &animation : layer->anims) collect(animation);
    for (const auto &interaction : m_interactions) if (interaction.enabled) driven.insert({interaction.holder, qs(interaction.path)});

    auto isDriven = [&](quint64 layer, const QString &path) {
        if (driven.count({layer, path})) return true;
        for (const auto &[owner, group] : driven)
            if (owner == layer && path.startsWith(group + QLatin1Char('/'))) return true;
        return false;
    };
    auto equal = [](const QJsonValue &a, const QJsonValue &b) {
        if (a.isDouble() && b.isDouble()) return std::abs(a.toDouble() - b.toDouble()) <= 1e-5 * std::max(1.0, std::abs(b.toDouble()));
        return a == b;
    };
    auto paramsMatch = [&](quint64 layer, const QJsonObject &values, const QString &prefix = QString(), const QJsonObject *liveValues = nullptr) {
        for (auto value = values.begin(); value != values.end(); ++value) {
            const QString path = prefix + value.key();
            if (path == QLatin1String("position") || path == QLatin1String("tc/position") || path == QLatin1String("rewind") ||
                path == QLatin1String("clock/elapsed") || path == QLatin1String("clock/rewind") || isDriven(layer, path))
                continue;
            const QJsonValue live = liveValues ? liveValues->value(value.key()) : parameterValue(layer, path);
            if (!equal(live, value.value())) return mismatch(path);
        }
        return true;
    };
    QSet<quint64> named;
    for (const auto &value : snapshot.layers) {
        const auto stored = value.toObject();
        const quint64 layerId = stored.value("id").toString().toULongLong();
        named.insert(layerId);
        if (!stored.value("included").toBool(true)) continue;
        const int row = indexOfId(layerId);
        if (row < 0) return mismatch(QStringLiteral("Layer removed"));
        if (isLocked(row)) continue; // the recall itself leaves this layer alone
        const QJsonObject live = layerJson(row);
        for (const char *field : {"source", "fx", "parent", "enable", "name", "viewports", "masks", "matte", "mask"}) {
            if (!stored.contains(QLatin1String(field)))
                continue;
            QJsonValue a = live.value(QLatin1String(field)), b = stored.value(QLatin1String(field));
            if (QLatin1String(field) == QLatin1String("source")) {
                auto clean = [](QJsonValue value) { auto o = value.toObject(); o.remove("relative_path"); return QJsonValue(o); };
                a = clean(a); b = clean(b);
            }
            // An optional field left out: the same as empty
            if (b.isUndefined()) {
                if (a.isUndefined() || (a.isArray() && a.toArray().isEmpty()) ||
                    (a.isObject() && a.toObject().isEmpty())) continue;
            }
            if (a != b) return mismatch(QString::fromLatin1(field));
        }
        auto a = live.value("mesh").toObject(), b = stored.value("mesh").toObject();
        a.remove("edit"); b.remove("edit");
        if (stored.contains("mesh") && a != b)
            return mismatch(QStringLiteral("Mesh"));
        auto definitions = [](const QJsonArray &animations) {
            QJsonArray result;
            for (const auto &value : animations) {
                auto definition = value.toObject();
                definition.remove("state"); definition.remove("clock");
                definition.remove("pinned"); definition.remove("folded");
                result.append(definition);
            }
            return result;
        };
        if (stored.contains("anims") &&
            definitions(live.value("anims").toArray()) != definitions(stored.value("anims").toArray()))
            return mismatch(QStringLiteral("Animation settings"));
        const QJsonObject liveValues = live.value("params").toObject();
        if (!paramsMatch(layerId, stored.value("params").toObject(), QString(), &liveValues)) return false;
    }
    for (int row = 0; row < int(m_layers.size()); ++row) {
        const auto &layer = m_layers[size_t(row)];
        if (!layer->isViewport && !named.contains(layer->id) && !isLocked(row) && layer->enabled)
            return mismatch(QStringLiteral("Additional visible layer"));
    }
    if (!snapshot.composition.isEmpty() && snapshot.composition.value("included").toBool(true)) {
        for (const char *field : {"opacity", "volume"}) {
            const QString path = QString::fromLatin1(field);
            if (snapshot.composition.contains(path) && !isDriven(0, path) &&
                !equal(parameterValue(0, path), snapshot.composition.value(path))) return mismatch(path);
        }
    }
    QSet<quint64> interactionIds;
    for (const auto &value : snapshot.interactions) {
        const auto stored = value.toObject();
        const quint64 interaction = stored.value("id").toString().toULongLong();
        interactionIds.insert(interaction);
        if (!stored.value("included").toBool(true)) continue;
        if (!paramsMatch(0, stored.value("params").toObject(), QStringLiteral("interaction/%1/").arg(interaction))) return false;
    }
    for (const auto &interaction : m_interactions)
        if (interaction.enabled && !interactionIds.contains(interaction.id))
            return mismatch(QStringLiteral("Additional enabled interaction"));
    for (const auto &value : snapshot.fixtures) {
        const auto stored = value.toObject();
        if (!stored.value("included").toBool(true)) continue;
        const quint64 fixture = stored.value("id").toString().toULongLong();
        if (!m_fixtures.findFixture(fixture)) continue; // removed since: the recall leaves it
        if (!paramsMatch(0, stored.value("params").toObject(), QStringLiteral("fixture/%1/").arg(fixture))) return false;
    }
    return true;
}

void Engine::cancelParameterRecall(quint64 layer, const QString &path)
{
    Lock lock(&m_mutex);
    cancelScheduledRecall(layer, path);
    if (layer) {
        takeOverFades(layer, QSet<QString>{path});
        if (path == QLatin1String("text/content"))
            if (Layer *l = this->layer(indexOfId(layer))) l->text.stopTyping();
    } else {
        if (path == QLatin1String("opacity")) m_compFade.opacity = false;
        if (path == QLatin1String("volume")) m_compFade.volume = false;
        m_interactionFades.erase(std::remove_if(m_interactionFades.begin(), m_interactionFades.end(),
            [&](const InteractionFade &fade) { return fade.path == path; }), m_interactionFades.end());
    }
}

void Engine::setSnapshots(const std::vector<Snapshot> &all, const std::vector<SnapshotNode> &tree)
{
    {
        Lock lock(&m_mutex);
        m_snapshots.clear();
        for (const auto &snapshot : all) m_snapshots.push_back(linkMedia(snapshot));
        for (const auto &snapshot : all)
            m_nextSnapshotId = std::max(m_nextSnapshotId, snapshot.id + 1);
        m_libraryTree = tree;
        normalizeLibraryTree();
    }
    emit snapshotsChanged();
    emit presetsChanged();
}
