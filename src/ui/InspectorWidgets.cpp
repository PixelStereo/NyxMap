#include "InspectorWidgets.h"
#include "Widgets.h"

#include <QButtonGroup>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>

#include <cmath>

// ---------------------------------------------------------------------------
// Switch
// ---------------------------------------------------------------------------

Switch::Switch(QWidget *parent) : QAbstractButton(parent)
{
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    connect(theme::notifier(), &theme::Notifier::changed, this, qOverload<>(&QWidget::update));
}

void Switch::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool on = isChecked(), en = isEnabled();
    const QRectF track(1, (height() - 16) / 2.0, 28, 16);
    QColor bg = on ? theme::accent() : QColor(0x34, 0x34, 0x3b);
    if (!en) bg.setAlphaF(0.4);
    p.setPen(hasFocus() ? QPen(theme::accent().lighter(130), 1) : Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(track, 8, 8);
    const double d = 12, x = on ? track.right() - d - 2 : track.left() + 2;
    QColor knob = on ? theme::onAccent() : QColor(0x8a, 0x8a, 0x90);
    if (!en) knob.setAlphaF(0.5);
    p.setPen(Qt::NoPen);
    p.setBrush(knob);
    p.drawEllipse(QRectF(x, track.top() + 2, d, d));
}

// ---------------------------------------------------------------------------
// SegmentedControl
// ---------------------------------------------------------------------------

SegmentedControl::SegmentedControl(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("segmented"));
    setAttribute(Qt::WA_StyledBackground);
    m_layout = new QHBoxLayout(this);
    m_layout->setContentsMargins(2, 2, 2, 2);
    m_layout->setSpacing(2);
    m_group = new QButtonGroup(this);
    m_group->setExclusive(true);
    connect(m_group, &QButtonGroup::idClicked, this, [this](int id) {
        emit activated(id);
        emit currentIndexChanged(id);
    });
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void SegmentedControl::addItem(const QString &text, const QVariant &data, const QString &tip)
{
    auto *b = new QToolButton;
    b->setText(text);
    b->setToolTip(tip.isEmpty() ? text : tip);
    b->setCheckable(true);
    b->setAutoRaise(true);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    b->setMinimumWidth(20);
    const int id = int(m_buttons.size());
    m_group->addButton(b, id);
    m_layout->addWidget(b, 1);
    m_buttons.push_back(b);
    m_data.push_back(data.isValid() ? data : QVariant(text));
    if (id == 0) b->setChecked(true);
}

void SegmentedControl::addItems(const QStringList &texts)
{
    for (const QString &t : texts) addItem(t);
}

int SegmentedControl::currentIndex() const { return m_group->checkedId(); }

void SegmentedControl::clearCurrent()
{
    m_group->setExclusive(false);
    for (QToolButton *b : m_buttons) b->setChecked(false);
    m_group->setExclusive(true);
}

void SegmentedControl::setCurrentIndex(int i)
{
    if (i < 0 || i >= count() || i == currentIndex()) return;
    m_buttons[size_t(i)]->setChecked(true);
    if (!signalsBlocked()) emit currentIndexChanged(i);
}

QVariant SegmentedControl::itemData(int i) const { return i >= 0 && i < count() ? m_data[size_t(i)] : QVariant(); }

QString SegmentedControl::itemText(int i) const { return i >= 0 && i < count() ? m_buttons[size_t(i)]->text() : QString(); }

int SegmentedControl::findData(const QVariant &data) const
{
    for (int i = 0; i < count(); ++i)
        if (m_data[size_t(i)] == data) return i;
    return -1;
}

// A category's icon, stroked with the painter's pen in `box` (18 × 18 units)
void paintCategoryIcon(QPainter &p, const QString &category, const QRectF &box)
{
    p.save();
    p.translate(box.topLeft());
    p.scale(box.width() / 18.0, box.height() / 18.0);
    const QString c = category.section(' ', 0, 0) == QLatin1String("Audio") ? QStringLiteral("Audio") : category.section(' ', 0, 0);
    QPainterPath path;
    if (c == QLatin1String("Source")) {
        path.addRoundedRect(QRectF(2, 3.5, 14, 11), 2, 2);
        path.moveTo(7.5, 6.5);
        path.lineTo(11.5, 9);
        path.lineTo(7.5, 11.5);
        path.closeSubpath();
    } else if (c == QLatin1String("Composite")) {
        path.addRoundedRect(QRectF(2, 2, 9, 9), 1.5, 1.5);
        path.addRoundedRect(QRectF(7, 7, 9, 9), 1.5, 1.5);
    } else if (c == QLatin1String("Color")) {
        path.addEllipse(QPointF(9, 9), 6.5, 6.5);
        QPainterPath half;
        half.moveTo(9, 2.5);
        half.arcTo(QRectF(2.5, 2.5, 13, 13), 90, -180);
        half.closeSubpath();
        p.fillPath(half, p.pen().color());
    } else if (c == QLatin1String("Spatial")) {
        path.moveTo(3, 6); path.lineTo(9, 3); path.lineTo(15, 6); path.lineTo(9, 9); path.closeSubpath();
        path.moveTo(3, 6); path.lineTo(3, 12); path.lineTo(9, 15); path.lineTo(15, 12); path.lineTo(15, 6);
        path.moveTo(9, 9); path.lineTo(9, 15);
    } else if (c == QLatin1String("Masks")) {
        path.moveTo(3, 14); path.lineTo(5, 5); path.lineTo(12, 3); path.lineTo(15, 11); path.lineTo(9, 15); path.closeSubpath();
    } else if (c == QLatin1String("FX")) {
        const QPointF ctr(9, 9);
        for (int k = 0; k < 8; ++k) {
            const double a = k * M_PI / 4, r0 = k % 2 ? 3.2 : 3.6, r1 = k % 2 ? 6 : 7;
            path.moveTo(ctr + QPointF(std::cos(a) * r0, std::sin(a) * r0));
            path.lineTo(ctr + QPointF(std::cos(a) * r1, std::sin(a) * r1));
        }
    } else if (c == QLatin1String("Audio")) {
        path.moveTo(2, 9); path.lineTo(4, 9); path.lineTo(5.5, 5); path.lineTo(7.5, 14); path.lineTo(9.5, 3);
        path.lineTo(11.5, 12); path.lineTo(13, 9); path.lineTo(16, 9);
    } else if (c == QLatin1String("Anim")) {
        path.moveTo(2, 12);
        path.cubicTo(4.5, 4, 6.5, 4, 9, 9);
        path.cubicTo(11.5, 14, 13.5, 14, 16, 6);
    } else if (c == QLatin1String("Output")) {
        path.addRoundedRect(QRectF(2, 3, 14, 9.5), 1.5, 1.5);
        path.moveTo(6.5, 15.5); path.lineTo(11.5, 15.5);
        path.moveTo(9, 12.5); path.lineTo(9, 15.5);
    } else if (c == QLatin1String("Material")) {
        path.addEllipse(QPointF(9, 9), 6.5, 6.5);
        path.moveTo(5.5, 7);
        path.quadTo(6.5, 4.8, 8.8, 4.3);
    } else if (c == QLatin1String("Scene")) {
        path.addRoundedRect(QRectF(2, 5, 10, 8), 1.5, 1.5);
        path.moveTo(12, 8); path.lineTo(16, 6); path.lineTo(16, 12); path.lineTo(12, 10);
    } else { // 3D, anything else: a cube
        path.moveTo(9, 2.5); path.lineTo(15, 5.5); path.lineTo(15, 12.5); path.lineTo(9, 15.5); path.lineTo(3, 12.5);
        path.lineTo(3, 5.5); path.closeSubpath();
        path.moveTo(3, 5.5); path.lineTo(9, 8.5); path.lineTo(15, 5.5);
        path.moveTo(9, 8.5); path.lineTo(9, 15.5);
    }
    QPen pen = p.pen();
    pen.setWidthF(pen.widthF() * 18.0 / box.width());
    p.setPen(pen);
    p.drawPath(path);
    p.restore();
}
