// The timecode outputs, their MIDI ports and their LTC channels are the devices' (pxs-qt's Devices). A Timecode device is a timecode
// output: its OUT patches are its routes (a MIDI endpoint: MTC; a channel of an audio endpoint: LTC). A MIDI endpoint is a MIDI output.
// An LTC channel is a channel of an audio endpoint, patched from a timecode. A viewport route (ATC, in the pictures of its NDI and
// DeckLink outputs) is the application's: it is kept here, by the timecode device's id. TimecodeRouter (TimecodeOutputs.h) sends what
// the routes say; the snapshots of the outputs it takes are made from the devices here.
#include "EngineInternal.h"

#include <pxs/Devices.h>

#include <algorithm>
#include <set>

namespace {

// The route id of an LTC channel: its audio endpoint and its channel (0-based; the routes name it by this id)
constexpr quint64 kChannelStride = 256;
quint64 channelRoute(quint64 endpoint, int channel0) { return endpoint * kChannelStride + quint64(channel0); }
quint64 endpointOfChannel(quint64 route) { return route / kChannelStride; }
int channelOfRoute(quint64 route) { return int(route % kChannelStride); }

QString text(const std::string &s) { return QString::fromUtf8(s.data(), qsizetype(s.size())); }
std::string utf8(const QString &s) { return s.toUtf8().toStdString(); }

// The Timecode devices, by id
std::vector<const pxs::core::device::Device *> timecodeDevices(const pxs::devices::Devices &devices)
{
    std::vector<const pxs::core::device::Device *> out;
    for (const auto *d : devices.all())
        if (d->kind == pxs::core::device::Kind::Timecode) out.push_back(d);
    return out;
}

} // namespace

// The routes a timecode device has now: its OUT patches in their order, then its viewports
QStringList Engine::timecodeRoutesOf(quint64 timecode) const
{
    QStringList routes;
    const pxs::core::device::Device *d = m_devices->find(timecode);
    if (!d) return routes;
    for (const auto &p : d->patches) {
        if (p.direction != pxs::core::device::Direction::Out) continue;
        const auto *e = m_devices->endpoint(p.endpoint);
        if (!e) continue;
        if (e->kind == pxs::core::device::Kind::Midi) routes << tcroute::midi(e->id);
        else if (e->kind == pxs::core::device::Kind::Audio) routes << tcroute::audio(channelRoute(e->id, p.channel - 1));
    }
    if (const auto it = m_tcViewports.find(timecode); it != m_tcViewports.end())
        for (const QString &v : it->second)
            if (routeTargetExists(v) && !routes.contains(v)) routes << v;
    return routes;
}

QString Engine::uniquePatchName(const QString &base, PatchKind kind) const
{
    std::set<QString> names;
    switch (kind) {
    case PatchKind::Timecode:
        for (const auto *d : timecodeDevices(*m_devices)) names.insert(text(d->name));
        break;
    case PatchKind::Midi:
        for (const auto &m : midiOutputs()) names.insert(m.name);
        break;
    case PatchKind::Audio:
        for (const auto *e : m_devices->endpoints())
            if (e->kind == pxs::core::device::Kind::Audio) names.insert(text(e->name));
        break;
    }
    const QString stem = !base.isEmpty()                 ? base
                         : kind == PatchKind::Midi      ? QStringLiteral("MIDI")
                         : kind == PatchKind::Audio     ? QStringLiteral("LTC")
                                                        : QStringLiteral("Timecode");
    if (!base.isEmpty() && !names.count(base)) return base;
    for (int k = base.isEmpty() ? 1 : 2;; ++k)
        if (!names.count(QStringLiteral("%1 %2").arg(stem).arg(k))) return QStringLiteral("%1 %2").arg(stem).arg(k);
}

bool Engine::routeTargetExists(const QString &route) const
{
    const quint64 id = tcroute::id(route);
    switch (tcroute::kind(route)) {
    case tcroute::Kind::Midi: {
        const auto *e = m_devices->endpoint(id);
        return e && e->kind == pxs::core::device::Kind::Midi && e->manual;
    }
    case tcroute::Kind::Audio: {
        const auto *e = m_devices->endpoint(endpointOfChannel(id));
        return e && e->kind == pxs::core::device::Kind::Audio && e->manual && channelOfRoute(id) >= 0;
    }
    case tcroute::Kind::Viewport: {
        const int i = indexOfId(id);
        return i >= 0 && m_layers[size_t(i)]->isViewport;
    }
    case tcroute::Kind::None: break;
    }
    return false;
}

bool Engine::hasTimecodeOutput(quint64 id) const
{
    const auto *d = m_devices->find(id);
    return d && d->kind == pxs::core::device::Kind::Timecode;
}

std::vector<TimecodeOutput> Engine::timecodeOutputs() const
{
    std::vector<TimecodeOutput> out;
    for (const auto *d : timecodeDevices(*m_devices)) {
        TimecodeOutput t;
        t.id = d->id;
        t.name = text(d->name);
        t.routes = timecodeRoutesOf(d->id);
        out.push_back(t);
    }
    return out;
}

quint64 Engine::addTimecodeOutput(const QString &name)
{
    pxs::core::device::Device d = *pxs::core::device::defaultDevice(pxs::core::device::Kind::Timecode);
    d.name = utf8(uniquePatchName(name.trimmed(), PatchKind::Timecode));
    const quint64 id = m_devices->add(d);
    emit timecodeRoutingChanged();
    return id;
}

bool Engine::setTimecodeOutput(const TimecodeOutput &o)
{
    const auto *held = m_devices->find(o.id);
    if (!held || held->kind != pxs::core::device::Kind::Timecode) return false;
    // A destination takes one timecode output: the others' routes are left out (the first one keeps it)
    std::set<QString> taken;
    for (const auto *d : timecodeDevices(*m_devices))
        if (d->id != o.id)
            for (const QString &r : timecodeRoutesOf(d->id)) taken.insert(r);
    QStringList routes = o.routes;
    tcroute::claim(routes, taken, [this](const QString &route) { return routeTargetExists(route); });

    pxs::core::device::Device d = *held;
    const QString name = o.name.trimmed();
    if (!name.isEmpty()) d.name = utf8(name);
    d.patches.erase(std::remove_if(d.patches.begin(), d.patches.end(),
                                   [](const auto &p) { return p.direction == pxs::core::device::Direction::Out; }),
                    d.patches.end());
    QStringList viewports;
    for (const QString &r : routes) {
        switch (tcroute::kind(r)) {
        case tcroute::Kind::Midi:
            d.patches.push_back({tcroute::id(r), pxs::core::device::Direction::Out, 1, 1, 1});
            break;
        case tcroute::Kind::Audio: {
            const quint64 route = tcroute::id(r);
            d.patches.push_back({endpointOfChannel(route), pxs::core::device::Direction::Out, 1, 1, channelOfRoute(route) + 1});
            break;
        }
        case tcroute::Kind::Viewport: viewports << r; break;
        case tcroute::Kind::None: break;
        }
    }
    if (!m_devices->set(d)) return false;
    if (viewports.isEmpty()) {
        m_tcViewports.erase(o.id);
    } else {
        m_tcViewports[o.id] = viewports;
    }
    emit timecodeRoutingChanged();
    return true;
}

void Engine::removeTimecodeOutput(quint64 id)
{
    const int user = timecodeOutputUser(id);
    if (user >= 0) {
        if (std::optional<TimecodeSettings> s = layerTimecode(user)) {
            s->output = 0;
            setLayerTimecode(user, *s);
        }
    }
    if (!hasTimecodeOutput(id)) return;
    m_devices->remove(id);
    m_tcViewports.erase(id);
    emit timecodeRoutingChanged();
}

QString Engine::routeName(const QString &route) const
{
    const quint64 id = tcroute::id(route);
    switch (tcroute::kind(route)) {
    case tcroute::Kind::Midi:
        if (const auto *e = m_devices->endpoint(id)) return text(e->name);
        break;
    case tcroute::Kind::Audio:
        if (const auto *e = m_devices->endpoint(endpointOfChannel(id)))
            return QStringLiteral("%1 · channel %2").arg(text(e->name)).arg(channelOfRoute(id) + 1);
        break;
    case tcroute::Kind::Viewport: {
        const int i = indexOfId(id);
        if (i >= 0) return m_layers[size_t(i)]->name;
        break;
    }
    case tcroute::Kind::None: break;
    }
    return QString();
}

QString Engine::timecodeOutputStatus(quint64 id) const
{
    if (!hasTimecodeOutput(id)) return QString();
    const int user = timecodeOutputUser(id);
    QString s = user >= 0 ? QStringLiteral("From %1").arg(m_layers[size_t(user)]->name) : QStringLiteral("No layer sends to it");
    QStringList to;
    for (const QString &r : timecodeRoutesOf(id)) {
        const QString name = routeName(r);
        if (!name.isEmpty()) to << QStringLiteral("%1 to %2").arg(tcroute::protocol(tcroute::kind(r)), name);
    }
    return s + QStringLiteral(" · ") + (to.isEmpty() ? QStringLiteral("not patched") : to.join(QStringLiteral(", ")));
}

std::vector<MidiOutput> Engine::midiOutputs() const
{
    std::vector<MidiOutput> out;
    for (const auto *e : m_devices->endpoints()) {
        if (e->kind != pxs::core::device::Kind::Midi || !e->manual) continue;
        MidiOutput m;
        m.id = e->id;
        m.name = text(e->name);
        m.port = text(e->midiPort);
        out.push_back(m);
    }
    return out;
}

quint64 Engine::addMidiOutput(const QString &name)
{
    pxs::core::device::Endpoint e = *pxs::core::device::defaultEndpoint(pxs::core::device::Kind::Midi);
    e.name = utf8(uniquePatchName(name.trimmed(), PatchKind::Midi));
    return m_devices->addEndpoint(e);
}

bool Engine::setMidiOutput(const MidiOutput &o)
{
    const auto *held = m_devices->endpoint(o.id);
    if (!held || held->kind != pxs::core::device::Kind::Midi || !held->manual) return false;
    pxs::core::device::Endpoint e = *held;
    const QString name = o.name.trimmed();
    if (!name.isEmpty()) e.name = utf8(name);
    e.midiPort = utf8(o.port);
    return m_devices->setEndpoint(e);
}

void Engine::removeMidiOutput(quint64 id) { m_devices->removeEndpoint(id); } // the routes to it go with it

QString Engine::midiOutputStatus(quint64 id) const { return m_tcRouter->midiStatus(id); }

std::vector<AudioChannelOutput> Engine::audioChannelOutputs() const
{
    // An LTC channel: each channel of an audio endpoint that a timecode is patched on
    std::set<quint64> channels;
    for (const auto *d : timecodeDevices(*m_devices))
        for (const auto &p : d->patches)
            if (p.direction == pxs::core::device::Direction::Out) {
                const auto *e = m_devices->endpoint(p.endpoint);
                if (e && e->kind == pxs::core::device::Kind::Audio) channels.insert(channelRoute(e->id, p.channel - 1));
            }
    std::vector<AudioChannelOutput> out;
    for (const quint64 route : channels) {
        const auto *e = m_devices->endpoint(endpointOfChannel(route));
        if (!e) continue;
        AudioChannelOutput a;
        a.id = route;
        a.name = routeName(tcroute::audio(route));
        a.device = text(e->audioDevice);
        a.channel = channelOfRoute(route);
        out.push_back(a);
    }
    return out;
}

quint64 Engine::addAudioChannelOutput(const QString &name)
{
    pxs::core::device::Endpoint e = *pxs::core::device::defaultEndpoint(pxs::core::device::Kind::Audio);
    e.name = utf8(uniquePatchName(name.trimmed(), PatchKind::Audio));
    const quint64 endpoint = m_devices->addEndpoint(e);
    return endpoint ? channelRoute(endpoint, 0) : 0;
}

bool Engine::setAudioChannelOutput(const AudioChannelOutput &o)
{
    // The endpoint is the device; the channel moves the timecodes' patches on it
    const quint64 endpoint = endpointOfChannel(o.id);
    const auto *held = m_devices->endpoint(endpoint);
    if (!held || held->kind != pxs::core::device::Kind::Audio || !held->manual) return false;
    pxs::core::device::Endpoint e = *held;
    e.audioDevice = utf8(o.device);
    if (!m_devices->setEndpoint(e)) return false;
    const int from = channelOfRoute(o.id), to = o.channel;
    if (from == to) return true;
    for (const auto *d : timecodeDevices(*m_devices)) {
        pxs::core::device::Device moved = *d;
        bool changed = false;
        for (auto &p : moved.patches)
            if (p.endpoint == endpoint && p.direction == pxs::core::device::Direction::Out && p.channel == from + 1) {
                p.channel = to + 1;
                changed = true;
            }
        if (changed) m_devices->set(moved);
    }
    emit timecodeRoutingChanged();
    return true;
}

void Engine::removeAudioChannelOutput(quint64 id)
{
    // The timecodes patched on that channel lose the patch; the audio endpoint stays (it is a port)
    const quint64 endpoint = endpointOfChannel(id);
    const int channel = channelOfRoute(id) + 1;
    for (const auto *d : timecodeDevices(*m_devices)) {
        pxs::core::device::Device without = *d;
        without.patches.erase(std::remove_if(without.patches.begin(), without.patches.end(),
                                             [&](const auto &p) {
                                                 return p.endpoint == endpoint && p.direction == pxs::core::device::Direction::Out && p.channel == channel;
                                             }),
                              without.patches.end());
        if (without.patches.size() != d->patches.size()) m_devices->set(without);
    }
    emit timecodeRoutingChanged();
}

QString Engine::audioChannelOutputStatus(quint64 id) const { return m_tcRouter->audioStatus(id); }

void Engine::claimTimecodeRoutes()
{
    // A destination takes one timecode output: the first one keeps it (a project loaded with two on one port)
    std::set<QString> taken;
    for (const auto *d : timecodeDevices(*m_devices)) {
        QStringList routes = timecodeRoutesOf(d->id);
        tcroute::claim(routes, taken, [this](const QString &route) { return routeTargetExists(route); });
        TimecodeOutput t;
        t.id = d->id;
        t.name = text(d->name);
        t.routes = routes;
        if (routes != timecodeRoutesOf(d->id)) setTimecodeOutput(t);
    }
}

void Engine::updateTimecodeRouting()
{
    std::vector<TimecodeRouter::Stream> streams;
    for (const auto &l : m_layers) {
        if (!l->tcClock || !l->timecode || !l->timecode->output) continue;
        const quint64 output = l->timecode->output;
        if (!hasTimecodeOutput(output)) continue;
        const auto clock = l->tcClock;
        streams.push_back({output, [clock] { return clock->reading(); }, [clock] { return clock->now(); }, timecodeRoutesOf(output)});
    }
    m_atc = m_tcRouter->configure(std::move(streams), midiOutputs(), audioChannelOutputs());
}

void Engine::timecodeDevicesChanged()
{
    // The state the router needs: each timecode's routes, the MIDI ports and the LTC channels (with their devices)
    QString signature;
    for (const TimecodeOutput &t : timecodeOutputs()) signature += QStringLiteral("T%1:%2;").arg(t.id).arg(t.routes.join(QLatin1Char(',')));
    for (const MidiOutput &m : midiOutputs()) signature += QStringLiteral("M%1:%2;").arg(m.id).arg(m.port);
    for (const AudioChannelOutput &a : audioChannelOutputs()) signature += QStringLiteral("A%1:%2:%3;").arg(a.id).arg(a.device).arg(a.channel);
    if (signature == m_timecodeSignature) return;
    m_timecodeSignature = signature;
    emit timecodeRoutingChanged();
}
