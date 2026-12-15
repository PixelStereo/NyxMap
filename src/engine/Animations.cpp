// Timelines (animations): numbers of the layers drawn over time — curves and oscillators — played on their own
// clock; the sequences drive their transport.
#include "EngineInternal.h"
#include "OscQt.h"
#include "Osc.h"
#include "InteractionOutput.h"
#include <QTimer>
#include <QThread>
#include <QUrl>

#include <QJsonArray>
#include <QRandomGenerator>
#include <cmath>
#include <limits>

// ---------------------------------------------------------------------------
// Values


// ---------------------------------------------------------------------------
// The list

int Engine::animationCount() const
{
    Lock lk(&m_mutex);
    return int(m_animations.size());
}

Engine::Animation Engine::animation(int i) const
{
    Lock lk(&m_mutex);
    return i >= 0 && i < int(m_animations.size()) ? m_animations[size_t(i)] : Animation();
}

int Engine::indexOfAnimation(quint64 id) const
{
    Lock lk(&m_mutex);
    for (size_t i = 0; i < m_animations.size(); ++i)
        if (m_animations[i].id == id) return int(i);
    return -1;
}

int Engine::addAnimation(const Animation &a, int at)
{
    {
        Lock lk(&m_mutex);
        Animation x = a;
        bool taken = !x.id;
        for (const Animation &o : m_animations) taken = taken || o.id == x.id;
        if (taken) x.id = m_nextAnimationId;
        m_nextAnimationId = std::max<quint64>(m_nextAnimationId, x.id + 1);
        x.state = pxtime::State::Stopped;
        x.clock = 0;
        x.oscillatorOffset = 0;
        for (pxanim::Track &t : x.tracks) pxanim::sortKeys(t);
        if (at < 0 || at > int(m_animations.size())) at = int(m_animations.size());
        m_animations.insert(m_animations.begin() + at, x);
    }
    emit animationsChanged();
    return at;
}

void Engine::setAnimation(int i, const Animation &a)
{
    {
        Lock lk(&m_mutex);
        if (i < 0 || i >= int(m_animations.size())) return;
        m_player.clearHistory(0, m_animations[size_t(i)].id);
        Animation &x = m_animations[size_t(i)];
        const Animation old = x;
        x = a;
        x.id = old.id;
        // Where it is stays: its clock, its way, the values captured when it started
        x.state = old.state;
        x.clock = old.clock;
        x.oscillatorOffset = old.oscillatorOffset;
        x.reversed = old.reversed;
        x.loop = old.loop;
        x.repeat = old.repeat;
        x.setLoop(a.loop, a.repeat); // a new loop mode: from where it is, without a jump
        x.clock = std::min(x.clock, x.length());
        for (pxanim::Track &t : x.tracks) {
            pxanim::sortKeys(t);
            t.captured = std::numeric_limits<double>::quiet_NaN();
            t.capturedRgb = pxanim::Track().capturedRgb;
            for (const pxanim::Track &o : old.tracks)
                if (o.holder == t.holder && o.path == t.path && o.color == t.color) {
                    t.captured = o.captured;
                    t.capturedRgb = o.capturedRgb;
                    if (t.isPoint() && o.isPoint()) for (int c = 0; c < 2; ++c)
                        t.axes[size_t(c)].captured = o.axes[size_t(c)].captured;
                }
        }
    }
    emit animationsChanged();
}

void Engine::removeAnimation(int i)
{
    {
        Lock lk(&m_mutex);
        if (i < 0 || i >= int(m_animations.size())) return;
        m_player.clearHistory(0, m_animations[size_t(i)].id);
        m_animations.erase(m_animations.begin() + i);
    }
    emit animationsChanged();
}

// ---------------------------------------------------------------------------
// Transport

void Engine::controlAnimation(quint64 id, pxtime::Action action, double time, pxtime::Loop loop, int repeat)
{
    static const char *const actions[] = {"play", "pause", "stop", "rewind", "seek", "loop_mode", "speed"};
    journal(QStringLiteral("timeline"),
            QStringLiteral("%1 %2").arg(id).arg(QLatin1String(actions[std::clamp(int(action), 0, 6)])));
    {
        Lock lk(&m_mutex);
        Animation *a = nullptr;
        for (Animation &x : m_animations)
            if (x.id == id) a = &x;
        if (!a) return;
        controlLocked(a, action, time, loop, repeat);
    }
    if (action == pxtime::Action::LoopMode || action == pxtime::Action::Speed) emit animationsChanged(); // its definition (saved with it)
}

// The engine's answers to a timeline's playback (AnimPlayer writes through them): where the values go, the locks, the fades, the journal
class Engine::TimelineSink final : public pxanim::Sink
{
public:
    explicit TimelineSink(Engine &engine) : m_e(engine) {}
    bool setNumber(std::uint64_t holder, const std::string &utf8, double value) override
    {
        const QString path = qs(utf8);
        // Steps on a switch or a choice
        if (const Parameter *p = m_e.findParameter(holder, path); p && !p->isNumber()) return m_e.setHeldValue(holder, path, value);
        if (!m_e.setAnimParam(holder, path, value)) return false;
        if (holder) m_e.releaseFromFades(holder, path); // a fade running on it lets go
        return true;
    }
    bool setColor(std::uint64_t holder, const std::string &path, const std::array<double, 3> &rgb) override { return m_e.setAnimColor(holder, qs(path), rgb); }
    bool setPoint(std::uint64_t holder, const std::string &path, double x, double y) override { return m_e.setAnimPoint(holder, qs(path), x, y); }
    bool setEvent(std::uint64_t holder, const std::string &utf8, const pxtime::Key &key) override
    {
        const QString path = qs(utf8);
        if (!holder && path.startsWith(QLatin1String("output/device/"))) return m_e.setAnimParam(holder, path, key.v);
        return m_e.setEventValue(holder, path, key.v, true); // a fade running on it lets go
    }
    bool currentNumber(std::uint64_t holder, const std::string &path, double *value) const override { return m_e.animParamValue(holder, qs(path), value); }
    bool currentColor(std::uint64_t holder, const std::string &path, std::array<double, 3> *rgb) const override { return m_e.animColorValue(holder, qs(path), rgb); }
    void eventFired(std::uint64_t timeline, std::uint64_t, const std::string &path) override
    {
        m_e.journal(QStringLiteral("timeline"), QStringLiteral("%1 event %2").arg(timeline).arg(qs(path)));
    }

private:
    Engine &m_e;
};

void Engine::controlLocked(Animation *a, pxtime::Action action, double time, pxtime::Loop loop, int repeat, Layer *owner)
{
    if (action == pxtime::Action::Play) resumeAfterStop();
    TimelineSink sink(*this);
    if (!owner) { // a timeline: the shared transport
        m_player.control(*a, action, time, loop, repeat, sink, &m_trackValues[a->id]);
        return;
    }
    // A layer's own animation: its values are set on the layer, its flags fire as a timeline's do
    if (action == pxtime::Action::Rewind || action == pxtime::Action::Stop || action == pxtime::Action::Seek ||
        (action == pxtime::Action::Play && a->state == pxtime::State::Stopped))
        m_player.clearHistory(owner->id, 0);
    const bool fresh = a->control(action, time, loop, repeat);
    switch (action) {
    case pxtime::Action::Play:
        if (fresh) m_player.capture(*a, sink); // the "current value" keys read now
        applyLayerAnim(*owner, *a);
        if (fresh) m_player.fireKeys(*a, 0, 0, true, sink); // the flags at the start
        break;
    case pxtime::Action::Rewind:
        m_player.capture(*a, sink);
        applyLayerAnim(*owner, *a);
        if (a->state == pxtime::State::Playing) m_player.fireKeys(*a, 0, 0, true, sink);
        break;
    case pxtime::Action::Seek:
        if (fresh) m_player.capture(*a, sink);
        applyLayerAnim(*owner, *a);
        break;
    default:
        break;
    }
}

bool Engine::animationFilterSignal(const pxanim::Player::Key &key, double *input, std::vector<double> *stages) const
{
    Lock lk(&m_mutex);
    return m_player.signal(key, input, stages);
}

void Engine::stepAnimations(double dt)
{
    dt = std::max(0.0, dt);
    // The lights and cameras going along their paths (2: an open path goes there and back)
    for (auto &lp : m_layers) {
        for (Fx3dEntry &fx : lp->fx3d) {
            if (!fx.enabled) continue;
            if (fx.kind == Fx3d::FollowPath && fx.s.layer && fx.s.speed != 0) // a 3D object's Follow Path FX
                fx.travel = std::fmod(fx.travel + double(fx.s.speed) * dt, 2.0);
            else if (fx.kind == Fx3d::Spin && fx.s.speed != 0) // a Spin turning: its turns, kept within one
                fx.travel = std::fmod(fx.travel + double(fx.s.speed) * dt, 1.0);
            else if (fx.kind == Fx3d::Noise && fx.s.rate != 0) // a Noise changing its values: its steps, as many as it has gone through
                fx.travel = std::fmod(fx.travel + double(fx.s.rate) * dt, 1048576.0);
        }
    }
    // The layers' own numbers first: a timeline playing the same number wins
    TimelineSink sink(*this);
    for (auto &lp : m_layers) {
        Layer &l = *lp;
        // Modulators run before the animations they control, including nested amplitudes.
        if (l.anims.empty() || !l.animsEnabled) continue; // its animations switched off: their values hold
        std::vector<Animation *> ordered;
        ordered.reserve(l.anims.size());
        for (auto &a : l.anims)
            ordered.push_back(&a);
        auto depth = [](const Animation *a) {
            QString path = a->tracks.empty() ? QString() : qs(a->tracks.front().path);
            int n = 0;
            while (path.startsWith("animation/") && n < 32) {
                path = QUrl::fromPercentEncoding(path.section('/', 1, 1).toLatin1());
                ++n;
            }
            return n;
        };
        std::stable_sort(ordered.begin(), ordered.end(), [&](auto *a, auto *b) { return depth(a) > depth(b); });
        for (Animation *entry : ordered) {
            Animation &a = *entry;
            if (a.state != pxtime::State::Playing || a.tracks.empty() || !a.tracks.front().enabled) continue;
            const double from = a.clock;
            const bool going = a.advance(dt);
            applyLayerAnim(l, a, dt);
            m_player.fireKeys(a, from, a.clock, false, sink);
            if (!going) { // over: its last values stay
                a.state = pxtime::State::Stopped;
                a.clock = 0;
                a.oscillatorOffset = 0;
                a.reversed = false;
            }
        }
    }
    // A timeline not playing holds; each track's value after its filters is kept (its address: timeline/<id>/track/<n>/value)
    for (Animation &a : m_animations)
        if (a.state == pxtime::State::Playing) m_player.advance(a, dt, sink, &m_trackValues[a.id]);
}

// ---------------------------------------------------------------------------
// The numbers a timeline drives

const std::vector<Parameter *> &Engine::compositionParameters()
{
    if (!m_compParamList.empty()) return m_compParamList;
    auto add = [this](const QString &path, const QString &label) -> Parameter & {
        m_compParams.push_back(std::make_unique<Parameter>(parameter(path, label, Parameter::Type::Float)));
        return *m_compParams.back();
    };
    add("opacity", "Opacity").range(0, 1).byDefault(1.0).bind(qget([this] { return QVariant(m_compositionOpacityTarget); }),
                                                               qset([this](const QVariant &v) {
                                                                   m_compositionOpacityTarget = v.toDouble();
                                                                   m_compositionOpacitySpeed = 0;
                                                               }));
    add("volume", "Volume").range(0, 2).byDefault(1.0).bind(qget([this] { return QVariant(double(m_audio->volume())); }),
                                                             qset([this](const QVariant &v) { m_audio->setVolume(float(v.toDouble())); }));
    add("speed", "Speed").range(0, 10).byDefault(1.0).bind(qget([this] { return QVariant(m_compositionSpeed.load()); }),
                                                           qset([this](const QVariant &v) { setCompositionSpeed(v.toDouble()); }));
    // What a frame of 3D may cost, for all the composition's 3D scenes: a setting of the project, not a value of the show
    const auto quality3d = [this](const QString &path, const QString &label, int Scene3DQuality::*m, const QStringList &levels) {
        m_compParams.push_back(std::make_unique<Parameter>(parameter(path, label, Parameter::Type::Choice)));
        m_compParams.back()
            ->choices(utf8List(levels))
            .byDefault(ss(levels.value(Scene3DQuality().*m)))

            .ramp(Parameter::Ramp::Cut)
            .animatable(false)
            .transient()
            .bind(qget([this, m, levels] { return QVariant(levels.value(m_quality3d.*m)); }),
                  qset([this, m, levels](const QVariant &v) { m_quality3d.*m = std::max(0, int(levels.indexOf(v.toString()))); }));
    };
    const QStringList levels{QStringLiteral("off"), QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")};
    quality3d("quality3d/antialiasing", "3D Quality › Antialiasing", &Scene3DQuality::antialiasing,
              {QStringLiteral("off"), QStringLiteral("2x"), QStringLiteral("4x"), QStringLiteral("8x")});
    quality3d("quality3d/shadows", "3D Quality › Shadows", &Scene3DQuality::shadows, levels);
    quality3d("quality3d/contact", "3D Quality › Contact Shadows", &Scene3DQuality::contact, levels);
    quality3d("quality3d/reflections", "3D Quality › Reflections", &Scene3DQuality::reflections, levels);
    quality3d("quality3d/glow", "3D Quality › Glow", &Scene3DQuality::glow, levels);
    quality3d("quality3d/atmosphere", "3D Quality › Fog", &Scene3DQuality::atmosphere, levels);
    // Read-only sources for Internal interactions; never saved or driven by a timeline.
    add("audio/level", "Audio analysis › Level").range(0,1).readOnly().bind(qget([this] { return QVariant(m_audio->analysis().level); }), qset({}));
    add("audio/bass", "Audio analysis › Bass").range(0,1).readOnly().bind(qget([this] { return QVariant(m_audio->analysis().bass); }), qset({}));
    add("audio/mid", "Audio analysis › Mid").range(0,1).readOnly().bind(qget([this] { return QVariant(m_audio->analysis().mid); }), qset({}));
    add("audio/high", "Audio analysis › High").range(0,1).readOnly().bind(qget([this] { return QVariant(m_audio->analysis().high); }), qset({}));
    add("audio/onset", "Audio analysis › Attacks").range(0,1).readOnly().bind(qget([this] { return QVariant(m_audio->analysis().onset); }), qset({}));
    for (auto &p : m_compParams) m_compParamList.push_back(p.get());
    return m_compParamList;
}

const std::vector<std::unique_ptr<Parameter>> &Engine::interactionParams()
{
    if (m_interactionParamsDirty) {
        makeInteractionParams();
        m_interactionParamsDirty = false;
    }
    return m_interactionParams;
}

Parameter *Engine::findParameter(quint64 layer, const QString &path)
{
    if (!layer) {
        if (path.startsWith(QLatin1String("interaction/"))) { // an interaction's (apart from the composition's own)
            for (const auto &p : interactionParams())
                if (p->path() == path) return p.get();
            return nullptr;
        }
        if (isShowParam(path)) { // the show's actions and states
            showParams(); // made again if what they act on changed
            return m_showParamIndex.value(path);
        }
        if (path.startsWith(QLatin1String("fixture/"))) { // a fixture's of the pixel mapping
            for (const auto &p : fixtureParams())
                if (p->path() == path) return p.get();
            return nullptr;
        }
        for (Parameter *p : compositionParameters())
            if (p->path() == path) return p;
        return nullptr;
    }
    for (auto &l : m_layers)
        if (l->id == layer) return l->parameter(path);
    return nullptr;
}

bool Engine::setAnimParam(quint64 layer, const QString &path, double v)
{
    if (!layer && path.startsWith(QLatin1String("output/device/"))) {
        const auto output = InteractionOutput::fromPath(path);
        const quint64 id = output.destination.toULongLong();
        if (!id || output.address.isEmpty()) return false;
        const auto device = m_dmxDevices.find(id);
        if (device != m_dmxDevices.end()) {
            if (!device->second.address(output.address.toStdString())) return false;
            m_timelineDeviceDmx[{id, output.address}] = v;
        } else {
            queueDeviceValue(id, output.address, v, false);
        }
        return true;
    }
    if (layer)
        for (auto &l : m_layers)
            if (l->id == layer && l->locked) return false; // a timeline leaves a locked layer alone
    Parameter *p = findParameter(layer, path);
    return p && p->isNumber() && p->setNumber(v);
}

std::optional<std::pair<double, double>> Engine::externalAnimationRange(quint64 layer, const QString &path) const
{
    if (layer || !path.startsWith(QLatin1String("output/device/")) || QThread::currentThread() != thread()) return {};
    const auto output = InteractionOutput::fromPath(path);
    for (const auto &parameter : m_devices->params(output.destination.toULongLong()))
        if (parameter.path == output.address) return std::pair{parameter.min, parameter.max};
    return {};
}

bool Engine::animParamValue(quint64 layer, const QString &path, double *value) const
{
    Lock lk(&m_mutex);
    if (!layer && path.startsWith(QLatin1String("output/device/"))) {
        const auto output = InteractionOutput::fromPath(path);
        const quint64 id = output.destination.toULongLong();
        const auto last = m_timelineDeviceDmx.find({id, output.address});
        if (last != m_timelineDeviceDmx.end()) {
            *value = last->second;
            return true;
        }
        if (QThread::currentThread() == thread() && m_devices->value(id, output.address, value)) return true;
        if (const auto sent = m_deviceLastSent.find({id, output.address}); sent != m_deviceLastSent.end()) {
            *value = sent->second;
            return true;
        }
        return false;
    }
    const Parameter *p = const_cast<Engine *>(this)->findParameter(layer, path);
    if (!p || !p->isNumber()) return false;
    *value = p->number();
    return true;
}

std::vector<ParamInfo> Engine::parameters(quint64 layer) const
{
    Lock lk(&m_mutex);
    std::vector<ParamInfo> out;
    auto *self = const_cast<Engine *>(this); // the lists are made when they are asked for
    const std::vector<Parameter *> *list = nullptr;
    if (!layer) list = &self->compositionParameters();
    for (auto &l : m_layers)
        if (l->id == layer) list = &l->parameters();
    if (list)
        for (const Parameter *p : *list) out.push_back(p->info());
    if (!layer) {
        for (const auto &p : self->showParams()) out.push_back(p->info());
        for (const auto &p : self->interactionParams())
            out.push_back(p->info());
        for (const auto &p : self->fixtureParams())
            out.push_back(p->info());
    }
    return out;
}

std::vector<Engine::AnimParam> Engine::animatableParams(quint64 layer) const
{
    Lock lock(&m_mutex);
    std::vector<AnimParam> out;
    for (const ParamInfo &i : parameters(layer))
        if (i.animatable) out.push_back(i);
    return out;
}

std::vector<Engine::AnimParam> Engine::triggerParams(quint64 layer) const
{
    std::vector<AnimParam> out;
    for (const ParamInfo &i : parameters(layer))
        if (i.type == ParamInfo::Type::Trigger && (i.access & ParamInfo::Write)) out.push_back(i);
    return out;
}

// What a key's number means at a target: a switch, a choice from its index, a number; none for an action
static QVariant eventVariant(const ParamInfo &info, double v)
{
    if (info.type == ParamInfo::Type::Bool) return v >= 0.5;
    if (info.type == ParamInfo::Type::Choice)
        return info.choices.empty() ? QString() : qs(info.choices[std::size_t(std::clamp(int(std::lround(v)), 0, int(info.choices.size()) - 1))]);
    if (info.isNumber()) return v;
    return {};
}

bool Engine::setHeldValue(quint64 layer, const QString &param, double v)
{
    const Parameter *p = findParameter(layer, param);
    // Written only when it differs: a step is read every frame
    if (!p || p->value() == pxs::convert::toValue(eventVariant(p->info(), v))) return false;
    return setEventValue(layer, param, v, true);
}

pxanim::TrackModes Engine::trackModes(quint64 layer, const QString &path) const
{
    ParamInfo info;
    // A command (Seek To, In, Out…: a number no curve drives, or a value that cannot be read back) is sent by flags only
    if (!path.isEmpty() && parameterInfo(layer, path, &info) &&
        (!(info.access & ParamInfo::Read) || (info.isNumber() && !info.animatable)))
        return {false, false};
    return m_animationHost.pxanim::Host::trackModes(layer, ss(path));
}

bool Engine::setEventValue(quint64 layer, const QString &param, double v, bool release)
{
    if (layer && std::any_of(m_layers.begin(), m_layers.end(), [&](const auto &l) { return l->id == layer && l->locked; }))
        return false;
    Parameter *p = findParameter(layer, param);
    if (!p) return false;
    const ParamInfo info = p->info();
    if (!(info.access & ParamInfo::Write) || info.type == ParamInfo::Type::Text) return false;
    const bool wrote = p->setValue(pxs::convert::toValue(eventVariant(info, v)));
    if (wrote && release && layer) releaseFromFades(layer, param); // a fade running on it lets go
    return wrote;
}

bool Engine::isEventTarget(const ParamInfo &i)
{
    if (!(i.access & ParamInfo::Write)) return false;
    switch (i.type) {
    case ParamInfo::Type::Trigger:
    case ParamInfo::Type::Bool:
    case ParamInfo::Type::Choice: return true;
    case ParamInfo::Type::Text: return false;
    default: return !i.animatable; // a number a curve drives is a curve's, not a flag's (Seek To, In, Elapsed…)
    }
}

std::vector<Engine::AnimParam> Engine::settableParams(quint64 layer) const
{
    std::vector<AnimParam> out;
    for (const ParamInfo &i : parameters(layer))
        if (i.type != ParamInfo::Type::Trigger && isEventTarget(i)) out.push_back(i);
    return out;
}

std::vector<Engine::AnimParam> Engine::animatableColors(quint64 layer) const
{
    const auto params = animatableParams(layer);
    std::vector<AnimParam> out;
    for (const auto &p : params) {
        if (p.colorComponent != 0 || !p.path.ends_with("/r")) continue;
        const std::string path = p.path.substr(0, p.path.size() - 2);
        bool complete = true;
        for (int c = 1; c < 3; ++c) {
            const std::string channel = path + '/' + "rgb"[c];
            complete &= std::any_of(params.begin(), params.end(), [&](const auto &x) {
                return x.path == channel && x.colorComponent == c;
            });
        }
        if (!complete) continue;
        AnimParam target = p;
        target.path = path;
        target.label = p.label.substr(0, p.label.size() - 2) + " (RGB)";
        out.push_back(target);
    }
    return out;
}

std::vector<Engine::AnimParam> Engine::animatablePoints(quint64 layer) const
{
    const auto params = animatableParams(layer);
    std::vector<AnimParam> out;
    for (const auto &p : params) {
        if (p.pointComponent != 0 || !p.path.ends_with("/x")) continue;
        const std::string base = p.path.substr(0, p.path.size() - 2);
        if (std::none_of(params.begin(), params.end(), [&](const auto &y) {
                return y.path == base + "/y" && y.pointComponent == 1;
            })) continue;
        AnimParam group = p;
        group.path = base;
        group.label = p.label;
        const std::size_t suffix = group.label.rfind(" X");
        if (suffix != std::string::npos) group.label.erase(suffix, 2);
        group.label += " (XY)";
        out.push_back(group);
    }
    return out;
}

bool Engine::setAnimPoint(quint64 layer, const QString &path, double x, double y)
{
    for (const auto &l : m_layers) if (l->id == layer && l->locked) return false;
    const std::array<double, 2> values{x, y};
    std::array<Parameter *, 2> params{};
    for (int c = 0; c < 2; ++c) {
        params[size_t(c)] = findParameter(layer, path + (c ? "/y" : "/x"));
        const Parameter *p = params[size_t(c)];
        if (!p || !p->animatable() || p->info().pointComponent != c) return false;
    }
    for (int c = 0; c < 2; ++c) if (std::isfinite(values[size_t(c)])) { // a NaN axis is not driven
        params[size_t(c)]->setNumber(values[size_t(c)]);
        if (layer) releaseFromFades(layer, qs(params[size_t(c)]->path()));
    }
    return true;
}

bool Engine::animColorValue(quint64 layer, const QString &path, std::array<double, 3> *value) const
{
    if (!value) return false;
    Lock lk(&m_mutex);
    std::array<double, 3> rgb;
    for (int c = 0; c < 3; ++c) {
        const Parameter *p = const_cast<Engine *>(this)->findParameter(layer, path + '/' + QChar("rgb"[c]));
        if (!p || !p->isNumber() || p->colorComponent() != c) return false;
        rgb[c] = p->number();
    }
    *value = rgb;
    return true;
}

bool Engine::setAnimColor(quint64 layer, const QString &path, const std::array<double, 3> &value)
{
    for (const auto &l : m_layers) if (l->id == layer && l->locked) return false;
    std::array<Parameter *, 3> channels;
    for (int c = 0; c < 3; ++c) {
        channels[c] = findParameter(layer, path + '/' + QChar("rgb"[c]));
        const Parameter *p = channels[c];
        if (!std::isfinite(value[c]) || !p || !p->animatable() || p->colorComponent() != c) return false;
    }
    // Validate the entire target first: a missing/replaced shader must never receive a partial color.
    for (int c = 0; c < 3; ++c) {
        channels[c]->setNumber(value[c]);
        if (layer) releaseFromFades(layer, qs(channels[c]->path()));
    }
    return true;
}

Engine::AnimationTargetState Engine::captureAnimationTargets(quint64 layer) const
{
    Lock lk(&m_mutex);
    AnimationTargetState state;
    state.layer = layer;
    for (const auto &l : m_layers) if (l->id == layer) state.layerAnimations = l->anims;
    for (const auto &a : m_animations)
        if (std::any_of(a.tracks.begin(), a.tracks.end(), [layer](const pxanim::Track &t) { return t.holder == layer; }))
            state.timelines.push_back(a);
    return state;
}

void Engine::restoreAnimationTargets(const AnimationTargetState &state)
{
    bool changed = false;
    {
        Lock lk(&m_mutex);
        if (!state.layer || indexOfId(state.layer) < 0) return;
        restoreLayerAnims(state.layer, state.layerAnimations);
        for (const auto &before : state.timelines) {
            const int index = indexOfAnimation(before.id);
            if (index < 0) continue;
            // Restore the captured start values too. setAnimation() intentionally discards captures for
            // newly added tracks, which would change an undone "start from current value" transition.
            m_animations[size_t(index)].tracks = before.tracks;
            m_player.clearHistory(0, before.id);
            changed = true; // the shared timeline's clock and transport keep running
        }
    }
    if (changed) emit animationsChanged();
}

void Engine::remapAnimationTargets(quint64 layer, const std::vector<std::pair<QString, QString>> &prefixes)
{
    if (prefixes.empty()) return;
    Lock lk(&m_mutex);
    bool localChanged = false, sharedChanged = false;
    auto remap = [&](pxanim::Track &track) {
        if (track.holder != layer) return false;
        for (const auto &[from, to] : prefixes) {
            const QString path = qs(track.path);
            const bool match = path == from || path.startsWith(from + '/') ||
                               ((track.color || track.isPoint()) && from.startsWith(path + '/'));
            if (!match) continue;
            if (to.isEmpty()) return true;
            track.path = ss(to + path.mid(from.size()));
            pxanim::sortKeys(track);
            return false;
        }
        return false;
    };
    for (auto &l : m_layers) if (l->id == layer) {
        for (auto it = l->anims.begin(); it != l->anims.end();) {
            if (!it->tracks.empty()) {
                const std::string before = it->tracks.front().path;
                auto view = l->animViews.extract(qs(before));
                if (remap(it->tracks.front())) { it = l->anims.erase(it); localChanged = true; continue; }
                if (view) {
                    view.key() = qs(it->tracks.front().path);
                    l->animViews.insert(std::move(view));
                }
                localChanged |= it->tracks.front().path != before;

            }
            ++it;
        }
    }
    for (auto &a : m_animations) {
        bool changed = false;
        for (auto it = a.tracks.begin(); it != a.tracks.end();) {
            const std::string before = it->path;
            if (remap(*it)) { // its destination is gone: the track with it
                changed = true;
                it = a.tracks.erase(it);
                continue;
            }
            changed |= it->path != before;
            ++it;
        }
        if (changed) m_player.clearHistory(0, a.id);
        sharedChanged |= changed;
    }
    // Source/FX edits call this under the lock. Refresh editors after the new topology is complete.
    if (localChanged || sharedChanged) QMetaObject::invokeMethod(this, [this, layer, localChanged, sharedChanged] {
        if (localChanged) emit layerAnimsChanged(layer);
        if (sharedChanged) emit animationsChanged();
    }, Qt::QueuedConnection);
}

void Engine::removeSourceAnimations(Layer &layer)
{
    std::vector<std::pair<QString, QString>> removed;
    for (const auto *parameter : layer.parameters())
        if (partOf(qs(parameter->path())) & (PartSource | PartTransport)) removed.push_back({qs(parameter->path()), {}});
    remapAnimationTargets(layer.id, removed);
}

bool Engine::parameterInfo(quint64 layer, const QString &path, ParamInfo *info) const
{
    Lock lk(&m_mutex);
    const Parameter *p = const_cast<Engine *>(this)->findParameter(layer, path);
    if (!p) return false;
    if (info) *info = p->info();
    return true;
}

QJsonValue Engine::parameterValue(quint64 layer, const QString &path) const
{
    Lock lk(&m_mutex);
    const Parameter *p = const_cast<Engine *>(this)->findParameter(layer, path);
    return p && p->isStored() ? pxs::convert::toJson(p->stored()) : QJsonValue(QJsonValue::Undefined);
}

bool Engine::setParameter(quint64 layer, const QString &path, const QJsonValue &v)
{
    Lock lk(&m_mutex);
    Parameter *p = findParameter(layer, path);
    if (!p || !p->setStored(pxs::convert::fromJson(v))) return false;
    if (layer) releaseFromFades(layer, path);
    return true;
}

QString Engine::shaderPrefix(quint64 layer, int slot) const
{
    if (slot < 0) return QString();
    Lock lk(&m_mutex);
    for (const auto &l : m_layers) {
        if (l->id != layer) continue;
        QStringList names;
        for (const auto &x : l->effects) names << x->name();
        const QStringList segs = oscUniqueSegments(names);
        return slot < segs.size() ? QStringLiteral("fx/%1/").arg(segs[slot]) : QString();
    }
    return QString();
}

// ---------------------------------------------------------------------------
// The animations of a layer's numbers

void Engine::applyLayerAnim(Layer &l, Animation &a, double dt)
{
    if (a.tracks.empty()) return;
    const pxanim::Track &t = a.tracks.front();
    if (!t.enabled || t.path.empty()) return;
    const QString param = qs(t.path);
    using Part = pxanim::Player::Key::Part;
    if (t.isPoint()) {
        std::array<double, 2> v{std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()};
        for (int c = 0; c < 2; ++c) {
            const pxanim::Track &axis = t.axes[size_t(c)];
            if (axis.enabled && !axis.isEvents()) v[size_t(c)] = m_player.filter(layerFilterKey(t.holder, param, c ? Part::Y : Part::X), axis.filters,
                                                                axis.valueAt(a.position(), a.played()), dt, a.played());
        }
        if (!(t.axes[0].isEvents() && t.axes[1].isEvents())) setAnimPoint(t.holder, param, v[0], v[1]);
        return;
    }
    if (t.isEvents()) return; // fired as the clock crosses them, not held
    if (t.color) {
        auto rgb = t.colorAt(a.position());
        for (int c = 0; c < 3; ++c)
            rgb[size_t(c)] = m_player.filter(layerFilterKey(l.id, param, Part(int(Part::Red) + c)), t.filters, rgb[size_t(c)], dt, a.played());
        setAnimColor(l.id, param, rgb);
        return;
    }
    const double v = m_player.filter(layerFilterKey(l.id, param), t.filters, t.valueAt(a.position(), a.played()), dt, a.played());
    Parameter *p = l.parameter(param);
    if (std::isfinite(v) && p && p->setNumber(v)) releaseFromFades(l.id, param);
}

void Engine::startLayerAnim(Animation &a)
{
    a.state = pxtime::State::Stopped; // Play from the start, its "current value" keys read now
    Layer *owner = nullptr;
    for (auto &lp : m_layers)
        for (Animation &x : lp->anims)
            if (&x == &a) owner = lp.get();
    controlLocked(&a, pxtime::Action::Play, 0, a.loop, a.repeat, owner);
}

static Animation *findLayerAnim(Layer &l, const QString &param)
{
    for (Animation &a : l.anims)
        if (!a.tracks.empty() && a.tracks.front().path == param) return &a;
    return nullptr;
}

std::vector<Animation> Engine::layerAnims(quint64 layer) const
{
    Lock lk(&m_mutex);
    for (auto &l : m_layers)
        if (l->id == layer) return l->anims;
    return {};
}

bool Engine::layerAnim(quint64 layer, const QString &param, Animation *a) const
{
    Lock lk(&m_mutex);
    for (auto &l : m_layers)
        if (l->id == layer)
            if (const Animation *x = findLayerAnim(*l, param)) {
                if (a) *a = *x;
                return true;
            }
    return false;
}

void Engine::assignLayerAnims(Layer &l, const std::vector<Animation> &anims)
{
    m_player.clearHistory(l.id, 0);
    std::vector<Animation> old = std::move(l.anims);
    l.anims.clear();
    for (const Animation &in : anims) {
        if (in.tracks.empty() || in.tracks.front().path.empty() || findLayerAnim(l, qs(in.tracks.front().path)))

            continue; // one animation per number
        Animation a = in;
        a.tracks.resize(1);
        pxanim::Track &t = a.tracks.front();
        t.holder = l.id;
        pxanim::sortKeys(t);
        a.state = pxtime::State::Stopped;
        a.clock = 0;
        a.oscillatorOffset = 0;
        a.reversed = false;
        const Animation *was = nullptr;
        for (const Animation &o : old)
            if (!o.tracks.empty() && o.tracks.front().path == t.path) was = &o;
        if (was && was->tracks.front().enabled && t.enabled) { // it goes on from where it is
            a.state = was->state;
            a.clock = was->clock;
            a.oscillatorOffset = was->oscillatorOffset;
            a.reversed = was->reversed;
            a.loop = was->loop;
            a.repeat = was->repeat;
            a.setLoop(in.loop, in.repeat);
            a.clock = std::min(a.clock, a.length());
            t.captured = was->tracks.front().captured;
            t.capturedRgb = was->tracks.front().capturedRgb;
            if (t.isPoint() && was->tracks.front().isPoint()) for (int c = 0; c < 2; ++c)
                t.axes[size_t(c)].captured = was->tracks.front().axes[size_t(c)].captured;
        }
        l.anims.push_back(a);
    }
    // New, or turned on: from the start
    for (Animation &a : l.anims) {
        const std::string &param = a.tracks.front().path;
        bool wasOn = false;
        for (const Animation &o : old)
            if (!o.tracks.empty() && o.tracks.front().path == param) wasOn = o.tracks.front().enabled;
        if (a.tracks.front().enabled && !wasOn) controlLocked(&a, pxtime::Action::Play, 0, a.loop, a.repeat, &l);
    }
}

void Engine::restoreLayerAnims(quint64 layer, std::vector<Animation> anims)
{
    {
        Lock lock(&m_mutex);
        const int index = indexOfId(layer);
        if (index < 0 || isLocked(index)) return;
        auto &current = m_layers[size_t(index)]->anims;
        m_player.clearHistory(layer, 0);
        current = std::move(anims);
    }
    emit layerAnimsChanged(layer);
}

void Engine::setLayerAnims(quint64 layer, const std::vector<Animation> &anims)
{
    {
        Lock lk(&m_mutex);
        Layer *l = nullptr;
        for (auto &x : m_layers)
            if (x->id == layer) l = x.get();
        if (!l) return;
        assignLayerAnims(*l, anims);
    }
    emit layerAnimsChanged(layer);
}

void Engine::setLayerAnim(quint64 layer, const QString &param, const Animation *a, int at)
{
    {
        Lock lk(&m_mutex);
        Layer *l = nullptr;
        for (auto &x : m_layers)
            if (x->id == layer) l = x.get();
        if (!l) return;
        std::vector<Animation> list = l->anims; // the others as they are
        auto it = std::find_if(list.begin(), list.end(), [&](const Animation &x) { return x.tracks.front().path == param; });
        if (a && it != list.end()) {
            *it = *a;
        } else if (a) {
            list.insert(at >= 0 && at <= int(list.size()) ? list.begin() + at : list.end(), *a);
        } else if (it != list.end()) {
            list.erase(it);
        } else {
            return;
        }
        assignLayerAnims(*l, list);
    }
    emit layerAnimsChanged(layer);
}

void Engine::setLayerAnimOn(quint64 layer, const QString &param, bool on)
{
    {
        Lock lk(&m_mutex); // read and written under the same lock: an edit meanwhile is not lost
        Layer *l = nullptr;
        for (auto &x : m_layers)
            if (x->id == layer) l = x.get();
        Animation *a = l ? findLayerAnim(*l, param) : nullptr;
        if (!a || a->tracks.front().enabled == on) return;
        std::vector<Animation> list = l->anims;
        for (Animation &x : list)
            if (x.tracks.front().path == param) x.tracks.front().enabled = on;
        assignLayerAnims(*l, list);
    }
    emit layerAnimsChanged(layer);
}

int Engine::layerAnimIndex(quint64 layer, const QString &param) const
{
    Lock lk(&m_mutex);
    for (auto &l : m_layers)
        if (l->id == layer)
            for (size_t i = 0; i < l->anims.size(); ++i)
                if (l->anims[i].tracks.front().path == param) return int(i);
    return -1;
}

void Engine::setLayerAnimView(quint64 layer, const QString &param, bool pinned, bool folded)
{
    {
        Lock lk(&m_mutex);
        for (auto &l : m_layers)
            if (l->id == layer && findLayerAnim(*l, param)) l->animViews[param] = {pinned, folded};
    }
    emit layerAnimsChanged(layer);
}

LayerAnimView Engine::layerAnimView(quint64 layer, const QString &param) const
{
    Lock lk(&m_mutex);
    for (const auto &l : m_layers)
        if (l->id == layer) {
            const auto it = l->animViews.find(param);
            return it == l->animViews.end() ? LayerAnimView{} : it->second;
        }
    return {};
}

void Engine::controlLayerAnim(quint64 layer, const QString &param, pxtime::Action action, double time, pxtime::Loop loop, int repeat)
{
    {
        Lock lk(&m_mutex);
        for (auto &l : m_layers)
            if (l->id == layer)
                if (Animation *a = findLayerAnim(*l, param)) controlLocked(a, action, time, loop, repeat, l.get());
    }
    if (action == pxtime::Action::LoopMode || action == pxtime::Action::Speed) emit layerAnimsChanged(layer); // its definition
}

void Engine::waveAround(quint64 layer, const QString &param, double *center, double *amplitude) const
{
    double lo = 0, hi = 1, v = 0;
    for (const AnimParam &p : animatableParams(layer))
        if (p.path == param) lo = p.min, hi = p.max;
    if (!animParamValue(layer, param, &v)) v = (lo + hi) / 2;
    QSize comp;
    {
        Lock lk(&m_mutex);
        comp = m_compSize;
    }
    const bool horizontal = param.endsWith("/x") || param == "width";
    *center = v;
    ParamInfo info;
    parameterInfo(layer, param, &info);
    if (info.ramp == ParamInfo::Ramp::Angle) {
        *center = 0; // a saw turns round and round, a sine swings
        *amplitude = 180;
    } else if (param.startsWith("position/") || param.startsWith("size/") || param.startsWith("pivot/") || param == "width" ||
               param == "height") {
        *amplitude = 0.1 * (horizontal ? comp.width() : comp.height()); // pixels: a tenth of the composition
    } else {
        *amplitude = std::min(v - lo, hi - v); // as far as it can go both ways…
        if (*amplitude < 0.1 * (hi - lo) / 2) { // …or, at a bound, the whole range
            *center = (lo + hi) / 2;
            *amplitude = (hi - lo) / 2;
        }
    }
}

Animation Engine::makeLayerAnim(quint64 layer, const QString &param, int wave) const
{
    const auto points = animatablePoints(layer);
    const std::string utf8 = ss(param);
    if (std::any_of(points.begin(), points.end(), [&](const auto &p) { return p.path == utf8; })) {
        Animation a;
        pxanim::Track t;
        t.holder = layer;
        t.path = utf8;
        for (int c = 0; c < 2; ++c) {
            auto axis = makeLayerAnim(layer, param + (c ? "/y" : "/x"), wave).tracks.front();
            if (wave >= 0 && c == 1) axis.oscillator.phase = 0.25; // a quarter cycle: an ellipse for sine waves
            t.axes.push_back(axis);
        }
        a.tracks = {t};
        return a;
    }
    const auto colors = animatableColors(layer);
    if (std::any_of(colors.begin(), colors.end(), [&](const auto &p) { return p.path == utf8; })) {
        Animation a;
        pxanim::Track t;
        t.holder = layer;
        t.path = utf8;
        t.color = true;
        pxtime::Key start, end;
        end.t = a.duration;
        animColorValue(layer, param, &start.rgb);
        end.rgb = start.rgb;
        t.keys = {start, end};
        a.tracks = {t};
        return a;
    }
    double v = 0, center = 0, amp = 0;
    waveAround(layer, param, &center, &amp);
    if (!animParamValue(layer, param, &v)) v = center;
    Animation a;
    a.duration = 4;
    a.loop = pxtime::Loop::Loop;
    pxanim::Track t;
    t.holder = layer;
    t.path = utf8;
    t.oscillator.seed = QRandomGenerator::global()->generate() | 1u;
    if (wave >= 0) {
        t.oscillating = true;
        t.oscillator.wave = pxtime::Wave(std::clamp(wave, 0, pxtime::kWaveCount - 1));
        t.oscillator.period = 2;
        t.oscillator.center = center;
        t.oscillator.amplitude = amp;
    } else { // from where it is, out and back
        const double far = std::abs(center + amp - v) >= std::abs(center - amp - v) ? center + amp : center - amp;
        auto keyAt = [](double time, double value) {
            pxtime::Key key;
            key.t = time;
            key.v = value;
            key.curve = 3;
            return key;
        };
        t.keys = {keyAt(0, v), keyAt(a.duration / 2, far), keyAt(a.duration, v)};
    }
    a.tracks.push_back(t);
    return a;
}

// ---------------------------------------------------------------------------
// Project

// How a timeline is saved (its keys, its oscillator, its transport) is pxs-core's: what a track drives is said here, beside it

// Its duration, loop, passes and speed, written into / read from an object that says more
static void animTransportToJson(const Animation &a, QJsonObject &o)
{
    Animation transport;
    static_cast<pxtime::Transport &>(transport) = a;
    const QJsonObject d = pxs::timeline::definitionToJson(transport);
    for (const char *key : {"duration", "loop", "repeat", "speed"})
        if (d.contains(QLatin1String(key))) o[QLatin1String(key)] = d.value(QLatin1String(key));
}

static void animTransportFromJson(Animation &a, const QJsonObject &o)
{
    QJsonObject d{{"id", 1}, {"tracks", QJsonArray()}};
    for (const char *key : {"duration", "loop", "repeat", "speed"})
        if (o.contains(QLatin1String(key))) d[QLatin1String(key)] = o.value(QLatin1String(key));
    if (const auto read = pxs::timeline::definitionFromJson(d))
        static_cast<pxtime::Transport &>(a) = static_cast<const pxtime::Transport &>(*read);
}

// A track without what it drives
static void animTrackToJson(const pxanim::Track &t, QJsonObject &o)
{
    const QJsonObject d = pxs::timeline::trackToJson(t);
    for (auto it = d.begin(); it != d.end(); ++it)
        if (it.key() != QLatin1String("holder") && it.key() != QLatin1String("path") &&
            it.key() != QLatin1String("name") && it.key() != QLatin1String("slug"))
            o[it.key()] = it.value();
}

// `t` has its holder and path: the rest is read (left as it is when the text is not a track)
static void animTrackFromJson(pxanim::Track &t, QJsonObject o, double duration)
{
    o["holder"] = double(t.holder);
    o["path"] = qs(t.path);
    o.remove("name");
    o.remove("slug");
    if (const auto read = pxs::timeline::trackFromJson(o, duration)) t = *read;
}


QJsonObject layerAnimToJson(const Animation &a)
{
    QJsonObject o;
    if (a.tracks.empty()) return o;
    o["param"] = qs(a.tracks.front().path);
    animTransportToJson(a, o);
    animTrackToJson(a.tracks.front(), o);
    // Its transport (what a snapshot recalls; a project opened plays the ones that are on)
    o["state"] = a.state == pxtime::State::Playing ? "playing" : a.state == pxtime::State::Paused ? "paused" : "stopped";
    if (a.state == pxtime::State::Paused) o["clock"] = a.clock;
    return o;
}

pxtime::State animStateFromJson(const QJsonObject &o)
{
    const QString s = o.value("state").toString();
    if (s == QLatin1String("paused")) return pxtime::State::Paused;
    if (s == QLatin1String("stopped")) return pxtime::State::Stopped;
    return pxtime::State::Playing; // "playing"
}

Animation layerAnimFromJson(const QJsonObject &o, quint64 layer)
{
    Animation a;
    animTransportFromJson(a, o);
    pxanim::Track t;
    t.holder = layer;
    t.path = ss(o.value("param").toString());
    animTrackFromJson(t, o, a.duration);
    a.tracks.push_back(t);
    return a;
}

QJsonArray Engine::animationsToJson() const
{
    QJsonArray out;
    for (const Animation &a : m_animations) {
        QJsonArray tracks;
        for (const pxanim::Track &t : a.tracks) {
            QJsonObject o{{"layer", QString::number(t.holder)}, {"param", qs(t.path)}};
            animTrackToJson(t, o);
            tracks.append(o);
        }
        QJsonObject o{{"id", QString::number(a.id)}, {"name", qs(a.name)}, {"tracks", tracks}};
        animTransportToJson(a, o);
        out.append(o);
    }
    return out;
}

// A timeline as animationsToJson writes it: its id, name, transport and tracks
static Animation timelineFromJson(const QJsonObject &o)
{
    Animation a;
    a.id = o.value("id").toString().toULongLong();
    a.name = ss(o.value("name").toString());
    animTransportFromJson(a, o);
    for (const QJsonValue &tv : o.value("tracks").toArray()) {
        const QJsonObject to = tv.toObject();
        pxanim::Track t;
        t.holder = to.value("layer").toString().toULongLong();
        t.path = ss(to.value("param").toString());
        animTrackFromJson(t, to, a.duration);
        a.tracks.push_back(t);
    }
    return a;
}

QJsonArray Engine::captureTimelines() const
{
    Lock lk(&m_mutex);
    QJsonArray out = animationsToJson();
    for (int k = 0; k < int(out.size()) && k < int(m_animations.size()); ++k) {
        QJsonObject o = out[k].toObject();
        const Animation &a = m_animations[size_t(k)];
        o["state"] = a.state == pxtime::State::Playing ? "playing" : a.state == pxtime::State::Paused ? "paused" : "stopped";
        o["clock"] = a.clock; // where it is, playing or not
        out[k] = o;
    }
    return out;
}

void Engine::recallTimelines(const QJsonArray &stored, bool stopOthers)
{
    const quint64 recall = ++m_timelineRecall;
    if (stopOthers) {
        QSet<quint64> held;
        for (const QJsonValue &v : stored) held.insert(v.toObject().value("id").toString().toULongLong());
        std::vector<quint64> others;
        {
            Lock lk(&m_mutex);
            for (const Animation &x : m_animations)
                if (!held.contains(x.id) && x.state != pxtime::State::Stopped) others.push_back(x.id);
        }
        for (const quint64 id : others) controlAnimation(id, pxtime::Action::Stop);
    }
    for (const QJsonValue &v : stored) {
        const QJsonObject o = v.toObject();
        if (!o.value("included").toBool(true)) continue;
        const double delay = std::clamp(o.value("delay").toDouble(0), 0.0, 600.0);
        if (delay > 0)
            QTimer::singleShot(int(std::lround(delay * 1000)), this, [this, o, recall] {
                if (recall == m_timelineRecall) recallTimeline(o);
            });
        else
            recallTimeline(o);
    }
}

void Engine::recallTimeline(const QJsonObject &o)
{
    {
        const Animation a = timelineFromJson(o);
        if (!a.id) return;
        const int i = indexOfAnimation(a.id);
        if (i < 0) addAnimation(a, -1);
        else setAnimation(i, a); // its definition; its transport is set below
        const double clock = o.value("clock").toDouble();
        const QString state = o.value("state").toString();
        if (state == QLatin1String("playing")) {
            controlAnimation(a.id, pxtime::Action::Seek, clock);
            controlAnimation(a.id, pxtime::Action::Play);
        } else if (state == QLatin1String("paused")) {
            controlAnimation(a.id, pxtime::Action::Seek, clock);
            controlAnimation(a.id, pxtime::Action::Pause);
        } else {
            controlAnimation(a.id, pxtime::Action::Stop);
        }
    }
}

void Engine::animationsFromJson(const QJsonArray &arr)
{
    m_animations.clear();
    for (const QJsonValue &v : arr) {
        Animation a = timelineFromJson(v.toObject());
        bool taken = !a.id;
        for (const Animation &x : m_animations) taken = taken || x.id == a.id;
        if (taken) a.id = 0;
        m_animations.push_back(a);
    }
    m_nextAnimationId = 1;
    for (const Animation &a : m_animations) m_nextAnimationId = std::max<quint64>(m_nextAnimationId, a.id + 1);
    for (Animation &a : m_animations)
        if (!a.id) a.id = m_nextAnimationId++;
}

// What a timeline told to play will play, in real seconds (a sequence's step waits for it)
double Engine::animationPlayTime(quint64 id) const
{
    Lock lk(&m_mutex);
    for (const Animation &a : m_animations) {
        if (a.id != id) continue;
        const double len = a.length();
        if (!std::isfinite(len)) return 0; // endless: nothing to wait for
        const double v = a.speed * timeScale();
        if (v <= 1e-9) return std::numeric_limits<double>::infinity(); // frozen: waits for its speed
        return (a.state == pxtime::State::Stopped ? len : std::max(0.0, len - a.clock)) / v; // in real seconds
    }
    return 0;
}

// What a timeline that was told to play still has to play, in real seconds: 0 once it is over (or stopped,
// or gone, or endless: nothing to wait for), infinity while it does not move (paused, or speed 0)
double Engine::animationRemaining(quint64 id) const
{
    Lock lk(&m_mutex);
    for (const Animation &a : m_animations) {
        if (a.id != id) continue;
        const double len = a.length();
        if (a.state == pxtime::State::Stopped || !std::isfinite(len)) return 0;
        const double v = a.speed * timeScale();
        if (a.state == pxtime::State::Paused || v <= 1e-9) return std::numeric_limits<double>::infinity();
        return std::max(0.0, len - a.clock) / v;
    }
    return 0;
}


namespace {
Engine::AnimationPlayback playbackOf(const Animation &a, bool captures)
{
    Engine::AnimationPlayback out;
    out.id = a.id; out.name = qs(a.name); 
out.state = a.state; out.loop = a.loop;
    out.position = a.position(); out.duration = a.duration; out.clock = a.clock;
    out.played = a.played(); out.backwards = a.backwardsAt(a.clock);
    out.speed = a.speed; out.length = a.length(); out.tracks = int(a.tracks.size());
    out.pass = a.pass();
    if (captures) {
        out.captured.reserve(a.tracks.size());
        out.capturedRgb.reserve(a.tracks.size());
        for (const auto &track : a.tracks) {
            out.captured.push_back(track.captured);
            out.capturedRgb.push_back(track.capturedRgb);
            const double nan = std::numeric_limits<double>::quiet_NaN();
            out.capturedXy.push_back(track.isPoint() ? std::array<double, 2>{track.axes[0].captured, track.axes[1].captured}
                                                   : std::array<double, 2>{nan, nan});
        }
    }
    return out;
}
}

bool Engine::sampleAnimations(std::vector<AnimationPlayback> *out) const
{
    if (!out || !m_mutex.tryLock()) return false;
    std::vector<AnimationPlayback> sample;
    sample.reserve(m_animations.size());
    for (const auto &animation : m_animations) sample.push_back(playbackOf(animation, false));
    m_mutex.unlock();
    *out = std::move(sample);
    return true;
}

bool Engine::sampleAnimation(quint64 timeline, quint64 layer, const QString &param, AnimationPlayback *out) const
{
    if (!out || !m_mutex.tryLock()) return false;
    const Animation *found = nullptr;
    if (timeline) {
        for (const auto &animation : m_animations) if (animation.id == timeline) { found = &animation; break; }
    } else {
        for (const auto &owner : m_layers) if (owner->id == layer)
            for (const auto &animation : owner->anims)
                if (!animation.tracks.empty() && animation.tracks.front().path == param) { found = &animation; break; }
    }
    if (found) *out = playbackOf(*found, true);
    m_mutex.unlock();
    return found != nullptr;
}

// --- pxs-core's animation::Host (EngineHosts.h)
bool EngineAnimationHost::animationFilterSignal(const pxanim::Player::Key &key, double *input, std::vector<double> *stages) const
{
    return m_e.animationFilterSignal(key, input, stages);
}
std::vector<ParamInfo> EngineAnimationHost::animatableParams(std::uint64_t holder) const { return m_e.animatableParams(holder); }
std::vector<ParamInfo> EngineAnimationHost::animatableColors(std::uint64_t holder) const { return m_e.animatableColors(holder); }
std::vector<ParamInfo> EngineAnimationHost::animatablePoints(std::uint64_t holder) const { return m_e.animatablePoints(holder); }
std::optional<std::pair<double, double>> EngineAnimationHost::externalAnimationRange(std::uint64_t holder, const std::string &path) const
{
    return m_e.externalAnimationRange(holder, qs(path));
}
bool EngineAnimationHost::animParamValue(std::uint64_t holder, const std::string &path, double *value) const
{
    return m_e.animParamValue(holder, qs(path), value);
}
bool EngineAnimationHost::animColorValue(std::uint64_t holder, const std::string &path, std::array<double, 3> *value) const
{
    return m_e.animColorValue(holder, qs(path), value);
}
void EngineAnimationHost::waveAround(std::uint64_t holder, const std::string &path, double *center, double *amplitude) const
{
    m_e.waveAround(holder, qs(path), center, amplitude);
}
pxanim::TrackModes EngineAnimationHost::trackModes(std::uint64_t holder, const std::string &path) const { return m_e.trackModes(holder, qs(path)); }
bool EngineAnimationHost::parameterInfo(std::uint64_t holder, const std::string &path, ParamInfo *info) const
{
    return m_e.parameterInfo(holder, qs(path), info);
}
