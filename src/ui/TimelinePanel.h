#pragma once
#include "AnimEditor.h"
#include "LibraryTree.h"

#include <memory>
#include <QWidget>

class QPushButton;
class QStackedWidget;
class TimelineActivity;
class QUndoStack;
class QMenu;

// A timeline dragged from the list of the timelines carries its id (onto a step of a sequence)
inline constexpr const char *kTimelineMime = "application/x-nyxmap-timeline";

// The list of the timelines, in their groups; a timeline dragged from it carries its id
class TimelineList : public LibraryList
{
public:
    enum Roles { TimelineRole = Qt::UserRole, GroupRole = Qt::UserRole + 1 };
    TimelineList();
};

// A timeline of the show (Engine::animation), edited: its tracks each drive a number of a layer (or of the
// composition), chosen in the track's settings; tracks are added for the layer selected in the layer list
class TimelineEditor : public AnimEditor
{
    Q_OBJECT
public:
    TimelineEditor(Engine *engine, QUndoStack *undo, QWidget *parent = nullptr);
    void setTimeline(quint64 id); // the one shown (0: none)
    quint64 timeline() const { return m_id; }
    void setCurrentLayer(quint64 id) { m_currentLayer = id; } // the layer a new track drives
    void deleteTrack(int index);

protected:
    bool fetch(Animation *a) const override;
    bool fetchPlayback(Engine::AnimationPlayback *a) const override;
    void store(const Animation &before, const Animation &after, const QString &text, const QString &mergeKey) override;
    void control(AnimAction action, double time) override;
    TrackRow *makeRow(int index) override;
    std::vector<std::pair<quint64, QString>> targetHolders() const override;
    void showEvent(QShowEvent *e) override;

private:
    friend class TimelineTrackRow;
    QByteArray targetsKey() const;
    void rebuildTargets();
    QByteArray m_targetsKey; // what its rows were last made from
    bool m_targetsStale = false;
    quint64 m_id = 0, m_currentLayer = 0;
    QPushButton *m_addTrack;
};

// The timelines of the show, in a floating window that stays in front: the list (new, duplicate, delete, rename;
// a timeline dragged onto a step of a sequence), and the one selected in a TimelineEditor.
class TimelineWindow : public QWidget
{
    Q_OBJECT
public:
    explicit TimelineWindow(Engine *engine, QUndoStack *undo, QWidget *parent = nullptr);
    QWidget *listPanel() const { return m_listPanel; }
    TimelineEditor *editor() const { return m_editor; }
    QWidget *workspace() const; // the one selected, or all of them folded on a line each
    void selectTimeline(quint64 id);
    static void fillValueMenu(QMenu *menu, Engine *engine, QUndoStack *undo, quint64 layer,
                              const QStringList &paths, QWidget *anchor);
    static void fillParameterMenu(QMenu *menu, Engine *engine, QUndoStack *undo, quint64 layer,
                                  const QStringList &paths, QWidget *anchor);
    void setCurrentLayer(quint64 id) { m_editor->setCurrentLayer(id); } // the layer a new track drives

signals:
    void edited(); // the timelines changed: the project is modified
    void showRequested();

private:
    void refreshList();
    void showCurrent();
    void pollList(); // the ones playing
    Engine *m_engine;
    QUndoStack *m_undo = nullptr;
    QWidget *m_listPanel;
    TimelineList *m_list;
    QPushButton *m_add, *m_dup, *m_del, *m_group, *m_go, *m_overview;
    std::unique_ptr<LibraryGroups> m_groups;
    TimelineEditor *m_editor;
    QStackedWidget *m_workspace;
    TimelineActivity *m_activity;
    TimelineActivity *m_foldedActivity = nullptr;
    QWidget *m_foldedPage = nullptr;
    quint64 m_current = 0;
    bool m_filling = false, m_renaming = false;
};
