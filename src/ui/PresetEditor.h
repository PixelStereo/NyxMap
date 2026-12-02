#pragma once
#include "../engine/Engine.h"
// Presets in the interface: which one is selected, the Edit mode, and the parameters' widgets that can go in one.
//
// The inspector's widgets of a value register here (AnimateMenu::attach does it). In Edit mode (⌘P / Ctrl+P), each one in
// the selected preset is underlined: green, or orange once its value is no longer the preset's; each one that could go in
// it and is not, red; the window gets a red frame and a badge. A click on its name (or an Alt-click on its field) puts it
// in the preset or takes it out. Out of Edit mode the lines go. A right-click on it
// offers Add to New Preset / Add to Selected Preset. Every change is one undo step.

#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <vector>

class Engine;
class QMenu;
class QUndoStack;
class QWidget;

class PresetEditor : public QObject
{
    Q_OBJECT
public:
    PresetEditor(Engine *engine, QUndoStack *undo, QObject *parent = nullptr);
    ~PresetEditor() override;
    static PresetEditor *instance(); // the application's (null in the tests)

    bool editing() const { return m_editing; }
    void setEditing(bool on);
    quint64 selected() const { return m_selected; } // the selected preset's id (0: none)
    void select(quint64 preset);

    // `w` (and what is in it) shows the values at `paths` of `layer` (0: the composition); those that are not stored
    // values are ignored
    void track(QWidget *w, quint64 layer, const QStringList &paths);
    // The preset actions for those values, at the end of a right-click menu
    void fillMenu(QMenu *menu, quint64 layer, const QStringList &paths);
    void selectSnapshot(quint64 id) { m_selectedSnapshot = id; }
    void updateSnapshot(quint64 snapshot, quint64 layer, const QStringList &paths);
    // Every stored value of `layer`, by category, in an "Add to Preset" sub-menu (the selected preset, else a new
    // one): whatever the inspector shows or not, any value can go in a preset
    void fillLayerMenu(QMenu *menu, quint64 layer);
    // The stored values of `layer` grouped by category ("Source", "Spatial"…), in the layer's order (tests)
    static std::vector<std::pair<QString, QStringList>> layerValues(Engine *engine, quint64 layer);
    void fillCategoryMenu(QMenu *menu, quint64 layer, const QString &category);
    // Everything that can go in the selected preset, whether the inspector shows it or not: the composition, each layer, the
    // interactions (a value already in it is ticked)
    void fillAddElements(QMenu *menu);
    void fillInteractionMenu(QMenu *menu, quint64 interaction);
    void addInteraction(quint64 id, bool newPreset);
    void addTimeline(quint64 id, bool newPreset); // the timeline, its definition and transport, goes in the preset
    void capturePresetDrivers(Engine::Preset &preset, quint64 layer, const QStringList &paths) const;
    void addToNew(quint64 layer, const QStringList &paths);
    void addToSelected(quint64 layer, const QStringList &paths);
    void addToPreset(quint64 preset, quint64 layer, const QStringList &paths, bool updateOnly = false);
    void removeFromSelected(quint64 layer, const QStringList &paths);
    void removeFromPreset(quint64 preset, quint64 layer, const QStringList &paths);
    bool inSelected(quint64 layer, const QStringList &paths) const; // one of them at least
    // How a tracked widget is marked now: 0 none, 1 in the selected preset, 2 in it with another value, 3 could go in it
    // (Edit mode, red), -1 not tracked (tests)
    int mark(const QWidget *w);

signals:
    void editingChanged(bool on);
    void selectedChanged(quint64 preset);

protected:
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    struct Tracked {
        QPointer<QWidget> widget;
        quint64 layer = 0;
        QStringList paths;
        bool name = false; // a label or a switch: its name, the one marked
        int state = 0;     // 0 not marked, 1 in the selected preset, 2 in it with another value now, 3 could go in it (Edit mode)
        bool driven = false; // an enabled animation track or interaction targets one of these values
    };
    void captureCategory(Engine::Preset &preset, quint64 layer, const QString &path) const;
    QStringList stored(quint64 layer, const QStringList &paths) const;
    void toggle(const Tracked &t);
    void updateMarks();
    const Tracked *trackedFor(QObject *o) const;

    Engine *m_engine;
    QUndoStack *m_undo;
    bool m_editing = false;
    quint64 m_selectedSnapshot = 0;
    quint64 m_selected = 0;
    QString m_editingName; // the selected preset's, on the Edit mode badge
    std::vector<Tracked> m_tracked;
    QTimer m_timer;
    QObject *m_swallow = nullptr; // a press taken: its release and double-click go too
    class Overlay;
    QPointer<QWidget> m_overlay; // over the window: the lines, drawn where the widgets are seen
    friend class Overlay;
};
