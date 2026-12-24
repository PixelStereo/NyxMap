// Engine: the interactions (Interactions.h) — their list, their sources' events, and the chains run each frame.
#include "EngineInternal.h"
#include <pxs/core/interaction/describe.h>

#include "InteractionOutput.h"
#include <pxs/Midi.h>
#include "EventLog.h"
#include <pxs/core/osc/codec.h>
#include "SequenceFeedback.h"
#include <QHostInfo>
#include <QRegularExpression>
#include <QUdpSocket>

#include <QJsonArray>
#include <QJsonDocument>
#include <QScopedValueRollback>
#include <QSet>
#include <QTimer>
#include <QThread>
#include <cmath>
#include <utility>

// One of a filter's four settings (a, b, c, d)
static double &settingOf(InteractionStage &stage, int which) { return stage.value(which); }

// Each one has a name of its own (its address in OSC, its name in the presets and the snapshots): an empty one is
// given "Interaction N", one taken gets a number after it
static void nameInteractions(std::vector<Interaction> &list)
{
    QSet<QString> taken;
    int next = 1;
    for (Interaction &it : list) {
        QString base = qs(it.name).trimmed();
        if (base.isEmpty()) {
            while (taken.contains(QStringLiteral("Interaction %1").arg(next))) ++next;
            base = QStringLiteral("Interaction %1").arg(next);
        }
        QString n = base;
        for (int k = 2; taken.contains(n); ++k) n = QStringLiteral("%1 %2").arg(base).arg(k);
        it.name = ss(n);
        taken.insert(n);
    }
}

void Engine::configureInteractionTarget(Interaction &it, quint64 layer, const QString &path) const
{
    Lock lk(&m_mutex);
    m_interactionRunner.configureTarget(it, layer, ss(path));
}

InteractionGraph Engine::interactionGraph() const
{
    Lock lk(&m_mutex);
    return m_interactionGraph;
}

bool Engine::setInteractionGraph(const InteractionGraph &graph, QString *error)
{
    {
        Lock lk(&m_mutex);
        std::string why;
        if (!graph.compile(nullptr, &why)) {
            if (error) *error = qs(why);
            return false;
        }
        m_interactionGraph = graph;
        m_interactionGraphDirty = true;
    }
    updateMidiInputs();
    emit interactionsChanged();
    return true;
}

std::vector<Interaction> Engine::interactions() const
{
    Lock lk(&m_mutex);
    // The runner holds the live envelope settings when a filter follows an ADSR control.
    return m_interactionDefinitionsDirty ? m_interactions : m_interactionRunner.interactions();
}

std::vector<InteractionGroup> Engine::interactionGroups() const
{
    Lock lk(&m_mutex);
    return m_interactionGroups;
}

void Engine::setInteractions(const std::vector<Interaction> &list, const std::vector<InteractionGroup> &groups)
{
    {
        Lock lk(&m_mutex);
        m_interactionGroups = groups;
        for (const InteractionGroup &g : m_interactionGroups) m_nextInteractionGroupId = std::max<quint64>(m_nextInteractionGroupId, g.id + 1);
        for (InteractionGroup &g : m_interactionGroups)
            if (!g.id) g.id = m_nextInteractionGroupId++;
    }
    setInteractions(list);
}

void Engine::setInteractions(const std::vector<Interaction> &list)
{
    {
        Lock lk(&m_mutex);
        m_interactions = list;
        nameInteractions(m_interactions);
        // Groups whose parent is gone (or that would hold themselves) go to the top level; so do interactions of a gone group
        for (InteractionGroup &g : m_interactionGroups) {
            const auto parent = std::find_if(m_interactionGroups.begin(), m_interactionGroups.end(), [&](const auto &x) { return x.id == g.parent; });
            if (parent == m_interactionGroups.end() || g.parent == g.id) g.parent = 0;
        }
        for (Interaction &it : m_interactions)
            if (it.group && std::none_of(m_interactionGroups.begin(), m_interactionGroups.end(), [&](const auto &g) { return g.id == it.group; }))
                it.group = 0;
        for (const Interaction &it : m_interactions) m_nextInteractionId = std::max<quint64>(m_nextInteractionId, it.id + 1);
        for (Interaction &it : m_interactions)
            if (!it.id) it.id = m_nextInteractionId++;
        m_interactionParamsDirty = true;
        m_interactionDefinitionsDirty = true;
    }
    updateMidiInputs();
    emit interactionsChanged();
}

quint64 Engine::addInteraction(const Interaction &it)
{
    quint64 id;
    {
        Lock lk(&m_mutex);
        Interaction n = it;
        n.id = id = m_nextInteractionId++;
        m_interactions.push_back(n);
        nameInteractions(m_interactions);
        m_interactionDefinitionsDirty = true;
        m_interactionParamsDirty = true;
    }
    updateMidiInputs();
    emit interactionsChanged();
    return id;
}

bool Engine::setInteraction(const Interaction &it)
{
    {
        Lock lk(&m_mutex);
        auto f = std::find_if(m_interactions.begin(), m_interactions.end(), [&](const Interaction &x) { return x.id == it.id; });
        if (f == m_interactions.end()) return false;
        *f = it;
        nameInteractions(m_interactions);
        m_interactionParamsDirty = true;
        m_interactionDefinitionsDirty = true;
    }
    updateMidiInputs();
    emit interactionsChanged();
    return true;
}

void Engine::removeInteraction(quint64 id)
{
    {
        Lock lk(&m_mutex);
        const auto n = m_interactions.size();
        m_interactions.erase(std::remove_if(m_interactions.begin(), m_interactions.end(), [id](const Interaction &x) { return x.id == id; }),
                             m_interactions.end());
        if (n == m_interactions.size()) return;
        m_interactionDefinitionsDirty = true;
        m_interactionParamsDirty = true;
    }
    updateMidiInputs();
    emit interactionsChanged();
}

bool Engine::interactionLevels(quint64 id, double *level, double *output, double *curveIn) const
{
    Lock lk(&m_mutex);
    return m_interactionRunner.levels(id, level, output, curveIn);
}

bool Engine::sampleInteractionLevels(std::vector<InteractionLevel> *out) const
{
    if (!out || !m_mutex.tryLock()) return false;
    m_interactionRunner.sampleLevels(out);
    m_mutex.unlock();
    return true;
}

bool Engine::oscAddressClaimed(const QString &address) const
{
    Lock lk(&m_mutex);
    return m_interactionRunner.oscAddressClaimed(ss(address));
}

void Engine::feedInteraction(const InteractionEvent &e)
{
    if (e.source == InteractionSource::Keyboard || e.source == InteractionSource::Midi) {
        const int channel = e.source == InteractionSource::Keyboard ? EventLog::Keyboard : EventLog::MidiIn;
        if (EventLog::instance().wants(channel)) {
            const QString line = qs(pxs::core::interaction::describe(e)) + QStringLiteral(" = ") + QString::number(e.value, 'g', 5);
            EventLog::instance().append(channel, line);
            emit eventObserved(EventLog::channelName(channel), line);
        }
    }
    m_interactionRunner.feed(e);
}

void Engine::setInteractionLearn(bool on, std::optional<InteractionSource> kind)
{
    m_interactionRunner.setLearning(on, kind);
    updateMidiInputs();
}

bool Engine::interactionLearning() const
{
    return m_interactionRunner.learning();
}

std::vector<InteractionEvent> Engine::takeLearnedInteractions(int settleMs)
{
    return m_interactionRunner.takeLearned(settleMs / 1000.0);
}

// ---------------------------------------------------------------------------
// MIDI: every input of the machine, open while a MIDI interaction is there (or while learning); looked for again every
// few seconds (a controller plugged in)
// ---------------------------------------------------------------------------
void Engine::requestMidiInputUpdate()
{
    if (!m_midiUpdatePending.exchange(true))
        QMetaObject::invokeMethod(this, "applyMidiInputUpdate", Qt::QueuedConnection);
}

void Engine::applyMidiInputUpdate()
{
    m_midiUpdatePending = false;
    updateMidiInputs();
}

void Engine::updateMidiInputs()
{
    // Presets can restore interactions on the cue-clock thread. Timers and the
    // MIDI port list are owned exclusively by the Engine's QObject thread.
    if (QThread::currentThread() != thread()) {
        requestMidiInputUpdate();
        return;
    }
    bool wanted;
    {
        Lock lk(&m_mutex);
        syncInteractionDefinitions();
        wanted = m_interactionRunner.wantsMidi();
    }
    m_midiInputs->setWanted(wanted);
    if (wanted) m_midiInputs->rescan();
}

// ---------------------------------------------------------------------------
// The chains, each frame
// ---------------------------------------------------------------------------
// An Action's value: a number with a time goes there from where it is, a step each frame (stepActionFades); the rest,
// at once. Either way, what was moving it (a snapshot's fade, another action's) lets go.
void Engine::feedControlAction(const QString &path, double value)
{
    pxs::changeFeed().address(ss(QLatin1Char('/') + path.section(QLatin1Char('/'), 0, 1))); // the control and what is under it: its feedback
    syncInteractionDefinitions();
    m_interactionRunner.feedControlAction(ss(path), value);
}

void Engine::sendInteractionOsc(const InteractionConsequence &c, double sourceValue)
{
    QString host;
    quint16 port = 0;
    static const QRegularExpression addressPattern(QStringLiteral("^/[^\\s#*,?\\[\\]{}]+$"));
    if (!SequenceFeedback::parseTarget(qs(c.oscDestination), &host, &port) ||
        !addressPattern.match(qs(c.oscAddress)).hasMatch() || qs(c.oscAddress).contains(QChar::Null)) return;
    QString types;
    QVariantList arguments;
    for (const QJsonValue argument : pxs::convert::jsonArrayFromText(c.oscArguments)) {
        QVariant value = argument.toVariant();
        char tag = 'N';
        if (argument.isString()) {
            if (argument.toString() == QStringLiteral("$value")) {
                tag = 'f';
                value = sourceValue;
            } else {
                if (argument.toString().contains(QChar::Null)) return;
                tag = 's';
            }
        } else if (argument.isDouble()) {
            const double number = argument.toDouble();
            tag = number >= std::numeric_limits<qint32>::min() && number <= std::numeric_limits<qint32>::max() &&
                          std::trunc(number) == number ? 'i' : 'f';
        } else if (argument.isBool()) {
            tag = argument.toBool() ? 'T' : 'F';
        } else if (!argument.isNull()) {
            return;
        }
        types += QLatin1Char(tag);
        arguments.push_back(value);
    }
    const QByteArray packet = oscPacket(oscMessage(qs(c.oscAddress), types, arguments));
    if (packet.size() > 65507) return;
    QMetaObject::invokeMethod(this, [this, host, port, packet, address = qs(c.oscAddress)] {
        const auto send = [this, port, packet, address](const QHostAddress &target) {
            QUdpSocket socket;
            if (socket.writeDatagram(packet, target, port) == packet.size() && EventLog::instance().wants(EventLog::OscOut)) {
                EventLog::instance().append(EventLog::OscOut, address);
                emit eventObserved(QStringLiteral("OSC OUT"), address);
            }
        };
        const QHostAddress numeric(host);
        if (!numeric.isNull()) send(numeric);
        else if (host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0) send(QHostAddress::LocalHost);
        else QHostInfo::lookupHost(host, this, [send](const QHostInfo &info) {
            if (!info.addresses().isEmpty()) send(info.addresses().constFirst());
        });
    }, Qt::QueuedConnection);
}

bool Engine::writeInteractionOutput(const QString &path, double value, bool action)
{
    const auto output = InteractionOutput::fromPath(path);
    if (output.protocol.isEmpty()) return false;
    if (!std::isfinite(value)) return true;
    if (output.protocol == "device") {
        writeDeviceOutput(output.destination.toULongLong(), output.address, value, action);
    } else if (output.protocol == "osc") {
        InteractionConsequence message;
        message.oscDestination = ss(output.destination);
        message.oscAddress = ss(output.address);
        message.oscArguments = pxs::convert::toJsonText(output.arguments);
        sendInteractionOsc(message, value);
    } else if (output.protocol == "dmx") {
        const auto id = output.destination.toULongLong();
        const auto *configured = findOutput(m_dmxOutputs, id);
        if (!configured || !configured->enabled) return true;
        const bool sacn = configured->protocol == pxs::dmx::Protocol::Sacn;
        if (output.channel >= 1 && output.channel <= 512 &&
            output.number >= (sacn ? 1 : 0) && output.number <= (sacn ? 63999 : 32767)) {
            auto &values = action ? m_actionDmx : m_interactionDmx;
            values[{id, sacn ? output.number : output.number + 1}][output.channel - 1] = quint8(std::lround(std::clamp(value, 0.0, 1.0) * 255));
        }
    } else if (output.channel >= 1 && output.channel <= 16 && output.number >= 0 && output.number <= 127) {
        const auto id = output.destination.toULongLong();
        m_tcRouter->sendMidi(id, pxs::midi::controlChange(output.channel, output.number, value));
    }
    return true;
}

bool Engine::runConsequence(const InteractionConsequence &c, double sourceValue)
{
    const bool osc = qs(c.path).startsWith(QLatin1String("output/osc/"));
    if (!c.holder && writeInteractionOutput(qs(c.path), osc ? sourceValue : c.value, true)) return true;
    releaseFromFades(c.holder, qs(c.path));
    Parameter *p = c.time > 0 ? findParameter(c.holder, qs(c.path)) : nullptr;
    const ParamInfo info = p ? p->info() : ParamInfo{};
    if (!p || !holderWritable(c.holder) || !info.isNumber() || !(info.access & ParamInfo::Write) || info.ramp == ParamInfo::Ramp::Cut) {
        setEventValue(c.holder, qs(c.path), c.value, true);
        return true;
    }
    const double from = p->asNumber();
    m_actionFades.push_back(ActionFade{c.holder, qs(c.path), info.ramp, from, c.value, c.time, 0, from, c.curve});
    return true;
}

bool Engine::readNumber(quint64 holder, const QString &path, double *value) const
{
    const auto *parameter = const_cast<Engine *>(this)->findParameter(holder, path);
    if (!parameter) return false;
    *value = parameter->asNumber();
    return true;
}

bool Engine::writeValue(quint64 holder, const QString &path, const QVariant &value)
{
    auto *parameter = findParameter(holder, path);
    return parameter && (parameter->info().access & ParamInfo::Write) && parameter->setValue(pxs::convert::toValue(value));
}

bool Engine::holderWritable(quint64 holder) const
{
    if (!holder) return true;
    const int index = indexOfId(holder);
    return index >= 0 && !m_layers[size_t(index)]->locked;
}

void Engine::written(quint64 holder, const QString &path)
{
    if (holder) releaseFromFades(holder, path);
}

bool Engine::writeOutput(const QString &path, double value, bool action)
{
    return writeInteractionOutput(path, value, action);
}

bool Engine::rewritesEachFrame(const QString &path) const { return holdsDmxOutput(path); }
void Engine::sendOsc(const InteractionConsequence &c, double value) { sendInteractionOsc(c, value); }

double Engine::audioBand(bool input, double low, double high)
{
    auto &spectrum = m_interactionSpectrum[input];
    if (!spectrum) spectrum = input ? m_audioInput->spectrum() : m_audio->spectrum();
    return spectrum->band(float(low), float(high));
}
double Engine::audioLevel(bool input) { return input ? m_audioInput->analysis().level : m_audio->analysis().level; }
double Engine::audioOnset(bool input) { return input ? m_audioInput->analysis().onset : m_audio->analysis().onset; }
OnsetFlux Engine::audioFlux(bool input) { return input ? m_audioInput->onsetFlux() : m_audio->onsetFlux(); }

bool Engine::adsr(const QString &key, std::array<double, 4> *values) const
{
    for (const auto &control : m_controls) {
        if (control.kind == ShowControl::Kind::Adsr && qs(control.key) == key) {
            *values = control.adsr;
            return true;
        }
    }
    return false;
}

void Engine::fired(quint64 interaction, bool met)
{
    journal(QStringLiteral("interaction"), QStringLiteral("%1 %2").arg(interaction).arg(met ? QStringLiteral("true") : QStringLiteral("false")));
}

void Engine::syncInteractionDefinitions()
{
    if (m_steppingInteractions) return;
    if (m_interactionDefinitionsDirty.exchange(false))
        m_interactionRunner.setInteractions(m_interactions, m_interactionGroups);
    if (std::exchange(m_interactionGraphDirty, false))
        m_interactionRunner.setGraph(m_interactionGraph);
    if (std::exchange(m_interactionOutputsDirty, false))
        m_interactionRunner.invalidateOutputs("output/device/");
    if (std::exchange(m_interactionResetPending, false))
        m_interactionRunner.reset();
}

void Engine::resetInteractionRuntime()
{
    m_interactionResetPending = true;
    syncInteractionDefinitions();
}

void Engine::stepInteractions(double dt)
{
    m_interactionDmx.clear();
    m_deviceDmx.clear();
    syncInteractionDefinitions();
    for (auto &spectrum : m_interactionSpectrum) spectrum.reset();
    const QScopedValueRollback stepping(m_steppingInteractions, true);
    m_interactionRunner.step(dt);
}

// ---------------------------------------------------------------------------
// Their values as the composition's parameters, and in the snapshots
// ---------------------------------------------------------------------------
void Engine::interactionValuesTouched()
{
    m_interactionDefinitionsDirty = true;
    if (m_interactionValuesPending.exchange(true)) return; // one is on its way
    QMetaObject::invokeMethod(this, "notifyInteractionValuesChanged", Qt::QueuedConnection);
}

void Engine::notifyInteractionValuesChanged()
{
    m_interactionValuesPending = false;
    emit interactionValuesChanged();
}

void Engine::makeInteractionParams()
{
    m_interactionParams.clear();
    using T = Parameter::Type;
    auto graph = std::make_unique<Parameter>(parameter(QStringLiteral("interaction/0/graph"), QStringLiteral("Interactions › Graph"), T::Text));
    graph->bind(qget([this] { return QVariant(QString::fromUtf8(QJsonDocument(interactionGraphToJson(m_interactionGraph)).toJson(QJsonDocument::Compact))); }),
        qset([this](const QVariant &value) {
            InteractionGraph next;
            const auto document = QJsonDocument::fromJson(value.toString().toUtf8());
            if (interactionGraphFromJson(document.object(), &next)) setInteractionGraph(next);
        }));
    m_interactionParams.push_back(std::move(graph));
    for (const Interaction &root : m_interactions) for (int axis = 0; axis < (root.xyInputs.empty() ? 1 : 2); ++axis) {
        const Interaction &it = axis ? root.xyInputs.front() : root;
        const quint64 id = root.id;
        const QString prefix = QStringLiteral("interaction/%1/%2").arg(id).arg(axis ? QStringLiteral("xy/y/") : QString());
        const QString cat = QStringLiteral("Interactions › %1 › %2").arg(qs(root.name)).arg(axis ? QStringLiteral("Y › ") : QString());
        // Read and written in the interaction of that id (the lock held by the caller); a write tells the interface
        auto find = [this, id, axis]() -> Interaction * {
            for (Interaction &x : m_interactions)
                if (x.id == id) return axis ? (x.xyInputs.empty() ? nullptr : &x.xyInputs.front()) : &x;
            return nullptr;
        };
        auto add = [&](const QString &path, const QString &name, T type) -> Parameter & {
            m_interactionParams.push_back(std::make_unique<Parameter>(parameter(prefix + path, cat + name, type)));
            return *m_interactionParams.back();
        };
        auto number = [&](const QString &path, const QString &name, double lo, double hi, double def,
                          std::function<double &(Interaction &)> field) -> Parameter & {
            return add(path, name, T::Float)
                .animatable()
                .range(lo, hi)
                .limits(-1e9, 1e9)
                .step((hi - lo) / 100.0)
                .byDefault(def)
                .bind(
                    qget([find, field] {
                        Interaction *x = find();
                        return x ? QVariant(field(*x)) : QVariant();
                    }),
                    qset([this, find, field](const QVariant &v) {
                        if (Interaction *x = find()) {
                            field(*x) = v.toDouble();
                            interactionValuesTouched();
                        }
                    }));
        };
        auto flag = [&](const QString &path, const QString &name, bool def, std::function<bool &(Interaction &)> field) {
            add(path, name, T::Bool).byDefault(def).ramp(Parameter::Ramp::Cut).bind(
                qget([find, field] {
                    Interaction *x = find();
                    return x ? QVariant(field(*x)) : QVariant();
                }),
                qset([this, find, field](const QVariant &v) {
                    if (Interaction *x = find()) {
                        field(*x) = v.toBool();
                        interactionValuesTouched();
                    }
                }));
        };
        // The source's values and the target's, as the interface shows them. The composition's own values are read
        // in its own list (the whole one is being made)
        auto lookup = [this](quint64 layer, const QString &path) -> const Parameter * {
            if (layer) return findParameter(layer, path);
            for (const auto &p : m_compParams)
                if (p->path() == path) return p.get();
            return nullptr;
        };
        // (a Remap's: its In shown in the source's, its Out in the target's)
        double sLo = 0, sHi = 1, tLo = 0, tHi = 1;
        if (it.source == InteractionSource::Internal) {
            if (const Parameter *p = lookup(it.sourceHolder, qs(it.sourcePath)); p && p->isNumber()) {
                sLo = p->info().min;
                sHi = p->info().max;
            }
        }
        if (it.source == InteractionSource::Device) {
            const auto device = m_deviceInputParams.find(it.sourceHolder);
            if (device != m_deviceInputParams.end())
                for (const auto &p : device->second)
                    if (p.path == it.sourcePath) { sLo = p.min; sHi = p.max; break; }
        }
        if (const Parameter *p = lookup(root.holder, root.xyInputs.empty() ? qs(root.path) : qs(root.path) + (axis ? "/y" : "/x")); p && p->isNumber()) {
                tLo = p->info().min;
                tHi = p->info().max;
            }

        // Only what is in play for this interaction: the settings of its kind of source, its chain (a Mapping's, not an
        // Action's), the alpha of a whole color target
        const bool mapping = !it.isAction();
        const bool wholeColor = !lookup(root.holder, qs(root.path)) && lookup(root.holder, qs(root.path) + QStringLiteral("/r"));
        flag(QStringLiteral("enable"), QStringLiteral("On"), true, [](Interaction &x) -> bool & { return x.enabled; });
        if (mapping)
            number(QStringLiteral("master"), QStringLiteral("Master Level"), 0, 1, 1, [](Interaction &x) -> double & { return x.master; })
                .limits(0, 1)
                .animatable();
        if (mapping && wholeColor)
            flag(QStringLiteral("color/map_alpha"), QStringLiteral("Map Color Alpha"), false,
                 [](Interaction &x) -> bool & { return x.colorMapAlpha; });
        if (mapping && (it.source == InteractionSource::Midi || it.source == InteractionSource::Osc))
        add(QStringLiteral("takeover"), QStringLiteral("Takeover"), T::Choice)
            .choices({"pickup", "jump"})
            .byDefault("jump")
            .bind(qget([find] {
                      Interaction *x = find();
                      return x ? QVariant(x->takeover == Takeover::PickUp ? QStringLiteral("pickup") : QStringLiteral("jump")) : QVariant();
                  }),
                  qset([this, find](const QVariant &v) {
                      if (Interaction *x = find()) {
                          x->takeover = v.toString() == QLatin1String("pickup") ? Takeover::PickUp : Takeover::Jump;
                          interactionValuesTouched();
                      }
                  }));
        // Each filter in its order: on / off and its settings (a preset, a snapshot, OSC, a timeline reach them); what
        // the filters are, all together, below ("filters")
        for (size_t k = 0; mapping && k < it.filters.size(); ++k) {
            const InteractionStage &f = it.filters[k];
            const QString path = QStringLiteral("filters/%1/").arg(k + 1);
            const QString name = QStringLiteral("Filter %1 %2 › ").arg(k + 1).arg(interactionStageName(f));
            flag(path + QStringLiteral("enable"), name + QStringLiteral("On"), true, [k](Interaction &x) -> bool & {
                static bool gone = false; // the filters changed meanwhile (the list is made again)
                return k < x.filters.size() ? x.filters[k].enabled : gone;
            });
            if (f.kind == InteractionFilter::Math) {
                QStringList ops;
                for (int n = 0; n < kMathOpCount; ++n)
                    ops << mathOpName(MathOp(n));
                add(path + "operation", name + "Operation", T::Choice)
                    .choices(utf8List(ops))
                    .byDefault(ss(ops[int(MathOp::Multiply)]))
                    .bind(
                        qget([find, k, ops] {
                            auto *x = find();
                            return x && k < x->filters.size() ? QVariant(ops[int(x->filters[k].op)]) : QVariant();
                        }),
                        qset([this, find, k, ops](const QVariant &value) {
                            const int op = ops.indexOf(value.toString());
                            if (auto *x = find(); x && k < x->filters.size() && op >= 0) {
                                x->filters[k].op = MathOp(op);
                                interactionValuesTouched();
                            }
                        }));
            }
            for (int which = 0; which < kFilterSettingCount; ++which) {
                const FilterSetting set = interactionFilterSetting(f.kind, which);
                if (set.name.isEmpty()) continue;
                const bool remap = f.kind == InteractionFilter::Remap;
                const double lo = remap ? (which < 2 ? sLo : tLo) : set.min, hi = remap ? (which < 2 ? sHi : tHi) : set.max;
                Parameter &p = number(path + QChar('a' + which), name + set.name, lo, hi, set.def, [k, which](Interaction &x) -> double & {
                    static double gone = 0;
                    return k < x.filters.size() ? settingOf(x.filters[k], which) : gone;
                });
                if (remap && which >= 2) p.animatable(); // its Out: where the target goes (a timeline can move it)
            }
        }

        // What it is: its name, its source, its target, its curve — set at once (presets and snapshots hold them; a
        // snapshot holds them all, so that one removed since is made again as it was)
        auto changed = [this] { // its name, its source or its target: the list, the MIDI inputs, the labels
            m_interactionParamsDirty = true;
            interactionValuesTouched();
            requestMidiInputUpdate();
        };
        auto text = [&](const QString &path, const QString &name, std::function<QString(const Interaction &)> get,
                        std::function<void(Interaction &, const QString &)> set) {
            add(path, name, T::Text).ramp(Parameter::Ramp::Cut).bind(
                qget([find, get] {
                    Interaction *x = find();
                    return x ? QVariant(get(*x)) : QVariant();
                }),
                qset([this, find, set, changed](const QVariant &v) {
                    if (Interaction *x = find()) {
                        set(*x, v.toString());
                        nameInteractions(m_interactions);
                        changed();
                    }
                }));
        };
        auto whole = [&](const QString &path, const QString &name, int lo, int hi, int def, std::function<int &(Interaction &)> field) {
            add(path, name, T::Int).range(lo, hi).limits(lo, hi).step(1).byDefault(def).ramp(Parameter::Ramp::Cut).bind(
                qget([find, field] {
                    Interaction *x = find();
                    return x ? QVariant(field(*x)) : QVariant();
                }),
                qset([find, field, changed](const QVariant &v) {
                    if (Interaction *x = find()) {
                        field(*x) = v.toInt();
                        changed();
                    }
                }));
        };
        auto choice = [&](const QString &path, const QString &name, const QStringList &choiceKeys,
                          std::function<int(const Interaction &)> get, std::function<void(Interaction &, int)> set) {
            QStringList keys;
            for (const auto &key : choiceKeys)
                keys << key.toLower();
            add(path, name, T::Choice).choices(utf8List(keys)).byDefault(ss(keys.front())).ramp(Parameter::Ramp::Cut).bind(
                qget([find, get, keys] {
                    Interaction *x = find();
                    return x ? QVariant(keys.value(get(*x))) : QVariant();
                }),
                qset([find, set, keys, changed](const QVariant &v) {
                    const int k = int(keys.indexOf(v.toString()));
                    if (Interaction *x = find(); x && k >= 0) {
                        set(*x, k);
                        changed();
                    }
                }));
        };
        // A value of the show, as text: "<layer id>:<address>" (0: the composition)
        auto valueRef = [](quint64 layer, const std::string &path) { return path.empty() ? QString() : QStringLiteral("%1:%2").arg(layer).arg(qs(path)); };
        auto parseRef = [](const QString &s, std::uint64_t *layer, std::string *path) {
            const int colon = s.indexOf(QLatin1Char(':'));
            *layer = colon < 0 ? 0 : s.left(colon).toULongLong();
            *path = colon < 0 ? std::string() : ss(s.mid(colon + 1));
        };
        text(QStringLiteral("name"), QStringLiteral("Name"), [](const Interaction &x) { return qs(x.name); },
             [](Interaction &x, const QString &v) {
                 if (!v.trimmed().isEmpty()) x.name = ss(v.trimmed());
             });
        choice(
            QStringLiteral("source/kind"), QStringLiteral("Source"),
            {QStringLiteral("keyboard"), QStringLiteral("midi"), QStringLiteral("osc"), QStringLiteral("internal"),
             QStringLiteral("audio"), QStringLiteral("device")},
            [](const Interaction &x) { return int(x.source); },
            [](Interaction &x, int k) { x.source = InteractionSource(k); });
        text(QStringLiteral("source/key"), QStringLiteral("Key"), [](const Interaction &x) { return qs(x.key); },
             [](Interaction &x, const QString &v) { x.key = ss(v); });
        text(QStringLiteral("source/midi/input"), QStringLiteral("MIDI Input"), [](const Interaction &x) { return qs(x.midiPort); },
             [](Interaction &x, const QString &v) { x.midiPort = ss(v); });
        if (it.source == InteractionSource::Midi)
        whole(QStringLiteral("source/midi/channel"), QStringLiteral("MIDI Channel"), 0, 16, 0, [](Interaction &x) -> int & { return x.midiChannel; });
        if (it.source == InteractionSource::Midi)
        choice(QStringLiteral("source/midi/message"), QStringLiteral("MIDI Message"),
               {QStringLiteral("cc"), QStringLiteral("note"), QStringLiteral("pitch_bend"), QStringLiteral("program")},
               [](const Interaction &x) { return int(x.midiMessage); },
               [](Interaction &x, int k) { x.midiMessage = MidiMessageKind(k); });
        if (it.source == InteractionSource::Midi && it.midiMessage != MidiMessageKind::PitchBend)
        whole(QStringLiteral("source/midi/number"), QStringLiteral("MIDI Number"), 0, 127, 0, [](Interaction &x) -> int & { return x.midiNumber; });
        text(QStringLiteral("source/osc/address"), QStringLiteral("OSC Address"), [](const Interaction &x) { return qs(x.oscAddress); },
             [](Interaction &x, const QString &v) { x.oscAddress = ss(v); });
        if (it.source == InteractionSource::Osc)
        whole(QStringLiteral("source/osc/argument"), QStringLiteral("OSC Argument"), 0, 63, 0, [](Interaction &x) -> int & { return x.oscArgument; });
        text(QStringLiteral("source/internal"), QStringLiteral("Follows"),
             [valueRef](const Interaction &x) { return valueRef(x.sourceHolder, x.sourcePath); },
             [parseRef](Interaction &x, const QString &v) { parseRef(v, &x.sourceHolder, &x.sourcePath); });
        if (it.source == InteractionSource::Device)
            text(QStringLiteral("source/device"), QStringLiteral("Device address"),
                 [valueRef](const Interaction &x) { return valueRef(x.sourceHolder, x.sourcePath); },
                 [parseRef](Interaction &x, const QString &v) { parseRef(v, &x.sourceHolder, &x.sourcePath); });
        if (it.source == InteractionSource::Audio)
        number(QStringLiteral("source/audio/low"),QStringLiteral("Audio Low Hz"),20,20000,20,[](Interaction &x)->double &{return x.audioLow;}).limits(20,20000);
        if (it.source == InteractionSource::Audio)
        number(QStringLiteral("source/audio/high"),QStringLiteral("Audio High Hz"),20,20000,20000,[](Interaction &x)->double &{return x.audioHigh;}).limits(20,20000);
        if (it.source == InteractionSource::Audio && it.audioFeature == pxs::core::interaction::AudioFeature::Hit)
        number(QStringLiteral("source/audio/sensitivity"),QStringLiteral("Audio Hit Sensitivity"),0,1,0.5,[](Interaction &x)->double &{return x.audioSensitivity;}).limits(0,1);
        if (it.source == InteractionSource::Audio && it.audioFeature == pxs::core::interaction::AudioFeature::Hit)
        number(QStringLiteral("source/audio/gap"),QStringLiteral("Audio Hit Minimum Gap"),0.04,2,0.08,[](Interaction &x)->double &{return x.audioGap;}).limits(0.04,2);
        if (it.source == InteractionSource::Audio)
        choice(QStringLiteral("source/audio/feature"),QStringLiteral("Audio Measure"),{QStringLiteral("band"),QStringLiteral("level"),QStringLiteral("onset"),QStringLiteral("hit")},
            [](const Interaction &x){return int(x.audioFeature);},[](Interaction &x,int k){x.audioFeature=pxs::core::interaction::AudioFeature(k);});
        if (it.source == InteractionSource::Audio)
        choice(QStringLiteral("source/audio/input"),QStringLiteral("Audio Source"),{QStringLiteral("program"),QStringLiteral("input")},
            [](const Interaction &x){return x.audioInput?1:0;},[](Interaction &x,int k){x.audioInput=k==1;});
        text(QStringLiteral("target"), QStringLiteral("Target"), [valueRef](const Interaction &x) { return valueRef(x.holder, x.path); },
             [this, parseRef, axis](Interaction &x, const QString &v) {
                 if (axis) return; // the Y chain shares the root target
                 std::uint64_t layer = 0;
                 std::string path;
                 parseRef(v, &layer, &path);
                 configureInteractionTarget(x, layer, qs(path));
             });
        // Its filters, all of them: their kinds, order, settings and curves, set at once (their settings then fade)
        text(QStringLiteral("filters"), QStringLiteral("Filters"),
             [](const Interaction &x) { return QString::fromUtf8(QJsonDocument(interactionFiltersToJson(x.filters)).toJson(QJsonDocument::Compact)); },
             [](Interaction &x, const QString &v) {
                 const QJsonDocument d = QJsonDocument::fromJson(v.toUtf8());
                 if (d.isArray()) x.filters = interactionFiltersFromJson(QJsonObject{{"filters", d.array()}});
             });
    }
}

// ---------------------------------------------------------------------------
// A media that follows a Timecode
// ---------------------------------------------------------------------------
namespace {
const QString kFollowName = QStringLiteral("Follow Timecode");
bool isFollow(const Interaction &it, quint64 media)
{
    return it.holder == media && it.path == QLatin1String("time") && it.name == kFollowName.toStdString() && it.source == InteractionSource::Internal &&
           it.sourcePath == QLatin1String("tc/time");
}
} // namespace

std::vector<Interaction> Engine::withTimecodeFollow(std::vector<Interaction> list, quint64 media, quint64 timecode, double start) const
{
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Interaction &it) { return isFollow(it, media); }), list.end());
    if (!timecode) return list;
    double duration = 0;
    {
        Lock lk(&m_mutex);
        const int i = indexOfId(media);
        if (i >= 0) duration = std::max(0.0, m_layers[size_t(i)]->duration());
    }
    if (duration <= 0) return list;
    Interaction it = Interaction::made(InteractionSource::Internal);
    it.name = ss(kFollowName);
    it.sourceHolder = timecode;
    it.sourcePath = "tc/time";
    it.holder = media;
    it.path = "time";
    it.takeover = Takeover::Jump;
    // One frame short of the end: at the very end a looping media is back at its start, and the last frame is what is to be held
    const double last = std::max(0.0, duration - 0.04);
    it.filters = {InteractionStage::remap(start, start + last, 0, last)};
    list.push_back(it);
    return list;
}

std::optional<Engine::TimecodeFollow> Engine::timecodeFollowed(quint64 media) const
{
    for (const Interaction &it : interactions())
        if (isFollow(it, media) && !it.filters.empty()) return TimecodeFollow{it.sourceHolder, it.filters.front().a};
    return std::nullopt;
}

// --- pxs-core's interaction::Host (EngineHosts.h)
bool EngineInteractionHost::info(std::uint64_t holder, const std::string &path, pxs::core::interaction::Info *out) const
{
    ParamInfo declared;
    if (!m_e.parameterInfo(holder, qs(path), &declared) || declared.type > ParamInfo::Type::Trigger) return false;
    using Info = pxs::core::interaction::Info;
    *out = Info{Info::Type(int(declared.type)), declared.access, declared.min, declared.max, declared.step, declared.choices,
                declared.colorComponent, declared.pointComponent};
    return true;
}
bool EngineInteractionHost::read(std::uint64_t holder, const std::string &path, double *value) const
{
    return m_e.readNumber(holder, qs(path), value);
}
bool EngineInteractionHost::write(std::uint64_t holder, const std::string &path, const pxs::core::Value &value)
{
    return m_e.writeValue(holder, qs(path), pxs::convert::toVariant(value));
}
bool EngineInteractionHost::writable(std::uint64_t holder) const { return m_e.holderWritable(holder); }
void EngineInteractionHost::written(std::uint64_t holder, const std::string &path) { m_e.written(holder, qs(path)); }
bool EngineInteractionHost::writeOutput(const std::string &path, double value, bool action) { return m_e.writeOutput(qs(path), value, action); }
bool EngineInteractionHost::rewritesEachFrame(const std::string &path) const { return m_e.rewritesEachFrame(qs(path)); }
void EngineInteractionHost::runConsequence(const pxs::core::interaction::Consequence &c, double sourceValue)
{
    if (!c.sendsOsc() && m_e.runConsequence(c, sourceValue)) return;
    Host::runConsequence(c, sourceValue); // sends the OSC
}
void EngineInteractionHost::sendOsc(const pxs::core::interaction::Consequence &c, double sourceValue) { m_e.sendOsc(c, sourceValue); }
double EngineInteractionHost::audioBand(bool input, double low, double high) { return m_e.audioBand(input, low, high); }
double EngineInteractionHost::audioLevel(bool input) { return m_e.audioLevel(input); }
double EngineInteractionHost::audioOnset(bool input) { return m_e.audioOnset(input); }
pxs::core::interaction::OnsetFlux EngineInteractionHost::audioFlux(bool input) { return m_e.audioFlux(input); }
bool EngineInteractionHost::adsr(const std::string &key, std::array<double, 4> *values) const { return m_e.adsr(qs(key), values); }
void EngineInteractionHost::fired(std::uint64_t interaction, bool met) { m_e.fired(interaction, met); }
