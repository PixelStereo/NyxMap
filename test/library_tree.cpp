#include "Commands.h"
#include "Engine.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QUndoStack>
#include <cstdio>

// One tree for the snapshots and the presets: groups that hold both, each kind numbered apart, the lists' views, the
// project file (and the older one of two trees), the undo of a deletion
using Node = Engine::SnapshotNode;

static Node snap(quint64 id) { Node n; n.snapshot = id; return n; }
static Node pre(quint64 id) { Node n; n.preset = id; return n; }
static Node grp(quint64 id, const QString &name, std::vector<Node> children) { Node n; n.group = id; n.name = name; n.children = std::move(children); return n; }

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    Engine e;
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL library_tree: %s\n", why); } };
    Engine::Snapshot s;
    s.fade = 0;
    quint64 sid[3];
    for (int i = 0; i < 3; ++i) {
        s.name = QStringLiteral("S%1").arg(i + 1);
        sid[i] = e.snapshot(e.addSnapshot(s, i)).id;
    }
    quint64 pid[3];
    for (int i = 0; i < 3; ++i) {
        Engine::Preset p;
        p.name = QStringLiteral("P%1").arg(i + 1);
        pid[i] = e.preset(e.addPreset(p, i)).id;
    }
    check(sid[0] == pid[0] || sid[0] != 0, "ids exist");

    // Both kinds are in the tree, and the ids of one kind are not the other's
    auto count = [&](const std::vector<Node> &t, bool presets) {
        int n = 0;
        std::function<void(const std::vector<Node> &)> walk = [&](const std::vector<Node> &nodes) {
            for (const Node &x : nodes) {
                if (x.snapshot && !presets) ++n;
                else if (x.preset && presets) ++n;
                else if (!x.snapshot && !x.preset) walk(x.children);
            }
        };
        walk(t);
        return n;
    };
    check(count(e.libraryTree(), false) == 3 && count(e.libraryTree(), true) == 3, "every snapshot and every preset is in the tree, once");

    // A group that holds both; each kind numbered among its own
    e.setLibraryTree({grp(0, "Act 1", {pre(pid[2]), snap(sid[2])}), snap(sid[0]), pre(pid[0]), snap(sid[1]), pre(pid[1])});
    check(e.snapshot(0).id == sid[2] && e.snapshot(1).id == sid[0] && e.snapshot(2).id == sid[1], "the snapshots are numbered in the tree's order, among themselves");
    check(e.preset(0).id == pid[2] && e.preset(1).id == pid[0] && e.preset(2).id == pid[1], "the presets too");
    const auto tree = e.libraryTree();
    check(tree.size() == 5 && tree[0].group != 0 && tree[0].children.size() == 2 && tree[0].children[0].preset == pid[2] && tree[0].children[1].snapshot == sid[2],
          "a group holds a preset and a snapshot, in order");
    const quint64 act = tree[0].group;

    // The views of one kind: the groups kept, the other kind left out
    const auto snapshots = e.snapshotTree(), presets = e.presetTree();
    check(snapshots.size() == 3 && snapshots[0].group == act && snapshots[0].children.size() == 1 && snapshots[0].children[0].snapshot == sid[2],
          "the snapshots' view: the group and its snapshot");
    check(presets.size() == 3 && presets[0].group == act && presets[0].children.size() == 1 && presets[0].children[0].snapshot == pid[2],
          "the presets' view: the group and its preset (a node's `snapshot` holds the member there)");

    // Rearranging one kind leaves the other where it is
    e.setSnapshotTree({snapshots[0], snap(sid[1]), snap(sid[0])});
    check(e.snapshot(1).id == sid[1] && e.snapshot(2).id == sid[0], "the snapshots rearranged");
    check(e.preset(0).id == pid[2] && e.preset(1).id == pid[0] && e.preset(2).id == pid[1], "the presets stayed in their order");
    const auto kept = e.libraryTree();
    check(!kept.empty() && kept[0].group == act && kept[0].children.size() == 2 && kept[0].children[0].snapshot == sid[2] &&
              kept[0].children[1].preset == pid[2],
          "and in their group");
    // A group dragged out of the snapshots' list takes its presets to the root
    e.setSnapshotTree({snap(sid[2]), snap(sid[1]), snap(sid[0])});
    check(e.libraryTree().size() == 6 && e.libraryTree().back().preset != 0, "a group gone: its presets go to the root");
    e.setLibraryTree(tree);

    // Taking a snapshot out leaves the presets where they are
    e.removeSnapshot(e.indexOfSnapshot(sid[1]));
    check(e.snapshotCount() == 2 && count(e.libraryTree(), true) == 3, "a snapshot removed: the presets stay");

    // The project file
    QTemporaryDir dir;
    const QString path = dir.filePath("library.nyxmap");
    QString err;
    const auto saved = e.libraryTree();
    check(e.saveProject(path, {}, &err), "saved");
    e.newProject();
    check(e.libraryTree().empty(), "a new project: an empty tree");
    check(e.loadProject(path, nullptr, &err), "loaded");
    check(e.libraryTree() == saved, "the tree comes back as it was");

    // The older project: two trees
    {
        QFile f(path);
        check(f.open(QIODevice::ReadOnly), "open the project");
        QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        root.remove("library_tree");
        QJsonArray st, pt;
        for (int i = 0; i < e.snapshotCount(); ++i) st.append(QString::number(e.snapshot(i).id));
        for (int i = e.presetCount() - 1; i >= 0; --i) pt.append(QString::number(e.preset(i).id)); // reversed
        root["snapshot_tree"] = st;
        root["preset_tree"] = pt;
        QFile out(path);
        check(out.open(QIODevice::WriteOnly | QIODevice::Truncate), "rewrite the project");
        out.write(QJsonDocument(root).toJson());
        out.close();
        const quint64 first = e.preset(0).id;
        check(e.loadProject(path, nullptr, &err), "an older project loads");
        check(e.snapshotCount() == 2 && e.presetCount() == 3 && e.preset(2).id == first, "its snapshots, and its presets in its preset tree's order");
        check(count(e.libraryTree(), false) == 2 && count(e.libraryTree(), true) == 3, "both kinds in the one tree");
    }

    // The undo of a preset taken out: back where it was
    {
        e.setLibraryTree({pre(e.preset(0).id), grp(0, "G", {pre(e.preset(1).id), snap(e.snapshot(0).id)}), pre(e.preset(2).id), snap(e.snapshot(1).id)});
        const auto before = e.libraryTree();
        const quint64 gone = before[1].children[0].preset;
        QUndoStack undo;
        cmd::editPresets(&undo, &e, QStringLiteral("Delete"), [&](std::vector<Engine::Preset> &all) {
            all.erase(std::remove_if(all.begin(), all.end(), [&](const Engine::Preset &p) { return p.id == gone; }), all.end());
        });
        check(e.presetCount() == 2 && count(e.libraryTree(), true) == 2, "deleted");
        undo.undo();
        check(e.presetCount() == 3 && e.libraryTree() == before, "the undo puts the preset back in its group, at its place");
        undo.redo();
        check(e.presetCount() == 2, "redo deletes it again");
    }
    if (!failures) std::printf("library_tree: ok\n");
    return failures ? 1 : 0;
}
