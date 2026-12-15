// The show's controls (ShowControl.h): their list, and each as a parameter of the show (control/<key>, ShowParams.cpp).
// The list's logic (keys, groups, values, views of a parameter) is pxs's (pxs/ControlList.h); here are the engine's lock, its signals,
// the keys' effect on the show (remapControlKeys) and the parameters a view drives.
#include "EngineInternal.h"
#include "ParameterKey.h"
#include "ShowControl.h"

#include <QJsonDocument>
#include <pxs/Convert.h>

namespace {
constexpr int kMaxControls = controls::kMaxControls;

std::string controlKey(const std::string &name, const std::vector<std::string> &taken, int index)
{
    QStringList used;
    for (const std::string &key : taken) used << qs(key);
    return ss(faustControlKey(qs(name), used, index));
}
} // namespace

// The parameters of the show, as the views of a parameter see them (lock held by the caller)
class EngineParameterSource final : public controls::ParameterSource
{
public:
    explicit EngineParameterSource(Engine *e) : m_e(e) {}
    bool info(std::uint64_t scope, const std::string &path, ParamInfo *out) const override
    {
        return m_e->parameterInfo(scope, qs(path), out);
    }
    pxs::core::Value value(std::uint64_t scope, const std::string &path) const override
    {
        const Parameter *p = m_e->findParameter(scope, qs(path));
        return p ? p->stored() : pxs::core::Value();
    }
    bool setNumber(std::uint64_t scope, const std::string &path, double v) override
    {
        Parameter *p = m_e->findParameter(scope, qs(path));
        return p && p->setNumber(v);
    }
    bool setValue(std::uint64_t scope, const std::string &path, const pxs::core::Value &v) override
    {
        Parameter *p = m_e->findParameter(scope, qs(path));
        return p && p->setStored(v);
    }
    void touched(std::uint64_t scope, const std::string &path) override
    {
        if (scope) m_e->releaseFromFades(scope, qs(path));
    }

    // What a value set on a control is for the show: its address, control/<key>[/<address>]
    static controls::Feed feed(Engine *e, const std::string &key)
    {
        return [e, key = qs(key)](const std::string &address, double v) {
            e->feedControlAction(QStringLiteral("control/") + key + (address.empty() ? QString() : QLatin1Char('/') + qs(address)), v);
        };
    }

private:
    Engine *m_e;
};

std::vector<ShowControl> Engine::controls() const
{
    Lock lk(&m_mutex);
    std::vector<ShowControl> list = m_controls;
    EngineParameterSource source(const_cast<Engine *>(this));
    for (ShowControl &c : list)
        if (!c.boundParam.empty()) controls::fillBound(c, source);
    controls::fillPhysics(list);
    return list;
}

QJsonArray Engine::controlsJson() const
{
    Lock lk(&m_mutex);
    QJsonArray a;
    for (const ShowControl &c : m_controls) a.append(pxs::convert::jsonObjectFromText(c.toJson()));
    return a;
}

void Engine::remapControlKeys(const QHash<QString, QString> &keys)
{
    if (keys.isEmpty()) return;
    const QString prefix = QStringLiteral("control/");
    const auto remap = [&](quint64 layer, QString &path) {
        if (layer || !path.startsWith(prefix)) return;
        const auto slash = path.indexOf(QLatin1Char('/'), prefix.size());
        const auto key = keys.constFind(path.mid(prefix.size(), slash < 0 ? -1 : slash - prefix.size()));
        if (key != keys.cend()) path = prefix + key.value() + (slash < 0 ? QString() : path.mid(slash));
    };
    const auto remapUtf8 = [&](quint64 holder, std::string &path) {
        QString text = qs(path);
        remap(holder, text);
        path = ss(text);
    };
    const auto interaction = [&](Interaction &entry) {
        const auto binding = [&](Interaction &item) {
            if (item.source == InteractionSource::Internal) remapUtf8(item.sourceHolder, item.sourcePath);
            remapUtf8(item.holder, item.path);
            for (auto *actions : {&item.onTrue, &item.onFalse})
                for (auto &action : *actions) remapUtf8(action.holder, action.path);
        };
        binding(entry);
        for (auto &axis : entry.xyInputs) binding(axis);
    };
    const auto timeline = [&](Animation &entry) {
        for (auto &track : entry.tracks) {
            remapUtf8(track.holder, track.path);
            for (auto &axis : track.axes) remapUtf8(axis.holder, axis.path);
        }
    };
    const auto remapGraph = [&](InteractionGraph &graph) {
        for (auto &node : graph.nodes) interaction(node.settings);
    };
    const auto storedValue = [&](const QString &path, QJsonValue value) {
        QString text = value.toString();
        if ((path == "source/internal" || path == "target") && text.startsWith(QLatin1String("0:"))) {
            text.remove(0, 2);
            remap(0, text);
            return QJsonValue(QStringLiteral("0:") + text);
        }
        if (path == "graph") {
            InteractionGraph graph;
            if (pxs::interaction::interactionGraphFromJson(QJsonDocument::fromJson(text.toUtf8()).object(), &graph)) {
                remapGraph(graph);
                return QJsonValue(QString::fromUtf8(QJsonDocument(pxs::interaction::interactionGraphToJson(graph)).toJson(QJsonDocument::Compact)));
            }
        }
        return value;
    };
    for (auto &entry : m_interactions) interaction(entry);
    m_interactionParamsDirty = true;
    for (auto &fade : m_actionFades) remap(fade.layer, fade.path);
    for (auto &entry : m_animations) timeline(entry);
    for (auto &preset : m_presets) {
        for (auto &entry : preset.interactions) interaction(entry);
        for (auto &entry : preset.animations) timeline(entry);
        for (auto &value : preset.values) {
            remap(value.layer, value.path);
            if (!value.layer && value.path.startsWith(QLatin1String("interaction/")))
                value.value = storedValue(value.path.section(QLatin1Char('/'), 2), value.value);
        }
    }
    for (auto &snapshot : m_snapshots) {
        for (qsizetype i = 0; i < snapshot.interactions.size(); ++i) {
            auto entry = snapshot.interactions.at(i).toObject();
            if (entry.contains("definition")) {
                auto definition = pxs::interaction::interactionFromJson(entry.value("definition").toObject());
                interaction(definition);
                entry["definition"] = pxs::interaction::interactionToJson(definition);
            }
            auto params = entry.value("params").toObject();
            for (const char *path : {"source/internal", "target", "graph"})
                if (params.contains(path)) params[path] = storedValue(QLatin1String(path), params.value(path));
            entry["params"] = params;
            snapshot.interactions[i] = entry;
        }
    }
    if (!m_interactionGraph.nodes.empty()) {
        remapGraph(m_interactionGraph);
        m_interactionGraphDirty = true;
    }
    m_interactionDefinitionsDirty = true;
    m_interactionRunner.remapControlEvents([&](std::string &path) { remapUtf8(0, path); });
}

bool Engine::setControlsJson(const QJsonArray &a, QString *error, bool remapKeys)
{
    if (a.size() > kMaxControls) {
        if (error) *error = QStringLiteral("At most %1 controls").arg(kMaxControls);
        return false;
    }
    std::vector<ShowControl> next;
    std::uint64_t highest = 0;
    QStringList seen;
    for (const QJsonValue &v : a) {
        if (!v.isObject()) {
            if (error) *error = QStringLiteral("Invalid control");
            return false;
        }
        ShowControl c = ShowControl::fromJson(pxs::convert::toJsonText(v.toObject()));
        if (c.key.find('/') != std::string::npos || seen.contains(qs(c.key))) c.key.clear(); // a hand-edited duplicate: a new key
        if (!c.key.empty()) seen << qs(c.key);
        highest = std::max(highest, c.id);
        next.push_back(std::move(c));
    }
    // Ids: those saved, a new one for what has none or repeats one
    QSet<quint64> ids;
    for (ShowControl &c : next) {
        if (!c.id || ids.contains(c.id)) c.id = 0;
        else ids.insert(c.id);
    }
    std::uint64_t id = std::max(highest, m_nextControlId - 1);
    for (ShowControl &c : next)
        if (!c.id) c.id = ++id;
    controls::keyAll(next, controlKey);
    controls::tidyGroups(next);
    {
        Lock lk(&m_mutex);
        if (remapKeys) {
            QHash<QString, QString> keys;
            for (const auto &control : next)
                if (const auto *old = controlLocked(control.id); old && old->key != control.key)
                    keys.insert(qs(old->key), qs(control.key));
            remapControlKeys(keys);
        }
        m_controls = std::move(next);
        m_nextControlId = std::max(m_nextControlId, id + 1);
        ++m_controlsRevision;
    }
    emit controlsChanged();
    if (remapKeys) {
        emit interactionsChanged();
        emit animationsChanged();
        emit presetsChanged();
        emit snapshotsChanged();
    }
    return true;
}

quint64 Engine::addControl(const ShowControl &control)
{
    quint64 id = 0;
    {
        Lock lk(&m_mutex);
        id = controls::add(m_controls, m_nextControlId, control, controlKey);
        if (!id) return 0;
        ++m_controlsRevision;
    }
    emit controlsChanged();
    return id;
}

bool Engine::setControlLayouts(const QHash<quint64, std::array<int, 4>> &places)
{
    bool changed = false;
    {
        Lock lk(&m_mutex);
        changed = controls::setLayouts(m_controls, std::unordered_map<std::uint64_t, std::array<int, 4>>(places.keyValueBegin(), places.keyValueEnd()));
        if (changed) ++m_controlsRevision;
    }
    if (changed) emit controlsChanged();
    return changed;
}

quint64 Engine::addControlForParameter(quint64 layer, const QString &path, quint64 group)
{
    EngineParameterSource source(this);
    const std::optional<ShowControl> c = controls::forParameter(source, layer, ss(path), group);
    return c ? addControl(*c) : 0;
}

quint64 Engine::driveParameterFromControl(quint64 layer, const QString &path, quint64 controlId, const QString &sub)
{
    ParamInfo info;
    if (!parameterInfo(layer, path, &info) || !(info.access & ParamInfo::Write) || !info.isNumber()) return 0;
    const std::optional<ShowControl> control = this->control(controlId);
    if (!control) return 0;
    const auto sources = control->numberSources();
    if (std::none_of(sources.begin(), sources.end(), [&](const auto &s) { return s.second == ss(sub); })) return 0;
    Interaction it = Interaction::made(InteractionSource::Internal);
    it.sourceHolder = 0;
    it.sourcePath = "control/" + control->key + (sub.isEmpty() ? std::string() : "/" + ss(sub));
    it.holder = layer;
    it.path = ss(path);
    it.takeover = Takeover::Jump;
    const double lo = control->kind == ShowControl::Kind::Adsr ? 0.0 : control->min, hi = control->kind == ShowControl::Kind::Adsr
                                                                                                ? (sub == QLatin1String("sustain") ? 1.0 : control->max)
                                                                                                : control->max;
    if (lo != info.min || hi != info.max) it.filters = {InteractionStage::remap(lo, hi, info.min, info.max)};
    return addInteraction(it);
}

bool Engine::updateControl(quint64 id, const ShowControl &change)
{
    bool keyChanged = false;
    {
        Lock lk(&m_mutex);
        const controls::Updated u = controls::update(m_controls, id, change, controlKey);
        if (!u.found) return false;
        keyChanged = u.keyChanged;
        if (keyChanged) remapControlKeys({{qs(u.oldKey), qs(u.newKey)}});
        ++m_controlsRevision;
    }
    emit controlsChanged();
    if (keyChanged) {
        emit interactionsChanged();
        emit animationsChanged();
        emit presetsChanged();
        emit snapshotsChanged();
    }
    return true;
}

bool Engine::removeControl(quint64 id)
{
    {
        Lock lk(&m_mutex);
        if (!controls::remove(m_controls, id)) return false;
        ++m_controlsRevision;
    }
    emit controlsChanged();
    return true;
}

bool Engine::moveControl(quint64 id, int to)
{
    {
        Lock lk(&m_mutex);
        if (!controls::move(m_controls, id, to)) return false;
        ++m_controlsRevision;
    }
    emit controlsChanged();
    return true;
}

bool Engine::setControlValue(quint64 id, double value)
{
    Lock lk(&m_mutex);
    ShowControl *c = controls::find(m_controls, id);
    if (!c || c->kind == ShowControl::Kind::Color || c->kind == ShowControl::Kind::Group || !std::isfinite(value)) return false;
    if (c->physTarget) return controls::setPhysics(m_controls, id, value);
    if (!c->boundParam.empty()) { // a view of a parameter: the parameter is what is set
        EngineParameterSource source(this);
        return controls::setBound(*c, source, value);
    }
    const bool kept = controls::setValue(m_controls, id, value, EngineParameterSource::feed(this, c->key));
    if (c->macro()) { // a macro: its value goes to each parameter it sends to, in that one's range and curve
        EngineParameterSource source(this);
        return controls::setTargets(*c, source, value, 0, c->widget != "tap") || kept;
    }
    return kept;
}

void Engine::setMousePosition(double x, double y)
{
    Lock lk(&m_mutex);
    if (!std::isfinite(x) || !std::isfinite(y)) return;
    m_mouseX = std::clamp(x, 0.0, 1.0);
    m_mouseY = std::clamp(y, 0.0, 1.0);
}

bool Engine::setControlPoint(quint64 id, double x, double y)
{
    Lock lk(&m_mutex);
    const ShowControl *c = controls::find(m_controls, id);
    if (c && !c->boundParam2.empty()) { // a pad over two parameters
        EngineParameterSource source(this);
        return controls::setBoundPoint(*c, source, x, y);
    }
    const bool kept = c && controls::setPoint(m_controls, id, x, y, EngineParameterSource::feed(this, c->key));
    if (c && c->macro()) { // a macro pad: X and Y each go to their targets
        EngineParameterSource source(this);
        const bool a = controls::setTargets(*c, source, x, 0), b = controls::setTargets(*c, source, y, 1);
        return a || b || kept;
    }
    return kept;
}

bool Engine::setControlPoints(quint64 id, const std::vector<double> &xy)
{
    Lock lk(&m_mutex);
    const ShowControl *c = controls::find(m_controls, id);
    return c && controls::setPoints(m_controls, id, xy, EngineParameterSource::feed(this, c->key));
}

bool Engine::setControlMulti(quint64 id, const std::vector<double> &values)
{
    Lock lk(&m_mutex);
    const ShowControl *c = controls::find(m_controls, id);
    return c && controls::setMulti(m_controls, id, values, EngineParameterSource::feed(this, c->key));
}

bool Engine::setControlAdsr(quint64 id, const std::array<double, 4> &adsr)
{
    Lock lk(&m_mutex);
    const ShowControl *c = controls::find(m_controls, id);
    return c && controls::setAdsr(m_controls, id, adsr, EngineParameterSource::feed(this, c->key));
}

bool Engine::setControlColor(quint64 id, double r, double g, double b)
{
    Lock lk(&m_mutex);
    ShowControl *c = controls::find(m_controls, id);
    if (!c || c->kind != ShowControl::Kind::Color) return false;
    if (!c->boundParam.empty()) { // a view of a color: its three channels
        EngineParameterSource source(this);
        return controls::setBoundColor(*c, source, r, g, b);
    }
    return controls::setColor(*c, r, g, b, EngineParameterSource::feed(this, c->key));
}

std::optional<ShowControl> Engine::control(quint64 id) const
{
    Lock lk(&m_mutex);
    const ShowControl *c = controls::find(m_controls, id);
    if (!c) return std::nullopt;
    ShowControl out = *c;
    if (!out.boundParam.empty()) {
        EngineParameterSource source(const_cast<Engine *>(this));
        controls::fillBound(out, source);
    }
    if (out.physTarget) {
        const ShowControl *target = controls::find(m_controls, out.physTarget);
        if (target)
            if (const auto view = controls::forPhysics(*target, out.physKey))
                out.value = std::clamp(view->value, out.min, out.max);
    }
    return out;
}

// A control's parameters, by its id (the lookups of the bindings: its place in the list changes)
ShowControl *Engine::controlLocked(quint64 id) { return controls::find(m_controls, id); }
