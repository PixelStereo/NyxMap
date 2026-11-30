#include "FoldBox.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QSettings>
#include <QStyleOptionGroupBox>

namespace {
QString keyOf(const QString &title) { return QStringLiteral("ui/fold/") + title; }

// The box's option, as the style lays its frame, title and contents out
QStyleOptionGroupBox optionOf(const QGroupBox *box)
{
    QStyleOptionGroupBox opt;
    opt.initFrom(box);
    opt.rect = box->rect();
    opt.text = box->title();
    opt.lineWidth = 1;
    opt.midLineWidth = 0;
    opt.textAlignment = Qt::AlignLeft;
    opt.subControls = QStyle::SC_GroupBoxFrame | QStyle::SC_GroupBoxLabel | QStyle::SC_GroupBoxContents;
    return opt;
}
} // namespace

FoldBox::FoldBox(const QString &title, bool foldedByDefault, QWidget *parent)
    : QGroupBox(title, parent)
{
    setFolded(QSettings().value(keyOf(title), foldedByDefault).toBool());
}

// Folded, the box is as high as its title row: the contents are clipped away, and they stay where they are when it opens again
void FoldBox::setFolded(bool folded)
{
    m_folded = folded;
    if (folded) {
        setMinimumHeight(headerHeight() + 2);
        setMaximumHeight(headerHeight() + 2);
    } else {
        setMinimumHeight(0);
        setMaximumHeight(QWIDGETSIZE_MAX);
    }
    updateGeometry();
    update();
}

int FoldBox::headerHeight() const
{
    const QStyleOptionGroupBox opt = optionOf(this);
    return style()->subControlRect(QStyle::CC_GroupBox, &opt, QStyle::SC_GroupBoxContents, this).top();
}

QRect FoldBox::labelRect() const
{
    const QStyleOptionGroupBox opt = optionOf(this);
    return style()->subControlRect(QStyle::CC_GroupBox, &opt, QStyle::SC_GroupBoxLabel, this);
}

void FoldBox::paintEvent(QPaintEvent *event)
{
    QGroupBox::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(palette().color(QPalette::Link), 1.6));
    const QPointF c(width() - 14, labelRect().center().y());
    if (m_folded) // pointing right: folded
        painter.drawPolyline(QPolygonF({QPointF(c.x() - 3, c.y() - 4), QPointF(c.x() + 1, c.y()), QPointF(c.x() - 3, c.y() + 4)}));
    else // pointing down: open
        painter.drawPolyline(QPolygonF({QPointF(c.x() - 4, c.y() - 2), QPointF(c.x(), c.y() + 2), QPointF(c.x() + 4, c.y() - 2)}));
}

void FoldBox::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && event->position().y() < headerHeight()) {
        setFolded(!m_folded);
        QSettings().setValue(keyOf(title()), m_folded);
        event->accept();
        return;
    }
    QGroupBox::mousePressEvent(event);
}
