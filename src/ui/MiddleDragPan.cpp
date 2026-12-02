#include "MiddleDragPan.h"

#include <QAbstractItemView>
#include <QAbstractScrollArea>
#include <QAbstractSlider>
#include <QApplication>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QScrollBar>
#include <cmath>

namespace {
constexpr const char *kOwnsMiddle = "nyxmapOwnsMiddleButton";
constexpr int kClickSlop = 4; // px: less than this is a click of the middle button, not a drag

bool hasRange(const QScrollBar *bar) { return bar && bar->isVisibleTo(bar->parentWidget()) && bar->maximum() > bar->minimum(); }

// The innermost scrolling area under the pointer that has something to scroll; none where a widget pans by itself (`owned`)
QAbstractScrollArea *areaUnder(QWidget *from, bool *owned)
{
    for (QWidget *w = from; w; w = w->parentWidget()) {
        if (w->property(kOwnsMiddle).toBool() || qobject_cast<QAbstractSlider *>(w)) {
            *owned = true;
            return nullptr;
        }
        if (auto *area = qobject_cast<QAbstractScrollArea *>(w))
            if (hasRange(area->horizontalScrollBar()) || hasRange(area->verticalScrollBar())) return area;
    }
    return nullptr;
}

// A bar's value moved by `pixels` of the content: a list that scrolls by item moves in items (its row's height is a step)
void moveBar(QScrollBar *bar, double pixels, double unit, double *remainder)
{
    if (!hasRange(bar) || pixels == 0) return;
    *remainder += pixels;
    const double steps = std::trunc(*remainder / unit);
    if (steps == 0) return;
    *remainder -= steps * unit;
    bar->setValue(bar->value() - int(steps)); // the content goes with the pointer: the bar goes the other way
}
} // namespace

void MiddleDragPan::install(QApplication *app)
{
    static bool done = false;
    if (done || !app) return;
    done = true;
    app->installEventFilter(new MiddleDragPan(app));
}

void MiddleDragPan::markOwnsMiddle(QWidget *widget)
{
    if (widget) widget->setProperty(kOwnsMiddle, true);
}

bool MiddleDragPan::eventFilter(QObject *watched, QEvent *event)
{
    switch (event->type()) {
    case QEvent::MouseButtonPress: {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() != Qt::MiddleButton || m_area) return false;
        // A press a widget left alone goes on to its parents: they must not take it up
        if (m_refused && mouse->globalPosition() == m_refusedAt) return false;
        auto *widget = qobject_cast<QWidget *>(watched);
        if (!widget) return false;
        bool owned = false;
        m_area = areaUnder(widget, &owned);
        m_refused = owned;
        m_refusedAt = mouse->globalPosition();
        if (!m_area) return false;
        m_start = m_last = mouse->globalPosition();
        m_remainderX = m_remainderY = 0;
        m_moved = false;
        return false; // the press goes on: a click of the middle button is still a click
    }
    case QEvent::MouseMove: {
        if (!m_area) return false;
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (!(mouse->buttons() & Qt::MiddleButton)) { // released where we did not see it (a dialog, another window)
            finish();
            return false;
        }
        const QPointF now = mouse->globalPosition();
        if (!m_moved) {
            if ((now - m_start).manhattanLength() < kClickSlop) return false;
            m_moved = true;
            QGuiApplication::setOverrideCursor(Qt::ClosedHandCursor);
        }
        scrollBy(now - m_last);
        m_last = now;
        return true;
    }
    case QEvent::MouseButtonRelease: {
        if (static_cast<QMouseEvent *>(event)->button() == Qt::MiddleButton) m_refused = false;
        if (!m_area || static_cast<QMouseEvent *>(event)->button() != Qt::MiddleButton) return false;
        const bool wasDrag = m_moved;
        finish();
        return wasDrag; // a drag is not a click: what was under the pointer is not clicked
    }
    default:
        return false;
    }
}

void MiddleDragPan::scrollBy(const QPointF &delta)
{
    if (!m_area) return;
    double unitX = 1, unitY = 1;
    if (auto *view = qobject_cast<QAbstractItemView *>(m_area.data())) { // by item: one item's extent is a step
        if (view->verticalScrollMode() == QAbstractItemView::ScrollPerItem) unitY = std::max(1, view->sizeHintForRow(0));
        if (view->horizontalScrollMode() == QAbstractItemView::ScrollPerItem) unitX = std::max(1, view->sizeHintForColumn(0));
    }
    moveBar(m_area->horizontalScrollBar(), delta.x(), unitX, &m_remainderX);
    moveBar(m_area->verticalScrollBar(), delta.y(), unitY, &m_remainderY);
}

void MiddleDragPan::finish()
{
    if (m_moved) QGuiApplication::restoreOverrideCursor();
    m_area = nullptr;
    m_moved = false;
}
