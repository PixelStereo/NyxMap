// How the snapshots are arranged (groups, order), and the presets: a few values recalled with a fade.
#include "EngineInternal.h"

#include <QSet>
#include <QJsonArray>
#include <functional>

// ---------------------------------------------------------------------------
// The snapshots' tree

bool Engine::SnapshotNode::operator==(const SnapshotNode &o) const
{
    return snapshot == o.snapshot && preset == o.preset && group == o.group && name == o.name && open == o.open &&
           children == o.children;
}

namespace {
using Node = Engine::SnapshotNode;
bool isGroup(const Node &n) { return !n.snapshot && !n.preset; }

// A kind's view: its members and every group. A preset is a `snapshot` there (the lists' trees hold their member's id so)
std::vector<Node> viewOf(const std::vector<Node> &nodes, bool presets)
{
    std::vector<Node> out;
    for (const Node &n : nodes) {
        if (isGroup(n)) {
            Node g = n;
            g.children = viewOf(n.children, presets);
            out.push_back(g);
        } else if (presets ? n.preset != 0 : n.snapshot != 0) {
            Node m;
            m.snapshot = presets ? n.preset : n.snapshot;
            out.push_back(m);
        }
    }
    return out;
}

void groupsOf(const std::vector<Node> &nodes, QSet<quint64> &into)
{
    for (const Node &n : nodes)
        if (isGroup(n)) {
            if (n.group) into.insert(n.group);
            groupsOf(n.children, into);
        }
}

// `current` with the members of one kind arranged as `view` has them (groups as the view has them); the other kind's members
// stay in their group, after those of the view, and go to the root when their group is gone
std::vector<Node> arrangedLike(const std::vector<Node> &current, const std::vector<Node> &view, bool presets)
{
    QSet<quint64> kept;
    groupsOf(view, kept);
    std::map<quint64, std::vector<Node>> others; // by group (0: the root)
    std::function<void(const std::vector<Node> &, quint64)> collect = [&](const std::vector<Node> &nodes, quint64 in) {
        for (const Node &n : nodes) {
            if (isGroup(n)) collect(n.children, n.group);
            else if (presets ? n.snapshot != 0 : n.preset != 0) {
                Node m = n;
                m.children.clear();
                others[(in && kept.contains(in)) ? in : 0].push_back(m);
            }
        }
    };
    collect(current, 0);
    std::function<std::vector<Node>(const std::vector<Node> &, quint64)> build = [&](const std::vector<Node> &nodes, quint64 in) {
        std::vector<Node> out;
        for (const Node &n : nodes) {
            if (isGroup(n)) {
                Node g = n;
                g.children = build(n.children, n.group);
                out.push_back(g);
            } else {
                Node m;
                (presets ? m.preset : m.snapshot) = n.snapshot;
                out.push_back(m);
            }
        }
        const auto rest = others.find(in);
        if (rest != others.end()) out.insert(out.end(), rest->second.begin(), rest->second.end());
        return out;
    };
    return build(view, 0);
}
} // namespace

std::vector<Engine::SnapshotNode> Engine::libraryTree() const
{
    Lock lk(&m_mutex);
    return m_libraryTree;
}

void Engine::setLibraryTree(const std::vector<SnapshotNode> &tree)
{
    {
        Lock lk(&m_mutex);
        m_libraryTree = tree;
        normalizeLibraryTree();
    }
    emit snapshotsChanged();
    emit presetsChanged();
}

std::vector<Engine::SnapshotNode> Engine::snapshotTree() const
{
    Lock lk(&m_mutex);
    return viewOf(m_libraryTree, false);
}

quint64 Engine::newSnapshotGroupId()
{
    Lock lk(&m_mutex);
    return m_nextSnapshotGroupId++;
}

void Engine::setSnapshotTree(const std::vector<SnapshotNode> &tree)
{
    {
        Lock lk(&m_mutex);
        m_libraryTree = arrangedLike(m_libraryTree, tree, false);
        normalizeLibraryTree();
    }
    emit snapshotsChanged();
    emit presetsChanged();
}

// A tree as its list holds now: what is gone left out, what is new at the end
static std::vector<Engine::SnapshotNode> arrangedTree(const std::vector<Engine::SnapshotNode> &tree, const std::vector<quint64> &members)
{
    QSet<quint64> known(members.begin(), members.end()), seen;
    std::function<std::vector<Engine::SnapshotNode>(const std::vector<Engine::SnapshotNode> &)> clean = [&](const std::vector<Engine::SnapshotNode> &nodes) {
        std::vector<Engine::SnapshotNode> out;
        for (const Engine::SnapshotNode &n : nodes) {
            if (n.snapshot) {
                if (known.contains(n.snapshot) && !seen.contains(n.snapshot)) {
                    seen.insert(n.snapshot);
                    out.push_back(n);
                }
            } else {
                Engine::SnapshotNode group = n;
                group.children = clean(n.children);
                out.push_back(group);
            }
        }
        return out;
    };
    std::vector<Engine::SnapshotNode> out = clean(tree);
    for (const quint64 id : members)
        if (!seen.contains(id)) {
            Engine::SnapshotNode n;
            n.snapshot = id;
            out.push_back(n);
        }
    return out;
}

std::vector<Engine::SnapshotNode> Engine::presetTree() const
{
    Lock lk(&m_mutex);
    return viewOf(m_libraryTree, true);
}

void Engine::setPresetTree(const std::vector<SnapshotNode> &tree)
{
    {
        Lock lk(&m_mutex);
        m_libraryTree = arrangedLike(m_libraryTree, tree, true);
        normalizeLibraryTree();
    }
    emit snapshotsChanged();
    emit presetsChanged();
}

std::vector<Engine::SnapshotNode> Engine::timelineTree() const
{
    Lock lk(&m_mutex);
    std::vector<quint64> ids;
    for (const Animation &a : m_animations) ids.push_back(a.id);
    return arrangedTree(m_timelineTree, ids);
}

void Engine::setTimelineTree(const std::vector<SnapshotNode> &tree)
{
    {
        Lock lk(&m_mutex);
        m_timelineTree = tree;
        std::function<void(const std::vector<SnapshotNode> &)> walk = [&](const std::vector<SnapshotNode> &nodes) {
            for (const SnapshotNode &n : nodes)
                if (!n.snapshot) {
                    m_nextSnapshotGroupId = std::max(m_nextSnapshotGroupId, n.group + 1);
                    walk(n.children);
                }
        };
        walk(tree);
    }
    emit animationsChanged();
}

void Engine::normalizeLibraryTree()
{
    QSet<quint64> knownSnapshots, knownPresets, seenSnapshots, seenPresets, groups;
    for (const Snapshot &m : m_snapshots) knownSnapshots.insert(m.id);
    for (const Preset &p : m_presets) knownPresets.insert(p.id);
    std::vector<quint64> snapshotOrder, presetOrder;
    std::function<void(std::vector<SnapshotNode> &)> clean = [&](std::vector<SnapshotNode> &nodes) {
        for (auto it = nodes.begin(); it != nodes.end();) {
            if (it->snapshot) {
                if (!knownSnapshots.contains(it->snapshot) || seenSnapshots.contains(it->snapshot)) {
                    it = nodes.erase(it);
                    continue;
                }
                seenSnapshots.insert(it->snapshot);
                snapshotOrder.push_back(it->snapshot);
                it->children.clear();
                it->preset = 0;
                it->group = 0;
            } else if (it->preset) {
                if (!knownPresets.contains(it->preset) || seenPresets.contains(it->preset)) {
                    it = nodes.erase(it);
                    continue;
                }
                seenPresets.insert(it->preset);
                presetOrder.push_back(it->preset);
                it->children.clear();
                it->group = 0;
            } else {
                if (!it->group || groups.contains(it->group)) it->group = m_nextSnapshotGroupId++;
                groups.insert(it->group);
                m_nextSnapshotGroupId = std::max(m_nextSnapshotGroupId, it->group + 1);
                clean(it->children);
            }
            ++it;
        }
    };
    clean(m_libraryTree);
    for (const Snapshot &m : m_snapshots) // not in it yet: at the end
        if (!seenSnapshots.contains(m.id)) {
            SnapshotNode n;
            n.snapshot = m.id;
            m_libraryTree.push_back(n);
            snapshotOrder.push_back(m.id);
        }
    for (const Preset &p : m_presets)
        if (!seenPresets.contains(p.id)) {
            SnapshotNode n;
            n.preset = p.id;
            m_libraryTree.push_back(n);
            presetOrder.push_back(p.id);
        }
    std::vector<Snapshot> sortedSnapshots;
    sortedSnapshots.reserve(m_snapshots.size());
    for (quint64 id : snapshotOrder)
        for (const Snapshot &m : m_snapshots)
            if (m.id == id) sortedSnapshots.push_back(m);
    m_snapshots.swap(sortedSnapshots);
    std::vector<Preset> sortedPresets;
    sortedPresets.reserve(m_presets.size());
    for (quint64 id : presetOrder)
        for (const Preset &p : m_presets)
            if (p.id == id) sortedPresets.push_back(p);
    m_presets.swap(sortedPresets);
}

// ---------------------------------------------------------------------------
// Presets

int Engine::Preset::indexOf(quint64 layer, const QString &path) const
{
    for (size_t k = 0; k < values.size(); ++k)
        if (values[k].layer == layer && values[k].path == path) return int(k);
    return -1;
}

int Engine::presetCount() const
{
    Lock lk(&m_mutex);
    return int(m_presets.size());
}

std::vector<Engine::Preset> Engine::presets() const
{
    Lock lk(&m_mutex);
    std::vector<Preset> all;
    for (const Preset &p : m_presets) all.push_back(resolveMedia(p));
    return all;
}

void Engine::setPresets(const std::vector<Preset> &all)
{
    {
        Lock lk(&m_mutex);
        m_presets.clear();
        for (const Preset &p : all) m_presets.push_back(linkMedia(p)); // their files: named by their Media Bin items
        for (const Preset &p : m_presets) m_nextPresetId = std::max(m_nextPresetId, p.id + 1);
        normalizeLibraryTree();
    }
    emit presetsChanged();
}

Engine::Preset Engine::preset(int i) const
{
    Lock lk(&m_mutex);
    return i >= 0 && i < int(m_presets.size()) ? resolveMedia(m_presets[size_t(i)]) : Preset();
}

int Engine::indexOfPreset(quint64 id) const
{
    Lock lk(&m_mutex);
    for (size_t i = 0; i < m_presets.size(); ++i)
        if (m_presets[i].id == id) return int(i);
    return -1;
}

void Engine::setPreset(int i, const Preset &p)
{
    {
        Lock lk(&m_mutex);
        if (i < 0 || i >= int(m_presets.size())) return;
        const quint64 id = m_presets[size_t(i)].id;
        m_presets[size_t(i)] = linkMedia(p);
        m_presets[size_t(i)].id = id;
    }
    emit presetsChanged();
}

int Engine::addPreset(const Preset &p, int at)
{
    {
        Lock lk(&m_mutex);
        if (at < 0 || at > int(m_presets.size())) at = int(m_presets.size());
        Preset copy = linkMedia(p);
        bool taken = !copy.id;
        for (const Preset &o : m_presets) taken = taken || o.id == copy.id;
        if (taken) copy.id = m_nextPresetId++;
        m_nextPresetId = std::max(m_nextPresetId, copy.id + 1);
        // In the tree: after the preset before it (in its group); the first of all at the end (after the snapshots), a
        // new first among others first
        SnapshotNode node;
        node.preset = copy.id;
        const quint64 before = at > 0 ? m_presets[size_t(at - 1)].id : 0;
        const bool firstOfAll = m_presets.empty();
        m_presets.insert(m_presets.begin() + at, copy);
        std::function<bool(std::vector<SnapshotNode> &)> place = [&](std::vector<SnapshotNode> &nodes) {
            for (size_t k = 0; k < nodes.size(); ++k) {
                if (nodes[k].preset && nodes[k].preset == before) {
                    nodes.insert(nodes.begin() + long(k) + 1, node);
                    return true;
                }
                if (isGroup(nodes[k]) && place(nodes[k].children)) return true;
            }
            return false;
        };
        if (!before || !place(m_libraryTree)) {
            if (firstOfAll) m_libraryTree.push_back(node);
            else m_libraryTree.insert(m_libraryTree.begin(), node);
        }
        normalizeLibraryTree();
        at = indexOfPreset(copy.id);
    }
    emit presetsChanged();
    return at;
}

void Engine::removePreset(int i)
{
    {
        Lock lk(&m_mutex);
        if (i < 0 || i >= int(m_presets.size())) return;
        m_presets.erase(m_presets.begin() + i);
        normalizeLibraryTree();
    }
    emit presetsChanged();
}

Engine::PresetValue Engine::presetValue(quint64 layer, const QString &path) const
{
    PresetValue v;
    v.layer = layer;
    v.path = path;
    v.value = parameterValue(layer, path);
    if (v.value.isUndefined()) { // a transient value (an operator's control, a switch): held as it is now, not stored by a cue
        Lock lock(&m_mutex);
        if (const Parameter *p = const_cast<Engine *>(this)->findParameter(layer, path); p && p->info().presettable && !p->info().action)
            v.value = p->json();
    }
    // An action: a trigger is held as "do it"; a value it can only be sent (Seek To) as where the media is now
    ParamInfo info;
    if (v.value.isUndefined() && parameterInfo(layer, path, &info) && info.action) {
        if (info.type == ParamInfo::Type::Trigger) {
            v.value = true;
        } else {
            double now = info.lo;
            if (path == QLatin1String("seek")) animParamValue(layer, QStringLiteral("playhead"), &now);
            v.value = std::isfinite(now) ? now : info.lo;
        }
    }
    if (layer && path == "enable") {
        Lock lock(&m_mutex);
        const int index = indexOfId(layer);
        if (index >= 0)
            v.value = m_layers[size_t(index)]->enabled;
    }
    return v;
}

// --- In the project

QJsonObject presetToJson(const Engine::Preset &p)
{
    QJsonArray values;
    for (const Engine::PresetValue &v : p.values) {
        QJsonObject o{{"layer", QString::number(v.layer)}, {"path", v.path}, {"value", v.value}};
        if (v.time >= 0) o["time"] = v.time;
        if (v.delay > 0) o["delay"] = v.delay;
        if (!v.easing.isEmpty()) o["easing"] = v.easing;
        values.append(o);
    }
    QJsonArray animations, interactions;
    for (const Animation &a : p.animations) {
        if (a.tracks.empty()) continue;
        QJsonObject o = layerAnimToJson(a);
        o["layer"] = QString::number(a.tracks.front().layer);
        animations.append(o);
    }
    for (const Interaction &it : p.interactions) interactions.append(it.toJson());
    return QJsonObject{{"id", QString::number(p.id)}, {"name", p.name}, {"fade", p.fade},
                       {"values", values}, {"animations", animations}, {"interactions", interactions}, {"geometry", p.geometry},
                       {"categories", p.categories}, {"views", p.views}, {"timelines", p.timelines}};
}

Engine::Preset presetFromJson(const QJsonObject &o)
{
    Engine::Preset p;
    p.id = o.value("id").toString().toULongLong();
    p.name = o.value("name").toString();
    p.geometry = o.value("geometry").toObject();
    p.categories = o.value("categories").toObject();
    p.views = o.value("views").toObject();
    p.timelines = o.value("timelines").toArray();
    p.fade = std::clamp(o.value("fade").toDouble(1.0), 0.0, 600.0);
    for (const QJsonValue &x : o.value("values").toArray()) {
        const QJsonObject vo = x.toObject();
        Engine::PresetValue v;
        v.layer = vo.value("layer").toString().toULongLong();
        v.path = vo.value("path").toString();
        v.value = vo.value("value");
        v.time = vo.contains("time") ? std::clamp(vo.value("time").toDouble(), 0.0, 600.0) : -1.0;
        v.delay = std::clamp(vo.value("delay").toDouble(0), 0.0, 600.0);
        v.easing = vo.value("easing").toString();
        if (!v.path.isEmpty()) p.values.push_back(v);
    }
    for (const QJsonValue &v : o.value("animations").toArray()) {
        const QJsonObject item = v.toObject();
        const quint64 layer = item.value("layer").toString().toULongLong();
        if (layer && !item.value("param").toString().isEmpty()) p.animations.push_back(layerAnimFromJson(item, layer));
    }
    for (const QJsonValue &v : o.value("interactions").toArray()) {
        const Interaction it = Interaction::fromJson(v.toObject());
        if (!it.param.isEmpty()) p.interactions.push_back(it);
    }
    return p;
}

QJsonArray snapshotTreeToJson(const std::vector<Engine::SnapshotNode> &nodes)
{
    QJsonArray a;
    for (const Engine::SnapshotNode &n : nodes) {
        if (n.snapshot) a.append(QString::number(n.snapshot));
        else if (n.preset) a.append(QStringLiteral("p%1").arg(n.preset)); // a preset in the library's tree
        else
            a.append(QJsonObject{{"group", n.name}, {"id", QString::number(n.group)}, {"open", n.open},
                                 {"children", snapshotTreeToJson(n.children)}});
    }
    return a;
}

std::vector<Engine::SnapshotNode> snapshotTreeFromJson(const QJsonArray &a)
{
    std::vector<Engine::SnapshotNode> out;
    for (const QJsonValue &v : a) {
        Engine::SnapshotNode n;
        if (v.isString()) {
            const QString text = v.toString();
            if (text.startsWith(QLatin1Char('p'))) n.preset = text.mid(1).toULongLong();
            else n.snapshot = text.toULongLong();
            if (!n.snapshot && !n.preset) continue;
        } else {
            const QJsonObject o = v.toObject();
            n.name = o.value("group").toString();
            n.group = o.value("id").toString().toULongLong();
            n.open = o.value("open").toBool(true);
            n.children = snapshotTreeFromJson(o.value("children").toArray());
        }
        out.push_back(n);
    }
    return out;
}
