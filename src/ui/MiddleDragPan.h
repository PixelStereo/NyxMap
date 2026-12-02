#pragma once
// The middle button drags the content of any scrolling area (lists, trees, tables, scroll areas, text), as the hand tool does
// in DaVinci Resolve: the content follows the pointer, in both directions. The views that pan on their own (the preview, the 3D
// view, the mapping view) say so with markOwnsMiddle and are left alone. Installed once on the application.
#include <QObject>
#include <QPointF>
#include <QPointer>

class QAbstractScrollArea;
class QApplication;
class QWidget;

class MiddleDragPan : public QObject
{
public:
    // The filter of the application (made once; a second call does nothing)
    static void install(QApplication *app);
    // This widget uses the middle button itself: it, and what it holds, are not panned from here
    static void markOwnsMiddle(QWidget *widget);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    explicit MiddleDragPan(QObject *parent) : QObject(parent) {}
    void scrollBy(const QPointF &delta);
    void finish();

    QPointer<QAbstractScrollArea> m_area;
    QPointF m_start, m_last;
    double m_remainderX = 0, m_remainderY = 0; // what a step of items did not take of the last move
    bool m_moved = false;                      // past the few pixels of a click: from there the press is a drag
    bool m_refused = false;                    // the press at m_refusedAt was left to a widget that pans by itself
    QPointF m_refusedAt;
};
