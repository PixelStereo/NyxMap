// What a step says of some values of the snapshot or preset it recalls (StepFade::rules), and the lines that tell it.
//
// A rule is kept by a key (SequencerHost.h): a value's own ("layer:12/opacity", "composition/volume"), or a category of one layer
// ("layer:12/cat:color") or of every layer ("*/cat:color"). The nearest to the value wins: its own rule, its layer's
// category, the category of every layer, then the step's mode, time and curve, then what the content stores. The rules are
// written as explicit entries into a copy of the content, at each value's exact address (never at a group's: a time stored
// for "position/x" would win over a rule written at "position"), and that copy is what is played and what the lines read.
#include "Engine.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <algorithm>
#include <map>
#include <tuple>

namespace {

using Source = Engine::TimingSource;

// The values of a layer that are written one by one under a group: x, y, z, r, g, b, a
bool isComponent(const QString &last)
{
    static const QSet<QString> components{QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("z"), QStringLiteral("r"),
                                          QStringLiteral("g"), QStringLiteral("b"), QStringLiteral("a")};
    return components.contains(last);
}

struct Chosen {
    double time = -1, delay = -1;
    int curve = -1;
    Source timeFrom = Source::Stored, delayFrom = Source::Stored, curveFrom = Source::Stored;
    bool hasRule = false; // a rule of the value's own
    int anchor = -1;      // a value that does not fade: its moment (0 start, 1 middle, 2 end of the fade), -1 none said
    double offset = 0;
    Source momentFrom = Source::Stored;
};

// What the rules say of one value: the category of every layer, the layer's category, then the value's own, the most exact
// address last
Chosen chooseRules(const StepFade &fade, const QString &owner, const QString &path, const QString &category)
{
    Chosen c;
    auto take = [&c](const StepFade::Rule &rule, Source from) {
        if (rule.time >= 0) { c.time = rule.time; c.timeFrom = from; }
        if (rule.delay >= 0) { c.delay = rule.delay; c.delayFrom = from; }
        if (rule.curve >= 0) { c.curve = rule.curve; c.curveFrom = from; }
        if (rule.anchor >= 0 || rule.offset != 0) {
            c.anchor = rule.anchor >= 0 ? rule.anchor : std::max(c.anchor, 0);
            c.offset = rule.offset;
            c.momentFrom = from;
        }
    };
    if (const auto it = fade.rules.find(ss(QStringLiteral("*/cat:") + category)); it != fade.rules.end()) take(it->second, Source::AllLayers);
    if (const auto it = fade.rules.find(ss(owner + QStringLiteral("/cat:") + category)); it != fade.rules.end())
        take(it->second, Source::LayerCategory);
    std::vector<std::pair<int, const StepFade::Rule *>> own;
    const QString prefix = owner + QLatin1Char('/');
    for (const auto &[utf8, rule] : fade.rules) {
        const QString key = qs(utf8);
        if (!key.startsWith(prefix)) continue;
        const QString address = key.mid(prefix.size());
        if (address.startsWith(QLatin1String("cat:"))) continue;
        if (path == address || path.startsWith(address + QLatin1Char('/'))) own.push_back({int(address.size()), &rule});
    }
    std::sort(own.begin(), own.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    for (const auto &[length, rule] : own) take(*rule, Source::Value);
    c.hasRule = !own.empty();
    return c;
}

// The numbers a snapshot's object holds (what fades): a layer's, an interaction's or a fixture's "params", or the composition's
// own members
QStringList numbersOf(const QJsonObject &o, bool composition)
{
    static const QSet<QString> reserved{QStringLiteral("timing"), QStringLiteral("delay"), QStringLiteral("easing"),
                                        QStringLiteral("included"), QStringLiteral("id"), QStringLiteral("name")};
    QStringList out;
    const QJsonObject params = composition ? o : o.value("params").toObject();
    for (auto it = params.begin(); it != params.end(); ++it) {
        if (composition && reserved.contains(it.key())) continue;
        if (it.value().isDouble()) out << it.key();
    }
    out.sort();
    return out;
}

// What does not fade (a switch, a choice): it is set at once, or at its delay. A text typed in fades over its time
QStringList discreteOf(const QJsonObject &o, bool composition)
{
    static const QSet<QString> reserved{QStringLiteral("timing"), QStringLiteral("delay"), QStringLiteral("easing"),
                                        QStringLiteral("included"), QStringLiteral("id"), QStringLiteral("name")};
    QStringList out;
    const QJsonObject params = composition ? o : o.value("params").toObject();
    for (auto it = params.begin(); it != params.end(); ++it) {
        if (composition && reserved.contains(it.key())) continue;
        if (it.value().isBool() || (it.value().isString() && it.key() != QLatin1String("text/content"))) out << it.key();
    }
    out.sort();
    return out;
}

// Where a moment falls: the start, the middle or the end of the step's fade, then its offset
double momentDelay(const Chosen &c, double fadeEnd)
{
    const double base = c.anchor == 2 ? fadeEnd : c.anchor == 1 ? fadeEnd / 2 : 0;
    return std::clamp(base + c.offset, 0.0, 600.0);
}

// A snapshot's timed objects, in turn: each layer (not the viewports), the composition, each interaction and fixture it includes
template <typename Fn> void forEachTimed(Engine::Snapshot &m, Fn fn)
{
    for (int i = 0; i < m.layers.size(); ++i) {
        QJsonObject o = m.layers[i].toObject();
        if (!o.value("included").toBool(true) || o.value("viewport").toBool()) continue;
        fn(o, Engine::layerOwnerKey(o.value("id").toString().toULongLong()), true, false);
        m.layers[i] = o;
    }
    if (!m.composition.isEmpty() && m.composition.value("included").toBool(true))
        fn(m.composition, QStringLiteral("composition"), false, true);
    for (int i = 0; i < m.interactions.size(); ++i) {
        QJsonObject o = m.interactions[i].toObject();
        if (!o.value("included").toBool(true)) continue;
        fn(o, QStringLiteral("interaction:%1").arg(o.value("id").toVariant().toString()), false, false);
        m.interactions[i] = o;
    }
    for (int i = 0; i < m.fixtures.size(); ++i) {
        QJsonObject o = m.fixtures[i].toObject();
        if (!o.value("included").toBool(true)) continue;
        fn(o, QStringLiteral("fixture:%1").arg(o.value("id").toVariant().toString()), false, false);
        m.fixtures[i] = o;
    }
}

} // namespace

QString Engine::layerOwnerKey(quint64 layer) { return QStringLiteral("layer:%1").arg(layer); }

QString Engine::categoryKeyOf(const QString &path)
{
    const int part = partOf(path);
    if (part == PartRoi) return QStringLiteral("roi");
    if (part == PartColor) return QStringLiteral("color");
    if (part == PartSpatial) return QStringLiteral("spatial");
    if (part == PartEffects) return QStringLiteral("effects");
    if (part == PartCompositing) return QStringLiteral("compositing");
    if (part == PartMasks) return QStringLiteral("masks");
    if (part == PartAnimations) return QStringLiteral("animations");
    if (part == PartTransport) return QStringLiteral("transport");
    return QStringLiteral("source");
}

QString Engine::categoryNameOf(const QString &category)
{
    if (category == QLatin1String("roi")) return QStringLiteral("Region");
    if (category == QLatin1String("color")) return QStringLiteral("Color");
    if (category == QLatin1String("spatial")) return QStringLiteral("Spatial");
    if (category == QLatin1String("effects")) return QStringLiteral("Effects");
    if (category == QLatin1String("compositing")) return QStringLiteral("Compositing");
    if (category == QLatin1String("masks")) return QStringLiteral("Masks");
    if (category == QLatin1String("animations")) return QStringLiteral("Animations");
    if (category == QLatin1String("transport")) return QStringLiteral("Transport");
    if (category == QLatin1String("values")) return QStringLiteral("Values");
    return QStringLiteral("Source");
}

// ---------------------------------------------------------------------------
// The rules on a copy

void Engine::applyStepRules(Snapshot &m, const StepFade &fade)
{
    if (fade.curve < 0 && fade.rules.empty()) return;
    const QStringList curves = easingKeys();
    const bool curved = fade.curve >= 0 && fade.curve < curves.size();
    forEachTimed(m, [&](QJsonObject &o, const QString &owner, bool layer, bool composition) {
        QJsonObject timing = o.value("timing").toObject(), delay = o.value("delay").toObject(), easing = o.value("easing").toObject();
        for (const QString &path : numbersOf(o, composition)) {
            if (curved) easing[path] = curves[fade.curve];
            const Chosen c = chooseRules(fade, owner, path, layer ? categoryKeyOf(path) : QStringLiteral("values"));
            if (c.time >= 0) timing[path] = std::clamp(c.time, 0.0, 600.0);
            if (c.delay >= 0) delay[path] = std::clamp(c.delay, 0.0, 600.0);
            if (c.curve >= 0 && c.curve < curves.size()) easing[path] = curves[c.curve];
        }
        if (!timing.isEmpty()) o["timing"] = timing;
        if (!delay.isEmpty()) o["delay"] = delay;
        if (!easing.isEmpty()) o["easing"] = easing;
    });
    // The moments of what does not fade: relative to where the step's fade ends, so after the numbers
    const double fadeEnd = snapshotLength(m);
    forEachTimed(m, [&](QJsonObject &o, const QString &owner, bool layer, bool composition) {
        QJsonObject delay = o.value("delay").toObject(), timing = o.value("timing").toObject();
        bool changed = false;
        for (const QString &path : discreteOf(o, composition)) {
            const Chosen c = chooseRules(fade, owner, path, layer ? categoryKeyOf(path) : QStringLiteral("values"));
            if (c.anchor < 0) continue;
            delay[path] = momentDelay(c, fadeEnd);
            timing[path] = 0.0; // set at its moment: it takes no time, the step does not wait for a fade that is not there
            changed = true;
        }
        if (changed) {
            o["delay"] = delay;
            o["timing"] = timing;
        }
    });
}

void Engine::applyStepRules(Preset &p, const StepFade &fade)
{
    if (fade.curve < 0 && fade.rules.empty()) return;
    const QStringList curves = easingKeys();
    for (PresetValue &v : p.values) {
        const QString owner = v.layer ? layerOwnerKey(v.layer) : QStringLiteral("composition");
        if (fade.curve >= 0 && fade.curve < curves.size()) v.easing = curves[fade.curve];
        const Chosen c = chooseRules(fade, owner, v.path, v.layer ? categoryKeyOf(v.path) : QStringLiteral("values"));
        if (c.time >= 0) v.time = std::clamp(c.time, 0.0, 600.0);
        if (c.delay >= 0) v.delay = std::clamp(c.delay, 0.0, 600.0);
        if (c.curve >= 0 && c.curve < curves.size()) v.easing = curves[c.curve];
    }
    // The moments of what does not fade: from where the step's fade ends
    const double fadeEnd = presetLength(p);
    for (PresetValue &v : p.values) {
        if (!(v.value.isBool() || (v.value.isString() && v.path != QLatin1String("text/content")))) continue;
        const QString owner = v.layer ? layerOwnerKey(v.layer) : QStringLiteral("composition");
        const Chosen c = chooseRules(fade, owner, v.path, v.layer ? categoryKeyOf(v.path) : QStringLiteral("values"));
        if (c.anchor < 0) continue;
        v.delay = momentDelay(c, fadeEnd);
        v.time = 0;
    }
}

// ---------------------------------------------------------------------------
// The lines

namespace {

// Values that share a row: x, y and z of a point, r, g, b and a of a colour, under one address
struct Grouped {
    QString address, label;
    QStringList members;
};

std::vector<Grouped> grouped(const QStringList &paths, const std::map<QString, QString> &labels)
{
    std::vector<Grouped> out;
    std::map<QString, int> at;
    for (const QString &path : paths) {
        const int cut = path.lastIndexOf(QLatin1Char('/'));
        const QString group = cut > 0 && isComponent(path.mid(cut + 1)) ? path.left(cut) : path;
        const auto found = at.find(group);
        if (found == at.end()) {
            at[group] = int(out.size());
            out.push_back({group, QString(), {path}});
        } else {
            out[size_t(found->second)].members << path;
        }
    }
    for (Grouped &g : out) {
        if (g.members.size() == 1) g.address = g.members.front(); // alone under its group: its own address
        const auto label = labels.find(g.address);
        if (label != labels.end()) {
            g.label = label->second;
        } else {
            QString name = g.address.mid(g.address.lastIndexOf(QLatin1Char('/')) + 1);
            if (!name.isEmpty()) name[0] = name[0].toUpper();
            g.label = name;
        }
    }
    return out;
}

// A group whose values do not all have the same time, delay and curve (a rule of one of them) is shown value by value
template <typename Effective>
std::vector<Grouped> splitDifferent(const std::vector<Grouped> &groups, const std::map<QString, QString> &labels, Effective effective)
{
    std::vector<Grouped> out;
    for (const Grouped &g : groups) {
        bool same = true;
        for (const QString &member : g.members) same = same && effective(member) == effective(g.members.front());
        if (same || g.members.size() == 1) {
            out.push_back(g);
            continue;
        }
        for (const QString &member : g.members) {
            Grouped single{member, QString(), {member}};
            const auto label = labels.find(member);
            if (label != labels.end()) single.label = label->second;
            else {
                single.label = member.mid(member.lastIndexOf(QLatin1Char('/')) + 1);
                if (!single.label.isEmpty()) single.label[0] = single.label[0].toUpper();
                const int cut = member.lastIndexOf(QLatin1Char('/'));
                if (cut > 0) { // "Tint g": its group, then which
                    QString group = member.left(cut);
                    group = group.mid(group.lastIndexOf(QLatin1Char('/')) + 1);
                    if (!group.isEmpty()) group[0] = group[0].toUpper();
                    single.label = group + QLatin1Char(' ') + member.mid(cut + 1);
                }
            }
            out.push_back(single);
        }
    }
    return out;
}

double numberAt(const QJsonObject &timing, const QString &path, bool *has)
{
    const QJsonValue v = timing.value(Engine::timingKeyOf(timing, path));
    if (has) *has = v.isDouble();
    return v.isDouble() ? v.toDouble() : 0.0;
}

int curveIndex(const QJsonObject &easing, const QString &path)
{
    const QString key = Engine::timingKeyOf(easing, path);
    const QStringList keys = Engine::easingKeys();
    const int i = keys.indexOf(key.isEmpty() ? Engine::defaultEasing(path) : easing.value(key).toString());
    return i < 0 ? 3 : i; // in-out by default
}

} // namespace

Engine::StepTimingReport Engine::stepTiming(const Snapshot &stored, const StepFade &fade) const
{
    StepTimingReport report;
    Snapshot played = stored;
    applyStepFade(played, fade); // the mode, the step's curve and the rules: what plays
    report.fade = std::max(0.0, played.fade);
    report.length = snapshotLength(played);
    Snapshot original = stored;
    const bool timeStep = fade.seconds >= 0;
    const bool modeStep = timeStep && fade.mode != StepFade::Mode::Follow;
    QSet<QString> valid;
    valid.insert(QStringLiteral("*/cat:values"));

    auto lines = [&](const QJsonObject &now, const QJsonObject &before, const QString &owner, const QString &ownerName,
                     bool layer, bool composition, const std::map<QString, QString> &labels) {
        const QJsonObject timing = now.value("timing").toObject(), delay = now.value("delay").toObject(), easing = now.value("easing").toObject();
        const QJsonObject storedTiming = before.value("timing").toObject(), storedDelay = before.value("delay").toObject();
        const QStringList paths = numbersOf(now, composition);
        QSet<QString> categories;
        auto effective = [&](const QString &p) {
            bool h = false;
            const double t = numberAt(timing, p, &h);
            return std::make_tuple(h, h ? t : -1.0, numberAt(delay, p, nullptr), curveIndex(easing, p));
        };
        for (const Grouped &g : splitDifferent(grouped(paths, labels), labels, effective)) {
            const QString first = g.members.front();
            const QString category = layer ? categoryKeyOf(first) : QStringLiteral("values");
            categories.insert(category);
            StepTimingRow row;
            row.owner = owner;
            row.ownerName = ownerName;
            row.category = category;
            row.categoryName = categoryNameOf(category);
            row.label = g.label;
            row.paths = g.members;
            row.key = owner + QLatin1Char('/') + g.address;
            bool has = false;
            row.time = numberAt(timing, first, &has);
            row.follow = !has;
            if (row.follow) row.time = played.fade;
            row.delay = numberAt(delay, first, nullptr);
            row.curve = curveIndex(easing, first);
            const Chosen c = chooseRules(fade, owner, first, category);
            row.hasRule = c.hasRule;
            bool hadTime = false;
            const double storedTime = numberAt(storedTiming, first, &hadTime);
            row.timeSource = c.time >= 0 ? c.timeFrom : (timeStep && (modeStep ? !(hadTime && storedTime == 0) : row.follow) ? Source::Step : Source::Stored);
            row.delaySource = c.delay >= 0 ? c.delayFrom : (modeStep && numberAt(storedDelay, first, nullptr) > 0 ? Source::Step : Source::Stored);
            row.curveSource = c.curve >= 0 ? c.curveFrom : (fade.curve >= 0 ? Source::Step : Source::Stored);
            report.rows.push_back(row);
            for (const QString &member : g.members) {
                valid.insert(owner + QLatin1Char('/') + member);
                for (int cut = member.lastIndexOf(QLatin1Char('/')); cut > 0; cut = member.lastIndexOf(QLatin1Char('/'), cut - 1))
                    valid.insert(owner + QLatin1Char('/') + member.left(cut));
            }
        }
        for (const QString &path : discreteOf(now, composition)) { // what does not fade: a moment
            const QString category = layer ? categoryKeyOf(path) : QStringLiteral("values");
            categories.insert(category);
            const Chosen c = chooseRules(fade, owner, path, category);
            StepTimingRow row;
            row.owner = owner;
            row.ownerName = ownerName;
            row.category = category;
            row.categoryName = categoryNameOf(category);
            row.paths = {path};
            row.key = owner + QLatin1Char('/') + path;
            const auto label = labels.find(path);
            if (label != labels.end()) row.label = label->second;
            else {
                row.label = path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
                if (!row.label.isEmpty()) row.label[0] = row.label[0].toUpper();
            }
            row.moment = true;
            row.anchor = std::max(0, c.anchor);
            row.offset = c.anchor >= 0 ? c.offset : 0;
            row.delay = numberAt(delay, path, nullptr);
            row.hasRule = c.hasRule && c.anchor >= 0;
            row.delaySource = c.anchor >= 0 ? c.momentFrom : (modeStep && numberAt(storedDelay, path, nullptr) > 0 ? Source::Step : Source::Stored);
            report.rows.push_back(row);
            valid.insert(owner + QLatin1Char('/') + path);
            for (int cut = path.lastIndexOf(QLatin1Char('/')); cut > 0; cut = path.lastIndexOf(QLatin1Char('/'), cut - 1))
                valid.insert(owner + QLatin1Char('/') + path.left(cut));
        }
        for (const QString &category : categories) {
            valid.insert(owner + QStringLiteral("/cat:") + category);
            valid.insert(QStringLiteral("*/cat:") + category);
        }
    };

    auto find = [&](const QJsonArray &list, const QString &id) {
        for (const QJsonValue &v : list)
            if (v.toObject().value("id").toVariant().toString() == id) return v.toObject();
        return QJsonObject();
    };
    for (const QJsonValue &v : played.layers) {
        const QJsonObject now = v.toObject();
        if (!now.value("included").toBool(true) || now.value("viewport").toBool()) continue;
        const QString id = now.value("id").toString();
        const quint64 layerId = id.toULongLong();
        std::map<QString, QString> labels;
        QString name = now.value("name").toString();
        if (indexOfId(layerId) >= 0) {
            for (const ParamInfo &info : parameters(layerId)) labels[qs(info.path)] = qs(info.name());
            if (const Layer *layer = const_cast<Engine *>(this)->layer(indexOfId(layerId))) name = layer->name;
        }
        if (name.isEmpty()) name = QStringLiteral("Layer %1").arg(id);
        lines(now, find(original.layers, id), layerOwnerKey(layerId), name, true, false, labels);
    }
    if (!played.composition.isEmpty() && played.composition.value("included").toBool(true))
        lines(played.composition, original.composition, QStringLiteral("composition"), QStringLiteral("Composition"), false, true, {});
    for (const auto &list : {std::make_pair(QStringLiteral("interaction"), &played.interactions), std::make_pair(QStringLiteral("fixture"), &played.fixtures)})
        for (const QJsonValue &v : *list.second) {
            const QJsonObject now = v.toObject();
            if (!now.value("included").toBool(true)) continue;
            const QString id = now.value("id").toVariant().toString();
            const QJsonArray &before = list.first == QLatin1String("interaction") ? original.interactions : original.fixtures;
            const QString name = now.value("name").toString();
            lines(now, find(before, id), QStringLiteral("%1:%2").arg(list.first, id), name.isEmpty() ? list.first + QLatin1Char(' ') + id : name, false, false, {});
        }
    for (const auto &[key, rule] : fade.rules)
        if (!rule.isEmpty() && !valid.contains(qs(key))) report.orphans << qs(key);

    return report;
}

Engine::StepTimingReport Engine::stepTiming(const Preset &stored, const StepFade &fade) const
{
    StepTimingReport report;
    Preset played = stored;
    applyStepFade(played, fade);
    report.fade = std::max(0.0, played.fade);
    report.length = presetLength(played);
    const bool timeStep = fade.seconds >= 0;
    const bool modeStep = timeStep && fade.mode != StepFade::Mode::Follow;
    const QStringList curves = easingKeys();
    QSet<QString> valid;
    valid.insert(QStringLiteral("*/cat:values"));
    std::map<quint64, std::vector<size_t>> byLayer; // the values of each layer (0: the composition), in their order
    for (size_t i = 0; i < played.values.size(); ++i) byLayer[played.values[i].layer].push_back(i);
    for (const auto &[layerId, indexes] : byLayer) {
        const bool layer = layerId != 0;
        const QString owner = layer ? layerOwnerKey(layerId) : QStringLiteral("composition");
        QString ownerName = layer ? QStringLiteral("Layer %1").arg(layerId) : QStringLiteral("Composition");
        std::map<QString, QString> labels;
        if (layer && indexOfId(layerId) >= 0) {
            for (const ParamInfo &info : parameters(layerId)) labels[qs(info.path)] = qs(info.name());
            if (const Layer *l = const_cast<Engine *>(this)->layer(indexOfId(layerId))) ownerName = l->name;
        }
        QStringList paths, discretePaths;
        std::map<QString, size_t> at;
        for (size_t i : indexes) {
            const PresetValue &v = played.values[i];
            const bool discrete = v.value.isBool() || (v.value.isString() && v.path != QLatin1String("text/content"));
            (discrete ? discretePaths : paths) << v.path;
            at[v.path] = i;
        }
        QSet<QString> categories;
        auto effective = [&](const QString &p) {
            const PresetValue &v = played.values[at[p]];
            return std::make_tuple(v.time < 0, v.time, std::max(0.0, v.delay), curves.indexOf(v.easing.isEmpty() ? defaultEasing(p) : v.easing));
        };
        for (const Grouped &g : splitDifferent(grouped(paths, labels), labels, effective)) {
            const QString first = g.members.front();
            const PresetValue &now = played.values[at[first]];
            const PresetValue &before = stored.values[at[first]];
            const QString category = layer ? categoryKeyOf(first) : QStringLiteral("values");
            categories.insert(category);
            StepTimingRow row;
            row.owner = owner;
            row.ownerName = ownerName;
            row.category = category;
            row.categoryName = categoryNameOf(category);
            row.label = g.label;
            row.paths = g.members;
            row.key = owner + QLatin1Char('/') + g.address;
            row.follow = now.time < 0;
            row.time = row.follow ? std::max(0.0, played.fade) : now.time;
            row.delay = std::max(0.0, now.delay);
            const int curve = curves.indexOf(now.easing.isEmpty() ? defaultEasing(first) : now.easing);
            row.curve = curve < 0 ? 3 : curve;
            const Chosen c = chooseRules(fade, owner, first, category);
            row.hasRule = c.hasRule;
            row.timeSource = c.time >= 0 ? c.timeFrom : (timeStep && (modeStep ? before.time != 0 : row.follow) ? Source::Step : Source::Stored);
            row.delaySource = c.delay >= 0 ? c.delayFrom : (modeStep && before.delay > 0 ? Source::Step : Source::Stored);
            row.curveSource = c.curve >= 0 ? c.curveFrom : (fade.curve >= 0 ? Source::Step : Source::Stored);
            report.rows.push_back(row);
            for (const QString &member : g.members) {
                valid.insert(owner + QLatin1Char('/') + member);
                for (int cut = member.lastIndexOf(QLatin1Char('/')); cut > 0; cut = member.lastIndexOf(QLatin1Char('/'), cut - 1))
                    valid.insert(owner + QLatin1Char('/') + member.left(cut));
            }
        }
        for (const QString &path : discretePaths) { // what does not fade: a moment
            const PresetValue &now = played.values[at[path]];
            const QString category = layer ? categoryKeyOf(path) : QStringLiteral("values");
            categories.insert(category);
            const Chosen c = chooseRules(fade, owner, path, category);
            StepTimingRow row;
            row.owner = owner;
            row.ownerName = ownerName;
            row.category = category;
            row.categoryName = categoryNameOf(category);
            row.paths = {path};
            row.key = owner + QLatin1Char('/') + path;
            const auto label = labels.find(path);
            if (label != labels.end()) row.label = label->second;
            else {
                row.label = path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
                if (!row.label.isEmpty()) row.label[0] = row.label[0].toUpper();
            }
            row.moment = true;
            row.anchor = std::max(0, c.anchor);
            row.offset = c.anchor >= 0 ? c.offset : 0;
            row.delay = std::max(0.0, now.delay);
            row.hasRule = c.hasRule && c.anchor >= 0;
            row.delaySource = c.anchor >= 0 ? c.momentFrom : (modeStep && stored.values[at[path]].delay > 0 ? Source::Step : Source::Stored);
            report.rows.push_back(row);
            valid.insert(owner + QLatin1Char('/') + path);
        }
        for (const QString &category : categories) {
            valid.insert(owner + QStringLiteral("/cat:") + category);
            valid.insert(QStringLiteral("*/cat:") + category);
        }
    }
    for (const auto &[key, rule] : fade.rules)
        if (!rule.isEmpty() && !valid.contains(qs(key))) report.orphans << qs(key);

    return report;
}
