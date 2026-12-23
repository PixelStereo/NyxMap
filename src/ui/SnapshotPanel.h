#pragma once
#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QWidget>
#include <functional>
#include <memory>
#include <vector>

#include "Engine.h"
#include "LibraryTree.h"
#include "StoredContent.h"

class QUndoStack;
class QLabel;
class QLineEdit;
class QDoubleSpinBox;
class QTreeWidget;
class QTreeWidgetItem;
class QPushButton;
class QVBoxLayout;

class QTableWidget;
class ValueCells;
struct ValueCell;
// A stored content (a preset, or a snapshot through StoredContent::toPreset) as lists: where a value is named, how it reads, and the
// table of the values that differ between two of them (a dash: not in it). The comparison window and the step inspector show the same
QString contentValueText(const QJsonValue &value);
QString contentValueName(Engine *engine, quint64 layer, const QString &path); // "Layer › Label"
Engine::Preset contentAsPreset(Engine *engine, bool preset, quint64 id, QString *name = nullptr); // empty and nameless if it is gone
// A content against the show as it is now: the values of it that the show has, as stored (`stored`) and as they are now (`live`),
// in the same order, and how many of them differ
void contentAgainstLive(Engine *engine, const Engine::Preset &content, Engine::Preset *stored, Engine::Preset *live);
int contentLiveDifferences(Engine *engine, bool preset, quint64 id);
// Every value of two contents side by side, those of the first in their order and then those only the second holds: the name, how each
// reads (a dash: not in it) and whether they differ
struct ContentRow {
    quint64 layer = 0;
    QString path, name, a, b;
    bool differs = false;
};
std::vector<ContentRow> contentRows(Engine *engine, const Engine::Preset &a, const Engine::Preset &b);
QTableWidget *contentDifferenceTable(Engine *engine, const Engine::Preset &first, const Engine::Preset &second,
                                     const QString &nameFirst, const QString &nameSecond, int *count = nullptr);

// Drag and drop of a snapshot (onto a step of a sequence): its id, as text
inline constexpr const char *kSnapshotMime = "application/x-nyxmap-snapshot";

// One editable (or informative) value stored in a snapshot, found by its path inside the layer's JSON.
struct MemField {
    enum Kind { Info, Bool, Number, Choice, Text };
    Kind kind = Info;
    int row = 0;          // index of the layer in the snapshot (-1: the snapshot's composition; -2 - k: its interaction k)
    QStringList path;     // inside the layer object, e.g. {"enable"} or {"params", "position/x"} (a parameter's address)
    double min = 0, max = 1, step = 0.01, scale = 1; // scale: displayed value = stored × scale (percentages)
    int decimals = 2;
    QString suffix;
    QStringList keys, labels; // Choice: stored key ↔ shown label
    QString label;            // as listed
    QString timeKey;          // a value (or a group of values) that fades: its address, the key of its time (empty otherwise)
};

// Snapshots (as the scenes / cues of MadMapper), at the bottom of the window, in three parts:
//  - the list of the snapshots (number, name, fade): + stores the current state, double-click / Enter / GO recalls
//    (with the snapshot's fade; undoable); a snapshot is dragged from there onto a step of a sequence;
//  - what the selected snapshot holds: its picture, name and fade, then its layers, each unfolding into its values
//    (source, roi, color, mapping, effects); a layer unchecked is left alone by the recall;
//  - the value selected there: its stored value, editable (the snapshot changes, the composition does not), and
//    for a value that fades, how it gets there: CUT (at once), FOLLOW (the snapshot's fade) or seconds of its own.
class SnapshotPanel : public QWidget
{
    Q_OBJECT
public:
    SnapshotPanel(Engine *engine, QUndoStack *undo, QWidget *parent = nullptr);
    QWidget *listPanel() const; // shared library column; inspection stays in this panel
    QWidget *valuesPanel() const; // what the selected snapshot or preset holds, and its status: the window may take it too
    void refresh(); // snapshots changed (project opened…)
    void setMode(int mode); // 0 Snapshots, 1 Presets; the main bottom tab controls which list/inspector is shown
    void recall(int i, double fadeOverride = -1);
    void recall(int i, const StepFade &fade); // as a step times it
    void updateContent(bool preset, quint64 id); // the snapshot or preset takes the show as it is now (undoable)
    QWidget *detailPanel() const { return m_detail; } // how the value chosen gets there, opened under its row when asked for (null when closed)
    void refreshDiffs(); // each row's distance from the show (read twice a second)
    void playContent(bool preset, quint64 id);   // recalled, out of any sequence
    // The value of a line of its timing (its owner, "layer:12", and an address) chosen in the sheet: opened, selected, in view
    void revealValue(const QString &owner, const QString &path);
    void selectContent(bool preset, quint64 id); // the snapshot or preset chosen in the list (from a step that recalls it)
    // The values that differ between the one selected and another snapshot or preset, in a window of their own (none: nothing selected)
    class QDialog *showComparison(bool otherPreset, quint64 otherId);
    int activeSnapshot() const { return m_active; } // last recalled (-1: none)
    void clearActive(); // another project: nothing recalled yet

signals:
    void contentSelected(bool preset, quint64 id); // a snapshot or a preset of the list was chosen
    void valueSelected(); // a value of what it holds was chosen: its editor is the detail pane
    void modeChanged(int mode); // if selection changes from an inspector/preset editor
    void edited();   // snapshots changed: the project is modified
    void recalled(); // the layers changed
    void contentActivated(bool preset, quint64 id); // a row of the list double-clicked: a step with it is asked for

private:
    void setupContentEditing();
    std::vector<StoredContent::Selection> snapshotSelection() const;
    std::vector<StoredContent::PresetSelection> presetSelection() const;
    void copyContents(bool preset, bool cut = false);
    void pasteContents(bool preset);
    void deleteContents(bool preset);
    void duplicateSelected(bool preset);
    void store();
    void updateSnapshot(int i); // stores the current state into it (layers left out stay out, times are kept)
    void updatePreset(int i);   // its values as they are now
    void takeLiveValues(Engine::Preset &p) const;
    void removeSnapshot(int i);
    void showInspector(int i);
    void showDetail(QTreeWidgetItem *it); // the selected value, on the right
    void fillLayer(QTreeWidgetItem *parent, int row, const QJsonObject &layer);
    QTreeWidgetItem *addField(QTreeWidgetItem *parent, const MemField &f, const QJsonValue &value);
    void showTime(QTreeWidgetItem *it, const MemField &f); // its time in the time column
    void showDelay(QTreeWidgetItem *it, const MemField &f); // parameter's delayed start (0 by default)
    void applyField(const MemField &f, const QJsonValue &value, const QString &merge = QString()); // writes it into the selected snapshot
    // The selected snapshot as `m` (undoable); the sheet shows it already, it is not filled again
    void editSnapshot(const Engine::Snapshot &m, const QString &text, const QString &merge = QString());
    // The widgets of the Value column
    ValueCell snapshotCell(QTreeWidgetItem *it);
    ValueCell presetCell(QTreeWidgetItem *it);
    ValueCell fieldCell(const MemField &f, std::function<QJsonValue()> read, std::function<void(const QJsonValue &, bool)> write);
    ValueCell colorCell(std::function<QColor()> read, std::function<void(const QColor &)> write);
    void setSnapshotColor(int row, const QString &path, const QColor &color);
    void setPresetValues(quint64 layer, const std::vector<std::pair<QString, QJsonValue>> &values, const QString &merge);
    void applyTime(int row, const QString &key, double seconds); // < 0: FOLLOW (the snapshot's fade)
    void applyDelay(int row, const QString &key, double seconds); // per-value delay (0: immediately)
    void applyEasingCurve(int row, const QString &paramKey, const QString &curveKey); // easing curve of a parameter
    void setInclusion(int i, quint64 layerId, bool included);
    void setCompositionIncluded(int i, bool included);
    void fillComposition(const QJsonObject &composition);
    void fillInteractions(const QJsonArray &interactions); // their part: each one, its values
    void setInteractionIncluded(int i, quint64 id, bool included);
    void fillFixtures(const QJsonArray &fixtures); // their part: each one, on / off, solo, intensity
    void fillTimelines(const QJsonArray &timelines); // their part: each one, and whether it plays, is paused or stopped
    void setFixtureIncluded(int i, quint64 id, bool included);
    void setTimelineIncluded(int i, quint64 id, bool included);
    void refreshRows(); // value and time texts of the tree, after an edit (no rebuild)
    QJsonValue liveValue(const MemField &f) const; // the value it stores, as it is now (undefined: not a live value)
    int markChanged(); // the stored values no longer at their live value: orange, as in a preset (their number)
    int markPresetChanged(); // a preset's the same
    void applyChangedOnly();
    void focusDetail(); // Return in the sheet: the value chosen takes the focus, in its row
    // The timing panel under a row: asked for from its Time or Delay cell (or Shift+Return), asked again or Esc closes it
    QString detailKey(const QTreeWidgetItem *it) const;
    void openDetail(QTreeWidgetItem *it);
    void toggleDetail(QTreeWidgetItem *it);
    void closeDetail();
    void focusPanel();
    void watchTimingCell(QWidget *cell);
    bool eventFilter(QObject *watched, QEvent *event) override;
    void refreshStatus();
    void updatePresetSelected();
    void updateWithLive(); // the selected values take their live value
    int selected() const;
    int indexOf(QTreeWidgetItem *it) const;  // the snapshot a row shows (-1: a group, none)
    QTreeWidgetItem *itemOf(int i) const;     // the row of a snapshot
    // Presets
    QWidget *buildPresetView();
    void connectPresets();
    void refreshPresets();
    void refreshUses(); // the ×N of the rows
    void showPreset();
    void selectPreset(quint64 id);
    int selectedPreset() const;
    void removePreset(int i);
    void convertToPreset(int snapshotIndex, const std::vector<StoredContent::Selection> &items); // values taken out of a snapshot
    void recallPreset(int i);
    void clearDetail();                              // the editor opened under a value closed
    void beginDetail();                              // a new editor, to fill m_detailLayout
    void attachDetail(QTreeWidget *tree, QTreeWidgetItem *it); // and opened under the row `it`
    void showPresetDetail(QTreeWidgetItem *it);      // a preset's value on the right: its value, delay, transition, easing
    void editPresetValue(quint64 layer, const QString &path, const QString &text, const QString &merge,
                         const std::function<void(Engine::PresetValue &)> &fn);
    QPair<quint64, QString> m_presetCurrent{0, QString()}; // the preset value shown on the right, kept across rebuilds

    Engine *m_engine;
    QUndoStack *m_undo;
    LibraryList *m_list;
    std::shared_ptr<LibraryGroups> m_groups, m_presetGroups;
    bool m_wasRunning = false, m_presetWasRunning = false;
    QTreeWidget *m_layers;
    QPushButton *m_go, *m_update, *m_delete, *m_store, *m_newGroup;
    QList<QPushButton *> m_snapshotButtons, m_presetButtons; // shown by the kind of the row selected
    void updateButtons();                                    // ... after the selection changed
    void installRowButtons(); // PLAY and Update, painted in each row of the list
    class QStackedWidget *m_modeListStack = nullptr; // snap/preset lists share the same left slot
    class QStackedWidget *m_middle;                  // the snapshot's contents, or the preset's
    LibraryList *m_presets;
    QTreeWidget *m_presetValues;
    ValueCells *m_layerCells = nullptr, *m_presetCells = nullptr;
    QPushButton *m_presetEdit, *m_presetNew, *m_presetGo, *m_presetUpdate, *m_presetDelete;
    QWidget *m_inspector;
    QPointer<QWidget> m_detail;
    QString m_detailFor; // the row whose panel was asked for (detailKey); empty: none
    QPoint m_timingPress;
    bool m_timingPressed = false, m_timingDouble = false;
    QWidget *m_valuesPanel = nullptr, *m_statusBar = nullptr; // the sheet and, above it, its status
    class QLabel *m_statusLabel = nullptr, *m_usageLabel = nullptr;
    QPushButton *m_updateAll = nullptr, *m_updateSelected = nullptr, *m_changedOnly = nullptr, *m_compare = nullptr;
    class QLineEdit *m_valuesFilter = nullptr;
    int m_changedCount = 0;  // the values that are not the show's, as the last look found them
    QString m_driftReason;   // a snapshot that matches in all its values but not in all (a layer more…)
    QVBoxLayout *m_detailLayout = nullptr;
    std::vector<MemField> m_fields;
    QSet<QString> m_expanded; // unfolded nodes (layer id / section), kept across refreshes
    QSet<quint64> m_openedOnce; // the snapshots whose layers were opened for a first look
    QString m_selectedKey;    // value selected in the tree, kept across refreshes
    int m_active = -1;        // last recalled: its row
    quint64 m_activeId = 0;   // and its id, which the row follows (0: none)
    bool m_filling = false, m_applying = false;
};
