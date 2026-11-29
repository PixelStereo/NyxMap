#pragma once

#include <QPointer>
#include <QWidget>
#include <functional>
#include <vector>

class Engine;
class QLabel;

class TimecodePanel : public QWidget
{
    Q_OBJECT
public:
    explicit TimecodePanel(Engine *engine, QWidget *parent = nullptr);

signals:
    void projectEdited();

private:
    void rebuildTimecodePatch();
    QString timecodePatchKey() const;
    void refreshTimecodeStatus();

    Engine *m_engine;
    QString m_tcPatchKey;
    std::vector<std::pair<QPointer<QLabel>, std::function<QString()>>> m_tcStatus;
};
