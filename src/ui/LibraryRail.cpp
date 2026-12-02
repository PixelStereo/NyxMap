#include "LibraryRail.h"
#include "SnapshotPanel.h"
#include "TimelinePanel.h"
#include <QApplication>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QFontMetrics>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>
#include <functional>

namespace {
constexpr int kIdRole = Qt::UserRole;
constexpr int kMarkRole = Qt::UserRole + 1; // S2, P1, T3, PR1
constexpr int kNameRole = Qt::UserRole + 2;
constexpr int kMetaRole = Qt::UserRole + 3;
constexpr int kUsesRole = Qt::UserRole + 4;
constexpr int kSwatchRole = Qt::UserRole + 5;
constexpr int kThumbRole = Qt::UserRole + 6; // the picture stored with a snapshot
constexpr int kKindRole = Qt::UserRole + 7;  // what the row is: a LibraryRail::Kind (the library's tab holds snapshots and presets)

// No snapshot or preset keeps a picture: a swatch of its kind, its shade drawn from its name so that a row is known at a glance
QColor swatchOf(LibraryRail::Kind kind, const QString &name)
{
    const uint h = qHash(name);
    const int spread = int(h % 40);
    switch (kind) {
    case LibraryRail::Snapshots: return QColor::fromHsl(205 + spread, 130, 92);
    case LibraryRail::Presets: return QColor::fromHsl(255 + spread, 110, 110);
    case LibraryRail::Timelines: return QColor::fromHsl(28 + spread / 2, 150, 90);
    case LibraryRail::Profiles: return QColor::fromHsl(350 + spread / 2, 110, 90);
    }
    return QColor(90, 90, 100);
}

class RailDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return QSize(100, 44); }
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override
    {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRectF row = QRectF(opt.rect).adjusted(4, 1, -4, -1);
        const bool selected = opt.state & QStyle::State_Selected;
        if (selected) {
            p->setPen(QPen(QColor(44, 88, 96), 1));
            p->setBrush(QColor(23, 54, 59));
            p->drawRoundedRect(row.adjusted(.5, .5, -.5, -.5), 6, 6);
        } else if (opt.state & QStyle::State_MouseOver) {
            p->setPen(Qt::NoPen);
            p->setBrush(QColor(255, 255, 255, 14));
            p->drawRoundedRect(row, 6, 6);
        }
        const QRectF swatch(row.left() + 6, row.center().y() - 14, 44, 28);
        const QColor base = idx.data(kSwatchRole).value<QColor>();
        QLinearGradient g(swatch.topLeft(), swatch.bottomRight());
        g.setColorAt(0, base.darker(115));
        g.setColorAt(1, base.darker(190));
        p->setPen(Qt::NoPen);
        p->setBrush(g);
        p->drawRoundedRect(swatch, 4, 4);
        const QImage picture = idx.data(kThumbRole).value<QImage>();
        if (!picture.isNull()) { // what the output showed when it was stored
            p->save();
            QPainterPath clip;
            clip.addRoundedRect(swatch, 4, 4);
            p->setClipPath(clip);
            p->fillRect(swatch, Qt::black);
            const QImage fitted = picture.scaled(swatch.size().toSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
            p->drawImage(QPointF(swatch.center().x() - fitted.width() / 2.0, swatch.center().y() - fitted.height() / 2.0), fitted);
            p->restore();
        }
        QFont mono = opt.font;
        mono.setFamilies({QStringLiteral("JetBrains Mono"), QStringLiteral("Menlo"), QStringLiteral("monospace")});
        mono.setPixelSize(11);
        mono.setBold(true);
        p->setFont(mono);
        if (picture.isNull()) {
            p->setPen(QColor(255, 255, 255, 215));
            p->drawText(swatch, Qt::AlignCenter, idx.data(kMarkRole).toString());
        }

        // ×N, at the right
        const int uses = idx.data(kUsesRole).toInt();
        const QString badge = QStringLiteral("×%1").arg(uses);
        QFont small = opt.font;
        small.setPixelSize(10);
        const int bw = QFontMetrics(small).horizontalAdvance(badge) + 14;
        const QRectF br(row.right() - bw - 6, row.center().y() - 9, bw, 18);
        const bool multi = uses > 1;
        p->setFont(small);
        p->setPen(QPen(multi ? QColor(44, 88, 96) : QColor(52, 52, 59), 1));
        p->setBrush(Qt::NoBrush);
        p->drawRoundedRect(br.adjusted(.5, .5, -.5, -.5), 9, 9);
        p->setPen(multi ? QColor(159, 214, 222) : (uses ? QColor(164, 164, 174) : QColor(110, 110, 118)));
        p->drawText(br, Qt::AlignCenter, badge);

        const qreal x = swatch.right() + 10;
        const qreal w = br.left() - x - 6;
        QFont title = opt.font;
        title.setPixelSize(12);
        title.setWeight(QFont::Medium);
        p->setFont(title);
        p->setPen(opt.palette.color(QPalette::Text));
        const QString head = QStringLiteral("%1 · %2").arg(idx.data(kMarkRole).toString(), idx.data(kNameRole).toString());
        p->drawText(QRectF(x, row.top() + 6, w, 16), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(title).elidedText(head, Qt::ElideRight, int(w)));
        QFont meta = mono;
        meta.setBold(false);
        meta.setPixelSize(10);
        p->setFont(meta);
        p->setPen(QColor(138, 138, 144));
        p->drawText(QRectF(x, row.top() + 22, w, 14), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(meta).elidedText(idx.data(kMetaRole).toString(), Qt::ElideRight, int(w)));
        p->restore();
    }
};

class RailList : public QListWidget
{
protected:
    QMimeData *mimeData(const QList<QListWidgetItem *> &items) const override
    {
        auto *mime = new QMimeData;
        if (items.isEmpty()) return mime;
        const QByteArray id = QByteArray::number(items.first()->data(kIdRole).toULongLong());
        switch (LibraryRail::Kind(items.first()->data(kKindRole).toInt())) {
        case LibraryRail::Snapshots: mime->setData(QString::fromLatin1(kSnapshotMime), id); break;
        case LibraryRail::Presets: mime->setData(QString::fromLatin1(kPresetMime), id); break;
        case LibraryRail::Timelines: mime->setData(QString::fromLatin1(kTimelineMime), id); break;
        case LibraryRail::Profiles: mime->setData(QString::fromLatin1(kProfileMime), id); break;
        }
        return mime;
    }
};

void countSteps(const std::vector<Sequencer::Step> &steps, const std::function<bool(const Sequencer::Step &)> &uses, int *n)
{
    for (const Sequencer::Step &s : steps) {
        if (uses(s)) ++*n;
        countSteps(s.actions, uses, n);
    }
}
} // namespace

int LibraryRail::usesOf(const Engine *engine, Kind kind, quint64 id)
{
    int n = 0;
    const auto uses = [&](const Sequencer::Step &s) {
        switch (kind) {
        case Snapshots: return s.snapshot == id && !s.timeline && !s.preset;
        case Presets: return s.preset == id;
        case Timelines: return s.timeline == id;
        case Profiles: return s.fadeProfile == id;
        }
        return false;
    };
    const Sequencer &sequencer = engine->sequencer();
    for (int i = 0; i < sequencer.count(); ++i) countSteps(sequencer.sequence(i).steps, uses, &n);
    return n;
}

LibraryRail::LibraryRail(Engine *engine, QWidget *parent) : QWidget(parent), m_engine(engine)
{
    setObjectName(QStringLiteral("libraryRail"));
    setMaximumWidth(kWidth);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setStyleSheet(QStringLiteral("#libraryRail { background: #18181d; border-right: 1px solid #2a2a31; }"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *head = new QWidget;
    auto *headLayout = new QVBoxLayout(head);
    headLayout->setContentsMargins(10, 10, 10, 8);
    headLayout->setSpacing(8);
    auto *title = new QLabel(QStringLiteral("LIBRARY"));
    title->setStyleSheet(QStringLiteral("color: #8a8a90; font-size: 10px; font-weight: 700; letter-spacing: 1px;"));
    headLayout->addWidget(title);
    // The three tabs, side by side, sharing the width: the library (snapshots and presets together), timelines, profiles
    auto *tabs = new QWidget;
    tabs->setObjectName(QStringLiteral("libraryRailTabs"));
    tabs->setStyleSheet(QStringLiteral(
        "#libraryRailTabs { background: #111115; border: 1px solid #2f2f36; border-radius: 7px; }"
        "#libraryRailTabs QToolButton { border: 0; border-radius: 5px; padding: 4px 0; color: #a4a4ae; font-size: 11px; font-weight: 500; background: transparent; }"
        "#libraryRailTabs QToolButton:checked { background: #2c2c34; color: #ececf0; }"));
    auto *tabsLayout = new QHBoxLayout(tabs);
    tabsLayout->setContentsMargins(2, 2, 2, 2);
    tabsLayout->setSpacing(2);
    m_tabs = new QButtonGroup(this);
    m_tabs->setExclusive(true);
    for (const auto &[name, id] : {std::pair<const char *, int>{"Library", int(Snapshots)}, {"Timelines", int(Timelines)}, {"Profiles", int(Profiles)}}) {
        auto *button = new QToolButton;
        button->setText(QString::fromLatin1(name));
        button->setCheckable(true);
        button->setFocusPolicy(Qt::NoFocus);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_tabs->addButton(button, id);
        tabsLayout->addWidget(button);
    }
    m_tabs->button(0)->setChecked(true);
    headLayout->addWidget(tabs);
    m_search = new QLineEdit;
    m_search->setObjectName(QStringLiteral("libraryRailSearch"));
    m_search->setPlaceholderText(QStringLiteral("Search…"));
    m_search->setClearButtonEnabled(true);
    headLayout->addWidget(m_search);
    layout->addWidget(head);
    m_list = new RailList;
    m_list->setObjectName(QStringLiteral("libraryRailList"));
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setItemDelegate(new RailDelegate(m_list));
    m_list->setMouseTracking(true);
    m_list->setDragEnabled(true);
    m_list->setDragDropMode(QAbstractItemView::DragOnly);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setStyleSheet(QStringLiteral("QListWidget { background: transparent; } QListWidget::item { border: 0; }"));
    layout->addWidget(m_list, 1);
    auto *foot = new QWidget;
    auto *footLayout = new QVBoxLayout(foot);
    footLayout->setContentsMargins(10, 8, 10, 10);
    footLayout->setSpacing(6);
    m_add = new QPushButton;
    m_add->setObjectName(QStringLiteral("libraryRailAdd"));
    footLayout->addWidget(m_add);
    m_hint = new QLabel;
    m_hint->setWordWrap(true);
    m_hint->setStyleSheet(QStringLiteral("color: #8a8a90; font-size: 10.5px;"));
    footLayout->addWidget(m_hint);
    layout->addWidget(foot);

    connect(m_tabs, &QButtonGroup::idClicked, this, [this] { refresh(); });
    connect(m_search, &QLineEdit::textChanged, this, [this] { refresh(); });
    connect(m_list, &QListWidget::currentItemChanged, this, [this] { picked(); });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        emit addStepRequested(item->data(kKindRole).toInt(), item->data(kIdRole).toULongLong());
    });
    // Right-click: a snapshot or a preset takes the show as it is now
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        const QListWidgetItem *item = m_list->itemAt(pos);
        if (!item) return;
        QMenu menu;
        fillMenu(&menu, Kind(item->data(kKindRole).toInt()), item->data(kIdRole).toULongLong());
        if (!menu.isEmpty()) menu.exec(m_list->viewport()->mapToGlobal(pos));
    });
    connect(m_add, &QPushButton::clicked, this, [this] {
        if (kind() == Snapshots) emit newSnapshotRequested();
        else if (kind() == Profiles) emit newProfileRequested();
    });
    connect(m_engine, &Engine::snapshotsChanged, this, &LibraryRail::refresh);
    connect(m_engine, &Engine::presetsChanged, this, &LibraryRail::refresh);
    connect(m_engine, &Engine::animationsChanged, this, &LibraryRail::refresh);
    connect(&m_engine->sequencer(), &Sequencer::changed, this, &LibraryRail::refresh);
    refresh();
}

LibraryRail::Kind LibraryRail::kind() const { return Kind(std::max(0, m_tabs->checkedId())); }

void LibraryRail::setKind(Kind kind)
{
    if (auto *b = m_tabs->button(int(kind))) b->setChecked(true);
    refresh();
}

// The row's menu: only snapshots and presets can take the show as it is
void LibraryRail::fillMenu(QMenu *menu, Kind itemKind, quint64 id)
{
    if (itemKind != Snapshots && itemKind != Presets) return;
    const bool preset = itemKind == Presets;
    menu->addAction(preset ? QStringLiteral("Update Preset with Current State") : QStringLiteral("Update Snapshot with Current State"),
                    this, [this, preset, id] { emit updateRequested(preset, id); });
}

void LibraryRail::picked()
{
    if (m_filling) return;
    const QListWidgetItem *item = m_list->currentItem();
    if (!item) return;
    const quint64 id = item->data(kIdRole).toULongLong();
    switch (Kind(item->data(kKindRole).toInt())) {
    case Snapshots: emit contentPicked(false, id); break;
    case Presets: emit contentPicked(true, id); break;
    case Timelines: emit timelinePicked(id); break;
    case Profiles: emit profilePicked(id); break;
    }
}

void LibraryRail::refresh()
{
    const Kind shown = kind();
    const QString needle = m_search->text().trimmed();
    const quint64 keep = m_list->currentItem() ? m_list->currentItem()->data(kIdRole).toULongLong() : 0;
    const int keepKind = m_list->currentItem() ? m_list->currentItem()->data(kKindRole).toInt() : -1;
    m_filling = true;
    m_list->clear();
    auto add = [&](Kind itemKind, const QString &mark, const QString &name, const QString &meta, quint64 id) {
        if (!needle.isEmpty() && !name.contains(needle, Qt::CaseInsensitive) && !mark.contains(needle, Qt::CaseInsensitive)) return;
        auto *item = new QListWidgetItem;
        item->setData(kIdRole, id);
        item->setData(kMarkRole, mark);
        item->setData(kNameRole, name);
        item->setData(kMetaRole, meta);
        item->setData(kKindRole, int(itemKind));
        item->setData(kUsesRole, usesOf(m_engine, itemKind, id));
        item->setData(kSwatchRole, swatchOf(itemKind, name));
        if (itemKind == Snapshots) item->setData(kThumbRole, m_engine->snapshot(m_engine->indexOfSnapshot(id)).thumbnail);
        item->setToolTip(QStringLiteral("%1\nDrag onto a step · double-click: add a step").arg(name));
        item->setFlags(item->flags() | Qt::ItemIsDragEnabled);
        m_list->addItem(item);
        if (id == keep && int(itemKind) == keepKind) m_list->setCurrentItem(item);
    };
    auto seconds = [](double s) { return QStringLiteral("%1 s").arg(s, 0, 'g', 4); };
    switch (shown) {
    case Snapshots: { // the library: its snapshots and its presets, in the order of its tree
        std::function<void(const std::vector<Engine::SnapshotNode> &)> walk = [&](const std::vector<Engine::SnapshotNode> &nodes) {
            for (const Engine::SnapshotNode &n : nodes) {
                if (n.snapshot) {
                    const int i = m_engine->indexOfSnapshot(n.snapshot);
                    const Engine::Snapshot sn = m_engine->snapshot(i);
                    const int values = int(m_engine->stepTiming(sn, StepFade()).rows.size());
                    add(Snapshots, QStringLiteral("S%1").arg(i + 1), sn.name, QStringLiteral("%1 · %2 values").arg(seconds(sn.fade)).arg(values), sn.id);
                } else if (n.preset) {
                    const int i = m_engine->indexOfPreset(n.preset);
                    const Engine::Preset pr = m_engine->preset(i);
                    add(Presets, QStringLiteral("P%1").arg(i + 1), pr.name, QStringLiteral("%1 · %2 values").arg(seconds(pr.fade)).arg(pr.values.size()), pr.id);
                } else {
                    walk(n.children);
                }
            }
        };
        walk(m_engine->libraryTree());
        break;
    }
    case Presets: break; // (the library's tab shows them)
    case Timelines:
        for (int i = 0; i < m_engine->animationCount(); ++i) {
            const Engine::Animation a = m_engine->animation(i);
            const double length = a.length();
            add(Timelines, QStringLiteral("T%1").arg(i + 1), a.name,
                (std::isfinite(length) ? seconds(length) : QStringLiteral("∞")) + QStringLiteral(" · timeline"), a.id);
        }
        break;
    case Profiles: {
        int n = 0;
        for (const auto &profile : m_engine->sequencer().profiles()) {
            const StepFade &f = profile.fade;
            const QString mode = f.mode == StepFade::Mode::Scale ? QStringLiteral("Scale") : f.mode == StepFade::Mode::Uniform ? QStringLiteral("Uniform") : QStringLiteral("Follow");
            add(Profiles, QStringLiteral("PR%1").arg(++n), profile.name, mode + (f.seconds >= 0 ? QStringLiteral(" · ") + seconds(f.seconds) : QString()), profile.id);
        }
        break;
    }
    }
    m_filling = false;
    switch (shown) {
    case Snapshots:
        m_add->setText(QStringLiteral("+  New snapshot step"));
        m_add->setToolTip(QStringLiteral("Stores the show as it is now, and a step recalling it after the one selected"));
        m_add->show();
        m_hint->setText(QStringLiteral("Drag a snapshot (S) or a preset (P) onto a step, or double-click it to add a step."));
        break;
    case Presets:
        m_add->hide();
        m_hint->setText(QStringLiteral("Presets are stored in the Presets tab. Drag one onto a step, or double-click it to add a step."));
        break;
    case Timelines:
        m_add->hide();
        m_hint->setText(QStringLiteral("Timelines are made in the Timelines tab. Drag one onto a step, or double-click it to add a step."));
        break;
    case Profiles:
        m_add->setText(QStringLiteral("+  New timing profile"));
        m_add->setToolTip(QStringLiteral("A way to time a recall, kept under a name: the steps that use it say only what they change"));
        m_add->show();
        m_hint->setText(QStringLiteral("Drag a profile onto the steps that recall a snapshot or a preset, or double-click it to give it to the selected steps."));
        break;
    }
}
