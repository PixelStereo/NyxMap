// Pixel mapping: the fixtures of the project (Fixtures.h) sampled in the composition at every frame (RhiRenderer.cpp),
// their universes built from the colours read back and handed to the DMX sender (pxs/DmxOut.h).
#include "EngineInternal.h"

FixturePatch Engine::fixturePatch() const
{
    Lock lk(&m_mutex);
    return m_fixtures;
}

void Engine::setFixturePatch(FixturePatch p)
{
    p.normalize();
    {
        Lock lk(&m_mutex);
        m_fixtures = std::move(p);
        ++m_fixturesVersion;
        m_fixtureParamsDirty = true;
    }
    emit fixturesChanged();
}

// Each fixture's values a show changes: on / off, solo, its intensity. Read and written in the fixture of that id
// (the lock held by the caller); on / off and solo change the pixels sampled, a write tells the interface
const std::vector<std::unique_ptr<Parameter>> &Engine::fixtureParams()
{
    if (!m_fixtureParamsDirty) return m_fixtureParams;
    m_fixtureParamsDirty = false;
    m_fixtureParams.clear();
    using T = Parameter::Type;
    for (const Fixture &f : m_fixtures.fixtures) {
        const quint64 id = f.id;
        const QString prefix = QStringLiteral("fixture/%1/").arg(id);
        const QString cat = QStringLiteral("Fixtures › %1 › ").arg(f.name.isEmpty() ? QStringLiteral("Fixture %1").arg(id) : f.name);
        auto find = [this, id] { return m_fixtures.findFixture(id); };
        auto flag = [&](const QString &key, const QString &name, bool def, bool Fixture::*field) {
            m_fixtureParams.push_back(std::make_unique<Parameter>(parameter(prefix + key, cat + name, T::Bool)));
            m_fixtureParams.back()->byDefault(def).ramp(Parameter::Ramp::Cut).bind(
                qget([find, field] {
                    const Fixture *x = find();
                    return x ? QVariant(x->*field) : QVariant();
                }),
                qset([this, find, field](const QVariant &v) {
                    Fixture *x = find();
                    if (!x || x->*field == v.toBool()) return;
                    x->*field = v.toBool();
                    ++m_fixturesVersion; // the pixels sampled
                    fixtureValuesTouched();
                }));
        };
        flag(QStringLiteral("enable"), QStringLiteral("On"), true, &Fixture::enabled);
        flag(QStringLiteral("solo"), QStringLiteral("Solo"), false, &Fixture::solo);
        m_fixtureParams.push_back(std::make_unique<Parameter>(parameter(prefix + QStringLiteral("intensity"), cat + QStringLiteral("Intensity"), T::Float)));
        m_fixtureParams.back()->range(0, 1).limits(0, 1).step(0.01).byDefault(1.0).animatable().bind(
            qget([find] {
                const Fixture *x = find();
                return x ? QVariant(x->intensity) : QVariant();
            }),
            qset([this, find](const QVariant &v) {
                Fixture *x = find();
                if (!x) return;
                x->intensity = std::clamp(v.toDouble(), 0.0, 1.0);
                fixtureValuesTouched();
            }));
        // Each fixed channel ("ch5": the fifth from its address): what it sends, set by the show as any value
        for (const FixedChannel &fc : fixedChannels(m_fixtures, f)) {
            const int channel = fc.channel, typeValue = fc.typeValue;
            m_fixtureParams.push_back(std::make_unique<Parameter>(parameter(prefix + QStringLiteral("ch%1").arg(channel),
                                                                  cat + QStringLiteral("Channel %1").arg(channel), T::Int)));
            m_fixtureParams.back()->range(0, 255).limits(0, 255).step(1).byDefault(typeValue).animatable().bind(
                qget([find, channel, typeValue] {
                    const Fixture *x = find();
                    if (!x) return QVariant();
                    const auto own = x->channels.find(channel);
                    return QVariant(own != x->channels.end() && own->second.role == ChannelRole::Fixed ? int(own->second.value) : typeValue);
                }),
                qset([this, find, channel](const QVariant &v) {
                    Fixture *x = find();
                    if (!x) return;
                    const int value = std::clamp(int(std::lround(v.toDouble())), 0, 255);
                    const auto own = x->channels.find(channel);
                    if (own != x->channels.end() && own->second.role == ChannelRole::Fixed && own->second.value == value) return;
                    x->channels[channel] = FixtureChannel{ChannelRole::Fixed, false, quint8(value)};
                    fixtureValuesTouched();
                }));
        }
    }
    // Each group's values ("fixture/g<id>/…"): on / off, solo, intensity, combined with its fixtures' (effectiveOf)
    for (const FixtureGroup &g : m_fixtures.groups) {
        const quint64 id = g.id;
        const QString prefix = QStringLiteral("fixture/g%1/").arg(id);
        const QString cat = QStringLiteral("Fixtures › %1 › ").arg(g.name.isEmpty() ? QStringLiteral("Group %1").arg(id) : g.name);
        auto find = [this, id]() -> FixtureGroup * {
            for (FixtureGroup &x : m_fixtures.groups)
                if (x.id == id) return &x;
            return nullptr;
        };
        auto flag = [&](const QString &key, const QString &name, bool def, bool FixtureGroup::*field) {
            m_fixtureParams.push_back(std::make_unique<Parameter>(parameter(prefix + key, cat + name, T::Bool)));
            m_fixtureParams.back()->byDefault(def).ramp(Parameter::Ramp::Cut).bind(
                qget([find, field] {
                    const FixtureGroup *x = find();
                    return x ? QVariant(x->*field) : QVariant();
                }),
                qset([this, find, field](const QVariant &v) {
                    FixtureGroup *x = find();
                    if (!x || x->*field == v.toBool()) return;
                    x->*field = v.toBool();
                    ++m_fixturesVersion; // the pixels sampled
                    fixtureValuesTouched();
                }));
        };
        flag(QStringLiteral("enable"), QStringLiteral("On"), true, &FixtureGroup::enabled);
        flag(QStringLiteral("solo"), QStringLiteral("Solo"), false, &FixtureGroup::solo);
        m_fixtureParams.push_back(std::make_unique<Parameter>(parameter(prefix + QStringLiteral("intensity"), cat + QStringLiteral("Intensity"), T::Float)));
        m_fixtureParams.back()->range(0, 1).limits(0, 1).step(0.01).byDefault(1.0).animatable().bind(
            qget([find] {
                const FixtureGroup *x = find();
                return x ? QVariant(x->intensity) : QVariant();
            }),
            qset([this, find](const QVariant &v) {
                FixtureGroup *x = find();
                if (!x) return;
                x->intensity = std::clamp(v.toDouble(), 0.0, 1.0);
                fixtureValuesTouched();
            }));
    }
    return m_fixtureParams;
}

void Engine::fixtureValuesTouched()
{
    if (m_fixtureValuesPending.exchange(true)) return; // one is on its way
    QMetaObject::invokeMethod(this, "notifyFixtureValuesChanged", Qt::QueuedConnection);
}

void Engine::notifyFixtureValuesChanged()
{
    m_fixtureValuesPending = false;
    emit fixturesChanged();
}

QByteArray Engine::dmxUniverse(quint64 output, int universe) const
{
    std::lock_guard<std::mutex> lk(m_dmxMutex);
    const auto it = m_dmxLast.find({output, universe});
    return it != m_dmxLast.end() ? QByteArray(reinterpret_cast<const char *>(it->second.data()), qsizetype(it->second.size())) : QByteArray();
}

DmxOutputState Engine::dmxOutputState(quint64 output) const { return m_dmx.state(output); }

std::vector<DmxOutput> Engine::dmxOutputs() const { return m_devices->dmxOutputs(); }

std::map<quint64, std::vector<std::array<float, 3>>> Engine::fixtureLooks() const
{
    std::lock_guard<std::mutex> lk(m_dmxMutex);
    return m_fixtureLooks;
}

void Engine::followLineFixtures()
{
    bool moved = false;
    for (Fixture &f : m_fixtures.fixtures) {
        if (!f.lineLayer) continue;
        const int i = indexOfId(f.lineLayer);
        if (i < 0) continue; // the layer gone: the strip stays where it was
        const Layer &l = *m_layers[size_t(i)];
        if (l.type != SourceType::Isf || !isLineGeneratorPath(l.sourcePath) || f.lineIndex >= int(l.lines.size())) continue;
        const LinePath &line = l.lines[size_t(f.lineIndex)];
        std::vector<QPointF> path;
        path.reserve(line.points.size());
        for (const QPointF &q : line.points) path.push_back(l.mapping.map(q.x(), q.y()));
        if (path != f.path || line.closed != f.pathClosed) {
            f.path = std::move(path);
            f.pathClosed = line.closed;
            moved = true;
        }
    }
    if (moved) ++m_fixturesVersion; // its pixels sampled elsewhere
}

void Engine::preparePixelMapping()
{
    followLineFixtures();
    if (m_fixturesFollowed != m_fixturesVersion || m_fixturePointsComp != m_compSize) {
        m_fixturesFollowed = m_fixturesVersion;
        m_fixturePointsComp = m_compSize;
        m_fixturePoints = fixtureSamplePoints(m_fixtures, m_compSize);
        ++m_fixturePointsRevision;
        followDmxOutputs();
    }
}

// The sender takes the settings, then the levels: what an output was sending is not sent with other settings (another show's
// output has the same id). The levels of the outputs that stay as they are go on.
void Engine::followDmxOutputs()
{
    if (m_dmxOutputsSent == m_dmxOutputs) return;
    const auto dropStale = [this](DmxFrame &frame) {
        bool dropped = false;
        for (auto it = frame.begin(); it != frame.end();) {
            const DmxOutput *was = findOutput(m_dmxOutputsSent, it->first.first), *is = findOutput(m_dmxOutputs, it->first.first);
            const bool stays = was && is && *was == *is;
            dropped = dropped || !stays;
            it = stays ? std::next(it) : frame.erase(it);
        }
        return dropped;
    };
    {
        std::lock_guard<std::mutex> lk(m_dmxMutex);
        dropStale(m_dmxOwnedLast);
        if (dropStale(m_dmxLast)) submitDmx();
    }
    m_dmxOutputsSent = m_dmxOutputs;
    m_dmx.setOutputs(m_dmxOutputs);
}

void Engine::submitDmx()
{
    // An output that sends partial frames gets each universe up to its last channel that is ours
    DmxFrame toSend = m_dmxLast;
    for (auto &[key, data] : toSend) {
        const DmxOutput *out = findOutput(m_dmxOutputs, key.first);
        if (!out || out->transmission != pxs::dmx::Transmission::Partial) continue;
        const auto mine = m_dmxOwnedLast.find(key);
        size_t used = 0;
        if (mine != m_dmxOwnedLast.end())
            for (used = mine->second.size(); used > 0 && !mine->second[used - 1];) --used;
        data.resize(std::max<size_t>(2, used));
    }
    m_dmx.submit(std::move(toSend), m_dmxOwnedLast);
}

void Engine::stepPixelMapping()
{
    // One frame of latency. Discard samples from an earlier fixture layout, even if its point count matches.
    const bool got = !m_mappingColors.empty() && m_mappingRevision == m_fixturePointsRevision;
    if (got) {
        m_fixtureDmx = buildDmxFrame(m_fixtures, m_dmxOutputs, m_mappingColors);
        auto looks = fixtureOutput(m_fixtures, m_mappingColors);
        std::lock_guard<std::mutex> lk(m_dmxMutex);
        m_fixtureLooks = std::move(looks);
    } else if (m_fixturePoints.empty()) {
        std::lock_guard<std::mutex> lk(m_dmxMutex);
        m_fixtureLooks.clear();
        m_fixtureDmx.clear();
    }
    const bool deviceLevels = !m_deviceDmxActions.empty() || !m_deviceDmx.empty() || !m_timelineDeviceDmx.empty();
    if (got || m_fixturePoints.empty() || !m_actionDmx.empty() || !m_interactionDmx.empty() || deviceLevels || m_hadInteractionDmx) {
        m_hadInteractionDmx = !m_interactionDmx.empty() || deviceLevels;
        auto frame = m_fixtureDmx;
        DmxFrame owned = buildDmxOwnership(m_fixtures, m_dmxOutputs); // the channels that are ours: sACN gives the others away
        for (const auto *overrides : {&m_actionDmx, &m_interactionDmx}) {
            for (const auto &[key, values] : *overrides) {
                const auto *output = findOutput(m_dmxOutputs, key.first);
                if (!output || !output->enabled) continue;
                auto &universe = frame[key];
                universe.resize(512);
                auto &mine = owned[key];
                mine.resize(512);
                for (const auto &[channel, value] : values) {
                    universe[size_t(channel)] = value;
                    mine[size_t(channel)] = 1; // a channel an action or an interaction sets: ours
                }
            }
        }
        if (deviceLevels) {
            // A device is written in each of its patches: on the output it is patched on, in the application's universe
            DmxFrame levels, masks;
            for (const auto *values : {&m_timelineDeviceDmx, &m_deviceDmxActions, &m_deviceDmx}) {
                for (const auto &[key, value] : *values) {
                    const auto found = m_dmxDevices.find(key.first);
                    if (found == m_dmxDevices.end()) continue;
                    const auto &device = found->second;
                    const auto *address = device.address(key.second.toStdString());
                    if (!address) continue;
                    const double unit = values == &m_timelineDeviceDmx ? value
                        : value * pxs::core::device::nativeMaximum(device.kind, *address);
                    for (const auto &patch : device.patches) {
                        const quint64 outputId = pxs::devices::Devices::outputOf(patch.endpoint);
                        const DmxOutput *out = findOutput(m_dmxOutputs, outputId);
                        if (!out || !out->enabled || patch.endpoint < pxs::devices::Devices::kDmxEndpointBase) continue;
                        const DmxKey key{outputId, patch.universe};
                        const auto [channel, width] = pxs::core::device::dmxChannels(device, patch, *address);
                        if (!channel) continue;
                        auto &universe = levels.try_emplace(key, 512).first->second;
                        auto &mask = masks.try_emplace(key, 512).first->second;
                        if (pxs::core::device::writeDmx(device, patch, *address, unit, universe.data(), universe.size()))
                            for (int i = channel - 1; i < channel - 1 + width; ++i) mask[size_t(i)] = 1;
                    }
                }
            }
            for (const auto &[key, values] : levels) {
                auto &universe = frame.try_emplace(key, 512).first->second;
                auto &mine = owned.try_emplace(key, 512).first->second;
                const auto &mask = masks.at(key);
                for (size_t channel = 0; channel < mask.size(); ++channel) {
                    if (!mask.at(channel)) continue;
                    universe[channel] = values.at(channel);
                    mine[channel] = 1;
                }
            }
        }
        std::lock_guard<std::mutex> lk(m_dmxMutex);
        if (frame != m_dmxLast || owned != m_dmxOwnedLast) {
            m_dmxLast = std::move(frame);
            m_dmxOwnedLast = std::move(owned);
            submitDmx();
        }
    }
    m_mappingColors.clear();
}
