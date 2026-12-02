#pragma once
// The rail on the left of the sequence list: the show's library to hand — snapshots, presets, timelines and timing profiles —
// each with where it is used (×N: the steps that use it, more than one in teal). A row is dragged onto a step (it takes it), or
// double-clicked to add a step with it; a click shows it in the timing inspector. Read from the engine: nothing is kept here.
#include "Engine.h"
#include <QWidget>

class QLabel;
class QMenu;
class QLineEdit;
class QListWidget;
class QPushButton;
class QButtonGroup;

inline constexpr const char *kPresetMime = "application/x-nyxmap-preset";
inline constexpr const char *kProfileMime = "application/x-nyxmap-timing-profile";

class LibraryRail : public QWidget
{
    Q_OBJECT
public:
    enum Kind { Snapshots, Presets, Timelines, Profiles };
    explicit LibraryRail(Engine *engine, QWidget *parent = nullptr);
    Kind kind() const;
    static constexpr int kWidth = 264;
    QSize sizeHint() const override { return QSize(kWidth, 300); }
    QSize minimumSizeHint() const override { return QSize(0, 0); } // the sequence window hides it when it cannot have its room
    void setKind(Kind kind);
    void fillMenu(QMenu *menu, Kind itemKind, quint64 id); // right-click on a row: what it is (a snapshot, a preset…) and its id
    // How many steps (of every sequence, a group's too) use it; a profile: the steps that time with it
    static int usesOf(const Engine *engine, Kind kind, quint64 id);

public slots:
    void refresh();

signals:
    void contentPicked(bool preset, quint64 id); // a snapshot or a preset was clicked
    void profilePicked(quint64 id);
    void timelinePicked(quint64 id);
    void addStepRequested(int kind, quint64 id); // a row double-clicked: a step with it, after the current one
    void updateRequested(bool preset, quint64 id); // right-click, Update: the snapshot or preset takes the show as it is now
    void newSnapshotRequested();                 // "New snapshot step": the show as it is, and a step recalling it
    void newProfileRequested();

private:
    void picked();
    Engine *m_engine;
    QButtonGroup *m_tabs;
    QLineEdit *m_search;
    QListWidget *m_list;
    QPushButton *m_add;
    QLabel *m_hint;
    bool m_filling = false;
};
