#include "InspectorWidgets.h"
#include "Widgets.h"

#include <QButtonGroup>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>

namespace {
const QColor kOff(0xff, 0x6b, 0x5b); // a category switched off: its stroke
}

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
    setStyleSheet(QStringLiteral(
        "#segmented { background:#16161b; border:1px solid #34343b; border-radius:6px; }"
        "#segmented QToolButton { border:0; border-radius:4px; padding:1px 6px; color:#a4a4ae; background:transparent; }"
        "#segmented QToolButton:hover { color:#ececf0; }"
        "#segmented QToolButton:checked { background:%1; color:%2; }"
        "#segmented QToolButton:disabled { color:#5a5a62; }")
                      .arg(theme::css(), theme::onAccent().name()));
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

// ---------------------------------------------------------------------------
// IconRail
// ---------------------------------------------------------------------------

// One category: its icon over its name, its count, struck through when switched off
class IconRail::Button : public QToolButton
{
public:
    Item item;
    bool current = false;
    explicit Button(QWidget *parent = nullptr) : QToolButton(parent)
    {
        setCursor(Qt::PointingHandCursor);
        setFixedSize(52, 50);
        setFocusPolicy(Qt::TabFocus);
        setAttribute(Qt::WA_Hover);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool hover = underMouse();
        if (current || hover) p.fillRect(rect(), current ? QColor(0x26, 0x26, 0x2d) : QColor(0x20, 0x20, 0x26));
        if (current) {
            p.setPen(Qt::NoPen);
            p.setBrush(theme::accent());
            p.drawRoundedRect(QRectF(0, 8, 2.5, height() - 16), 1.2, 1.2);
        }
        QColor ink = current || hover ? QColor(0xec, 0xec, 0xf0) : QColor(0x9a, 0x9a, 0xa2);
        if (item.off) ink = QColor(0x6f, 0x6f, 0x79);
        p.setPen(QPen(ink, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        const QRectF icon((width() - 18) / 2.0, 7, 18, 18);
        IconRail::paintIcon(p, item.name, icon);
        QFont f = font();
        f.setPixelSize(9);
        f.setStrikeOut(item.off);
        p.setFont(f);
        p.setPen(ink);
        const QString label = item.name == QLatin1String("Audio FX") ? QStringLiteral("Audio") : item.name;
        p.drawText(QRectF(0, 29, width(), 14), Qt::AlignHCenter | Qt::AlignVCenter, label);
        if (item.off) { // struck through, cut out of the rail's ground so it reads over the icon
            const QPointF a(icon.left() - 4, icon.bottom() + 3), b(icon.right() + 4, icon.top() - 3);
            p.setPen(QPen(QColor(0x18, 0x18, 0x1d), 4.5, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(a, b);
            p.setPen(QPen(kOff, 1.8, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(a, b);
        }
        if (item.badge > 0) {
            const QString t = QString::number(item.badge);
            QFont bf = font();
            bf.setPixelSize(9);
            p.setFont(bf);
            const double w = std::max(14.0, QFontMetricsF(bf).horizontalAdvance(t) + 6);
            const QRectF badge(width() - 8 - w, 4, w, 14);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x34, 0x34, 0x3b));
            p.drawRoundedRect(badge, 7, 7);
            p.setPen(QColor(0xec, 0xec, 0xf0));
            p.drawText(badge, Qt::AlignCenter, t);
        }
        if (hasFocus()) {
            p.setPen(QPen(theme::accent(), 1));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(rect()).adjusted(2.5, 2.5, -2.5, -2.5), 4, 4);
        }
    }
};

IconRail::IconRail(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("inspectorRail"));
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(QStringLiteral("#inspectorRail { background:#18181d; border-right:1px solid #2a2a31; }"));
    setFixedWidth(53);
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 4, 1, 4);
    m_layout->setSpacing(0);
    m_layout->addStretch();
}

void IconRail::setItems(const std::vector<Item> &items)
{
    for (Button *b : m_buttons) b->deleteLater();
    m_buttons.clear();
    for (const Item &it : items) {
        auto *b = new Button;
        b->item = it;
        b->setAccessibleName(it.name + (it.off ? QStringLiteral(" (off)") : QString()));
        b->setToolTip(it.switchable ? QStringLiteral("%1%2\n⌥-click (Alt): switch it %3 without leaving this page")
                                          .arg(it.name, it.off ? QStringLiteral(" — off") : QString(),
                                               it.off ? QStringLiteral("on") : QStringLiteral("off"))
                                    : it.name);
        b->setContextMenuPolicy(Qt::CustomContextMenu);
        const int tab = it.tab;
        connect(b, &QToolButton::clicked, this, [this, b, tab] {
            const Qt::KeyboardModifiers mods = QGuiApplication::keyboardModifiers();
            if (b->item.switchable && (mods & (Qt::AltModifier | Qt::MetaModifier))) emit switchRequested(tab);
            else emit picked(tab);
        });
        connect(b, &QWidget::customContextMenuRequested, this,
                [this, b, tab](const QPoint &at) { emit menuRequested(tab, b->mapToGlobal(at)); });
        m_layout->insertWidget(m_layout->count() - 1, b);
        m_buttons.push_back(b);
    }
    setCurrentTab(m_current);
}

void IconRail::setCurrentTab(int tab)
{
    m_current = tab;
    for (Button *b : m_buttons) {
        const bool c = b->item.tab == tab;
        if (b->current != c) {
            b->current = c;
            b->update();
        }
        b->setAccessibleDescription(c ? QStringLiteral("current") : QString());
    }
}

void IconRail::setOff(int tab, bool off)
{
    for (Button *b : m_buttons)
        if (b->item.tab == tab && b->item.off != off) {
            b->item.off = off;
            b->setAccessibleName(b->item.name + (off ? QStringLiteral(" (off)") : QString()));
            b->setToolTip(QStringLiteral("%1%2\n⌥-click (Alt): switch it %3 without leaving this page")
                              .arg(b->item.name, off ? QStringLiteral(" — off") : QString(),
                                   off ? QStringLiteral("on") : QStringLiteral("off")));
            b->update();
        }
}

// A category's icon, stroked with the painter's pen in `box` (18 × 18 units)
void IconRail::paintIcon(QPainter &p, const QString &category, const QRectF &box)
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
