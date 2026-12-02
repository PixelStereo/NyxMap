#include "MiddleDragPan.h"
#include <QAbstractItemView>
#include <QApplication>
#include <QLabel>
#include <QMouseEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <cstdio>

// The middle button drags the content of a scrolling area, as the hand tool of DaVinci Resolve: the content follows the pointer;
// a list that scrolls by item moves by items; a widget that pans by itself is left alone; a click stays a click
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    MiddleDragPan::install(&app);
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL middle_pan_ui: %s\n", why); } };
    // The pointer is where it is on the screen: its place in the widget follows the widget, which moves as it scrolls
    auto send = [&](QWidget *target, QEvent::Type type, const QPoint &global, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent e(type, QPointF(target->mapFromGlobal(global)), QPointF(global), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(target, &e);
    };
    auto drag = [&](QWidget *target, const QPoint &from, const QPoint &to) { // in the widget, at the start
        const QPoint a = target->mapToGlobal(from), b = target->mapToGlobal(to);
        send(target, QEvent::MouseButtonPress, a, Qt::MiddleButton, Qt::MiddleButton);
        send(target, QEvent::MouseMove, (a + b) / 2, Qt::NoButton, Qt::MiddleButton);
        send(target, QEvent::MouseMove, b, Qt::NoButton, Qt::MiddleButton);
        send(target, QEvent::MouseButtonRelease, b, Qt::MiddleButton, Qt::NoButton);
    };

    // A scroll area of pixels, in both directions
    QScrollArea area;
    auto *content = new QLabel;
    content->setFixedSize(1200, 1600);
    area.setWidget(content);
    area.resize(300, 300);
    area.show();
    app.processEvents();
    area.verticalScrollBar()->setValue(500);
    area.horizontalScrollBar()->setValue(400);
    drag(area.viewport(), QPoint(100, 100), QPoint(140, 160)); // the content goes down and to the right with the pointer
    check(area.verticalScrollBar()->value() == 440 && area.horizontalScrollBar()->value() == 360, "the content follows the pointer, both ways");
    drag(area.viewport(), QPoint(100, 200), QPoint(100, 120)); // and up
    check(area.verticalScrollBar()->value() == 520, "up too");
    // On what the area holds
    drag(content, QPoint(10, 10), QPoint(10, 40));
    check(area.verticalScrollBar()->value() == 490, "from a widget inside the area");

    // A list that scrolls by item: a row's height is a step
    QTreeWidget list;
    list.setHeaderHidden(true);
    for (int i = 0; i < 200; ++i) list.addTopLevelItem(new QTreeWidgetItem(QStringList(QStringLiteral("row %1").arg(i))));
    list.resize(240, 300);
    list.show();
    app.processEvents();
    const int rowHeight = std::max(1, list.sizeHintForRow(0));
    list.verticalScrollBar()->setValue(50);
    list.setVerticalScrollMode(QAbstractItemView::ScrollPerItem);
    list.verticalScrollBar()->setValue(50);
    drag(list.viewport(), QPoint(50, 100), QPoint(50, 100 + 5 * rowHeight));
    check(list.verticalScrollBar()->value() == 45, "a list by item: five rows of pointer, five rows of content");
    list.setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list.verticalScrollBar()->setValue(900);
    drag(list.viewport(), QPoint(50, 100), QPoint(50, 160));
    check(list.verticalScrollBar()->value() == 840, "a list by pixel: the pixels of the pointer");

    // Where the widget pans by itself (the preview, the 3D and the mapping views say so)
    QScrollArea outer;
    auto *own = new QLabel;
    own->setFixedSize(400, 1200);
    MiddleDragPan::markOwnsMiddle(own);
    outer.setWidget(own);
    outer.resize(300, 300);
    outer.show();
    app.processEvents();
    outer.verticalScrollBar()->setValue(300);
    drag(own, QPoint(10, 10), QPoint(10, 90));
    check(outer.verticalScrollBar()->value() == 300, "a widget that uses the middle button itself is left alone");

    // A click of the middle button is not a drag; and the cursor is given back
    area.verticalScrollBar()->setValue(300);
    const QPoint spot = area.viewport()->mapToGlobal(QPoint(50, 50));
    send(area.viewport(), QEvent::MouseButtonPress, spot, Qt::MiddleButton, Qt::MiddleButton);
    send(area.viewport(), QEvent::MouseMove, spot + QPoint(1, 0), Qt::NoButton, Qt::MiddleButton);
    send(area.viewport(), QEvent::MouseButtonRelease, spot + QPoint(1, 0), Qt::MiddleButton, Qt::NoButton);
    check(area.verticalScrollBar()->value() == 300 && QGuiApplication::overrideCursor() == nullptr, "a click moves nothing, and no cursor is left");
    // Another button does nothing
    send(area.viewport(), QEvent::MouseButtonPress, spot, Qt::LeftButton, Qt::LeftButton);
    send(area.viewport(), QEvent::MouseMove, spot + QPoint(0, 100), Qt::NoButton, Qt::LeftButton);
    send(area.viewport(), QEvent::MouseButtonRelease, spot + QPoint(0, 100), Qt::LeftButton, Qt::NoButton);
    check(area.verticalScrollBar()->value() == 300, "the left button does not pan");

    if (!failures) std::printf("middle_pan_ui: ok\n");
    return failures ? 1 : 0;
}
