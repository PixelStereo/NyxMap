#include "StepInspector.h"
#include <QSplitter>
#include <set>
#include "InspectorWidgets.h"
#include "SequencePanel.h"
#include "SnapshotPanel.h"
#include "Widgets.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QInputDialog>
#include <QUndoStack>
#include <QCursor>
#include <QScrollBar>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTimer>
#include <QTableWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <map>

namespace {

enum Role {
    RKind = Qt::UserRole + 1, // 0 a layer (or the composition…), 1 a category, 2 a value
    RKey, ROwner, RCat,
    RTime, RDelay, RCurve, RFollow, RTimeSrc, RDelaySrc, RCurveSrc,
    RColor, RHasRule, RSpanStart, RSpanEnd, RTimeText, RDelayText,
    RMoment, RAnchor // a value that does not fade: a diamond at its delay; its anchor (0 start, 1 middle, 2 end)
};
enum Col { ColValue, ColDelay, ColTime, ColCurve, ColTrack, ColCount };
using Source = Engine::TimingSource;

// The comparison's rows: a group is a band with its number of differences; a value that differs has an orange bar at its left, its
// ground tinted, and the other side's value in orange
constexpr int kCompareDiff = Qt::UserRole + 40;
class CompareRowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override { return QSize(100, index.parent().isValid() ? 30 : 26); }
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override
    {
        const bool group = !index.parent().isValid();
        const bool differs = index.siblingAtColumn(0).data(kCompareDiff).toBool();
        p->save();
        p->setClipRect(opt.rect);
        if (group) p->fillRect(opt.rect, QColor(0x22, 0x22, 0x22));
        else if (differs) p->fillRect(opt.rect, QColor(0x21, 0x1a, 0x12));
        p->fillRect(QRect(opt.rect.left(), opt.rect.bottom(), opt.rect.width(), 1), QColor(0x24, 0x24, 0x24));
        if (differs && !group && index.column() == 0) p->fillRect(QRect(opt.rect.left(), opt.rect.top(), 3, opt.rect.height()), QColor(255, 159, 67));
        QFont f = opt.font;
        const QString text = index.data(Qt::DisplayRole).toString();
        QRect r = opt.rect.adjusted(index.column() == 0 ? (group ? 14 : 26) : 4, 0, -10, 0);
        if (index.column() == 0) {
            f.setPixelSize(group ? 11 : 12);
            f.setBold(group);
            p->setFont(f);
            p->setPen(group ? QColor(0xec, 0xec, 0xec) : QColor(0xd8, 0xd8, 0xd8));
            p->drawText(r, Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(f).elidedText(text, Qt::ElideRight, r.width()));
        } else {
            f.setFamilies({QStringLiteral("JetBrains Mono"), QStringLiteral("Menlo"), QStringLiteral("monospace")});
            f.setPixelSize(group ? 10 : 12);
            f.setBold((differs && index.column() == 2) || (group && index.column() == 2));
            p->setFont(f);
            QColor ink = QColor(0xa9, 0xa9, 0xa9);
            if (group) ink = QColor(255, 197, 138);
            else if (differs) ink = index.column() == 2 ? QColor(255, 184, 107) : QColor(0xec, 0xec, 0xec);
            p->setPen(ink);
            p->drawText(r, Qt::AlignRight | Qt::AlignVCenter, QFontMetrics(f).elidedText(text, Qt::ElideLeft, r.width()));
        }
        p->restore();
    }
};

const QStringList kCategoryOrder{QStringLiteral("source"), QStringLiteral("roi"), QStringLiteral("color"), QStringLiteral("spatial"),
                                 QStringLiteral("effects"), QStringLiteral("compositing"), QStringLiteral("masks"),
                                 QStringLiteral("animations"), QStringLiteral("transport"), QStringLiteral("values")};

QColor categoryColor(const QString &c)
{
    if (c == QLatin1String("color")) return QColor(0xd9, 0x8a, 0xb0);
    if (c == QLatin1String("spatial") || c == QLatin1String("roi")) return QColor(0x7b, 0xa2, 0xd8);
    if (c == QLatin1String("effects") || c == QLatin1String("animations")) return QColor(0xa5, 0x98, 0xcf);
    if (c == QLatin1String("compositing")) return QColor(0xf2, 0xb8, 0x4b);
    if (c == QLatin1String("transport")) return QColor(0x62, 0xad, 0x80);
    if (c == QLatin1String("masks") || c == QLatin1String("values")) return QColor(0xa4, 0xa4, 0xae);
    return QColor(0x6f, 0xb9, 0xc4); // source
}

constexpr QColor kTeal{0x6f, 0xb9, 0xc4};

// The engine's easings (Snapshots.cpp), to draw a curve
double ease(int curve, double t)
{
    t = std::clamp(t, 0.0, 1.0);
    switch (curve) {
    case 0: return t;
    case 1: return t * t;
    case 2: return t * (2 - t);
    case 3: return t * t * (3 - 2 * t);
    case 4: return t * t * t;
    case 5: return 1 - (1 - t) * (1 - t) * (1 - t);
    }
    return t;
}

QPolygonF curveLine(int curve, const QRectF &r, bool filled)
{
    QPolygonF poly;
    for (int i = 0; i <= 16; ++i) {
        const double t = i / 16.0;
        poly << QPointF(r.left() + t * r.width(), r.bottom() - ease(curve, t) * r.height());
    }
    if (filled) poly << r.bottomRight() << r.bottomLeft();
    return poly;
}

QIcon curveIcon(int curve, const QColor &color = kTeal)
{
    QPixmap pm(28, 16);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 1.6));
    p.drawPolyline(curveLine(curve, QRectF(2, 2, 24, 12), false));
    return QIcon(pm);
}

QString secondsText(double s)
{
    if (s >= 10) return QString::number(s, 'f', 0);
    const QString t = QString::number(s, 'f', 2);
    return t.endsWith(QLatin1String("0")) ? t.chopped(1) : t;
}

QString anchorText(int anchor, double offset)
{
    const QString name = anchor == 2 ? QStringLiteral("End") : anchor == 1 ? QStringLiteral("Middle") : QStringLiteral("Start");
    return offset == 0 ? name : name + (offset > 0 ? QStringLiteral(" +") : QStringLiteral(" ")) + secondsText(offset);
}

QString shortKey(const QString &key)
{
    const int cut = key.indexOf(QLatin1Char('/'));
    return cut < 0 ? key : key.mid(cut + 1);
}

// The ruler over the timelines: the seconds across the last column
class RulerHeader : public QHeaderView
{
public:
    explicit RulerHeader(QWidget *parent) : QHeaderView(Qt::Horizontal, parent) {}
    mutable double scale = 4;

protected:
    void paintSection(QPainter *p, const QRect &r, int index) const override
    {
        if (index != ColTrack) return QHeaderView::paintSection(p, r, index);
        p->save();
        p->fillRect(r, QColor(0x1a, 0x1a, 0x1f));
        p->setPen(QColor(0x2a, 0x2a, 0x31));
        p->drawLine(r.bottomLeft(), r.bottomRight());
        const double step = scale <= 1 ? 0.25 : scale <= 4 ? 1 : scale <= 12 ? 2 : 4;
        QFont f = font();
        f.setPointSizeF(8);
        p->setFont(f);
        const QRectF track = r.adjusted(2, 0, -2, 0);
        for (double x = 0; x <= scale + 1e-6; x += step) {
            const double px = track.left() + x / scale * track.width();
            p->setPen(QColor(0x3a, 0x3a, 0x42));
            p->drawLine(QPointF(px, r.bottom() - 4), QPointF(px, r.bottom()));
            p->setPen(QColor(0x8a, 0x8a, 0x90));
            const QString text = QString::number(x, 'g', 3);
            const QRectF box(px - 14, r.top(), 28, r.height() - 3);
            p->drawText(box, Qt::AlignHCenter | Qt::AlignBottom, text);
        }
        p->restore();
    }
};

// A line keeps its data on its first column; each cell reads it from there
QVariant lineData(const QModelIndex &index, int role) { return index.sibling(index.row(), 0).data(role); }

// The lines: a number with the dot that says where it comes from, a curve, and the bar on its timeline
class LaneDelegate : public QStyledItemDelegate
{
public:
    explicit LaneDelegate(QObject *parent) : QStyledItemDelegate(parent) {}
    double scale = 4;
    bool canEdit = false;
    std::function<void(const QModelIndex &, double)> commit;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override
    {
        return QSize(0, lineData(index, RKind).toInt() == 0 ? 24 : 26);
    }

    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override
    {
        const int kind = lineData(index, RKind).toInt();
        if (opt.state & QStyle::State_Selected) p->fillRect(opt.rect, QColor(0x1b, 0x2f, 0x35));
        else if (opt.state & QStyle::State_MouseOver) p->fillRect(opt.rect, QColor(0x20, 0x20, 0x27));
        if (index.column() == ColValue) {
            QStyleOptionViewItem o = opt;
            o.state &= ~QStyle::State_Selected;
            o.state &= ~QStyle::State_MouseOver;
            QStyledItemDelegate::paint(p, o, index);
            return;
        }
        if (kind == 0) return;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (index.column() == ColDelay || index.column() == ColTime) {
            const bool time = index.column() == ColTime;
            paintNumber(p, opt.rect, lineData(index, time ? RTimeText : RDelayText).toString(), Source(lineData(index, time ? RTimeSrc : RDelaySrc).toInt()));
        } else if (index.column() == ColCurve) {
            if (lineData(index, RMoment).toBool()) { p->restore(); return; } // no curve: it does not fade
            const Source src = Source(lineData(index, RCurveSrc).toInt());
            const QRectF chip = QRectF(opt.rect).adjusted(4, 4, -4, -4);
            p->setBrush(QColor(0x13, 0x13, 0x17));
            p->setPen(src == Source::Stored ? QColor(0x34, 0x34, 0x3b) : QColor(0x2c, 0x58, 0x60));
            p->drawRoundedRect(chip, 4, 4);
            const int curve = lineData(index, RCurve).toInt();
            if (curve >= 0) {
                p->setPen(QPen(src == Source::Stored ? QColor(0x8a, 0x8a, 0x90) : kTeal, 1.6));
                p->drawPolyline(curveLine(curve, chip.adjusted(5, 4, -5, -4), false));
            } else {
                p->setPen(QColor(0x8a, 0x8a, 0x90));
                p->drawText(chip, Qt::AlignCenter, QStringLiteral("…"));
            }
        } else {
            paintTrack(p, opt.rect, index, kind);
        }
        p->restore();
    }

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &, const QModelIndex &index) const override
    {
        if (!canEdit || lineData(index, RKind).toInt() == 0 || (index.column() != ColDelay && index.column() != ColTime)) return nullptr;
        if (lineData(index, RMoment).toBool() && index.column() == ColTime) return nullptr; // its anchor is chosen from a menu
        auto *box = new NumberBox(parent);
        box->setRange(0, 600);
        box->setDecimals(2);
        box->setSingleStep(0.1);
        box->setSuffix(QStringLiteral(" s"));
        return box;
    }
    void setEditorData(QWidget *editor, const QModelIndex &index) const override
    {
        if (auto *box = qobject_cast<QDoubleSpinBox *>(editor)) {
            box->setValue(lineData(index, index.column() == ColTime ? RTime : RDelay).toDouble());
            box->selectAll();
        }
    }
    void setModelData(QWidget *editor, QAbstractItemModel *, const QModelIndex &index) const override
    {
        if (auto *box = qobject_cast<QDoubleSpinBox *>(editor)) {
            box->interpretText();
            if (commit) commit(index, box->value());
        }
    }
    void updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &opt, const QModelIndex &) const override
    {
        editor->setGeometry(opt.rect);
    }

private:
    static void paintNumber(QPainter *p, const QRect &r, const QString &text, Source src)
    {
        const QPointF dot(r.left() + 7, r.center().y());
        p->setPen(Qt::NoPen);
        switch (src) {
        case Source::Value: p->setBrush(kTeal); p->drawEllipse(dot, 3.5, 3.5); break;
        case Source::LayerCategory:
        case Source::AllLayers:
            p->setBrush(Qt::NoBrush);
            p->setPen(QPen(kTeal, 1.4));
            p->drawEllipse(dot, 3, 3);
            break;
        case Source::Step: p->setBrush(QColor(0x5b, 0x6b, 0x8c)); p->drawEllipse(dot, 3.5, 3.5); break;
        case Source::Stored:
            p->setBrush(Qt::NoBrush);
            p->setPen(QPen(QColor(0x5a, 0x5a, 0x63), 1.4));
            p->drawEllipse(dot, 3, 3);
            break;
        }
        QFont f(QStringLiteral("Menlo"));
        f.setStyleHint(QFont::Monospace);
        f.setPointSizeF(9.5);
        f.setBold(src == Source::Value);
        p->setFont(f);
        p->setPen(src == Source::Value ? QColor(0xec, 0xec, 0xf0) : src == Source::Step ? QColor(0xb6, 0xbf, 0xd3)
                  : src == Source::Stored ? QColor(0x8a, 0x8a, 0x90) : QColor(0xcf, 0xe7, 0xea));
        p->drawText(r.adjusted(14, 0, -4, 0), Qt::AlignRight | Qt::AlignVCenter, text);
    }

    void paintTrack(QPainter *p, const QRect &rect, const QModelIndex &index, int kind) const
    {
        const QRectF track = QRectF(rect).adjusted(2, 5, -2, -5);
        p->setPen(QColor(0x20, 0x20, 0x26));
        for (int i = 0; i <= 8; ++i) {
            const double x = track.left() + track.width() * i / 8.0;
            p->drawLine(QPointF(x, track.top()), QPointF(x, track.bottom()));
        }
        const QColor color = lineData(index, RColor).value<QColor>();
        if (lineData(index, RMoment).toBool()) { // a diamond at its moment, and the wait before it
            const double at = lineData(index, RDelay).toDouble();
            const double x = track.left() + std::clamp(at / scale, 0.0, 1.0) * track.width();
            if (x > track.left() + 1) {
                p->setPen(Qt::NoPen);
                p->setBrush(QBrush(QColor(0x4a, 0x4a, 0x52), Qt::BDiagPattern));
                p->drawRect(QRectF(track.left(), track.center().y() - 2, x - track.left(), 4));
            }
            p->setPen(QPen(QColor(0x1a, 0x1a, 0x1f), 1.5));
            p->setBrush(color);
            p->save();
            p->translate(x, track.center().y());
            p->rotate(45);
            p->drawRoundedRect(QRectF(-4.5, -4.5, 9, 9), 1.5, 1.5);
            p->restore();
            return;
        }
        const double start = kind == 1 ? lineData(index, RSpanStart).toDouble() : lineData(index, RDelay).toDouble();
        const double end = kind == 1 ? lineData(index, RSpanEnd).toDouble() : start + lineData(index, RTime).toDouble();
        const double x0 = track.left() + std::clamp(start / scale, 0.0, 1.0) * track.width();
        const double x1 = std::max(x0 + 2, track.left() + std::clamp(end / scale, 0.0, 1.0) * track.width());
        if (x0 > track.left() + 1) { // the delay: hatched
            QBrush hatch(QColor(0x4a, 0x4a, 0x52), Qt::BDiagPattern);
            p->setPen(Qt::NoPen);
            p->setBrush(hatch);
            p->drawRect(QRectF(track.left(), track.center().y() - 2, x0 - track.left(), 4));
        }
        const QRectF bar(x0, track.top(), x1 - x0, track.height());
        QColor back = color;
        back.setAlphaF(kind == 1 ? 0.16 : 0.1);
        p->setPen(Qt::NoPen);
        p->setBrush(back);
        p->drawRoundedRect(bar, 3, 3);
        QColor fill = color;
        fill.setAlphaF(0.55);
        p->setBrush(fill);
        QPainterPath clip;
        clip.addRoundedRect(bar, 3, 3);
        p->setClipPath(clip);
        const int curve = lineData(index, RCurve).toInt();
        p->drawPolygon(curveLine(curve < 0 ? 0 : curve, bar, true));
        p->setClipping(false);
    }
};

} // namespace

StepInspector::StepInspector(Engine *engine, SequenceWindow *sequences, QWidget *parent)
    : QWidget(parent), m_engine(engine), m_sequences(sequences)
{
    setObjectName(QStringLiteral("stepInspector"));
    build();
    connect(sequences, &SequenceWindow::currentStepChanged, this, &StepInspector::showStep);
    connect(sequences, &SequenceWindow::stepsRefreshed, this, &StepInspector::refresh);
    showStep();
}

void StepInspector::build()
{
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(QStringLiteral(
        "#stepInspector { background:#1b1b1b; border-left:1px solid #2c2c2c; }"
        "#stepInspector QLabel { color:#ececf0; }"
        "#stepInspector QLabel[dim=\"true\"] { color:#8f8f8f; }"
        "#stepInspector QTreeWidget { background:#1b1b1b; border:0; outline:0; }"
        "#stepInspector QTreeWidget QHeaderView::section { background:#1b1b1b; color:#8f8f8f; border:0; "
        "border-bottom:1px solid #2c2c2c; padding:0 4px; font-size:10px; }"
        "#stepInspector QListWidget { background:#1b1b1b; border:0; outline:0; }"
        "#stepInspector QPushButton { background:#222222; border:1px solid #363636; border-radius:5px; padding:2px 9px; color:#ececf0; }"
        "#stepInspector QPushButton:hover { border-color:#4a4a4a; background:#2a2a2a; }"
        "#stepInspector QPushButton:checked { background:#17363b; border-color:#3d5c63; }"
        "#stepInspector QPushButton:disabled { color:#5a5a62; }"
        "#stepInspector QComboBox { background:#141414; border:1px solid #363636; border-radius:5px; padding:2px 6px; color:#ececf0; }"
        "#stepInspector QLineEdit { background:#141414; border:1px solid #363636; border-radius:5px; padding:2px 6px; color:#ececf0; }"
        "#stepInspector #stepInspectorCurve { background:#141414; border:1px solid #363636; border-radius:5px; padding:2px 20px 2px 6px; color:#ececf0; }"
        "#stepInspector #stepInspectorCurve::menu-indicator { subcontrol-origin:padding; subcontrol-position:right center; right:6px; }"
        "#stepInspector #card { background:#202020; border:1px solid #2c2c2c; border-radius:8px; }"
        "#stepInspector #banner { background:#2a2212; border:1px solid #5c4a22; border-radius:8px; }"
        "#stepInspector #banner QLabel { color:#f5d08a; }"
        "#stepInspector #bulk { background:#15272b; border-top:1px solid #2c5860; }"
        "#stepInspector #legend { background:#1a1a1a; border-top:1px solid #2c2c2c; }"));
    setMinimumWidth(400); // narrower, its pane scrolls
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // The band: what is edited, in the colour of its kind (a step: blue; a snapshot: teal; a preset: violet), as wide as the
    // inspector. Nothing else says it as loudly
    m_band = new QFrame;
    m_band->setObjectName(QStringLiteral("stepBand"));
    auto *bandRow = new QHBoxLayout(m_band);
    bandRow->setContentsMargins(12, 11, 14, 11);
    bandRow->setSpacing(12);
    m_crumb = new QLabel;
    m_crumb->setObjectName(QStringLiteral("stepBandKind"));
    auto *bandText = new QVBoxLayout;
    bandText->setSpacing(1);
    m_nameLabel = new QLabel;
    m_nameLabel->setObjectName(QStringLiteral("stepBandName"));
    m_nameLabel->setStyleSheet(QStringLiteral("font-size:13px; font-weight:600;"));
    m_scope = new QLabel;
    m_scope->setObjectName(QStringLiteral("stepBandScope"));
    bandText->addWidget(m_nameLabel);
    bandText->addWidget(m_scope);
    bandRow->addWidget(m_crumb);
    bandRow->addLayout(bandText, 1);
    m_bandPlay = new QPushButton(QStringLiteral("PLAY ▶"));
    m_bandPlay->setObjectName(QStringLiteral("stepBandPlay"));
    m_bandPlay->setMinimumSize(112, 34);
    m_bandPlay->setCursor(Qt::PointingHandCursor);
    m_bandPlay->setToolTip(QStringLiteral("Recall it, out of any sequence"));
    m_bandPlay->setStyleSheet(QStringLiteral(
        "QPushButton { font-weight:700; letter-spacing:1px; background:#2f6b3a; color:#eafbea; border:1px solid #62ad80; border-radius:6px; padding:0 14px; }"
        "QPushButton:hover { background:#357a42; }"));
    m_bandPlay->hide();
    connect(m_bandPlay, &QPushButton::clicked, this, [this] { if (m_valid && m_mode == Mode::Content) emit playRequested(m_preset, m_id); });
    bandRow->addWidget(m_bandPlay);
    root->addWidget(m_band);

    // What a step recalls: its snapshot or preset, one click away, and a copy of its own when it is shared
    m_recalls = new QWidget;
    m_recalls->setObjectName(QStringLiteral("stepRecalls"));
    auto *recallsRow = new QHBoxLayout(m_recalls);
    recallsRow->setContentsMargins(12, 7, 12, 7);
    recallsRow->setSpacing(8);
    auto *recallsLabel = new QLabel(QStringLiteral("Recalls"));
    recallsLabel->setProperty("dim", true);
    m_usedIn = new QPushButton;
    m_usedIn->setObjectName(QStringLiteral("stepUsedIn"));
    m_usedIn->setCursor(Qt::PointingHandCursor);
    m_usedIn->setToolTip(QStringLiteral("Show it, in the library"));
    m_copyHere = new QPushButton(QStringLiteral("Copy for this step"));
    m_copyHere->setObjectName(QStringLiteral("stepCopyHere"));
    m_copyHere->setCursor(Qt::PointingHandCursor);
    m_copyHere->setToolTip(QStringLiteral("This content is shared with other steps. Make a copy that this step alone recalls: editing it "
                                          "leaves the others as they are."));
    m_copyHere->setStyleSheet(QStringLiteral("QPushButton { color:#ffd9a0; border:1px solid #6b5230; border-radius:9px; padding:0 8px; background:transparent; font-size:10px; }"));
    m_copyHere->hide();
    connect(m_copyHere, &QPushButton::clicked, this, [this] { m_sequences->makeLocalCopy(); });
    recallsRow->addWidget(recallsLabel);
    recallsRow->addWidget(m_usedIn);
    recallsRow->addStretch();
    recallsRow->addWidget(m_copyHere);
    root->addWidget(m_recalls);

    m_tabs = new QTabBar;
    m_tabs->setObjectName(QStringLiteral("stepInspectorTabs"));
    m_tabs->setDrawBase(false);
    m_tabs->setExpanding(false);
    m_tabs->addTab(QStringLiteral("Timing"));
    m_tabs->addTab(QStringLiteral("Value"));
    m_tabs->setStyleSheet(QStringLiteral(
        "QTabBar::tab { background:transparent; color:#a9a9a9; padding:8px 4px 6px 4px; margin-right:18px; border:0; border-bottom:2px solid transparent; font-size:12.5px; font-weight:500; }"
        "QTabBar::tab:hover { color:#ececec; }"
        "QTabBar::tab:selected { color:#ececec; border-bottom:2px solid #6fb9c4; }"));
    auto *tabsRow = new QWidget;
    tabsRow->setObjectName(QStringLiteral("stepTabsRow"));
    auto *tabsLayout = new QHBoxLayout(tabsRow);
    tabsLayout->setContentsMargins(12, 0, 12, 0);
    tabsLayout->addWidget(m_tabs);
    tabsLayout->addStretch();
    root->addWidget(tabsRow);
    auto *rule = new QFrame;
    rule->setFixedHeight(1);
    rule->setStyleSheet(QStringLiteral("background:#2c2c2c;"));
    root->addWidget(rule);

    // How far it is from the show (or from what it is compared with): on both tabs, so it is seen whatever is being done
    m_vsBar = new QFrame;
    m_vsBar->setObjectName(QStringLiteral("stepVsBar"));
    auto *vsRow = new QHBoxLayout(m_vsBar);
    vsRow->setContentsMargins(14, 8, 12, 8);
    vsRow->setSpacing(10);
    m_vsText = new QLabel;
    m_vsText->setObjectName(QStringLiteral("stepVsText"));
    m_vsText->setTextFormat(Qt::RichText);
    m_vsSee = new QPushButton(QStringLiteral("See them →"));
    m_vsSee->setObjectName(QStringLiteral("stepVsSee"));
    m_vsSee->setFlat(true);
    m_vsSee->setCursor(Qt::PointingHandCursor);
    m_vsUpdate = new QPushButton(QStringLiteral("Update"));
    m_vsUpdate->setObjectName(QStringLiteral("stepVsUpdate"));
    m_vsUpdate->setCursor(Qt::PointingHandCursor);
    vsRow->addWidget(m_vsText, 1);
    vsRow->addWidget(m_vsSee);
    vsRow->addWidget(m_vsUpdate);
    root->addWidget(m_vsBar);
    connect(m_vsSee, &QPushButton::clicked, this, [this] { m_tabs->setCurrentIndex(1); });

    m_pages = new QStackedWidget;
    root->addWidget(m_pages, 1);

    // ---- The timing page
    m_timing = new QWidget;
    auto *tv = new QVBoxLayout(m_timing);
    tv->setContentsMargins(0, 0, 0, 0);
    tv->setSpacing(0);
    m_top = new QWidget;
    auto *top = new QVBoxLayout(m_top);
    top->setContentsMargins(12, 8, 12, 6);
    top->setSpacing(6);

    m_banner = new QFrame;
    m_banner->setObjectName(QStringLiteral("banner"));
    auto *bn = new QHBoxLayout(m_banner);
    bn->setContentsMargins(10, 8, 10, 8);
    m_bannerText = new QLabel;
    m_bannerText->setWordWrap(true);
    m_bannerText->setStyleSheet(QStringLiteral("font-size:11px;"));
    auto *clean = new QPushButton(QStringLiteral("Clean up"));
    clean->setObjectName(QStringLiteral("stepCleanUp"));
    bn->addWidget(m_bannerText, 1);
    bn->addWidget(clean);
    connect(clean, &QPushButton::clicked, this, [this] {
        const QStringList lost = m_report.orphans;
        edit([&](StepFade &f) { for (const QString &key : lost) f.rules.erase(ss(key)); });
    });
    top->addWidget(m_banner);

    m_usage = new QListWidget;
    m_usage->setObjectName(QStringLiteral("stepUsage"));
    m_usage->setMaximumHeight(110);
    m_usage->setCursor(Qt::PointingHandCursor);
    connect(m_usage, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        const QList<QVariant> at = item->data(Qt::UserRole).toList();
        if (at.size() != 3) return;
        if (m_sequences->showStep(at[0].toInt(), at[1].toInt(), at[2].toInt())) showStep();
    });
    top->addWidget(m_usage);

    // The step's card: the mode, its time and curve
    m_card = new QFrame;
    m_card->setObjectName(QStringLiteral("card"));
    auto *cv = new QVBoxLayout(m_card);
    cv->setContentsMargins(10, 6, 10, 6);
    cv->setSpacing(5);
    m_profileRow = new QWidget;
    auto *profileLayout = new QHBoxLayout(m_profileRow);
    profileLayout->setContentsMargins(0, 0, 0, 0);
    profileLayout->setSpacing(6);
    auto *profileLabel = new QLabel(QStringLiteral("Profile"));
    profileLabel->setProperty("dim", true);
    m_profileBox = new QComboBox;
    m_profileBox->setObjectName(QStringLiteral("stepInspectorProfile"));
    m_profileBox->setToolTip(QStringLiteral("A way to time a recall, kept under a name and shared by the steps that use it. This step says only what it changes"));
    m_profileEdit = new QPushButton(QStringLiteral("Edit"));
    m_profileEdit->setObjectName(QStringLiteral("stepInspectorProfileEdit"));
    m_profileRename = new QPushButton(QStringLiteral("Rename"));
    m_profileRename->setObjectName(QStringLiteral("stepInspectorProfileRename"));
    m_profileDelete = new QPushButton(QStringLiteral("Delete"));
    m_profileDelete->setObjectName(QStringLiteral("stepInspectorProfileDelete"));
    m_profileDelete->setToolTip(QStringLiteral("Steps that use it go on with the timing they set themselves"));
    profileLayout->addWidget(profileLabel);
    profileLayout->addWidget(m_profileBox, 1);
    profileLayout->addWidget(m_profileEdit);
    profileLayout->addWidget(m_profileRename);
    profileLayout->addWidget(m_profileDelete);
    cv->addWidget(m_profileRow);
    auto *modeRow = new QHBoxLayout;
    auto *modeLabel = new QLabel(QStringLiteral("Mode"));
    modeLabel->setProperty("dim", true);
    m_modes = new SegmentedControl;
    m_modes->setObjectName(QStringLiteral("stepTimingModes"));
    m_modes->setFixedHeight(26);
    m_modes->addItem(QStringLiteral("Follow"), 0, QStringLiteral("Values with a time of their own keep it; the others take the step's time"));
    m_modes->addItem(QStringLiteral("Scale"), 1, QStringLiteral("Every stored time and delay stretched together: the longest ends at the step's time"));
    m_modes->addItem(QStringLiteral("Uniform"), 2, QStringLiteral("Every value over the step's time, without delay. Cuts stay cuts"));
    m_total = new QLabel;
    m_total->setStyleSheet(QStringLiteral("font-size:11px; color:#a4a4ae;"));
    modeRow->addWidget(modeLabel);
    modeRow->addWidget(m_modes, 1);
    modeRow->addWidget(m_total);
    cv->addLayout(modeRow);
    auto *timeRow = new QHBoxLayout;
    timeRow->setSpacing(8);
    m_secondsDot = new QLabel(QStringLiteral("○"));
    auto *secondsLabel = new QLabel(QStringLiteral("Time"));
    secondsLabel->setProperty("dim", true);
    m_seconds = new NumberBox;
    m_seconds->setObjectName(QStringLiteral("stepInspectorTime"));
    m_seconds->setRange(-0.01, 3600); // below 0: the times of several steps that differ, shown as a dash
    m_seconds->setSpecialValueText(QStringLiteral("—"));
    m_seconds->setDecimals(2);
    m_seconds->setSingleStep(0.5);
    m_seconds->setSuffix(QStringLiteral(" s"));
    m_seconds->setMaximumWidth(96);
    m_curveDot = new QLabel(QStringLiteral("○"));
    auto *curveLabel = new QLabel(QStringLiteral("Curve"));
    curveLabel->setProperty("dim", true);
    m_curve = new QToolButton;
    m_curve->setObjectName(QStringLiteral("stepInspectorCurve"));
    m_curve->setPopupMode(QToolButton::InstantPopup);
    m_curve->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_reset = new QPushButton(QStringLiteral("Reset"));
    m_reset->setObjectName(QStringLiteral("stepInspectorReset"));
    m_reset->setToolTip(QStringLiteral("Back to the content's own timing: no time, mode, curve or rule on this step"));
    timeRow->addWidget(m_secondsDot);
    timeRow->addWidget(secondsLabel);
    timeRow->addWidget(m_seconds);
    timeRow->addSpacing(6);
    timeRow->addWidget(m_curveDot);
    timeRow->addWidget(curveLabel);
    timeRow->addWidget(m_curve);
    timeRow->addStretch();
    timeRow->addWidget(m_reset);
    cv->addLayout(timeRow);
    m_help = new QLabel;
    m_help->setWordWrap(true);
    m_help->setStyleSheet(QStringLiteral("font-size:11px; color:#8f8f8f;"));
    cv->addWidget(m_help);
    top->addWidget(m_card);

    auto *filterRow = new QHBoxLayout;
    filterRow->setSpacing(6);
    m_filter = new QLineEdit;
    m_filter->setObjectName(QStringLiteral("stepInspectorFilter"));
    m_filter->setPlaceholderText(QStringLiteral("Filter values — color, blur, wash…"));
    m_filter->setClearButtonEnabled(true);
    m_setHere = new QPushButton(QStringLiteral("Set here only"));
    m_setHere->setObjectName(QStringLiteral("stepInspectorSetHere"));
    m_setHere->setCheckable(true);
    m_unfold = new QPushButton(QStringLiteral("Unfold all"));
    m_unfold->setObjectName(QStringLiteral("stepInspectorUnfold"));
    m_unfold->setCheckable(true);
    filterRow->addWidget(m_filter, 1);
    filterRow->addWidget(m_setHere);
    filterRow->addWidget(m_unfold);
    top->addLayout(filterRow);

    // The top of the page may be taller than the room left: it scrolls above the lines
    auto *topScroll = new QScrollArea;
    topScroll->setWidgetResizable(true);
    topScroll->setFrameShape(QFrame::NoFrame);
    topScroll->setWidget(m_top);
    topScroll->setObjectName(QStringLiteral("stepInspectorTop"));
    topScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    topScroll->setStyleSheet(QStringLiteral("QScrollArea { background:#1b1b1b; } #qt_scrollarea_viewport { background:#1b1b1b; }"));
    tv->addWidget(topScroll);

    // The lines
    m_lanes = new QTreeWidget;
    m_lanes->setObjectName(QStringLiteral("stepInspectorLanes"));
    m_lanes->setColumnCount(ColCount);
    m_lanes->setHeader(new RulerHeader(m_lanes));
    m_lanes->setHeaderLabels({QStringLiteral("Value"), QStringLiteral("Delay"), QStringLiteral("Time"), QStringLiteral("Curve"), QString()});
    m_lanes->setIndentation(12);
    m_lanes->setUniformRowHeights(false);
    m_lanes->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_lanes->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_lanes->setMouseTracking(true);
    m_lanes->setContextMenuPolicy(Qt::CustomContextMenu);
    // In the library the numbers are read only: a double-click goes to the values the line stands for
    connect(m_lanes, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item, int) {
        if (m_mode != Mode::Content || !item) return;
        for (int depth = 0; depth < 2 && item->data(0, RKind).toInt() < 2 && item->childCount() > 0; ++depth) item = item->child(0);
        const QString owner = item->data(0, ROwner).toString();
        const QString path = item->toolTip(0).split(QStringLiteral(", ")).value(0);
        if (!owner.isEmpty()) emit valuesRequested(owner, path);
    });
    for (int c : {ColValue, ColDelay, ColTime, ColCurve}) m_lanes->header()->setSectionResizeMode(c, QHeaderView::Fixed);
    m_lanes->setColumnWidth(ColValue, 172);
    m_lanes->setColumnWidth(ColDelay, 58);
    m_lanes->setColumnWidth(ColTime, 64);
    m_lanes->setColumnWidth(ColCurve, 40);
    m_lanes->header()->setStretchLastSection(true); // the timeline takes the rest
    auto *delegate = new LaneDelegate(m_lanes);
    delegate->commit = [this](const QModelIndex &index, double value) { commitCell(index, value); };
    m_lanes->setItemDelegate(delegate);
    m_lanes->setMinimumHeight(110);
    m_multiNote = new QLabel;
    m_multiNote->setObjectName(QStringLiteral("stepInspectorMultiNote"));
    m_multiNote->setWordWrap(true);
    m_multiNote->setAlignment(Qt::AlignCenter);
    m_multiNote->setMargin(24);
    m_multiNote->setStyleSheet(QStringLiteral("color:#8f8f8f;"));
    m_multiNote->hide();
    tv->addWidget(m_multiNote, 1);
    tv->addWidget(m_lanes, 1);

    m_bulk = new QFrame;
    m_bulk->setObjectName(QStringLiteral("bulk"));
    auto *bv = new QVBoxLayout(m_bulk);
    bv->setContentsMargins(12, 6, 12, 6);
    bv->setSpacing(4);
    auto *bulkRow = new QHBoxLayout;
    m_bulkCount = new QLabel;
    m_bulkCount->setStyleSheet(QStringLiteral("font-weight:600;"));
    auto *cut = new QPushButton(QStringLiteral("Cut"));
    cut->setObjectName(QStringLiteral("stepBulkCut"));
    cut->setToolTip(QStringLiteral("These values take no time: they jump to their value"));
    auto *fan = new QPushButton(QStringLiteral("Fan delays 0 → 1.5"));
    fan->setObjectName(QStringLiteral("stepBulkFan"));
    fan->setToolTip(QStringLiteral("Their delays spread evenly, in the order of the lines, from 0 to 1.5 s"));
    auto *reset = new QPushButton(QStringLiteral("Reset"));
    reset->setObjectName(QStringLiteral("stepBulkReset"));
    reset->setToolTip(QStringLiteral("Back to the step's timing: these values lose their rules"));
    auto *clear = new QPushButton(QStringLiteral("✕"));
    clear->setObjectName(QStringLiteral("stepBulkClear"));
    clear->setFixedWidth(26);
    bulkRow->addWidget(m_bulkCount);
    bulkRow->addStretch();
    for (QPushButton *b : {cut, fan, reset, clear}) bulkRow->addWidget(b);
    bv->addLayout(bulkRow);
    m_curveTiles = new QWidget;
    auto *tiles = new QHBoxLayout(m_curveTiles);
    tiles->setContentsMargins(0, 0, 0, 0);
    tiles->setSpacing(6);
    const QStringList names = Engine::easingNames();
    for (int i = 0; i < names.size(); ++i) {
        auto *tile = new QToolButton;
        tile->setObjectName(QStringLiteral("stepBulkCurve%1").arg(i));
        tile->setIcon(curveIcon(i));
        tile->setIconSize(QSize(28, 16));
        tile->setToolTip(names[i]);
        tile->setToolButtonStyle(Qt::ToolButtonIconOnly);
        tile->setStyleSheet(QStringLiteral("QToolButton { background:#141414; border:1px solid #363636; border-radius:5px; padding:2px 6px; }"
                                           "QToolButton:hover { border-color:#4a4a4a; }"));
        tiles->addWidget(tile);
        connect(tile, &QToolButton::clicked, this, [this, i] { setRule(selectedKeys(), [i](StepFade::Rule &r) { r.curve = i; }); });
    }
    tiles->addStretch();
    bv->addWidget(m_curveTiles);
    m_anchorRow = new QWidget;
    auto *anchors = new QHBoxLayout(m_anchorRow);
    anchors->setContentsMargins(0, 0, 0, 0);
    anchors->setSpacing(6);
    auto *anchorLabel = new QLabel(QStringLiteral("Moment"));
    anchorLabel->setProperty("dim", true);
    anchors->addWidget(anchorLabel);
    const QStringList anchorNames{QStringLiteral("Start"), QStringLiteral("Middle"), QStringLiteral("End")};
    for (int i = 0; i < anchorNames.size(); ++i) {
        auto *button = new QPushButton(anchorNames[i]);
        button->setObjectName(QStringLiteral("stepBulkAnchor%1").arg(i));
        button->setToolTip(QStringLiteral("Where the selected switches happen, in the step's fade"));
        anchors->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, i] { setRule(selectedKeys(), [i](StepFade::Rule &r) { r.anchor = i; }); });
    }
    anchors->addStretch();
    bv->addWidget(m_anchorRow);
    tv->addWidget(m_bulk);

    auto *legend = new QLabel(QStringLiteral(
        "<span style='color:#6fb9c4'>●</span> this step &nbsp; <span style='color:#6fb9c4'>○</span> its category &nbsp; "
        "<span style='color:#5b6b8c'>●</span> step timing &nbsp; <span style='color:#5a5a63'>○</span> as stored"));
    legend->setObjectName(QStringLiteral("legend"));
    legend->setStyleSheet(QStringLiteral("font-size:10px; color:#a4a4ae; padding:6px 12px;"));
    tv->addWidget(legend);
    m_pages->addWidget(m_timing);

    // ---- The content page: what it holds against the show (or against another), read only; the ✎ Edit button opens its sheet
    m_valuePage = new QWidget;
    m_valuePage->setObjectName(QStringLiteral("stepInspectorContent"));
    m_valueLayout = new QVBoxLayout(m_valuePage);
    m_valueLayout->setContentsMargins(0, 0, 0, 0);
    m_valueLayout->setSpacing(0);
    // The editing banner: it says that the snapshot or the preset itself is being changed, and for whom
    m_editBanner = new QFrame;
    m_editBanner->setObjectName(QStringLiteral("stepEditBanner"));
    auto *editLayout = new QVBoxLayout(m_editBanner);
    editLayout->setContentsMargins(12, 9, 12, 9);
    editLayout->setSpacing(7);
    m_editTitle = new QLabel;
    m_editTitle->setObjectName(QStringLiteral("stepEditTitle"));
    m_editNote = new QLabel;
    m_editNote->setObjectName(QStringLiteral("stepEditNote"));
    m_editNote->setWordWrap(true);
    auto *editButtons = new QHBoxLayout;
    editButtons->setSpacing(8);
    m_editCopy = new QPushButton(QStringLiteral("⧉  Make a copy for this step only"));
    m_editCopy->setObjectName(QStringLiteral("stepEditCopy"));
    auto *done = new QPushButton(QStringLiteral("Done"));
    done->setObjectName(QStringLiteral("stepEditDone"));
    done->setToolTip(QStringLiteral("Back to the comparison (Esc)"));
    editButtons->addWidget(m_editCopy);
    editButtons->addStretch();
    editButtons->addWidget(done);
    editLayout->addWidget(m_editTitle);
    editLayout->addWidget(m_editNote);
    editLayout->addLayout(editButtons);
    m_valueLayout->addWidget(m_editBanner);
    connect(m_editCopy, &QPushButton::clicked, this, [this] { m_sequences->makeLocalCopy(); });
    connect(done, &QPushButton::clicked, this, [this] { setEditing(false); });
    // What it is compared with, and how
    m_compareRow = new QWidget;
    m_compareRow->setObjectName(QStringLiteral("stepCompareRow"));
    auto *compareLayout = new QHBoxLayout(m_compareRow);
    compareLayout->setContentsMargins(12, 8, 12, 8);
    compareLayout->setSpacing(8);
    auto *compareLabel = new QLabel(QStringLiteral("COMPARE WITH"));
    compareLabel->setStyleSheet(QStringLiteral("font-size:10px; font-weight:600; letter-spacing:1px; color:#8f8f8f;"));
    m_compareStep = new SegmentedControl; // a step: the show, the step before, another
    m_compareStep->setObjectName(QStringLiteral("stepCompare"));
    m_compareStep->addItem(QStringLiteral("Live"), 0, QStringLiteral("The show as it is now"));
    m_compareStep->addItem(QStringLiteral("Step before"), 1, QStringLiteral("The content of the step before this one"));
    m_compareStep->addItem(QStringLiteral("Other ▾"), 2, QStringLiteral("Another snapshot or preset of the library"));
    m_compareLibrary = new SegmentedControl; // the library: the show, or another
    m_compareLibrary->setObjectName(QStringLiteral("libraryCompare"));
    m_compareLibrary->addItem(QStringLiteral("Live"), 0, QStringLiteral("The show as it is now"));
    m_compareLibrary->addItem(QStringLiteral("Other ▾"), 2, QStringLiteral("Another snapshot or preset of the library"));
    m_diffOnly = new QPushButton(QStringLiteral("Differences only"));
    m_diffOnly->setObjectName(QStringLiteral("stepDiffOnly"));
    m_diffOnly->setCheckable(true);
    m_diffOnly->setChecked(true);
    m_diffOnly->setToolTip(QStringLiteral("Only the values that differ; the others are counted below"));
    m_editToggle = new QPushButton(QStringLiteral("✎  Edit"));
    m_editToggle->setObjectName(QStringLiteral("stepEditToggle"));
    m_editToggle->setToolTip(QStringLiteral("Change its values: the snapshot or preset itself changes"));
    compareLayout->addWidget(compareLabel);
    compareLayout->addWidget(m_compareStep);
    compareLayout->addWidget(m_compareLibrary);
    compareLayout->addStretch();
    compareLayout->addWidget(m_diffOnly);
    compareLayout->addWidget(m_editToggle);
    m_valueLayout->addWidget(m_compareRow);
    m_contentPages = new QStackedWidget;
    m_contentPages->setObjectName(QStringLiteral("stepContentPages"));
    // The comparison: the values of what it holds, group by group; those that differ marked in orange
    m_compareTree = new QTreeWidget;
    m_compareTree->setObjectName(QStringLiteral("stepContentCompare"));
    m_compareTree->setColumnCount(3);
    m_compareTree->setHeaderLabels({QStringLiteral("Value"), QStringLiteral("This"), QStringLiteral("Live")});
    m_compareTree->setRootIsDecorated(false);
    m_compareTree->setIndentation(0);
    m_compareTree->setUniformRowHeights(true);
    m_compareTree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_compareTree->setSelectionMode(QAbstractItemView::NoSelection);
    m_compareTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_compareTree->setFrameShape(QFrame::NoFrame);
    m_compareTree->setItemDelegate(new CompareRowDelegate(m_compareTree));
    m_compareTree->header()->setStretchLastSection(false);
    m_compareTree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_compareTree->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_compareTree->header()->setSectionResizeMode(2, QHeaderView::Fixed);
    m_compareTree->header()->resizeSection(1, 100);
    m_compareTree->header()->resizeSection(2, 100);
    m_compareTree->header()->setSectionsMovable(false);
    m_comparePage = new QWidget;
    m_comparePage->setObjectName(QStringLiteral("stepContentComparePage"));
    auto *comparePageLayout = new QVBoxLayout(m_comparePage);
    comparePageLayout->setContentsMargins(0, 0, 0, 0);
    comparePageLayout->setSpacing(0);
    comparePageLayout->addWidget(m_compareTree, 1);
    m_hiddenRow = new QWidget;
    m_hiddenRow->setObjectName(QStringLiteral("stepHiddenRow"));
    auto *hiddenLayout = new QHBoxLayout(m_hiddenRow);
    hiddenLayout->setContentsMargins(14, 8, 14, 8);
    m_hiddenText = new QLabel;
    m_hiddenText->setStyleSheet(QStringLiteral("color:#8f8f8f; font-size:11.5px;"));
    auto *showAll = new QPushButton(QStringLiteral("Show"));
    showAll->setObjectName(QStringLiteral("stepShowAll"));
    showAll->setFlat(true);
    showAll->setCursor(Qt::PointingHandCursor);
    showAll->setStyleSheet(QStringLiteral("QPushButton { color:#9fd6de; border:0; background:transparent; padding:0; }"));
    connect(showAll, &QPushButton::clicked, this, [this] { m_diffOnly->setChecked(false); refresh(); });
    hiddenLayout->addWidget(m_hiddenText);
    hiddenLayout->addWidget(showAll);
    hiddenLayout->addStretch();
    comparePageLayout->addWidget(m_hiddenRow);
    m_contentPages->addWidget(m_comparePage);
    m_valueSplit = new QSplitter(Qt::Vertical); // the sheet, when the content is edited
    m_valueSplit->setObjectName(QStringLiteral("stepInspectorValueSplit"));
    m_valueSplit->setChildrenCollapsible(false);
    m_contentPages->addWidget(m_valueSplit);
    m_valueLayout->addWidget(m_contentPages, 1);
    connect(m_compareStep, &SegmentedControl::activated, this, [this](int i) { chooseCompare(m_compareStep->itemData(i).toInt()); });
    connect(m_compareLibrary, &SegmentedControl::activated, this, [this](int i) { chooseCompare(m_compareLibrary->itemData(i).toInt()); });
    connect(m_diffOnly, &QPushButton::toggled, this, [this] { if (!m_filling) refresh(); });
    connect(m_editToggle, &QPushButton::clicked, this, [this] { setEditing(!m_editing); });
    m_pages->addWidget(m_valuePage);
    // The show moves under it: the comparison follows (twice a second, only when it is on view)
    auto *live = new QTimer(this);
    live->setInterval(500);
    connect(live, &QTimer::timeout, this, [this] { if (isVisible() && m_valid && !m_multi && m_mode != Mode::Profile && !m_editing) refreshLive(); });
    live->start();

    // ---- Nothing to show
    m_placeholder = new QLabel;
    m_placeholder->setObjectName(QStringLiteral("stepInspectorPlaceholder"));
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);
    m_placeholder->setMargin(24);
    m_placeholder->setStyleSheet(QStringLiteral("color:#8f8f8f;"));
    m_pages->addWidget(m_placeholder);

    // ---- Wiring
    connect(m_tabs, &QTabBar::currentChanged, this, [this] { refresh(); });
    connect(m_usedIn, &QPushButton::clicked, this, [this] {
        if (!m_valid) return;
        emit contentRequested(m_preset, m_id); // the library, in the rail, on its row
        showContent(m_preset, m_id);
    });
    connect(m_modes, &SegmentedControl::activated, this, [this](int mode) {
        if (!editable() || m_filling) return;
        editEach([&](StepFade &f, bool preset, quint64 id) {
            f.mode = StepFade::Mode(mode);
            f.modeSet = mode != 0 || f.profile != 0; // Follow chosen over a profile's Scale is the step's own
            // Scale and Uniform say nothing without a time: it starts from the content's whole length
            if (mode != 0 && id != 0 && m_engine->sequencer().resolvedFade(f).seconds < 0)
                f.seconds = mode == 1 ? storedLengthOf(preset, id) : storedFadeOf(preset, id);
        });
    });
    connect(m_seconds, &QAbstractSpinBox::editingFinished, this, [this] {
        if (!editable() || m_filling) return;
        m_seconds->interpretText();
        const double v = m_seconds->value();
        if (v < 0) return; // the dash: several times that differ, left as they are
        const double shown = m_resolved.seconds >= 0 ? m_resolved.seconds : m_storedFade;
        if (!m_multi && m_mode == Mode::Step && m_fade.seconds < 0 && std::abs(v - shown) < 1e-9) return; // untouched: still the profile's or the content's
        edit([&](StepFade &f) { f.seconds = v; });
    });
    connect(m_reset, &QPushButton::clicked, this, [this] {
        edit([](StepFade &f) { // what the step sets itself goes; its profile stays
            const quint64 profile = f.profile;
            f = StepFade();
            f.profile = profile;
        });
    });
    connect(m_profileBox, &QComboBox::activated, this, [this](int index) {
        if (m_filling || !editable()) return;
        const QVariant id = m_profileBox->itemData(index);
        if (id.toLongLong() < 0) newProfileFromStep();
        else chooseProfile(quint64(id.toULongLong()));
    });
    connect(m_profileEdit, &QPushButton::clicked, this, [this] { if (m_fade.profile) showProfile(m_fade.profile); });
    connect(m_profileRename, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, QStringLiteral("Timing profile"), QStringLiteral("Name"), QLineEdit::Normal, m_name, &ok).trimmed();
        if (!ok || name.isEmpty() || name == m_name) return;
        auto list = m_engine->sequencer().profiles();
        for (auto &p : list) if (p.id == m_profileId) p.name = ss(name);
        m_sequences->setProfiles(list, QStringLiteral("Rename Timing Profile"));
    });
    connect(m_profileDelete, &QPushButton::clicked, this, [this] {
        auto list = m_engine->sequencer().profiles();
        list.erase(std::remove_if(list.begin(), list.end(), [&](const auto &p) { return p.id == m_profileId; }), list.end());
        m_sequences->setProfiles(list, QStringLiteral("Delete Timing Profile"));
        showStep();
    });
    auto *curveMenu = new QMenu(m_curve);
    m_curve->setMenu(curveMenu);
    connect(curveMenu, &QMenu::aboutToShow, this, [this, curveMenu] {
        curveMenu->clear();
        QAction *stored = curveMenu->addAction(QStringLiteral("As stored"));
        stored->setCheckable(true);
        stored->setChecked(m_fade.curve < 0);
        connect(stored, &QAction::triggered, this, [this] { edit([](StepFade &f) { f.curve = -1; }); });
        const QStringList names = Engine::easingNames();
        for (int i = 0; i < names.size(); ++i) {
            QAction *a = curveMenu->addAction(curveIcon(i), names[i]);
            a->setCheckable(true);
            a->setChecked(m_fade.curve == i);
            connect(a, &QAction::triggered, this, [this, i] { edit([i](StepFade &f) { f.curve = i; }); });
        }
    });
    connect(m_filter, &QLineEdit::textChanged, this, [this] { fillLanes(); });
    connect(m_setHere, &QPushButton::toggled, this, [this] { fillLanes(); });
    connect(m_unfold, &QPushButton::toggled, this, [this](bool on) {
        m_unfoldAll = on;
        m_unfold->setText(on ? QStringLiteral("Fold all") : QStringLiteral("Unfold all"));
        fillLanes();
    });
    connect(m_lanes, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *it) {
        if (m_filling || it->data(0, RKind).toInt() != 1) return;
        const QString key = it->data(0, ROwner).toString() + '|' + it->data(0, RCat).toString();
        m_open.insert(key);
        m_shut.remove(key);
    });
    connect(m_lanes, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem *it) {
        if (m_filling || it->data(0, RKind).toInt() != 1) return;
        const QString key = it->data(0, ROwner).toString() + '|' + it->data(0, RCat).toString();
        m_open.remove(key);
        m_shut.insert(key);
    });
    connect(m_lanes, &QTreeWidget::itemSelectionChanged, this, [this] { updateBulk(); });
    connect(m_lanes, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *it, int column) {
        if (!editable() || it->data(0, RKind).toInt() == 0 || (column != ColCurve && column != ColTime)) return;
        const bool moment = it->data(0, RMoment).toBool();
        if ((column == ColCurve) == moment) return; // a moment has an anchor to choose, not a curve; a value, a curve, not an anchor
        const QString key = it->data(0, RKind).toInt() == 1 ? it->data(0, ROwner).toString() + "/cat:" + it->data(0, RCat).toString()
                                                              : it->data(0, RKey).toString();
        if (column == ColTime) chooseAnchor({key}, QCursor::pos());
        else chooseCurve({key}, QCursor::pos());
    });
    connect(m_lanes, &QWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        if (!editable()) return;
        const QList<QTreeWidgetItem *> items = m_lanes->selectedItems();
        if (items.isEmpty()) return;
        QMenu menu;
        menu.addAction(QStringLiteral("Cut"), this, [this] { setRule(selectedKeys(), [](StepFade::Rule &r) { r.time = 0; }); });
        menu.addAction(QStringLiteral("Back to the step's timing"), this, [this, items] { resetKeys(items); });
        bool categories = false;
        for (QTreeWidgetItem *it : items) categories = categories || it->data(0, RKind).toInt() == 1;
        if (categories && m_mode == Mode::Step)
            menu.addAction(QStringLiteral("Same for every layer"), this, [this, items] {
                edit([&](StepFade &f) {
                    for (QTreeWidgetItem *it : items) {
                        if (it->data(0, RKind).toInt() != 1) continue;
                        const QString layerKey = it->data(0, ROwner).toString() + "/cat:" + it->data(0, RCat).toString();
                        const auto found = f.rules.find(ss(layerKey));
                        if (found == f.rules.end()) continue;
                        f.rules[ss("*/cat:" + it->data(0, RCat).toString())] = found->second; // the category's, for every layer
                        f.rules.erase(ss(layerKey));
                    }
                });
            });
        menu.exec(m_lanes->viewport()->mapToGlobal(at));
    });
    connect(cut, &QPushButton::clicked, this, [this] { setRule(selectedKeys(), [](StepFade::Rule &r) { r.time = 0; }); });
    connect(fan, &QPushButton::clicked, this, [this] {
        const QStringList keys = selectedKeys();
        edit([&](StepFade &f) {
            for (int i = 0; i < keys.size(); ++i)
                f.rules[ss(keys[i])].delay = keys.size() > 1 ? std::round(i * 1.5 / (keys.size() - 1) * 100) / 100 : 0;
        });
    });
    connect(reset, &QPushButton::clicked, this, [this] { resetKeys(m_lanes->selectedItems()); });
    connect(clear, &QPushButton::clicked, this, [this] { m_lanes->clearSelection(); });
}

// ---------------------------------------------------------------------------
// What it shows

void StepInspector::showStep()
{
    if (m_mode != Mode::Step) { // from the library or a profile: the timing first
        QSignalBlocker blocker(m_tabs);
        m_tabs->setCurrentIndex(0);
        m_editing = false;
    }
    m_mode = Mode::Step;
    refresh();
}

void StepInspector::showProfile(quint64 id)
{
    m_mode = Mode::Profile;
    m_profileId = id;
    refresh();
}

void StepInspector::showContent(bool preset, quint64 id)
{
    if (m_holdStep) return; // the Edit view chose it in the library: the inspector stays on the step
    if (m_mode != Mode::Content || m_preset != preset || m_id != id) m_editing = false; // another content: read only first
    m_mode = Mode::Content;
    m_preset = preset;
    m_id = id;
    QSignalBlocker blocker(m_tabs);
    m_tabs->setCurrentIndex(1); // a row of the library: what it holds, its sheet (the timing is the other tab)
    refresh();
}

void StepInspector::showValue()
{
    if (m_mode != Mode::Content) return;
    m_editing = true; // a value was chosen in the sheet: it is being edited
    m_tabs->setTabVisible(1, true);
    m_tabs->setCurrentIndex(1); // refreshes
}

void StepInspector::setValuePanels(QWidget *sheet)
{
    if (!m_valueSplit) return;
    for (QWidget *panel : {sheet})
        if (panel) {
            m_valueSplit->addWidget(panel);
            panel->show();
        }
    m_valueSplit->setStretchFactor(0, 4); // the sheet has the room; the editor takes what it needs, and the handle moves it
}

void StepInspector::load()
{
    m_valid = false;
    m_multi = false;
    if (m_mode == Mode::Step) {
        m_selected = m_sequences->selectedFadeSteps();
        if (m_selected.size() > 1) { // several: what they share is set together, their lines are per step
            m_multi = true;
            m_valid = true;
            m_fade = m_selected.front().fade;
            m_resolved = m_fade;
            m_report = Engine::StepTimingReport();
            m_name = QStringLiteral("Several steps");
            m_chip = QStringLiteral("×%1").arg(m_selected.size());
            m_number.clear();
            return;
        }
        const SequenceWindow::CurrentStep cs = m_sequences->currentStep();
        if (!cs.valid) return;
        m_preset = cs.preset != 0;
        m_id = m_preset ? cs.preset : cs.snapshot;
        m_fade = cs.fade;
        m_resolved = m_engine->sequencer().resolvedFade(m_fade);
        m_number = cs.number;
        m_prevSnapshot = cs.prevSnapshot;
        m_prevPreset = cs.prevPreset;
    } else if (m_mode == Mode::Content) {
        m_fade = StepFade();
        m_resolved = StepFade();
        m_number.clear();
    } else if (m_mode == Mode::Profile) {
        const auto list = m_engine->sequencer().profiles();
        const auto found = std::find_if(list.begin(), list.end(), [&](const auto &p) { return p.id == m_profileId; });
        if (found == list.end()) return;
        m_name = qs(found->name);
        m_chip = QStringLiteral("PR");
        m_fade = found->fade;
        m_resolved = found->fade;
        m_report = Engine::StepTimingReport();
        m_number.clear();
        m_valid = true;
        return;
    } else {
        return;
    }
    if (m_preset) {
        const int i = m_engine->indexOfPreset(m_id);
        if (i < 0) return;
        const Engine::Preset p = m_engine->preset(i);
        m_name = p.name;
        m_chip = QStringLiteral("P%1").arg(i + 1);
        m_storedFade = p.fade;
        m_storedLength = Engine::presetLength(p);
        m_report = m_engine->stepTiming(p, m_resolved);
    } else {
        const int i = m_engine->indexOfSnapshot(m_id);
        if (i < 0) return;
        const Engine::Snapshot s = m_engine->snapshot(i);
        m_name = s.name;
        m_chip = QStringLiteral("S%1").arg(i + 1);
        m_storedFade = s.fade;
        m_storedLength = Engine::snapshotLength(s);
        m_report = m_engine->stepTiming(s, m_resolved);
    }
    m_valid = true;
}

void StepInspector::refresh()
{
    if (m_filling) return;
    m_filling = true;
    load();
    fillHeader();
    if (m_valid && !m_multi && m_mode != Mode::Profile) {
        computeCompare();
        updateVs();
    }
    if (!m_valid) {
        m_placeholder->setText(m_mode == Mode::Step ? QStringLiteral("The step selected in the list does not recall a snapshot or a preset.")
                               : m_mode == Mode::Profile ? QStringLiteral("This timing profile no longer exists.")
                                                         : QStringLiteral("Select a step in the list, or a snapshot or a preset in the library."));
        m_pages->setCurrentWidget(m_placeholder);
    } else if (m_mode == Mode::Profile) {
        m_tabs->setCurrentIndex(0);
        fillCard();
        fillUsage();
        fillProfileLines();
        m_pages->setCurrentWidget(m_timing);
        if (auto *top = findChild<QScrollArea *>(QStringLiteral("stepInspectorTop")))
            top->setFixedHeight(std::min(std::max(120, height() * 45 / 100), m_top->sizeHint().height() + 2));
    } else if (m_multi) {
        m_tabs->setCurrentIndex(0);
        fillCard();
        fillUsage();
        m_pages->setCurrentWidget(m_timing);
        if (auto *top = findChild<QScrollArea *>(QStringLiteral("stepInspectorTop")))
            top->setFixedHeight(std::min(std::max(120, height() * 45 / 100), m_top->sizeHint().height() + 2));
    } else if (m_tabs->currentIndex() == 1) {
        fillContentTab();
        m_pages->setCurrentWidget(m_valuePage);
    } else {
        fillCard();
        fillUsage();
        fillLanes();
        m_pages->setCurrentWidget(m_timing);
        // The card and the filter take what they need, up to a part of the height: above it they scroll over the lines
        if (auto *top = findChild<QScrollArea *>(QStringLiteral("stepInspectorTop")))
            top->setFixedHeight(std::min(std::max(120, height() * 45 / 100), m_top->sizeHint().height() + 2));
    }
    m_filling = false;
}

void StepInspector::fillHeader()
{
    // The second tab is the content: the library's (Value) or a step's (Content); a profile has none
    m_tabs->setTabVisible(1, (m_mode == Mode::Content || (m_mode == Mode::Step && !m_multi)) && m_valid);
    m_tabs->setTabText(1, m_mode == Mode::Step ? QStringLiteral("Content") : QStringLiteral("Value"));
    if (!m_tabs->isTabVisible(1) && m_tabs->currentIndex() == 1) m_tabs->setCurrentIndex(0);
    const bool step = m_mode == Mode::Step && m_valid;
    auto paintBand = [this](const QColor &c, const QString &kind, const QString &name, const QString &scope) {
        const QString rgb = QStringLiteral("%1,%2,%3").arg(c.red()).arg(c.green()).arg(c.blue());
        m_band->setStyleSheet(QStringLiteral("#stepBand { background: rgba(%1,42); border-left: 8px solid rgb(%1); border-bottom: 1px solid #2c2c2c; }").arg(rgb));
        m_crumb->setText(kind);
        m_crumb->setStyleSheet(QStringLiteral("font-family:'JetBrains Mono',Menlo,monospace; font-size:17px; font-weight:700; letter-spacing:1px; color:%1;").arg(c.lighter(135).name()));
        m_nameLabel->setText(name);
        m_scope->setText(scope);
        m_scope->setStyleSheet(QStringLiteral("font-size:11.5px; color:%1;").arg(c.lighter(135).name()));
    };
    m_bandPlay->hide();
    m_recalls->hide();
    m_vsBar->hide();
    if (!m_valid) {
        paintBand(QColor(0x8f, 0x8f, 0x8f), QStringLiteral("TIMING"), QString(), QStringLiteral("Select a step, or a snapshot or a preset in the library"));
        m_usedIn->hide();
        m_copyHere->hide();
        m_tabs->setEnabled(false);
        return;
    }
    const auto current = m_engine->sequencer().sequence(m_engine->sequencer().current());
    if (m_mode == Mode::Profile) {
        paintBand(QColor(0xe8, 0xa0, 0x90), QStringLiteral("PROFILE %1").arg(m_chip), m_name, QStringLiteral("Timing profile, shared by the steps that use it"));
        m_usedIn->hide();
        m_copyHere->hide();
        m_tabs->setEnabled(false);
        return;
    }
    m_tabs->setEnabled(!m_multi);
    if (m_multi) {
        paintBand(QColor(0x7b, 0xa2, 0xd8), QStringLiteral("%1 STEPS").arg(m_selected.size()), qs(current.name), QStringLiteral("Editing their timing together"));
        m_usedIn->hide();
        m_copyHere->hide();
        return;
    }
    const QColor kind = theme::cueColor(m_preset ? theme::CueKind::Preset : theme::CueKind::Snapshot);
    const size_t uses = usagesOf(m_preset, m_id).size();
    if (step) {
        paintBand(QColor(0x7b, 0xa2, 0xd8), QStringLiteral("STEP %1").arg(m_number), m_name, QStringLiteral("%1 — editing this step").arg(qs(current.name)));
        m_recalls->show();
        const QString tint = QStringLiteral("%1,%2,%3").arg(kind.red()).arg(kind.green()).arg(kind.blue());
        m_usedIn->setStyleSheet(QStringLiteral("QPushButton { color:%1; background:rgba(%2,40); border:1px solid rgba(%2,130); border-radius:6px; padding:3px 9px; }"
                                               "QPushButton:hover { background:rgba(%2,70); }").arg(kind.lighter(150).name(), tint));
        m_usedIn->setText(QStringLiteral("%1  %2%3  ↗").arg(m_chip, m_name, uses > 1 ? QStringLiteral(" · used by %1 steps").arg(uses) : QString()));
        m_usedIn->show();
        m_copyHere->setVisible(uses > 1); // shared with others: a copy of its own is offered
    } else {
        paintBand(kind, (m_preset ? QStringLiteral("PRESET %1") : QStringLiteral("SNAPSHOT %1")).arg(m_chip), m_name,
                  QStringLiteral("In the library — editing the %1 itself").arg(m_preset ? QStringLiteral("preset") : QStringLiteral("snapshot")));
        m_bandPlay->show();
        m_usedIn->hide();
        m_copyHere->hide();
    }
}

std::vector<StepInspector::Usage> StepInspector::usagesOf(bool preset, quint64 id) const
{
    std::vector<Usage> out;
    auto &sequencer = m_engine->sequencer();
    for (int s = 0; s < sequencer.count(); ++s) {
        const Sequencer::Sequence sequence = sequencer.sequence(s);
        auto text = [&](const Sequencer::Step &st, const QString &number) {
            const QString mode = st.fade.mode == StepFade::Mode::Scale ? QStringLiteral("Scale") : st.fade.mode == StepFade::Mode::Uniform ? QStringLiteral("Uniform") : QStringLiteral("Follow");
            const double length = sequencer.stepDuration(st);
            const int rules = int(st.fade.rules.size());
            return QStringLiteral("%1 · step %2 — %3%4 · %5 s%6")
                .arg(qs(sequence.name), number, mode, st.fade.seconds >= 0 ? QStringLiteral(" %1 s").arg(secondsText(st.fade.seconds)) : QString(),
                     secondsText(length), rules ? QStringLiteral(" · %1 rule%2").arg(rules).arg(rules > 1 ? "s" : "") : QString());
        };
        for (int i = 0; i < int(sequence.steps.size()); ++i) {
            const Sequencer::Step &st = sequence.steps[size_t(i)];
            if ((preset ? st.preset : st.snapshot) == id) out.push_back({s, i, -1, text(st, QString::number(i + 1))});
            for (int a = 0; a < int(st.actions.size()); ++a)
                if ((preset ? st.actions[size_t(a)].preset : st.actions[size_t(a)].snapshot) == id)
                    out.push_back({s, i, a, text(st.actions[size_t(a)], QStringLiteral("%1.%2").arg(i + 1).arg(a + 1))});
        }
    }
    return out;
}

std::vector<StepInspector::Usage> StepInspector::profileUsages(quint64 id) const
{
    std::vector<Usage> out;
    auto &sequencer = m_engine->sequencer();
    for (int s = 0; s < sequencer.count(); ++s) {
        const Sequencer::Sequence sequence = sequencer.sequence(s);
        auto text = [&](const Sequencer::Step &st, const QString &number) {
            const QString what = st.preset ? QStringLiteral("preset") : QStringLiteral("snapshot");
            const int own = int(st.fade.rules.size()) + (st.fade.seconds >= 0) + (st.fade.curve >= 0) + st.fade.modeSet;
            return QStringLiteral("%1 · step %2 — %3 · %4 s%5").arg(qs(sequence.name), number, what, secondsText(sequencer.stepDuration(st)),
                                                              own ? QStringLiteral(" · %1 exception%2").arg(own).arg(own > 1 ? "s" : "") : QString());
        };
        for (int i = 0; i < int(sequence.steps.size()); ++i) {
            const Sequencer::Step &st = sequence.steps[size_t(i)];
            if (st.fade.profile == id) out.push_back({s, i, -1, text(st, QString::number(i + 1))});
            for (int a = 0; a < int(st.actions.size()); ++a)
                if (st.actions[size_t(a)].fade.profile == id) out.push_back({s, i, a, text(st.actions[size_t(a)], QStringLiteral("%1.%2").arg(i + 1).arg(a + 1))});
        }
    }
    return out;
}

void StepInspector::fillUsage()
{
    const bool content = (m_mode == Mode::Content || m_mode == Mode::Profile) && !m_multi;
    m_usage->setVisible(content);
    if (!content) return;
    m_usage->clear();
    for (const Usage &u : m_mode == Mode::Profile ? profileUsages(m_profileId) : usagesOf(m_preset, m_id)) {
        auto *item = new QListWidgetItem(u.text, m_usage);
        item->setData(Qt::UserRole, QVariantList{u.sequence, u.step, u.action});
    }
    if (m_usage->count() == 0) {
        auto *item = new QListWidgetItem(QStringLiteral("Not used by any step yet"), m_usage);
        item->setFlags(Qt::NoItemFlags);
    }
    m_usage->setFixedHeight(std::min(110, 12 + 24 * m_usage->count())); // as many lines as there are steps, up to a few
}

void StepInspector::fillCard()
{
    const bool step = editable();
    const bool profile = m_mode == Mode::Profile;
    m_card->setVisible(step);
    m_banner->setVisible(step && !m_multi && !profile && !m_report.orphans.isEmpty());
    const bool lines = !m_multi; // several steps: no lines, they differ from one content to another
    m_lanes->setVisible(lines);
    m_filter->setVisible(lines && !profile);
    m_setHere->setVisible(lines && step && !profile);
    m_unfold->setVisible(lines && !profile);
    m_multiNote->setVisible(m_multi);
    m_total->setVisible(lines && !profile);
    // The step's profile: a choice, and its editor; in the editor, its name
    m_profileRow->setVisible(step);
    m_profileBox->setVisible(!profile);
    m_profileEdit->setVisible(!profile && !m_multi && m_fade.profile != 0);
    m_profileRename->setVisible(profile);
    m_profileDelete->setVisible(profile);
    if (step && !profile) fillProfileRow();
    if (!step) return;
    if (profile) { // a profile's own timing: what a step that uses it takes
        {
            QSignalBlocker b1(m_modes), b2(m_seconds);
            m_modes->setCurrentIndex(int(m_fade.mode));
            m_seconds->setValue(m_fade.seconds >= 0 ? m_fade.seconds : -0.01);
        }
        m_seconds->setStyleSheet(QString());
        const QStringList names = Engine::easingNames();
        m_curve->setText(m_fade.curve >= 0 && m_fade.curve < names.size() ? names[m_fade.curve] : QStringLiteral("As stored"));
        m_curve->setIcon(m_fade.curve >= 0 ? curveIcon(m_fade.curve) : QIcon());
        m_secondsDot->setText(m_fade.seconds >= 0 ? QStringLiteral("●") : QStringLiteral("○"));
        m_curveDot->setText(m_fade.curve >= 0 ? QStringLiteral("●") : QStringLiteral("○"));
        m_reset->hide();
        m_help->setText(QStringLiteral("What a step that uses this profile takes: a mode, a time and a curve, and rules for a category on every layer. "
                                       "Each step may change what it wants; changing it here changes every step that has not."));
        return;
    }
    if (m_multi) {
        bool sameMode = true, sameSeconds = true, sameCurve = true;
        for (const auto &c : m_selected) {
            sameMode = sameMode && c.fade.mode == m_fade.mode;
            sameSeconds = sameSeconds && std::abs(c.fade.seconds - m_fade.seconds) < 1e-9;
            sameCurve = sameCurve && c.fade.curve == m_fade.curve;
        }
        {
            QSignalBlocker b1(m_modes), b2(m_seconds);
            if (sameMode) m_modes->setCurrentIndex(int(m_fade.mode)); else m_modes->clearCurrent();
            m_seconds->setValue(!sameSeconds ? -0.01 : m_fade.seconds >= 0 ? m_fade.seconds : storedFadeOf(m_selected.front().preset != 0, m_selected.front().preset ? m_selected.front().preset : m_selected.front().snapshot));
        }
        m_seconds->setStyleSheet(QString());
        const QStringList names = Engine::easingNames();
        m_curve->setText(!sameCurve ? QStringLiteral("—") : m_fade.curve >= 0 && m_fade.curve < names.size() ? names[m_fade.curve] : QStringLiteral("As stored"));
        m_curve->setIcon(sameCurve && m_fade.curve >= 0 ? curveIcon(m_fade.curve) : QIcon());
        m_secondsDot->setText(sameSeconds && m_fade.seconds >= 0 ? QStringLiteral("●") : QStringLiteral("○"));
        m_curveDot->setText(sameCurve && m_fade.curve >= 0 ? QStringLiteral("●") : QStringLiteral("○"));
        bool any = false;
        for (const auto &c : m_selected) any = any || !c.fade.isDefault();
        m_reset->setVisible(any);
        m_help->setText(QStringLiteral("%1 steps selected — “—” where they differ. A mode, a time or a curve chosen here is set on each one; "
                                       "their lines are per step: open one step to set them.").arg(m_selected.size()));
        m_multiNote->setText(QStringLiteral("The values of each step differ: select a single step to see and set its lines."));
        return;
    }
    {
        QSignalBlocker b1(m_modes), b2(m_seconds);
        m_modes->setCurrentIndex(int(m_resolved.mode));
        m_seconds->setValue(m_resolved.seconds >= 0 ? m_resolved.seconds : m_storedFade);
    }
    // Where each comes from: this step's own (teal), its profile's (the step timing's blue), the content's (grey, italic)
    auto dot = [](bool own, bool profile) {
        return own ? QStringLiteral("color:#6fb9c4; font-size:9px;") : profile ? QStringLiteral("color:#5b6b8c; font-size:9px;") : QStringLiteral("color:#5a5a63; font-size:9px;");
    };
    const bool secondsOwn = m_fade.seconds >= 0, secondsProfile = !secondsOwn && m_resolved.seconds >= 0;
    const bool curveOwn = m_fade.curve >= 0, curveProfile = !curveOwn && m_resolved.curve >= 0;
    m_seconds->setStyleSheet(secondsOwn || secondsProfile ? QString() : QStringLiteral("QDoubleSpinBox { color:#8f8f8f; font-style:italic; }"));
    m_secondsDot->setText(secondsOwn || secondsProfile ? QStringLiteral("●") : QStringLiteral("○"));
    m_secondsDot->setStyleSheet(dot(secondsOwn, secondsProfile));
    m_curveDot->setText(curveOwn || curveProfile ? QStringLiteral("●") : QStringLiteral("○"));
    m_curveDot->setStyleSheet(dot(curveOwn, curveProfile));
    const QStringList names = Engine::easingNames();
    m_curve->setText(m_resolved.curve >= 0 && m_resolved.curve < names.size() ? names[m_resolved.curve] : QStringLiteral("As stored"));
    m_curve->setIcon(m_resolved.curve >= 0 ? curveIcon(m_resolved.curve) : QIcon());
    m_total->setText(QStringLiteral("Ends at <b>%1 s</b>").arg(secondsText(m_report.length)));
    const QString time = secondsText(m_report.fade);
    m_help->setText(m_resolved.mode == StepFade::Mode::Follow
                        ? QStringLiteral("Follow — as stored: values with a time of their own keep it, the others take %1 s.").arg(time)
                    : m_resolved.mode == StepFade::Mode::Scale
                        ? QStringLiteral("Scale — every stored time and delay stretched together: the longest ends at %1 s. Cuts stay cuts.").arg(secondsText(m_report.length))
                        : QStringLiteral("Uniform — every value over %1 s, without delay. Cuts stay cuts.").arg(time));
    {
        StepFade onlyProfile;
        onlyProfile.profile = m_fade.profile;
        m_reset->setVisible(m_fade != onlyProfile);
        m_reset->setText(m_fade.profile ? QStringLiteral("Back to the profile") : QStringLiteral("Reset"));
    }
    QStringList lost;
    for (const QString &key : m_report.orphans) lost << shortKey(key);
    m_bannerText->setText(QStringLiteral("%1 on this step no longer match anything in the content: %2. Kept in case they come back.")
                              .arg(m_report.orphans.size() == 1 ? QStringLiteral("1 rule") : QStringLiteral("%1 rules").arg(m_report.orphans.size()), lost.join(QStringLiteral(", "))));
}

double StepInspector::scaleSeconds() const
{
    static const double steps[] = {0.5, 1, 2, 4, 6, 8, 10, 12, 16, 20, 24, 32, 40};
    for (double s : steps)
        if (s >= m_report.length * 1.04) return s;
    return std::ceil(m_report.length / 8) * 8;
}

void StepInspector::fillLanes()
{
    if (m_multi) return;
    const bool step = editable();
    const double scale = scaleSeconds();
    auto *ruler = static_cast<RulerHeader *>(m_lanes->header());
    ruler->scale = scale;
    ruler->viewport()->update();
    auto *delegate = static_cast<LaneDelegate *>(m_lanes->itemDelegate());
    delegate->scale = scale;
    delegate->canEdit = step;

    // Kept across the rebuild: what is selected and where the list is
    QStringList selected = selectedKeys();
    const int scroll = m_lanes->verticalScrollBar()->value();
    const bool wasFilling = m_filling;
    m_filling = true;
    m_lanes->clear();
    m_filter->setEnabled(true);
    const QString needle = m_filter->text().trimmed();
    const bool onlyRules = m_setHere->isChecked() && step;
    m_setHere->setVisible(step);

    // Layer by layer, category by category (a fixed order), as the rows came
    std::vector<QString> owners;
    std::map<QString, QString> ownerNames;
    std::map<QString, std::map<QString, std::vector<const Engine::StepTimingRow *>>> byOwner;
    for (const Engine::StepTimingRow &row : m_report.rows) {
        if (!ownerNames.count(row.owner)) {
            owners.push_back(row.owner);
            ownerNames[row.owner] = row.ownerName;
        }
        byOwner[row.owner][row.category].push_back(&row);
    }
    auto numberTexts = [](const std::vector<const Engine::StepTimingRow *> &rows, QString *time, QString *delay, Source *timeSource, Source *delaySource, int *curve, Source *curveSource) {
        bool allFollow = true, allCut = true, sameTime = true, sameDelay = true, sameCurve = true, sameTS = true, sameDS = true, sameCS = true;
        const auto *first = rows.front();
        for (const auto *r : rows) {
            allFollow = allFollow && r->follow;
            allCut = allCut && !r->follow && r->time == 0;
            sameTime = sameTime && std::abs(r->time - first->time) < 1e-6 && r->follow == first->follow;
            sameDelay = sameDelay && std::abs(r->delay - first->delay) < 1e-6;
            sameCurve = sameCurve && r->curve == first->curve;
            sameTS = sameTS && r->timeSource == first->timeSource;
            sameDS = sameDS && r->delaySource == first->delaySource;
            sameCS = sameCS && r->curveSource == first->curveSource;
        }
        double tmin = 1e9, tmax = 0, dmin = 1e9;
        for (const auto *r : rows) { tmin = std::min(tmin, r->time); tmax = std::max(tmax, r->time); dmin = std::min(dmin, r->delay); }
        *time = allFollow ? QStringLiteral("Follow") : allCut ? QStringLiteral("Cut") : sameTime ? secondsText(first->time)
                : secondsText(tmin) + QStringLiteral("–") + secondsText(tmax);
        *delay = sameDelay ? secondsText(first->delay) : secondsText(dmin) + QStringLiteral("+");
        *timeSource = sameTS ? first->timeSource : Source::Stored;
        *delaySource = sameDS ? first->delaySource : Source::Stored;
        *curve = sameCurve ? first->curve : 0;
        *curveSource = sameCS ? first->curveSource : Source::Stored;
    };

    for (const QString &owner : owners) {
        QTreeWidgetItem *ownerItem = nullptr;
        for (const QString &category : kCategoryOrder) {
            const auto found = byOwner[owner].find(category);
            if (found == byOwner[owner].end()) continue;
            const auto &rows = found->second;
            const QColor color = categoryColor(category);
            auto visible = [&](const Engine::StepTimingRow *r) {
                auto set = [](Source s) { return s == Source::LayerCategory || s == Source::AllLayers || s == Source::Value; };
                if (onlyRules && !(r->hasRule || set(r->timeSource) || set(r->delaySource) || set(r->curveSource))) return false;
                if (needle.isEmpty()) return true;
                return r->label.contains(needle, Qt::CaseInsensitive) || r->categoryName.contains(needle, Qt::CaseInsensitive)
                    || r->ownerName.contains(needle, Qt::CaseInsensitive) || r->paths.join(' ').contains(needle, Qt::CaseInsensitive);
            };
            std::vector<const Engine::StepTimingRow *> shown;
            for (const auto *r : rows) if (visible(r)) shown.push_back(r);
            if (shown.empty()) continue;
            if (!ownerItem) {
                ownerItem = new QTreeWidgetItem(m_lanes, QStringList{ownerNames[owner].toUpper()});
                ownerItem->setData(0, RKind, 0);
                ownerItem->setFlags(Qt::ItemIsEnabled);
                QFont f = ownerItem->font(0);
                f.setBold(true);
                f.setPointSizeF(f.pointSizeF() * 0.85);
                ownerItem->setFont(0, f);
                ownerItem->setForeground(0, QColor(0xa4, 0xa4, 0xae));
            }
            auto *cat = new QTreeWidgetItem(ownerItem, QStringList{QStringLiteral("%1  ·  %2").arg(Engine::categoryNameOf(category)).arg(shown.size())});
            cat->setData(0, RKind, 1);
            cat->setData(0, ROwner, owner);
            cat->setData(0, RCat, category);
            cat->setData(0, RColor, color);
            QFont bold = cat->font(0);
            bold.setBold(true);
            cat->setFont(0, bold);
            QPixmap swatch(10, 10);
            swatch.fill(color);
            cat->setIcon(0, QIcon(swatch));
            cat->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | (step ? Qt::ItemIsEditable : Qt::ItemFlags()));
            QString timeText, delayText;
            Source ts, ds, cs;
            int curve;
            std::vector<const Engine::StepTimingRow *> fading;
            for (const auto *r : shown) if (!r->moment) fading.push_back(r);
            const bool momentsOnly = fading.empty();
            if (momentsOnly) { // a category of switches: its first moment stands for it
                const auto *first = shown.front();
                bool same = true;
                for (const auto *r : shown) same = same && std::abs(r->delay - first->delay) < 1e-6 && r->delaySource == first->delaySource;
                timeText = anchorText(first->anchor, first->offset);
                delayText = same ? secondsText(first->delay) : QStringLiteral("…");
                ts = ds = same ? first->delaySource : Source::Stored;
                cs = Source::Stored;
                curve = -2;
            } else {
                numberTexts(fading, &timeText, &delayText, &ts, &ds, &curve, &cs);
            }
            double spanStart = 1e9, spanEnd = 0, timeValue = 0, delayValue = 0;
            for (const auto *r : shown) {
                spanStart = std::min(spanStart, r->delay);
                spanEnd = std::max(spanEnd, r->moment ? r->delay : r->delay + r->time);
            }
            timeValue = shown.front()->time;
            delayValue = shown.front()->delay;
            cat->setData(0, RMoment, momentsOnly);
            cat->setData(0, RTimeText, timeText);
            cat->setData(0, RDelayText, delayText);
            cat->setData(0, RTimeSrc, int(ts));
            cat->setData(0, RDelaySrc, int(ds));
            cat->setData(0, RCurve, curve);
            cat->setData(0, RCurveSrc, int(cs));
            cat->setData(0, RTime, timeValue);
            cat->setData(0, RDelay, delayValue);
            cat->setData(0, RSpanStart, spanStart);
            cat->setData(0, RSpanEnd, spanEnd);
            for (const auto *r : shown) {
                auto *line = new QTreeWidgetItem(cat, QStringList{r->label});
                line->setData(0, RKind, 2);
                line->setData(0, RKey, r->key);
                line->setData(0, ROwner, owner);
                line->setData(0, RCat, category);
                line->setData(0, RColor, color);
                line->setData(0, RTime, r->time);
                line->setData(0, RDelay, r->delay);
                line->setData(0, RCurve, r->curve);
                line->setData(0, RFollow, r->follow);
                line->setData(0, RTimeSrc, int(r->timeSource));
                line->setData(0, RDelaySrc, int(r->delaySource));
                line->setData(0, RCurveSrc, int(r->curveSource));
                line->setData(0, RHasRule, r->hasRule);
                line->setData(0, RTimeText, r->follow ? QStringLiteral("Follow") : r->time == 0 ? QStringLiteral("Cut") : secondsText(r->time));
                line->setData(0, RDelayText, secondsText(r->delay));
                if (r->moment) { // what does not fade: where it happens, in place of a time and a curve
                    line->setData(0, RMoment, true);
                    line->setData(0, RAnchor, r->anchor);
                    line->setData(0, RTimeText, anchorText(r->anchor, r->offset));
                    line->setData(0, RTimeSrc, int(r->delaySource));
                    line->setData(0, RCurve, -2);
                }
                line->setToolTip(0, r->paths.join(QStringLiteral(", ")));
                line->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | (step ? Qt::ItemIsEditable : Qt::ItemFlags()));
                if (r->hasRule) {
                    QFont f = line->font(0);
                    f.setBold(true);
                    line->setFont(0, f);
                }
                if (selected.contains(r->key)) line->setSelected(true);
            }
            const QString openKey = owner + '|' + category;
            const bool hasRules = std::any_of(shown.begin(), shown.end(), [](const auto *r) { return r->hasRule; });
            cat->setExpanded(m_unfoldAll || !needle.isEmpty() || onlyRules || m_open.contains(openKey) || (hasRules && !m_shut.contains(openKey)));
            if (selected.contains(owner + "/cat:" + category)) cat->setSelected(true);
        }
        if (ownerItem) ownerItem->setExpanded(true);
    }
    m_lanes->setRootIsDecorated(true);
    m_lanes->verticalScrollBar()->setValue(scroll);
    m_filling = wasFilling;
    updateBulk();
}

// The categories of a profile: its rules for every layer, one line each
void StepInspector::fillProfileLines()
{
    auto *delegate = static_cast<LaneDelegate *>(m_lanes->itemDelegate());
    const auto list = m_engine->sequencer().profiles();
    const auto found = std::find_if(list.begin(), list.end(), [&](const auto &p) { return p.id == m_profileId; });
    StepFade fade = found != list.end() ? found->fade : StepFade();
    double longest = 1;
    for (const auto &[key, rule] : fade.rules) longest = std::max(longest, std::max(0.0, rule.delay) + std::max(0.0, rule.time));
    static const double steps[] = {1, 2, 4, 6, 8, 10, 12, 16, 20, 24, 32, 40};
    double scale = 48;
    for (double v : steps) if (v >= longest * 1.04) { scale = v; break; }
    auto *ruler = static_cast<RulerHeader *>(m_lanes->header());
    ruler->scale = scale;
    ruler->viewport()->update();
    delegate->scale = scale;
    delegate->canEdit = true;
    const QStringList selected = selectedKeys();
    const bool wasFilling = m_filling;
    m_filling = true;
    m_lanes->clear();
    auto *owner = new QTreeWidgetItem(m_lanes, QStringList{QStringLiteral("EVERY LAYER")});
    owner->setData(0, RKind, 0);
    owner->setFlags(Qt::ItemIsEnabled);
    QFont f = owner->font(0);
    f.setBold(true);
    f.setPointSizeF(f.pointSizeF() * 0.85);
    owner->setFont(0, f);
    owner->setForeground(0, QColor(0xa4, 0xa4, 0xae));
    for (const QString &category : kCategoryOrder) {
        if (category == QLatin1String("values")) continue;
        const StepFade::Rule rule = fade.rules.count(ss("*/cat:" + category)) ? fade.rules.at(ss("*/cat:" + category)) : StepFade::Rule();
        const QColor color = categoryColor(category);
        auto *cat = new QTreeWidgetItem(owner, QStringList{Engine::categoryNameOf(category)});
        cat->setData(0, RKind, 1);
        cat->setData(0, ROwner, QStringLiteral("*"));
        cat->setData(0, RCat, category);
        cat->setData(0, RColor, color);
        QPixmap swatch(10, 10);
        swatch.fill(color);
        cat->setIcon(0, QIcon(swatch));
        cat->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
        const double delay = std::max(0.0, rule.delay), time = std::max(0.0, rule.time);
        cat->setData(0, RDelay, delay);
        cat->setData(0, RTime, time);
        cat->setData(0, RDelayText, rule.delay >= 0 ? secondsText(rule.delay) : QStringLiteral("—"));
        cat->setData(0, RTimeText, rule.time >= 0 ? (rule.time == 0 ? QStringLiteral("Cut") : secondsText(rule.time)) : QStringLiteral("—"));
        cat->setData(0, RDelaySrc, int(rule.delay >= 0 ? Source::Value : Source::Stored));
        cat->setData(0, RTimeSrc, int(rule.time >= 0 ? Source::Value : Source::Stored));
        cat->setData(0, RCurve, rule.curve >= 0 ? rule.curve : 3);
        cat->setData(0, RCurveSrc, int(rule.curve >= 0 ? Source::Value : Source::Stored));
        cat->setData(0, RSpanStart, delay);
        cat->setData(0, RSpanEnd, rule.time >= 0 ? delay + time : delay);
        if (selected.contains(QStringLiteral("*/cat:") + category)) cat->setSelected(true);
    }
    owner->setExpanded(true);
    m_filling = wasFilling;
    updateBulk();
}

// What the content is compared with: the show, the step before (a step's only), or another snapshot or preset. The rows are read
// whatever tab is open, for the bar above the tabs
void StepInspector::computeCompare()
{
    m_rows.clear();
    m_compareUnavailable.clear();
    QString thisName;
    const Engine::Preset content = contentAsPreset(m_engine, m_preset, m_id, &thisName);
    int mode = m_compareMode;
    if (mode == 1 && m_mode != Mode::Step) mode = 0; // the library's content has no step before it
    m_compareTitle = QStringLiteral("Live");
    m_compareWhat = QStringLiteral("the live show");
    if (mode == 1) {
        const bool preset = m_prevPreset != 0;
        const quint64 previous = preset ? m_prevPreset : m_prevSnapshot;
        QString beforeName;
        const Engine::Preset before = previous ? contentAsPreset(m_engine, preset, previous, &beforeName) : Engine::Preset();
        const bool exists = previous && (preset ? m_engine->indexOfPreset(previous) : m_engine->indexOfSnapshot(previous)) >= 0;
        if (!exists) { // (a snapshot's content as a preset has no id: ask the library)
            m_compareUnavailable = QStringLiteral("Nothing before this step to compare with.");
        } else {
            m_rows = contentRows(m_engine, content, before);
            m_compareTitle = QStringLiteral("Before");
            m_compareWhat = QStringLiteral("the step before (%1)").arg(beforeName);
        }
    } else if (mode == 2) {
        QString otherName;
        const Engine::Preset other = contentAsPreset(m_engine, m_otherPreset, m_otherId, &otherName);
        const bool exists = m_otherId && (m_otherPreset ? m_engine->indexOfPreset(m_otherId) : m_engine->indexOfSnapshot(m_otherId)) >= 0;
        if (!exists) { // (a snapshot's content as a preset has no id: ask the library)
            m_compareUnavailable = QStringLiteral("What it was compared with is gone.");
        } else {
            m_rows = contentRows(m_engine, content, other);
            m_compareTitle = otherName;
            m_compareWhat = otherName;
        }
    } else {
        Engine::Preset stored, live;
        contentAgainstLive(m_engine, content, &stored, &live);
        m_rows = contentRows(m_engine, stored, live);
    }
    m_differing = 0;
    std::set<quint64> owners;
    for (const ContentRow &r : m_rows)
        if (r.differs) {
            ++m_differing;
            owners.insert(r.layer);
        }
    m_differingOwners = int(owners.size());
}

// The bar under the tabs: how many values differ (orange), or none (green)
void StepInspector::updateVs()
{
    const bool shown = m_valid && !m_multi && m_mode != Mode::Profile;
    m_vsBar->setVisible(shown);
    if (!shown) return;
    const bool content = m_tabs->currentIndex() == 1;
    m_vsSee->setVisible(!content && m_differing > 0);
    m_vsUpdate->setVisible(content);
    QString text;
    if (!m_compareUnavailable.isEmpty()) {
        text = m_compareUnavailable;
    } else if (m_differing > 0) {
        text = QStringLiteral("<span style=\"font-family:'JetBrains Mono',Menlo,monospace; font-size:13px; font-weight:700;\">%1</span>  value%2 differ%3 from %4 · %5 %6")
                   .arg(m_differing).arg(m_differing > 1 ? QStringLiteral("s") : QString()).arg(m_differing > 1 ? QString() : QStringLiteral("s"))
                   .arg(m_compareWhat).arg(m_differingOwners).arg(m_differingOwners > 1 ? QStringLiteral("layers") : QStringLiteral("layer"));
    } else {
        text = QStringLiteral("Identical to %1").arg(m_compareWhat);
    }
    const bool same = m_compareUnavailable.isEmpty() && m_differing == 0;
    m_vsText->setText(text);
    m_vsBar->setStyleSheet(same ? QStringLiteral("#stepVsBar { background:#14271b; border-bottom:1px solid #25402e; } #stepVsText { color:#9fdcae; }")
                                : QStringLiteral("#stepVsBar { background:#2a1f12; border-bottom:1px solid #4a3418; } #stepVsText { color:#ffc58a; }"));
    m_vsSee->setStyleSheet(QStringLiteral("QPushButton { color:#ffc58a; border:0; background:transparent; font-weight:600; padding:0 4px; }"));
    m_vsUpdate->setStyleSheet(QStringLiteral("QPushButton { color:#ffc58a; background:#2a1f12; border:1px solid #6b4a1f; border-radius:6px; padding:3px 12px; }"
                                             "QPushButton:hover { background:#33261a; } QPushButton::menu-indicator { subcontrol-position: right center; right: 5px; }"));
    // Update: the content takes the show as it is now; shared, it says what else it changes
    auto *menu = m_vsUpdate->menu() ? m_vsUpdate->menu() : new QMenu(m_vsUpdate);
    if (!m_vsUpdate->menu()) m_vsUpdate->setMenu(menu);
    menu->clear();
    const size_t uses = usagesOf(m_preset, m_id).size();
    const QString shared = m_mode == Mode::Step && uses > 1 ? QStringLiteral(" — also changes %1 other step%2").arg(uses - 1).arg(uses > 2 ? "s" : "") : QString();
    menu->addAction(QStringLiteral("Update %1 with the live show%2").arg(m_chip, shared), this, [this] { emit updateRequested(m_preset, m_id); });
}

void StepInspector::chooseCompare(int mode)
{
    if (mode == 2) { // another snapshot or preset of the library
        QMenu menu;
        for (int i = 0; i < m_engine->snapshotCount(); ++i) {
            const Engine::Snapshot sn = m_engine->snapshot(i);
            if (m_preset || sn.id != m_id) menu.addAction(QStringLiteral("S%1  %2").arg(i + 1).arg(sn.name), [this, id = sn.id] { m_otherPreset = false; m_otherId = id; });
        }
        menu.addSeparator();
        for (int i = 0; i < m_engine->presetCount(); ++i) {
            const Engine::Preset pr = m_engine->preset(i);
            if (!m_preset || pr.id != m_id) menu.addAction(QStringLiteral("P%1  %2").arg(i + 1).arg(pr.name), [this, id = pr.id] { m_otherPreset = true; m_otherId = id; });
        }
        const quint64 before = m_otherId;
        m_otherId = 0;
        menu.exec(QCursor::pos());
        if (!m_otherId) m_otherId = before; // none chosen: it stays as it was
        else m_compareMode = 2;
    } else {
        m_compareMode = mode;
    }
    refresh();
}

void StepInspector::setEditing(bool on)
{
    if (on == m_editing) return;
    m_editing = on;
    if (on && m_mode == Mode::Step && (!m_editShown || m_editPreset != m_preset || m_editId != m_id)) { // the sheet shows this step's content
        m_editShown = true;
        m_editPreset = m_preset;
        m_editId = m_id;
        m_holdStep = true;
        emit contentEditRequested(m_preset, m_id);
        m_holdStep = false;
    }
    refresh();
}

// The comparison follows the show: read again, and the table made again only if what it says changed
void StepInspector::refreshLive()
{
    computeCompare();
    QString signature;
    for (const ContentRow &r : m_rows) signature += r.name + QLatin1Char('|') + r.a + QLatin1Char('|') + r.b + QLatin1Char(r.differs ? '!' : '.');
    updateVs();
    if (m_tabs->currentIndex() == 1 && signature != m_rowsSignature) fillContentTab();
}

void StepInspector::fillContentTab()
{
    const bool step = m_mode == Mode::Step;
    const QColor kind = theme::cueColor(m_preset ? theme::CueKind::Preset : theme::CueKind::Snapshot);
    const QString tint = QStringLiteral("%1,%2,%3").arg(kind.red()).arg(kind.green()).arg(kind.blue());
    m_compareStep->setVisible(step);
    m_compareLibrary->setVisible(!step);
    const int mode = (m_compareMode == 1 && !step) ? 0 : m_compareMode;
    for (SegmentedControl *c : {m_compareStep, m_compareLibrary}) {
        const int at = c->findData(mode);
        QSignalBlocker blocker(c);
        if (at >= 0) c->setCurrentIndex(at);
    }
    const size_t uses = usagesOf(m_preset, m_id).size();
    // The editing: its banner, the frame around the sheet, and what else it changes
    m_editBanner->setVisible(m_editing);
    m_compareRow->setVisible(!m_editing);
    m_contentPages->setCurrentIndex(m_editing ? 1 : 0);
    m_editToggle->setStyleSheet(QStringLiteral("QPushButton { color:%1; background:rgba(%2,45); border:1px solid rgba(%2,140); border-radius:6px; padding:3px 11px; }"
                                               "QPushButton:hover { background:rgba(%2,80); }").arg(kind.lighter(150).name(), tint));
    m_diffOnly->setStyleSheet(QStringLiteral("QPushButton { color:#a9a9a9; background:transparent; border:1px solid #363636; border-radius:5px; padding:2px 9px; }"
                                             "QPushButton:checked { color:#ffc58a; background:#2a1f12; border-color:#6b4a1f; }"));
    if (m_editing) {
        m_editBanner->setStyleSheet(QStringLiteral("#stepEditBanner { background:rgba(%1,46); border-bottom:1px solid rgba(%1,140); }").arg(tint));
        m_editTitle->setText(QStringLiteral("✎  EDITING %1 %2").arg(m_preset ? QStringLiteral("PRESET") : QStringLiteral("SNAPSHOT"), m_chip));
        m_editTitle->setStyleSheet(QStringLiteral("font-family:'JetBrains Mono',Menlo,monospace; font-size:14px; font-weight:700; letter-spacing:1px; color:%1;").arg(kind.lighter(150).name()));
        m_editNote->setText(step ? (uses > 1 ? QStringLiteral("Shared: also changes %1 other step%2. The values change in the show too.").arg(uses - 1).arg(uses > 2 ? "s" : "")
                                              : QStringLiteral("Only this step recalls it."))
                                 : (uses == 0 ? QStringLiteral("No step recalls it yet.")
                                              : uses == 1 ? QStringLiteral("Used by 1 step: a change here applies to it.")
                                                          : QStringLiteral("Used by %1 steps: a change here applies to all of them.").arg(uses)));
        m_editNote->setStyleSheet(QStringLiteral("font-size:11.5px; color:%1;").arg(kind.lighter(150).name()));
        m_editCopy->setVisible(step && uses > 1);
        m_contentPages->setStyleSheet(QStringLiteral("QStackedWidget#stepContentPages { border:2px solid rgba(%1,150); }").arg(tint));
        return;
    }
    m_contentPages->setStyleSheet(QString());
    computeCompare();
    QString signature;
    for (const ContentRow &r : m_rows) signature += r.name + QLatin1Char('|') + r.a + QLatin1Char('|') + r.b + QLatin1Char(r.differs ? '!' : '.');
    m_rowsSignature = signature;
    m_compareTree->setHeaderLabels({QStringLiteral("Value"), step ? QStringLiteral("This step") : m_chip, m_compareTitle});
    const bool only = m_diffOnly->isChecked();
    // The values group by group, as the show's owners: a layer, the composition…
    m_compareTree->clear();
    std::map<QString, int> differing;
    for (const ContentRow &r : m_rows)
        if (r.differs) ++differing[r.name.section(QStringLiteral(" › "), 0, 0)];
    QTreeWidgetItem *group = nullptr;
    QString groupName;
    int hidden = 0;
    for (const ContentRow &r : m_rows) {
        if (only && !r.differs) {
            ++hidden;
            continue;
        }
        const QString owner = r.name.contains(QStringLiteral(" › ")) ? r.name.section(QStringLiteral(" › "), 0, 0) : r.name;
        const QString label = r.name.contains(QStringLiteral(" › ")) ? r.name.mid(owner.size() + 3) : r.name;
        if (!group || owner != groupName) {
            groupName = owner;
            group = new QTreeWidgetItem(m_compareTree, {owner, QString(), differing[owner] ? QStringLiteral("%1 differ").arg(differing[owner]) : QString()});
            group->setFlags(Qt::ItemIsEnabled);
        }
        auto *item = new QTreeWidgetItem(group, {label, r.a, r.b});
        item->setData(0, kCompareDiff, r.differs);
        item->setToolTip(0, r.path);
        item->setFlags(Qt::ItemIsEnabled);
    }
    m_compareTree->expandAll();
    const bool none = m_rows.empty() || (only && m_differing == 0);
    m_hiddenRow->setVisible(only && hidden > 0);
    m_hiddenText->setText(m_compareUnavailable.isEmpty() ? QStringLiteral("%1 identical value%2 hidden").arg(hidden).arg(hidden > 1 ? "s" : "") : m_compareUnavailable);
    if (!m_compareUnavailable.isEmpty()) m_hiddenRow->show();
    Q_UNUSED(none);
}

// ---------------------------------------------------------------------------
// Edits

void StepInspector::edit(const std::function<void(StepFade &)> &change)
{
    editEach([&](StepFade &f, bool, quint64) { change(f); });
}

void StepInspector::editProfile(const std::function<void(StepFade &)> &change)
{
    auto list = m_engine->sequencer().profiles();
    const auto found = std::find_if(list.begin(), list.end(), [&](const auto &p) { return p.id == m_profileId; });
    if (found == list.end()) return;
    StepFade f = found->fade;
    change(f);
    f.profile = 0;
    f.modeSet = false;
    for (auto it = f.rules.begin(); it != f.rules.end();) it = it->second.isEmpty() ? f.rules.erase(it) : std::next(it);
    if (f == found->fade) return;
    found->fade = f;
    m_sequences->setProfiles(list, QStringLiteral("Edit Timing Profile"));
}

void StepInspector::editEach(const std::function<void(StepFade &, bool, quint64)> &change)
{
    if (!editable()) return;
    if (m_mode == Mode::Profile) {
        editProfile([&](StepFade &f) { change(f, false, 0); });
        return;
    }
    if (m_multi) {
        m_sequences->changeSelectedFades([&](StepFade &f, const SequenceWindow::CurrentStep &c) {
            change(f, c.preset != 0, c.preset ? c.preset : c.snapshot);
        });
        return;
    }
    StepFade f = m_fade;
    change(f, m_preset, m_id);
    for (auto it = f.rules.begin(); it != f.rules.end();) it = it->second.isEmpty() ? f.rules.erase(it) : std::next(it);
    m_sequences->setCurrentStepFade(f);
}

double StepInspector::storedFadeOf(bool preset, quint64 id) const
{
    if (preset) {
        const int i = m_engine->indexOfPreset(id);
        return i < 0 ? 0 : m_engine->preset(i).fade;
    }
    const int i = m_engine->indexOfSnapshot(id);
    return i < 0 ? 0 : m_engine->snapshot(i).fade;
}

double StepInspector::storedLengthOf(bool preset, quint64 id) const
{
    if (preset) {
        const int i = m_engine->indexOfPreset(id);
        return i < 0 ? 0 : Engine::presetLength(m_engine->preset(i));
    }
    const int i = m_engine->indexOfSnapshot(id);
    return i < 0 ? 0 : Engine::snapshotLength(m_engine->snapshot(i));
}

QList<QTreeWidgetItem *> StepInspector::selectedValues() const
{
    QList<QTreeWidgetItem *> out;
    for (QTreeWidgetItem *it : m_lanes->selectedItems())
        if (it->data(0, RKind).toInt() == 2) out << it;
    return out;
}

QStringList StepInspector::selectedKeys() const
{
    QStringList keys;
    // In the order of the lines on screen
    for (int i = 0; i < m_lanes->topLevelItemCount(); ++i) {
        QTreeWidgetItem *owner = m_lanes->topLevelItem(i);
        for (int c = 0; c < owner->childCount(); ++c) {
            QTreeWidgetItem *cat = owner->child(c);
            if (cat->isSelected()) keys << cat->data(0, ROwner).toString() + "/cat:" + cat->data(0, RCat).toString();
            for (int v = 0; v < cat->childCount(); ++v)
                if (cat->child(v)->isSelected()) keys << cat->child(v)->data(0, RKey).toString();
        }
    }
    return keys;
}

void StepInspector::setRule(const QStringList &keys, const std::function<void(StepFade::Rule &)> &change)
{
    if (keys.isEmpty()) return;
    edit([&](StepFade &f) { for (const QString &key : keys) change(f.rules[ss(key)]); });
}

void StepInspector::resetKeys(const QList<QTreeWidgetItem *> &items)
{
    QStringList keys;
    for (QTreeWidgetItem *it : items) {
        if (it->data(0, RKind).toInt() == 2) {
            keys << it->data(0, RKey).toString();
        } else if (it->data(0, RKind).toInt() == 1) { // a category: its own rule and its values'
            keys << it->data(0, ROwner).toString() + "/cat:" + it->data(0, RCat).toString();
            for (int v = 0; v < it->childCount(); ++v) keys << it->child(v)->data(0, RKey).toString();
        }
    }
    edit([&](StepFade &f) { for (const QString &key : keys) f.rules.erase(ss(key)); });
}

void StepInspector::fillProfileRow()
{
    QSignalBlocker block(m_profileBox);
    m_profileBox->clear();
    m_profileBox->addItem(QStringLiteral("Custom"), 0);
    int current = 0;
    for (const auto &p : m_engine->sequencer().profiles()) {
        m_profileBox->addItem(qs(p.name), qulonglong(p.id));
        if (!m_multi && p.id == m_fade.profile) current = m_profileBox->count() - 1;
    }
    m_profileBox->insertSeparator(m_profileBox->count());
    m_profileBox->addItem(QStringLiteral("New profile from this step…"), -1);
    m_profileBox->setCurrentIndex(current);
}

void StepInspector::chooseProfile(quint64 id)
{
    editEach([&](StepFade &f, bool, quint64) {
        if (id) { // the profile gives its time, mode and curve; what the step says of values stays
            f.profile = id;
            f.seconds = -1;
            f.mode = StepFade::Mode::Follow;
            f.modeSet = false;
            f.curve = -1;
        } else if (f.profile) { // Custom: the profile's timing is copied into the step, which no longer follows it
            StepFade own = m_engine->sequencer().resolvedFade(f);
            own.profile = 0;
            own.modeSet = own.mode != StepFade::Mode::Follow;
            f = own;
        }
    });
}

void StepInspector::newProfileFromStep()
{
    if (m_mode != Mode::Step || m_multi) { refresh(); return; }
    bool ok = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("New timing profile"), QStringLiteral("Name"), QLineEdit::Normal,
                                               QStringLiteral("Timing %1").arg(m_engine->sequencer().profiles().size() + 1), &ok).trimmed();
    if (!ok || name.isEmpty()) { refresh(); return; }
    // The profile takes the step's timing, with the rules for a category on every layer (a value's rules are the content's)
    StepFade made = m_resolved;
    made.profile = 0;
    made.modeSet = false;
    for (auto it = made.rules.begin(); it != made.rules.end();) it = qs(it->first).startsWith(QLatin1String("*/cat:")) ? std::next(it) : made.rules.erase(it);
    auto list = m_engine->sequencer().profiles();
    quint64 id = 1;
    for (const auto &p : list) id = std::max<quint64>(id, p.id + 1);
    Sequencer::TimingProfile profile;
    profile.id = id;
    profile.name = ss(name);
    profile.fade = made;
    list.push_back(profile);
    QUndoStack *undo = m_sequences->undoStack();
    if (undo) undo->beginMacro(QStringLiteral("New Timing Profile"));
    m_sequences->setProfiles(list, QStringLiteral("New Timing Profile"));
    edit([&](StepFade &f) { // the step now uses it: only what it says of values stays its own
        f.profile = id;
        f.seconds = -1;
        f.mode = StepFade::Mode::Follow;
        f.modeSet = false;
        f.curve = -1;
        for (auto it = f.rules.begin(); it != f.rules.end();) it = qs(it->first).startsWith(QLatin1String("*/cat:")) ? f.rules.erase(it) : std::next(it);
    });
    if (undo) undo->endMacro();
}

void StepInspector::commitCell(const QModelIndex &index, double value)
{
    const int kind = lineData(index, RKind).toInt();
    if (!editable() || kind == 0) return;
    const QString key = kind == 1 ? lineData(index, ROwner).toString() + "/cat:" + lineData(index, RCat).toString() : lineData(index, RKey).toString();
    const bool time = index.column() == ColTime;
    if (lineData(index, RMoment).toBool()) { // a moment's delay typed: that long after the start of the step's fade
        setRule({key}, [&](StepFade::Rule &r) {
            r.anchor = 0;
            r.offset = value;
        });
        return;
    }
    setRule({key}, [&](StepFade::Rule &r) { (time ? r.time : r.delay) = value; });
}

void StepInspector::chooseCurve(const QStringList &keys, const QPoint &at)
{
    QMenu menu;
    const QStringList names = Engine::easingNames();
    QAction *stored = menu.addAction(QStringLiteral("As stored"));
    stored->setData(-1);
    for (int i = 0; i < names.size(); ++i) menu.addAction(curveIcon(i), names[i])->setData(i);
    if (QAction *chosen = menu.exec(at)) {
        const int curve = chosen->data().toInt();
        setRule(keys, [curve](StepFade::Rule &r) { r.curve = curve; });
    }
}

void StepInspector::chooseAnchor(const QStringList &keys, const QPoint &at)
{
    QMenu menu;
    menu.addAction(QStringLiteral("Start of the fade"))->setData(0);
    menu.addAction(QStringLiteral("Middle of the fade"))->setData(1);
    menu.addAction(QStringLiteral("End of the fade"))->setData(2);
    if (QAction *chosen = menu.exec(at)) {
        const int anchor = chosen->data().toInt();
        setRule(keys, [anchor](StepFade::Rule &r) { r.anchor = anchor; });
    }
}

void StepInspector::updateBulk()
{
    const int n = m_multi ? 0 : int(selectedKeys().size());
    m_bulk->setVisible(editable() && !m_multi && n > 0);
    bool moments = false; // an anchor to choose for the switches among them
    for (QTreeWidgetItem *it : m_lanes->selectedItems()) moments = moments || it->data(0, RMoment).toBool();
    m_anchorRow->setVisible(moments);
    m_bulkCount->setText(n == 1 ? QStringLiteral("1 line selected") : QStringLiteral("%1 lines selected").arg(n));
}
