#pragma once
// Track Matte of a layer or a group (Layer.h, LayerMatte), in the Composite tab of the inspector: another layer's
// picture sets where this one shows. Its layer (none, or any other layer that is not a viewport), its channel
// (luminance or alpha), invert, and the space it is taken in (this layer's own picture, or the composition).
// Each change is one undo step; a matte the engine refuses (a feedback) is shown and nothing is done.

#include <QWidget>

class Engine;
class QUndoStack;
class QComboBox;
class SegmentedControl;
class QPushButton;
class QLabel;
struct LayerMatte;

class MattePanel : public QWidget
{
    Q_OBJECT
public:
    MattePanel(Engine *engine, QUndoStack *undo, quint64 layer, bool locked, QWidget *parent = nullptr);
    void refresh(); // undone, recalled or changed elsewhere: the fields follow

signals:
    void edited(); // the matte changed (the preview redraws, the strip above the tabs follows)

private:
    void set(const LayerMatte &m);
    LayerMatte current() const;

    Engine *m_engine;
    QUndoStack *m_undo;
    quint64 m_layer;
    bool m_locked;
    QComboBox *m_matteLayer = nullptr;
    SegmentedControl *m_channel = nullptr, *m_space = nullptr;
    QPushButton *m_invert = nullptr;
    QLabel *m_note = nullptr;
};
