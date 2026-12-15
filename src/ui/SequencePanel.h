#pragma once
#include "Engine.h"
#include <QPersistentModelIndex>
#include <QHBoxLayout>
#include <QWidget>
#include "PxsWidgets.h"

class Engine;
class QComboBox;
class QLabel;
class QPushButton;
class QTableWidget;
class QPlainTextEdit;
class QCheckBox;
class QToolButton;
class QTimer;
class QMenu;
class LibraryRail;

// Where the snapshot recalled last is in its fade: a thin bar filling over its time (green while it runs), with the
// snapshot's name and the seconds as tooltip. Follows the engine by itself.
class RecallProgressBar : public QWidget
{
    Q_OBJECT
public:
    explicit RecallProgressBar(Engine *engine, QWidget *parent = nullptr);
    QSize sizeHint() const override { return QSize(100, 5); }
    QSize minimumSizeHint() const override { return QSize(10, 5); }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    void poll();
    Engine *m_engine;
    double m_fraction = 1;
    bool m_running = false;
};

// SequenceWindow: the panel of a sequence's steps, to edit everything: the sequences (new, duplicate, delete, rename,
// loop), their steps and groups of steps (+, delete, move, dragged in and out, a snapshot or a timeline dragged onto a
// step, a timeline step's action, its description), and to play any step. The step played and the one GO plays each have a thin frame.
class SequenceWindow : public QWidget
{
    Q_OBJECT
public:
    QString proposedTimecode(int row) const; // what an empty Timecode cell offers when edited
    void toggleNext(int row); // GO, or AUTO
    void editDescription(int row); // typed over the second line of a step's target
    // A list row is a step, a step of an open group (action >= 0), or the row of a group played one GO at a time
    // (action == kHeaderRow, step: its first step)
    static constexpr int kHeaderRow = -2;
    int stepOfRow(int row) const { return row >= 0 && row < int(m_rows.size()) ? m_rows[size_t(row)].step : -1; }
    int actionOfRow(int row) const { return row >= 0 && row < int(m_rows.size()) ? m_rows[size_t(row)].action : -1; }
    int rowOf(int step, int action = -1) const;
    void toggleFold(int step); // a group's steps shown or not
    void toggleFolder(int row);
    void setGroupOneGoEach(int step);      // a group whose steps start together: played one GO at a time
    void setGroupTogether(int headerRow);  // and back
    void groupStepsOneGoEach();            // the steps selected, or a new one, as such a group
    // The rows taken to a place: before the step `top` (action < 0), or before the step `action` of the group `top`.
    // A step dragged, or moved by ▲ ▼, gets in and out of the groups this way
    // `folder`: the group played one GO at a time they go into, when action < 0
    void moveRowsTo(QList<int> rows, int top, int action, quint64 folder = 0);
    void dropPlace(int y, int *top, int *action, quint64 *folder = nullptr) const; // where a row dropped at y in the list goes
    void openTimeEditor(int row, bool post = false); // the step's pre-wait and post-wait, in a small window on its Time cell
    explicit SequenceWindow(Engine *engine, QWidget *parent = nullptr, class QUndoStack *undo = nullptr);
    // The step the list is on when it recalls a snapshot or a preset: what the timing inspector shows and edits
    struct CurrentStep {
        bool valid = false;
        int row = -1;
        int sequence = -1;
        QString number;   // "4", "2.2"
        quint64 snapshot = 0, preset = 0;
        quint64 prevSnapshot = 0, prevPreset = 0; // what the step before it recalls (none: the first one)
        StepFade fade;
    };
    CurrentStep currentStep() const;
    void setCurrentStepFade(const StepFade &fade); // one undo step
    // The step the list is on shares its snapshot or preset with other steps: it gets a copy of its own, recalled by it alone (one
    // undo step: the copy in the library, then the step). The other steps keep the original
    bool makeLocalCopy();
    // Every selected step that recalls a snapshot or a preset (the list's selection), and a change made to each one's timing
    // in one undo step
    std::vector<CurrentStep> selectedFadeSteps() const;
    QUndoStack *undoStack() const { return m_undo; }
    LibraryRail *rail() const { return m_rail; } // the library on the left of the steps
    void setProfiles(const std::vector<Sequencer::TimingProfile> &after, const QString &text); // the timing profiles: one undo step
    void changeSelectedFades(const std::function<void(StepFade &, const CurrentStep &)> &change);
    bool showStep(int sequence, int step, int action = -1); // that step of that sequence, selected in the list
    void refresh();
    void setModified(bool on); // something changed since the current step was played
    void fillStepMenu(QMenu *menu, int row); // row -1: append a new step with the chosen target

signals:
    void currentStepChanged();    // the list's current step moved (a click, a key, showStep)
    void stepsRefreshed();        // the list was filled again: a step may have changed
    void goRequested();           // GO: the next step
    void backRequested();         // GO BACK
    void goToRequested(int step); // play that step of the current sequence
    void stopRequested();         // the pre-waits and follows still to come
    void stopAllRequested();      // those of every sequence, the ones playing in the background too
    void edited();                // the sequences changed: the project is modified

protected:
    bool eventFilter(QObject *o, QEvent *e) override; // disclosure clicks and drops onto the steps
    void resizeEvent(QResizeEvent *e) override;     // the library on the left goes where the steps need the room

private:
    QPoint m_clickPos; // where the last click on the steps was (the viewport's own coordinates), for what a double-click asks of the side or line
    LibraryRail *m_rail = nullptr;
    class QVBoxLayout *m_stepsColumn = nullptr;
    void addFromRail(int kind, quint64 id);
    void giveProfile(const QList<int> &rows, quint64 profile);
    void addStep(int at, quint64 snapshot, quint64 timeline = 0, quint64 preset = 0, quint64 sequence = 0, quint64 folder = 0);
    void setStepSnapshot(int row, quint64 snapshot);
    void setStepTimeline(int row, quint64 timeline); // Play, unless it was already a timeline step
    void setStepLibraryTarget(int row, quint64 preset, quint64 sequence);
    void fillActionMenu(QMenu *menu, int row);
    void simplifyStep(int row);
    void removeSteps();
    void applySequence(int index, const Sequencer::Sequence &sequence,
                       const QString &text = QStringLiteral("Edit Sequence"));
    QList<int> selectedSteps() const;
    void copySteps(bool cut = false);
    void pasteSteps();
    void duplicateSteps();
    void relayoutToolbar();
    QHBoxLayout *toolsLayout() const; // the flags, the clock when it fits, Edit mode
    void showEvent(QShowEvent *e) override;
    QWidget *m_clockBar = nullptr; // the show's clock: source, tempo, tap, beat
    QHBoxLayout *m_toolbar = nullptr, *m_clockRow = nullptr, *m_editRow = nullptr;
    int m_toolbarState = -1; // 0: the clock beside the flags, 1: under them, 2: under them and Edit mode on a line of its own
    Sequencer::Step *stepAt(Sequencer::Sequence &s, int row) const;
    Sequencer::Step *targetAt(Sequencer::Sequence &s, int row) const;
    void insertStep(int row, bool before, quint64 snapshot = 0);
    void newSnapshotStep(int row); // a snapshot of the show now, and a step recalling it after the row (or at the end)
    void groupSteps();
    void groupRange(QList<int> steps, bool leaveFolder = false);
    void ungroupStep();
    class QUndoStack *m_undo = nullptr;
    QCheckBox *m_editMode = nullptr;
    void moveStep(int delta);
    Engine *m_engine;
    QComboBox *m_sequences;
    quint64 m_shownSequence = 0; // the one whose steps are shown
    struct StepRow { int step, action; }; // action < 0: the step itself
    std::vector<StepRow> m_rows;
    std::vector<quint64> m_folders; // each step's
    class QFrame *m_dropLine = nullptr; // where a dragged row would go
    int m_followed = -1;         // the step the list last scrolled to, playing
    QCheckBox *m_loop, *m_beats;
    QCheckBox *m_tracking; // a jump plays first what the steps before it leave
    QToolButton *m_clock;  // the clock its steps' timecodes are on
    NumberBox *m_bpm;
    QPushButton *m_tap, *m_clockRun;
    QLabel *m_beatLabel;
    QTableWidget *m_steps;
    QPersistentModelIndex m_disclosurePress;
    QLabel *m_status; // the step played, and whether something changed since
    bool m_modified = false;
    QPushButton *m_add, *m_dup, *m_del, *m_stop, *m_stopAll, *m_go, *m_back;
    bool m_filling = false;
    std::vector<Sequencer::Run> m_runs; // the steps on their way, drawn in their time columns
    int m_position = -1, m_upcoming = -1; // the step played (green frame) and the one GO plays (red frame)
    void pollRuns();
    void pollClock();
    void refreshTransport();
    friend class StepDelegate;
};
