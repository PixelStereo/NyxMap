#include "ShowDesk.h"
#include "Engine.h"
#include "SequenceFeedback.h"
#include <QJsonArray>
#include <algorithm>
#include <cmath>

namespace {
QString idText(quint64 id) { return QString::number(id); }
double finiteTime(double seconds) { return std::isfinite(seconds) ? seconds : -1; }
quint64 idOf(const QJsonObject &o, const char *key) { return o.value(QLatin1String(key)).toString().toULongLong(); }
}

namespace showdesk {
QJsonObject catalog(Engine *e)
{
    Engine::Lock lock(&e->mutex());
    QJsonArray snapshots, presets, timelines, sequences, layers;
    auto item = [](quint64 id, int index, const QString &name) {
        return QJsonObject{{"id", idText(id)}, {"index", index + 1}, {"name", name}};
    };
    for (int k = 0; k < e->layerCount(); ++k) {
        const Layer *layer = e->layer(k);
        auto entry = item(layer->id, k, layer->name);
        entry["parent"] = idText(layer->parent);
        entry["group"] = layer->isGroup;
        entry["viewport"] = layer->isViewport;
        entry["path"] = "/show/layer/by-id/" + idText(layer->id);
        layers.append(entry);
    }
    for (int k = 0; k < e->snapshotCount(); ++k) {
        const auto value = e->snapshot(k);
        snapshots.append(item(value.id, k, value.name));
    }
    for (int k = 0; k < e->presetCount(); ++k) {
        const auto value = e->preset(k);
        presets.append(item(value.id, k, value.name));
    }
    for (int k = 0; k < e->animationCount(); ++k) {
        const auto value = e->animation(k);
        auto entry = item(value.id, k, qs(value.name));
        entry["duration"] = value.duration;
        timelines.append(entry);
    }
    const auto view = e->sequences(); // (asked from the remote control's thread)
    for (int k = 0; k < view->count(); ++k) {
        const SequencesView::Item &shown = view->items[std::size_t(k)];
        const auto &value = shown.sequence;
        auto entry = item(shown.id, k, qs(value.name));
        entry["loop"] = value.loop;
        entry["edit_mode"] = value.editMode;
        QJsonArray cues;
        for (size_t n = 0; n < value.steps.size(); ++n) {
            const auto &step = value.steps[n];
            QString kind = "empty", targetName;
            quint64 target = 0;
            int index = -1;
            if (!step.actions.empty()) {
                kind = "group";
                targetName = QStringLiteral("%1 actions").arg(step.actions.size());
            } else if (step.sequence) {
                kind = "sequence"; target = step.sequence; index = view->indexOf(target);
                if (index >= 0) targetName = qs(view->items[std::size_t(index)].sequence.name);
            } else if (step.preset) {
                kind = "preset"; target = step.preset; index = e->indexOfPreset(target);
                if (index >= 0) targetName = e->preset(index).name;
            } else if (step.timeline) {
                kind = "timeline"; target = step.timeline; index = e->indexOfAnimation(target);
                if (index >= 0) targetName = qs(e->animation(index).name);
            } else if (step.snapshot) {
                kind = "snapshot"; target = step.snapshot; index = e->indexOfSnapshot(target);
                if (index >= 0) targetName = e->snapshot(index).name;
            }
            auto cue = item(step.runtimeId, int(n), targetName);
            if (!step.actions.empty()) {
                QJsonArray actions;
                for (const auto &action : step.actions)
                    actions.append(pxs::convert::jsonObjectFromText(pxs::core::sequence::toJson(action)));
                cue["actions"] = actions;
            }
            cue["description"] = qs(step.description);
            cue["target_type"] = kind; cue["target_id"] = idText(target); cue["missing"] = target && index < 0;
            cue["prewait"] = step.preWait; cue["postwait"] = step.postWait;
            cue["action_duration"] = finiteTime(n < shown.durations.size() ? shown.durations[n] : 0.0);
            cue["continue"] = step.next == Sequencer::Continue::AutoFollow ? "auto" : "wait";
            cues.append(cue);
        }
        entry["cues"] = cues;
        sequences.append(entry);
    }
    return {{"version", 1}, {"snapshots", snapshots}, {"presets", presets}, {"timelines", timelines}, {"sequences", sequences}, {"layers", layers}};
}

QJsonObject state(Engine *e)
{
    Engine::Lock lock(&e->mutex());
    QJsonObject values;
    for (const auto &message : SequenceFeedback::stateFor(e)) {
        if (message.address == "/sequence/modified") continue; // GUI-only edit indicator
        values[qs(message.address)] = QJsonValue::fromVariant(oscArguments(message).value(0));
    }
    const auto view = e->sequences();
    values["/sequence/id"] = idText(view->current >= 0 && view->current < view->count() ? view->items[std::size_t(view->current)].id : 0);
    values["/composition/pause"] = e->paused();
    values["/composition/blackout"] = e->blackout();
    values["/composition/speed"] = e->compositionSpeed();
    QJsonArray timelines, sequences;
    std::vector<Engine::AnimationPlayback> playback;
    e->sampleAnimations(&playback); // small telemetry; never copies keyframes
    for (const auto &a : playback) {
        const double remaining = std::isfinite(a.length) ? std::max(0.0, a.length - a.clock) : -1;
        timelines.append(QJsonObject{{"id", idText(a.id)},
            {"state", a.state == pxtime::State::Playing ? "playing" : a.state == pxtime::State::Paused ? "paused" : "stopped"},
            {"position", a.position}, {"duration", a.duration}, {"elapsed", a.clock}, {"remaining", remaining},
            {"progress", a.duration > 0 ? std::clamp(a.position / a.duration, 0.0, 1.0) : 0},
            {"pass", a.pass}, {"speed", a.speed}});
    }
    for (const SequencesView::Item &shown : view->items)
        sequences.append(QJsonObject{{"id", idText(shown.id)}, {"active", shown.active}});
    return {{"version", 1}, {"values", values}, {"timelines", timelines}, {"sequences", sequences}};
}

bool command(Engine *e, const QJsonObject &o)
{
    const QString c = o.value("c").toString();
    // The sequencer is the engine thread's: a command is checked against the copy, then posted there
    if (c == QLatin1String("stop_all")) {
        e->onSequencer([](auto &sq) { sq.stopAll(); });
        return true;
    }
    if (c == QLatin1String("go") || c == QLatin1String("back") || c == QLatin1String("stop") || c == QLatin1String("select") ||
        c == QLatin1String("cue")) {
        const quint64 id = idOf(o, "id");
        const auto view = e->sequences();
        const int k = view->indexOf(id);
        if (k < 0) return false;
        const quint64 cue = c == QLatin1String("cue") ? idOf(o, "cue") : 0;
        if (c == QLatin1String("cue")) {
            const auto &steps = view->items[std::size_t(k)].sequence.steps;
            if (std::none_of(steps.begin(), steps.end(), [cue](const auto &step) { return step.runtimeId == cue; })) return false;
        }
        e->onSequencer([c, id, cue](auto &sq) {
            if (c == QLatin1String("go")) sq.goById(id);
            else if (c == QLatin1String("back")) sq.backById(id);
            else if (c == QLatin1String("stop")) sq.stopById(id);
            else if (c == QLatin1String("select")) sq.selectById(id);
            else sq.cueById(id, cue);
        });
        return true;
    }
    if (c == QLatin1String("snapshot")) {
        const quint64 id = idOf(o, "id");
        if (e->indexOfSnapshot(id) < 0) return false;
        e->onSequencer([id](auto &sq) { sq.requestSnapshot(id); });
        return true;
    }

    if (c == QLatin1String("preset")) {
        const int index = e->indexOfPreset(idOf(o, "id"));
        if (index < 0) return false;
        e->recallPreset(index);
        return true;
    }
    if (c == QLatin1String("timeline")) {
        const quint64 id = idOf(o, "id");
        if (e->indexOfAnimation(id) < 0) return false;
        const QString action = o.value("do").toString();
        if (action == QLatin1String("play")) e->controlAnimation(id, pxtime::Action::Play);
        else if (action == QLatin1String("pause")) e->controlAnimation(id, pxtime::Action::Pause);
        else if (action == QLatin1String("stop")) e->controlAnimation(id, pxtime::Action::Stop);
        else if (action == QLatin1String("rewind")) e->controlAnimation(id, pxtime::Action::Rewind);
        else return false;
        return true;
    }
    return false;
}
} // namespace showdesk
