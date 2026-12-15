#include "Naming.h"
#include "SnapshotPanel.h"
#include "ValueCells.h"
#include <ColorPicker.h>
#include "LibraryRail.h"
#include "FittedTableHeader.h"
#include "AdaptiveSplitter.h"
#include "Commands.h"
#include "LibraryTree.h"
#include <QKeySequence>
#include "PresetEditor.h"
#include "EngineInternal.h"
#include "Widgets.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QDialog>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QMouseEvent>
#include <QTreeWidgetItemIterator>
#include <QUndoStack>
#include <QVBoxLayout>
#include <cmath>
#include <functional>

static const QSize kThumb(112, 63);

// Roles of the trees
enum {
    IdRole = Qt::UserRole,
    FieldRole = Qt::UserRole + 1,
    KeyRole = Qt::UserRole + 3,
    SnapshotRole = Qt::UserRole + 6,
    GroupRole = Qt::UserRole + 7,
    PresetRole = Qt::UserRole + 8,
    ConcordanceRole = Qt::UserRole + 9,
    ContentRole = Qt::UserRole + 10,
    ActiveRole = Qt::UserRole + 11,
    MetaRole = Qt::UserRole + 12, // the second line of a row: its fade and how many values
    UsesRole = Qt::UserRole + 13, // the steps that use it
    ChangedRole = Qt::UserRole + 14, // a value row whose stored value is not the show's
    DetailRowRole = Qt::UserRole + 16, // the row of the value chosen, opened under it: its editor, in the table itself
    ColorRole = Qt::UserRole + 17, // a group row that is a color: its address (its row in the snapshot is in the map)
    DiffRole = Qt::UserRole + 15 // a row of the library: how many of its values differ from the show (-1: not known yet)
};
// Columns of the tree of what a snapshot holds
enum Column { ColName, ColValue, ColTime, ColDelay };

// How a value gets there at the recall: the time the snapshot gives it, or gives a group it is in (`from`: the key that
// gives it; none: it follows the snapshot's fade)
static QJsonValue timingValue(const QJsonObject &layer, const QString &key, QString *from = nullptr)
{
    const QJsonObject timing = layer.value("timing").toObject();
    const QString k = Engine::timingKeyOf(timing, key);
    if (from) *from = k;
    return k.isEmpty() ? QJsonValue() : timing.value(k);
}

static QString timeText(const QJsonValue &v, bool inherited = false)
{
    if (!v.isDouble()) return QStringLiteral("Follow");
    const QString t = v.toDouble() <= 0 ? QStringLiteral("Cut") : QStringLiteral("%1 s").arg(v.toDouble(), 0, 'g', 4);
    return inherited ? QStringLiteral("↑ ") + t : t;
}

static QString valueText(const MemField &f, const QJsonValue &value)
{
    switch (f.kind) {
    case MemField::Bool: return value.toBool() ? QStringLiteral("On") : QStringLiteral("Off");
    case MemField::Number: return QString::number(value.toDouble() * f.scale, 'f', f.decimals) + f.suffix;
    case MemField::Choice: {
        const int k = f.keys.indexOf(value.toString());
        return k >= 0 ? f.labels.value(k) : value.toString();
    }
    default: return value.toString();
    }
}

// Expand stored definitions using the same JSON that is written to the project.
static QTreeWidgetItem *showStoredSettings(QTreeWidgetItem *parent, const QString &label, const QJsonValue &value)
{
    QString text;
    if (value.isObject() || value.isArray()) {
        const auto count = value.isObject() ? value.toObject().size() : value.toArray().size();
        if (count == 0) text = QStringLiteral("None");
    } else if (value.isBool()) {
        text = value.toBool() ? QStringLiteral("On") : QStringLiteral("Off");
    } else if (value.isDouble()) {
        text = QString::number(value.toDouble(), 'g', 15);
    } else {
        text = value.toString();
    }
    auto *item = new QTreeWidgetItem(parent, {label, text});
    item->setToolTip(1, text);
    if (value.isObject()) {
        const auto fields = value.toObject();
        for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
            QString name = it.key();
            name.replace(QLatin1Char('_'), QLatin1Char(' '));
            if (!name.isEmpty()) name[0] = name.at(0).toUpper();
            showStoredSettings(item, name, it.value());
        }
    } else if (value.isArray()) {
        const auto entries = value.toArray();
        for (qsizetype i = 0; i < entries.size(); ++i)
            showStoredSettings(item, QString::number(i + 1), entries.at(i));
    }
    return item;
}

// The object a field's row refers to: a layer of the snapshot, (-1) its composition, (-2 - k) its interaction k,
// (kFixtureRow - k) its fixture k, or (kTimelineRow - k) its timeline k
static constexpr int kFixtureRow = -1000000;
static constexpr int kTimelineRow = -2000000;
static QJsonObject rowObject(const Engine::Snapshot &m, int row)
{
    if (row <= kTimelineRow) return kTimelineRow - row < m.timelines.size() ? m.timelines.at(kTimelineRow - row).toObject() : QJsonObject();
    if (row <= kFixtureRow) return kFixtureRow - row < m.fixtures.size() ? m.fixtures.at(kFixtureRow - row).toObject() : QJsonObject();
    if (row <= -2) return -2 - row < m.interactions.size() ? m.interactions.at(-2 - row).toObject() : QJsonObject();
    if (row < 0) return m.composition;
    return row < m.layers.size() ? m.layers.at(row).toObject() : QJsonObject();
}
static bool setRowObject(Engine::Snapshot &m, int row, const QJsonObject &o)
{
    if (row <= kTimelineRow) {
        if (kTimelineRow - row >= m.timelines.size()) return false;
        m.timelines[kTimelineRow - row] = o;
        return true;
    }
    if (row <= kFixtureRow) {
        if (kFixtureRow - row >= m.fixtures.size()) return false;
        m.fixtures[kFixtureRow - row] = o;
        return true;
    }
    if (row <= -2) {
        if (-2 - row >= m.interactions.size()) return false;
        m.interactions[-2 - row] = o;
        return true;
    }
    if (row < 0) {
        m.composition = o;
        return true;
    }
    if (row >= m.layers.size()) return false;
    m.layers[row] = o;
    return true;
}

// Value at `path` inside a JSON tree; a numeric component addresses an array.
static QJsonValue jsonAt(const QJsonValue &root, const QStringList &path, int from = 0)
{
    if (from >= path.size()) return root;
    bool isIndex = false;
    const int idx = path[from].toInt(&isIndex);
    if (isIndex && root.isArray()) return jsonAt(root.toArray().at(idx), path, from + 1);
    return jsonAt(root.toObject().value(path[from]), path, from + 1);
}

// Copy of the tree with the value at `path` replaced
static QJsonValue jsonWith(const QJsonValue &root, const QStringList &path, const QJsonValue &v, int from = 0)
{
    if (from >= path.size()) return v;
    bool isIndex = false;
    const int idx = path[from].toInt(&isIndex);
    if (isIndex && root.isArray()) {
        QJsonArray a = root.toArray();
        if (idx < 0 || idx >= a.size()) return root;
        a[idx] = jsonWith(a.at(idx), path, v, from + 1);
        return a;
    }
    QJsonObject o = root.toObject();
    o[path[from]] = jsonWith(o.value(path[from]), path, v, from + 1);
    return o;
}

static QPixmap thumbnail(const QImage &thumb)
{
    QPixmap pm(kThumb);
    pm.fill(Qt::black);
    QPainter p(&pm);
    if (!thumb.isNull()) {
        const QImage s = thumb.scaled(kThumb, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        p.drawImage(QPoint((kThumb.width() - s.width()) / 2, (kThumb.height() - s.height()) / 2), s);
    }
    return pm;
}

namespace {
// What a row of a list is, in a drag inside it: "s<id>" a member, "g<id>" a group
constexpr const char *kNodeMime = "application/x-nyxmap-snapshot-node";
using Node = Engine::SnapshotNode;

// Wide enough for its text: a style sheet's padding does not count in a button's size hint
void fitText(QPushButton *button, int padding = 18)
{
    button->setMinimumWidth(button->fontMetrics().horizontalAdvance(button->text()) + padding);
}
} // namespace

// The list of the snapshots: the one recalled last is marked apart from the selection — a green stripe on its left
// and ▶ before its number — and its fade fills the row's bottom while it runs.
namespace {
const QColor kLiveSnapshot(76, 217, 100);

// The default time of a row (its fade), edited in its cell: a number box over the cell, taken when it is left or Return
void editFadeCell(QTreeWidget *table, QTreeWidgetItem *row, double fade, const std::function<void(double)> &apply)
{
    const QRect line = table->visualItemRect(row);
    auto *box = new NumberBox(table->viewport());
    box->setRange(0, 600);
    box->setDecimals(1);
    box->setSingleStep(0.5);
    box->setSuffix(QStringLiteral(" s"));
    box->setGeometry(table->header()->sectionViewportPosition(2), line.top(), table->header()->sectionSize(2), line.height());
    box->setValue(fade);
    box->show();
    box->setFocus();
    if (QLineEdit *text = box->findChild<QLineEdit *>()) text->selectAll();
    auto taken = std::make_shared<bool>(false);
    QObject::connect(box, &QAbstractSpinBox::editingFinished, box, [box, taken, fade, apply] {
        if (*taken) return;
        *taken = true;
        if (box->value() != fade) apply(box->value());
        box->deleteLater();
    });
}

// The two buttons of a library row, at its right: PLAY (always) and Update (only when the row differs from the show), as
// rectangles of the row's second column. The delegate paints them and the list's viewport hears them: one place for both.
struct RowButtons { QRectF play, update, uses; };
static RowButtons libraryRowButtons(const QRect &row, int diff)
{
    RowButtons b;
    const qreal top = row.top() + (row.height() - 24) / 2.0;
    b.play = QRectF(row.right() - 64, top, 58, 24);
    qreal left = b.play.left() - 6;
    if (diff > 0) {
        b.update = QRectF(left - 82, top, 82, 24);
        left = b.update.left() - 6;
    } else if (diff == 0) {
        b.update = QRectF(left - 52, top, 52, 24); // the green "= live": no button
        left = b.update.left() - 6;
    }
    b.uses = QRectF(left - 34, top, 34, 24);
    return b;
}

// A row of the library's lists, on two lines: the name, and under it its time and how many values; at the right, where it is used
// (×N: the steps that use it, more than one in teal). The picture stored with a snapshot stays at its left.
class LibraryRowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &index) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(opt, index);
        s.setHeight(std::max(s.height(), 42));
        return s;
    }

protected:
    void paintRow(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const
    {
        const QModelIndex first = index.siblingAtColumn(0);
        const bool member = first.data(SnapshotRole).toULongLong() || first.data(PresetRole).toULongLong();
        if (index.column() == 0 && member) { // its number as a chip of its kind, as in the sequences' rail
            QStyleOptionViewItem o(opt);
            initStyleOption(&o, index);
            const QString number = o.text;
            o.text.clear();
            (opt.widget ? opt.widget->style() : QApplication::style())->drawControl(QStyle::CE_ItemViewItem, &o, p, opt.widget);
            const bool preset = first.data(PresetRole).toULongLong() != 0;
            const QString label = preset ? number : QStringLiteral("S") + number; // a preset's already reads P1
            const QColor kind = theme::cueColor(preset ? theme::CueKind::Preset : theme::CueKind::Snapshot);
            const bool live = first.data(ActiveRole).toBool();
            p->save();
            p->setRenderHint(QPainter::Antialiasing);
            QFont small = opt.font;
            small.setPixelSize(10);
            small.setBold(true);
            p->setFont(small);
            const int w = std::max(26, QFontMetrics(small).horizontalAdvance(label) + 12);
            const QRectF chip(opt.rect.right() - w - 6, opt.rect.center().y() - 9, w, 18);
            QColor fill = live ? kLiveSnapshot : kind;
            fill.setAlpha(live ? 60 : 55);
            p->setPen(Qt::NoPen);
            p->setBrush(fill);
            p->drawRoundedRect(chip, 5, 5);
            p->setPen(live ? kLiveSnapshot : kind.lighter(150));
            p->drawText(chip, Qt::AlignCenter, label);
            p->restore();
            return;
        }
        if (index.column() != 1 || !member) {
            QStyledItemDelegate::paint(p, opt, index);
            return;
        }
        QStyleOptionViewItem o(opt);
        initStyleOption(&o, index);
        const QString name = o.text;
        o.text.clear();
        (opt.widget ? opt.widget->style() : QApplication::style())->drawControl(QStyle::CE_ItemViewItem, &o, p, opt.widget);
        p->save();
        p->setClipRect(opt.rect, Qt::IntersectClip);
        p->setRenderHint(QPainter::Antialiasing);
        const bool selected = opt.state & QStyle::State_Selected;
        const int uses = index.data(UsesRole).toInt();
        const QString badge = QStringLiteral("×%1").arg(uses);
        QFont small = opt.font;
        small.setPixelSize(10);
        const QVariant known = first.data(DiffRole);
        const int diff = known.isValid() ? known.toInt() : -1;
        const RowButtons rb = libraryRowButtons(opt.rect, diff);
        const bool multi = uses > 1;
        const QRectF br = rb.uses.adjusted(4, 3, 0, -3);
        p->setFont(small);
        p->setPen(QPen(multi ? QColor(44, 88, 96) : QColor(80, 80, 80), 1));
        p->setBrush(Qt::NoBrush);
        p->drawRoundedRect(br.adjusted(.5, .5, -.5, -.5), 9, 9);
        p->setPen(multi ? QColor(159, 214, 222) : (uses ? QColor(164, 164, 164) : QColor(120, 120, 120)));
        p->drawText(br, Qt::AlignCenter, badge);
        qreal chipsLeft = rb.uses.left();
        QFont chipFont = small;
        chipFont.setBold(true);
        chipFont.setPixelSize(11);
        if (diff > 0) { // the distance from the show, and the button that takes the show as it is now
            p->setPen(QPen(QColor(107, 74, 31), 1));
            p->setBrush(QColor(42, 31, 18));
            p->drawRoundedRect(rb.update.adjusted(.5, .5, -.5, -.5), 6, 6);
            p->setFont(chipFont);
            p->setPen(QColor(255, 197, 138));
            p->drawText(rb.update, Qt::AlignCenter, QStringLiteral("Update · %1").arg(diff));
        } else if (diff == 0) {
            p->setFont(chipFont);
            p->setPen(QColor(143, 214, 164));
            p->drawText(rb.update, Qt::AlignCenter, QStringLiteral("● = live"));
        }
        // PLAY: the only green of the row, full on the selected one
        p->setPen(QPen(QColor(98, 173, 128), 1));
        p->setBrush(selected ? QColor(47, 107, 58) : QColor(26, 40, 29));
        p->drawRoundedRect(rb.play.adjusted(.5, .5, -.5, -.5), 6, 6);
        chipFont.setPixelSize(10);
        chipFont.setLetterSpacing(QFont::AbsoluteSpacing, 1);
        p->setFont(chipFont);
        p->setPen(selected ? QColor(234, 251, 234) : QColor(143, 214, 164));
        p->drawText(rb.play, Qt::AlignCenter, QStringLiteral("PLAY ▶"));
        const int left = opt.rect.left() + (index.data(Qt::DecorationRole).isValid() ? opt.decorationSize.width() + 14 : 8);
        const int width = int(chipsLeft) - left - 6;
        QFont title = opt.font;
        title.setPixelSize(13);
        title.setBold(index.data(Qt::FontRole).isValid() && index.data(Qt::FontRole).value<QFont>().bold());
        p->setFont(title);
        const QVariant fg = index.data(Qt::ForegroundRole);
        p->setPen(fg.isValid() ? fg.value<QBrush>().color() : opt.palette.color(selected ? QPalette::HighlightedText : QPalette::Text));
        p->drawText(QRect(left, opt.rect.top() + 5, width, 17), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(title).elidedText(name, Qt::ElideRight, width));
        QFont meta = opt.font;
        meta.setFamilies({QStringLiteral("JetBrains Mono"), QStringLiteral("Menlo"), QStringLiteral("monospace")});
        meta.setPixelSize(10);
        p->setFont(meta);
        p->setPen(selected ? opt.palette.color(QPalette::HighlightedText).darker(115) : QColor(138, 138, 144));
        p->drawText(QRect(left, opt.rect.top() + 23, width, 14), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(meta).elidedText(index.data(MetaRole).toString(), Qt::ElideRight, width));
        p->restore();
    }
};

class SnapshotRowDelegate : public LibraryRowDelegate
{
public:
    SnapshotRowDelegate(Engine *e, QObject *parent) : LibraryRowDelegate(parent), m_engine(e) {}
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override
    {
        paintRow(p, opt, index);
        const Engine::RecallProgress r = m_engine->recallProgress();
        if (!r.snapshot || index.siblingAtColumn(0).data(SnapshotRole).toULongLong() != r.snapshot) return;
        p->save();
        if (index.column() == 0) p->fillRect(QRectF(opt.rect.left(), opt.rect.top(), 4, opt.rect.height()),
            index.siblingAtColumn(0).data(ConcordanceRole).toInt() == 2 ? QColor("#f0a348") : kLiveSnapshot);
        if (r.running()) { // the whole row's width is the snapshot's time
            const QAbstractItemView *view = qobject_cast<const QAbstractItemView *>(opt.widget);
            const int total = view ? view->viewport()->width() : opt.rect.width();
            const double fill = r.fraction() * total;
            const QRectF bar(opt.rect.left(), opt.rect.bottom() - 2, opt.rect.width(), 3);
            const QRectF done = bar.intersected(QRectF(0, bar.top(), fill, bar.height()));
            if (!done.isEmpty()) p->fillRect(done, kLiveSnapshot);
        }
        p->restore();
    }

private:
    Engine *m_engine;
};

class PresetRowDelegate : public LibraryRowDelegate
{
public:
    PresetRowDelegate(Engine *e, QObject *parent) : LibraryRowDelegate(parent), m_engine(e) {}
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override
    {
        paintRow(p, opt, index);
        const Engine::RecallProgress r = m_engine->recallProgress();
        const quint64 id = index.siblingAtColumn(0).data(PresetRole).toULongLong();
        const bool mine = id && r.preset == id;
        if (!mine || !r.running()) return;
        // The whole row's width is the preset's time: the green line runs under it
        const QAbstractItemView *view = qobject_cast<const QAbstractItemView *>(opt.widget);
        const int total = view ? view->viewport()->width() : opt.rect.width();
        const QRectF bar(opt.rect.left(), opt.rect.bottom() - 2, opt.rect.width(), 3);
        const QRectF done = bar.intersected(QRectF(0, bar.top(), r.fraction() * total, bar.height()));
        if (!done.isEmpty()) p->fillRect(done, kLiveSnapshot);
    }

private:
    Engine *m_engine;
};

// A step of an undo stack that is two functions: used where what changes is not one of the library's lists
class FunctionCommand : public QUndoCommand
{
public:
    FunctionCommand(std::function<void()> undo, std::function<void()> redo, const QString &text) : m_undo(std::move(undo)), m_redo(std::move(redo))
    {
        setText(text);
    }
    void undo() override { m_undo(); }
    void redo() override { m_redo(); }

private:
    std::function<void()> m_undo, m_redo;
};

// The one list: a preset's row as a preset's, any other as a snapshot's (a group's falls to the default)
class MixedRowDelegate : public QStyledItemDelegate
{
public:
    MixedRowDelegate(Engine *e, QObject *parent)
        : QStyledItemDelegate(parent), m_snapshots(new SnapshotRowDelegate(e, this)), m_presets(new PresetRowDelegate(e, this))
    {
    }
    QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &index) const override { return m_snapshots->sizeHint(opt, index); }
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override
    {
        if (index.siblingAtColumn(0).data(PresetRole).toULongLong()) m_presets->paint(p, opt, index);
        else m_snapshots->paint(p, opt, index);
    }

private:
    SnapshotRowDelegate *m_snapshots;
    PresetRowDelegate *m_presets;
};
} // namespace

SnapshotPanel::SnapshotPanel(Engine *engine, QUndoStack *undo, QWidget *parent)
    : QWidget(parent), m_engine(engine), m_undo(undo)
{
    auto *h = new QHBoxLayout(this);
    h->setContentsMargins(8, 4, 8, 4);
    auto *split = new AdaptiveSplitter(560);
    split->setChildrenCollapsible(false);
    h->addWidget(split);

    // --- The library: the snapshots and the presets in one list (number, name, fade), in groups
    auto *left = new QWidget;
    auto *lv = new QVBoxLayout(left);
    lv->setContentsMargins(0, 0, 0, 0);
    auto *bar = new QHBoxLayout;
    bar->setSpacing(4);
    m_store = new QPushButton(QStringLiteral("＋ New"));
    m_store->setObjectName(QStringLiteral("libraryAdd"));
    m_store->setToolTip(QStringLiteral("A new snapshot (the current state of the layers) or a new preset (empty)"));
    m_store->setObjectName(QStringLiteral("libraryAdd"));
    m_store->setStyleSheet(QStringLiteral("QPushButton { color:#9fd6de; background:#183437; border:1px solid #2c5860; border-radius:6px; padding:4px 10px; }"
                                          "QPushButton:hover { background:#1d4044; } QPushButton::menu-indicator { subcontrol-position: right center; right: 4px; }"));
    m_go = new QPushButton(QStringLiteral("PLAY ▶"));
    m_go->setStyleSheet("QPushButton { font-weight:bold; background:#2f6b3a; color:white; padding:3px 8px; }");
    m_go->setToolTip(QStringLiteral("Recall the selected snapshot (⌘Return in the list)"));
    m_newGroup = new QPushButton(QStringLiteral("▤"));
    m_newGroup->setObjectName(QStringLiteral("libraryGroup"));
    symbolButton(m_newGroup);
    m_newGroup->setToolTip(QStringLiteral("A new group: drag snapshots and presets (and groups) into it"));
    lv->addLayout(bar);
    m_list = new LibraryList(SnapshotRole, GroupRole, kNodeMime, {QString::fromLatin1(kSnapshotMime), QString::fromLatin1(kPresetMime)});
    m_list->setPresetRole(PresetRole);
    m_list->carry = [](QMimeData *m, QTreeWidgetItem *it) { // onto a step of a sequence
        if (const quint64 preset = it->data(0, PresetRole).toULongLong()) m->setData(kPresetMime, QByteArray::number(preset));
        else m->setData(kSnapshotMime, QByteArray::number(it->data(0, SnapshotRole).toULongLong()));
        m->setText(it->text(1));
    };
    m_groups = std::make_shared<LibraryGroups>(m_list, QStringLiteral("Library"), LibraryGroups::Access{
        [this] { return m_engine->libraryTree(); },
        [this](const LibraryGroups::Tree &before, const LibraryGroups::Tree &after, const QString &text) {
            m_undo->push(new cmd::SetLibraryTree([e = m_engine](const LibraryGroups::Tree &tree) { e->setLibraryTree(tree); }, before, after, text));
            emit edited();
        },
        [this](const LibraryGroups::Tree &tree) {
            m_applying = true;
            m_engine->setLibraryTree(tree);
            m_applying = false;
            emit edited();
        },
        [this] { return m_filling; },
        [this] { return m_engine->newSnapshotGroupId(); }});
    m_presets = m_list; // the presets are rows of the same list
    m_presetGroups = m_groups;
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setColumnCount(3);
    m_list->setIconSize(QSize(56, 32));
    m_list->setHeaderLabels({QStringLiteral("#"), QStringLiteral("Name"), QStringLiteral("Fade")});
    m_list->headerItem()->setTextAlignment(0, Qt::AlignRight | Qt::AlignVCenter); // over the numbers and the times they head
    m_list->headerItem()->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
    m_list->setRootIsDecorated(true);
    m_list->setIndentation(12);
    m_list->setUniformRowHeights(true);
    m_list->setAlternatingRowColors(true);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setDragEnabled(true);
    m_list->setDragDropMode(QAbstractItemView::DragDrop);
    m_list->setDropIndicatorShown(true);
    m_list->setDefaultDropAction(Qt::MoveAction);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers); // a double-click or Return renames
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->header()->setStretchLastSection(false);
    m_list->setColumnWidth(0, 54); // room for the groups' indentation
    m_list->setColumnWidth(2, 58);
    m_list->setColumnHidden(2, true); // its time is on the row's second line: the room goes to the name and the two buttons
    new FittedTableHeader(m_list, m_list->header(), 1);
    m_list->setToolTip(QStringLiteral("⌘Return: recall · Double-click or Return: rename · Delete: delete · ⌘D: duplicate · ⌘G: new group\n"
                                      "Drag to reorder, into a group, or onto a step of a sequence\n"
                                      "Only the green PLAY ▶ of a row plays · green: the snapshot recalled last, and the line under it: its fade\n"
                                      "A snapshot is the whole scene (what it does not hold is switched off); a preset holds only the values put in it (P1, P2…)"));
    m_list->setItemDelegate(new MixedRowDelegate(m_engine, m_list));
    { // the fade running moves the line under its snapshot or its preset
        auto *t = new QTimer(this);
        t->setInterval(33);
        connect(t, &QTimer::timeout, this, [this] {
            const Engine::RecallProgress r = m_engine->recallProgress();
            if (r.running() || m_wasRunning) m_list->viewport()->update();
            m_wasRunning = r.running();
        });
        t->start();
    }
    m_list->setObjectName(QStringLiteral("snapshotList"));
    bar->insertWidget(0, new LibraryFilter(m_list, QStringLiteral("snapshotFilter"), [this] { refresh(); }), 1);
    lv->addWidget(m_list, 1);
    left->setMinimumWidth(220);
    m_modeListStack = new QStackedWidget;
    m_modeListStack->setObjectName(QStringLiteral("snapshotPresetLists"));
    m_modeListStack->addWidget(left); // the one list, snapshots and presets
    split->addWidget(m_modeListStack);

    // --- The buttons of the presets: in the library's bar, shown when a preset is the row selected
    m_presetEdit = new QPushButton(QStringLiteral("Edit"));
    m_presetEdit->setCheckable(true);
    m_presetEdit->setObjectName(QStringLiteral("presetEdit"));
    m_presetEdit->setToolTip(QStringLiteral("Edit mode (%1): the values of the selected preset are underlined in the inspector "
                                            "(green; orange once changed), those that could go in it in red, and the window is framed "
                                            "in red. Click a value's name — or Alt-click its field — to put it in the preset or take it out.")
                                 .arg(QKeySequence(Qt::CTRL | Qt::Key_P).toString(QKeySequence::NativeText)));
    // On, it is as loud as the frame around the window: the same red
    m_presetEdit->setStyleSheet(QStringLiteral("QPushButton:checked { background:#eb4034; color:white; font-weight:bold; }"));
    m_presetNew = new QPushButton(this); // pressed by the add menu and the list's: it is not shown
    m_presetNew->hide();
    m_presetNew->setObjectName(QStringLiteral("presetNew"));
    m_presetGo = new QPushButton(QStringLiteral("PLAY ▶"));
    m_presetGo->setStyleSheet("QPushButton { font-weight:bold; background:#2f6b3a; color:white; padding:3px 8px; }");
    m_presetGo->setToolTip(QStringLiteral("Recall the selected preset (⌘Return in the list)"));

    // --- What the selected snapshot holds
    m_inspector = new QWidget;
    auto *iv = new QVBoxLayout(m_inspector);
    iv->setContentsMargins(6, 0, 0, 0);
    auto *concordance = new QTimer(this);
    concordance->setInterval(500);
    connect(concordance, &QTimer::timeout, this, [this] {
        if (!m_middle->isVisible()) return; // the sheet is in the inspector, which may be on another tab: nothing to read then
        if (m_middle->currentIndex() == 1) { // a preset
            markPresetChanged();
            applyChangedOnly();
            refreshStatus();
            return;
        }
        const int index = selected();
        if (index < 0) return;
        QString reason;
        const bool same = m_engine->snapshotMatches(m_engine->snapshot(index).id, &reason);
        m_driftReason = same ? QString() : reason;
        markChanged();
        applyChangedOnly();
        refreshStatus();
        if (auto *item = itemOf(index)) {
            item->setData(0, ConcordanceRole, same ? 1 : 2);
            item->setToolTip(0, same ? QStringLiteral("Matches live state") : QStringLiteral("Modified: ") + reason);
            item->setForeground(0, same ? QColor("#4cd964") : QColor("#f0a348"));
        }
    });
    concordance->start();
    {
        auto *diffs = new QTimer(this);
        diffs->setInterval(600);
        connect(diffs, &QTimer::timeout, this, [this] { if (m_list->isVisible()) refreshDiffs(); });
        diffs->start();
    }
    m_update = new QPushButton(QStringLiteral("Update"));
    m_update->setToolTip(QStringLiteral("Store the current state of the layers into this snapshot"));
    m_delete = new QPushButton(QStringLiteral("Delete"));
    m_delete->setText(QStringLiteral("−"));
    m_delete->setToolTip(QStringLiteral("Delete selected snapshot"));
    m_delete->setObjectName(QStringLiteral("snapshotDelete"));
    symbolButton(m_delete);
    m_update->setObjectName(QStringLiteral("snapshotUpdate"));
    auto *duplicateSnapshot = new QPushButton(QStringLiteral("⧉"));
    symbolButton(duplicateSnapshot);
    duplicateSnapshot->setToolTip(QStringLiteral("Duplicate snapshot (Ctrl/Cmd+D)"));
    duplicateSnapshot->setObjectName("snapshotDuplicate");
    fitText(m_update);
    fitText(m_go, 22);
    connect(duplicateSnapshot, &QPushButton::clicked, this, [this] { duplicateSelected(false); });
    m_layers = new QTreeWidget;
    m_layers->setObjectName(QStringLiteral("snapshotValues"));
    m_layers->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_layers->setColumnCount(4);
    m_layers->setHeaderLabels({QStringLiteral("Layer / value"), QStringLiteral("Value"), QStringLiteral("Time"), QStringLiteral("Delay")});
    m_layers->setRootIsDecorated(true);
    m_layers->setIndentation(12);
    m_layers->setUniformRowHeights(true);
    m_layers->setAlternatingRowColors(true);
    m_layers->header()->setStretchLastSection(false);
    m_layers->setColumnWidth(ColValue, 96);
    m_layers->setColumnWidth(ColTime, 53);
    m_layers->setColumnWidth(ColDelay, 53);
    new FittedTableHeader(m_layers, m_layers->header(), 0);
    m_layers->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_layers->setToolTip(QStringLiteral("Unchecked layers are left alone when the snapshot is recalled; layers the snapshot "
                                        "does not know are hidden.\nValues are changed in their row; click a Time or Delay to choose "
                                        "how it gets there (Shift+Return)."));
    iv->addWidget(m_layers, 1);

    m_middle = new QStackedWidget;
    m_middle->setObjectName(QStringLiteral("snapshotPresetInspector"));
    m_middle->addWidget(m_inspector);
    m_middle->addWidget(buildPresetView());
    m_presetDelete->setText(QStringLiteral("−"));
    symbolButton(m_presetDelete);
    m_presetDelete->setToolTip(QStringLiteral("Delete selected preset"));
    m_presetDelete->setObjectName(QStringLiteral("presetDelete"));
    m_presetUpdate->setText(QStringLiteral("Update"));
    m_presetUpdate->setObjectName(QStringLiteral("presetUpdate"));
    auto *duplicatePreset = new QPushButton(QStringLiteral("⧉"));
    symbolButton(duplicatePreset);
    duplicatePreset->setToolTip(QStringLiteral("Duplicate preset"));
    duplicatePreset->setObjectName(QStringLiteral("presetDuplicate"));
    // The one bar: what holds for both, then the buttons of the kind of the row selected (the others hidden)
    m_snapshotButtons = {m_delete, m_update, duplicateSnapshot, m_go};
    m_presetButtons = {m_presetEdit, m_presetDelete, m_presetUpdate, duplicatePreset, m_presetGo};
    {
        auto *add = new QMenu(m_store);
        add->addAction(QStringLiteral("New Snapshot (current state of the layers)"), this, &SnapshotPanel::store);
        add->addAction(QStringLiteral("New Preset (empty: fill it in Edit mode, or right-click a value › Add to Preset)"), m_presetNew, &QPushButton::click);
        add->addAction(QStringLiteral("New Group"), m_newGroup, &QPushButton::click);
        m_store->setMenu(add);
    }
    bar->addWidget(m_store);
    // The buttons that have a menu entry or a key stay alive, out of sight: what is shown of the selection is its card
    for (QPushButton *b : m_snapshotButtons + m_presetButtons + QList<QPushButton *>{m_newGroup}) {
        b->setParent(left);
        b->hide();
    }
    installRowButtons();
    fitText(m_presetEdit);
    fitText(m_presetUpdate);
    fitText(m_presetGo, 22);
    connect(duplicatePreset, &QPushButton::clicked, this, [this] { duplicateSelected(true); });
    // The sheet's status: how it stands against the show, and what to do about it. Above both kinds of content
    m_valuesPanel = new QWidget;
    auto *panelLayout = new QVBoxLayout(m_valuesPanel);
    panelLayout->setContentsMargins(0, 0, 0, 0);
    panelLayout->setSpacing(4);
    m_statusBar = new QWidget;
    m_statusBar->setObjectName(QStringLiteral("valuesStatus"));
    auto *statusLayout = new QVBoxLayout(m_statusBar);
    statusLayout->setContentsMargins(6, 2, 0, 0);
    statusLayout->setSpacing(2);
    m_statusLabel = new QLabel;
    m_statusLabel->setObjectName(QStringLiteral("valuesStatusLabel"));
    m_statusLabel->setWordWrap(true);
    m_usageLabel = new QLabel;
    m_usageLabel->setObjectName(QStringLiteral("valuesUsage"));
    m_usageLabel->setWordWrap(true);
    m_usageLabel->setStyleSheet(QStringLiteral("font-size:11px; color:#a4a4ae;"));
    auto *statusButtons = new QHBoxLayout;
    statusButtons->setSpacing(4);
    m_updateAll = new QPushButton(QStringLiteral("Update all"));
    m_updateAll->setObjectName(QStringLiteral("valuesUpdateAll"));
    m_updateAll->setToolTip(QStringLiteral("Store the show as it is now in all the values of this one"));
    m_updateSelected = new QPushButton(QStringLiteral("Update selected"));
    m_updateSelected->setObjectName(QStringLiteral("valuesUpdateSelected"));
    m_updateSelected->setToolTip(QStringLiteral("Store the show as it is now in the values selected below"));
    m_changedOnly = new QPushButton(QStringLiteral("Changed only"));
    m_changedOnly->setObjectName(QStringLiteral("valuesChangedOnly"));
    m_changedOnly->setCheckable(true);
    m_changedOnly->setToolTip(QStringLiteral("Show only the values that are not the show's (orange)"));
    m_compare = new QPushButton(QStringLiteral("Compare…"));
    m_compare->setObjectName(QStringLiteral("valuesCompare"));
    m_compare->setToolTip(QStringLiteral("The values that differ between this one and another snapshot or preset"));
    {
        auto *others = new QMenu(m_compare);
        connect(others, &QMenu::aboutToShow, this, [this, others] { // the others: the library as it is now
            others->clear();
            const bool preset = m_middle->currentIndex() == 1;
            const quint64 self = preset ? (selectedPreset() >= 0 ? m_engine->preset(selectedPreset()).id : 0)
                                        : (selected() >= 0 ? m_engine->snapshot(selected()).id : 0);
            for (int i = 0; i < m_engine->snapshotCount(); ++i) {
                const Engine::Snapshot s = m_engine->snapshot(i);
                if (!preset && s.id == self) continue;
                others->addAction(QStringLiteral("S%1  %2").arg(i + 1).arg(s.name), this, [this, id = s.id] { showComparison(false, id); });
            }
            others->addSeparator();
            for (int i = 0; i < m_engine->presetCount(); ++i) {
                const Engine::Preset p = m_engine->preset(i);
                if (preset && p.id == self) continue;
                others->addAction(QStringLiteral("P%1  %2").arg(i + 1).arg(p.name), this, [this, id = p.id] { showComparison(true, id); });
            }
        });
        m_compare->setMenu(others);
    }
    for (QPushButton *b : {m_updateAll, m_updateSelected, m_changedOnly, m_compare}) {
        fitText(b);
        statusButtons->addWidget(b);
    }
    m_valuesFilter = new QLineEdit;
    m_valuesFilter->setObjectName(QStringLiteral("valuesFilter"));
    m_valuesFilter->setPlaceholderText(QStringLiteral("Filter the values (%1)").arg(QKeySequence(QKeySequence::Find).toString(QKeySequence::NativeText)));
    m_valuesFilter->setClearButtonEnabled(true);
    m_valuesFilter->setToolTip(QStringLiteral("Only the values whose name or address holds this, whatever the case"));
    connect(m_valuesFilter, &QLineEdit::textChanged, this, [this] { applyChangedOnly(); });
    {   // The filter's own keys: ⌘F brings it forward, Esc empties it and gives the sheet back
        auto *find = new QShortcut(QKeySequence::Find, m_valuesPanel);
        find->setContext(Qt::WidgetWithChildrenShortcut);
        connect(find, &QShortcut::activated, this, [this] {
            m_valuesFilter->setFocus();
            m_valuesFilter->selectAll();
        });
    }
    // Two lines: how it stands and who uses it, then the filter and the buttons (the filter takes what they leave)
    auto *statusRow = new QHBoxLayout;
    statusRow->setSpacing(10);
    statusRow->addWidget(m_statusLabel);
    statusRow->addWidget(m_usageLabel, 1);
    statusLayout->addLayout(statusRow);
    statusButtons->insertWidget(0, m_valuesFilter, 1);
    statusLayout->addLayout(statusButtons);
    panelLayout->addWidget(m_statusBar);
    panelLayout->addWidget(m_middle, 1);
    split->addWidget(m_valuesPanel);
    connect(m_updateAll, &QPushButton::clicked, this, [this] {
        if (m_middle->currentIndex() == 1) {
            if (const int i = selectedPreset(); i >= 0) updateContent(true, m_engine->preset(i).id);
        } else if (const int i = selected(); i >= 0) {
            updateContent(false, m_engine->snapshot(i).id);
        }
        refreshStatus();
    });
    connect(m_updateSelected, &QPushButton::clicked, this, [this] {
        if (m_middle->currentIndex() == 1) updatePresetSelected();
        else updateWithLive();
        refreshStatus();
    });
    connect(m_changedOnly, &QPushButton::toggled, this, [this](bool) { applyChangedOnly(); });
    // Return in the sheet goes on to the editor of the value chosen (its first field), as a form does; Esc there comes back to the sheet
    m_layerCells = new ValueCells(m_layers, ColValue, [this](QTreeWidgetItem *it) { return snapshotCell(it); });
    m_presetCells = new ValueCells(m_presetValues, ColValue, [this](QTreeWidgetItem *it) { return presetCell(it); });
    for (QTreeWidget *sheet : {m_layers, m_presetValues}) {
        new ListKeys(sheet, {[this] { focusDetail(); }, {}, {}, {}, {}});
        sheet->installEventFilter(this); // Shift+Return, Esc: the timing panel
        // A cell without a widget; one with a field is watched itself (watchTimingCell)
        connect(sheet, &QTreeWidget::itemPressed, this, [this, sheet](QTreeWidgetItem *it, int column) {
            if (column >= ColTime && !sheet->itemWidget(it, column) && !(QApplication::mouseButtons() & Qt::RightButton))
                toggleDetail(it);
        });
    }


    // --- The selected value: its editor opens under its row, in the sheet itself (see beginDetail / attachDetail)
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 2);
    split->setStretchFactor(2, 1);
    split->setSizes({480, 260});
    connectPresets();
    setupContentEditing();

    connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *it) {
        if (m_filling) return;
        m_detailFor.clear(); // another content: its panels are asked for again
        const quint64 preset = it ? it->data(0, PresetRole).toULongLong() : 0;
        // The shared controller may already have been destroyed during window teardown.
        if (PresetEditor *editor = PresetEditor::instance()) editor->select(preset);
        if (it && !it->data(0, GroupRole).toULongLong()) setMode(preset ? 1 : 0); // what a preset holds, or what a snapshot does
        updateButtons();
        refreshStatus();
        if (preset) {
            showPreset();
            emit contentSelected(true, preset);
            return;
        }
        showInspector(selected());
        if (const int chosen = selected(); chosen >= 0) emit contentSelected(false, m_engine->snapshot(chosen).id);
    });
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it, int column) {
        if (it->data(0, GroupRole).toULongLong()) return m_list->editItem(it, 0);
        if (column != 2) { // a step with it (renaming: Return, or the menu)
            const quint64 presetId = it->data(0, PresetRole).toULongLong();
            emit contentActivated(presetId != 0, presetId ? presetId : it->data(0, SnapshotRole).toULongLong());
            return;
        }
        if (const quint64 presetId = it->data(0, PresetRole).toULongLong()) {
            const int i = m_engine->indexOfPreset(presetId);
            if (i < 0) return;
            editFadeCell(m_list, it, m_engine->preset(i).fade, [this, presetId](double v) {
                cmd::editPresets(m_undo, m_engine, QStringLiteral("Preset Fade"), [presetId, v](std::vector<Engine::Preset> &all) {
                    for (Engine::Preset &p : all)
                        if (p.id == presetId) p.fade = v;
                });
                emit edited();
            });
            return;
        }
        const quint64 id = it->data(0, SnapshotRole).toULongLong();
        const int i = m_engine->indexOfSnapshot(id);
        if (i < 0) return;
        editFadeCell(m_list, it, m_engine->snapshot(i).fade, [this, id](double v) {
            const int at = m_engine->indexOfSnapshot(id);
            if (at < 0) return;
            Engine::Snapshot m = m_engine->snapshot(at);
            m.fade = v;
            m_applying = true;
            m_engine->setSnapshot(at, m);
            m_applying = false;
            if (QTreeWidgetItem *item = itemOf(at)) item->setText(2, QStringLiteral("%1 s").arg(v, 0, 'f', 1));
            emit edited();
        });
    });
    // A name typed in the row: taken once the editor is closed, the list being built again from it
    connect(m_list, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *it, int column) {
        const quint64 id = it->data(0, SnapshotRole).toULongLong(), presetId = it->data(0, PresetRole).toULongLong();
        if (m_filling || column != 1 || !(id || presetId)) return;
        const QString name = it->text(1).trimmed();
        QMetaObject::invokeMethod(this, [this, id, presetId, name] {
            if (presetId) {
                const int i = m_engine->indexOfPreset(presetId);
                if (i < 0) return;
                if (name.isEmpty() || m_engine->preset(i).name == name) return refresh();
                cmd::editPresets(m_undo, m_engine, QStringLiteral("Rename Preset"), [presetId, name](std::vector<Engine::Preset> &all) {
                    for (Engine::Preset &p : all)
                        if (p.id == presetId) p.name = name;
                });
                emit edited();
                return;
            }
            const int i = m_engine->indexOfSnapshot(id);
            if (i < 0) return;
            Engine::Snapshot m = m_engine->snapshot(i);
            if (name.isEmpty() || m.name == name) return refresh();
            m.name = name;
            m_engine->setSnapshot(i, m);
            emit edited();
        }, Qt::QueuedConnection);
    });
    connect(m_newGroup, &QPushButton::clicked, this, [this] { m_groups->newGroup(); });
    new ListKeys(m_list, {[this] {
                              if (QTreeWidgetItem *it = m_list->currentItem())
                                  m_list->editItem(it, it->data(0, GroupRole).toULongLong() ? 0 : 1);
                          },
                          [this] { (selectedPreset() >= 0 ? m_presetGo : m_go)->click(); },
                          [this] { (selectedPreset() >= 0 ? m_presetDelete : m_delete)->click(); },
                          [this] { duplicateSelected(selectedPreset() >= 0); }, [this] { m_newGroup->click(); }});
    connect(m_list, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *it = m_list->itemAt(pos);
        if (it && !it->isSelected())
            m_list->setCurrentItem(it);
        const int i = indexOf(it);
        const int presetIndex = it ? m_engine->indexOfPreset(it->data(0, PresetRole).toULongLong()) : -1;
        QMenu menu;
        menu.addAction(QStringLiteral("Store Current State (New Snapshot)"), this, &SnapshotPanel::store);
        menu.addAction(QStringLiteral("New Preset"), m_presetNew, &QPushButton::click);
        menu.addAction(QStringLiteral("New Group"), this, [this] { m_groups->newGroup(); });
        if (i >= 0) {
            menu.addSeparator();
            menu.addAction(QStringLiteral("Play"), this, [this, i] { recall(i); });
            menu.addAction(QStringLiteral("Update with Current State"), this, [this, i] { updateSnapshot(i); });
            menu.addAction(QStringLiteral("Duplicate Snapshot"), this, [this] { duplicateSelected(false); });
            menu.addAction(QStringLiteral("Rename"), this, [this] {
                if (QTreeWidgetItem *row = m_list->currentItem()) m_list->editItem(row, 1);
            });
        }
        if (presetIndex >= 0) {
            menu.addSeparator();
            menu.addAction(QStringLiteral("Recall"), this, [this] { recallPreset(selectedPreset()); });
            menu.addAction(QStringLiteral("Update Preset with Current State"), this, [this, presetIndex] { updatePreset(presetIndex); });
            menu.addAction(QStringLiteral("Duplicate Preset"), this, [this] { duplicateSelected(true); });
            menu.addAction(QStringLiteral("Rename"), this, [this] {
                if (QTreeWidgetItem *row = m_list->currentItem()) m_list->editItem(row, 1);
            });
            // The views as they are now (how many, what each shows, zoom, fixtures, the layer selected): shown again by it
            menu.addAction(QStringLiteral("Store Current Views in Preset"), this, [this] {
                const int index = selectedPreset();
                if (index < 0) return;
                const quint64 id = m_engine->preset(index).id;
                const QJsonObject views = m_engine->currentViews();
                cmd::editPresets(m_undo, m_engine, QStringLiteral("Store Views in Preset"), [&](std::vector<Engine::Preset> &all) {
                    for (Engine::Preset &p : all)
                        if (p.id == id) p.views = views;
                });
                emit edited();
            });
        }
        m_groups->fillMenu(menu, it);
        if (i >= 0 || presetIndex >= 0) {
            menu.addSeparator();
            menu.addAction(QStringLiteral("Delete"), this, [this, i, presetIndex] { i >= 0 ? removeSnapshot(i) : removePreset(presetIndex); });
        }
        menu.exec(m_list->viewport()->mapToGlobal(pos));
    });
    connect(m_go, &QPushButton::clicked, this, [this] { recall(selected()); });
    connect(m_update, &QPushButton::clicked, this, [this] { updateSnapshot(selected()); });
    connect(m_delete, &QPushButton::clicked, this, [this] {
        const QTreeWidgetItem *it = m_list->currentItem();
        if (const quint64 group = it ? it->data(0, GroupRole).toULongLong() : 0) m_groups->removeGroup(group);
        else removeSnapshot(selected());
    });
    connect(m_presetDelete, &QPushButton::clicked, this, [this] { removePreset(selectedPreset()); });
    connect(m_layers, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *it, int col) {
        if (m_filling || col != 0) return;
        if (it->data(0, KeyRole).toString() == QLatin1String("composition")) {
            setCompositionIncluded(selected(), it->checkState(0) == Qt::Checked);
            return;
        }
        if (it->data(0, KeyRole).toString().startsWith(QLatin1String("I")) && it->data(0, IdRole).isValid()) {
            setInteractionIncluded(selected(), it->data(0, IdRole).toULongLong(), it->checkState(0) == Qt::Checked);
            return;
        }
        if (it->data(0, KeyRole).toString().startsWith(QLatin1String("F")) && it->data(0, IdRole).isValid()) {
            setFixtureIncluded(selected(), it->data(0, IdRole).toULongLong(), it->checkState(0) == Qt::Checked);
            return;
        }
        if (it->data(0, KeyRole).toString().startsWith(QLatin1String("T")) && it->data(0, IdRole).isValid()) {
            setTimelineIncluded(selected(), it->data(0, IdRole).toULongLong(), it->checkState(0) == Qt::Checked);
            return;
        }
        if (!it->data(0, IdRole).isValid()) return;
        setInclusion(selected(), it->data(0, IdRole).toULongLong(), it->checkState(0) == Qt::Checked);
    });
    connect(m_layers, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *it) {
        if (m_filling) return;
        m_selectedKey = it ? it->data(0, KeyRole).toString() : QString();
        if (it && detailKey(it) != m_detailFor) m_detailFor.clear();
        showDetail(it);
        if (it) emit valueSelected();
    });
    // Unfolded nodes are kept from one refresh to the next
    auto remember = [this](QTreeWidgetItem *it, bool on) {
        const QString key = it->data(0, KeyRole).toString();
        if (key.isEmpty() || m_filling) return;
        if (on) m_expanded.insert(key);
        else m_expanded.remove(key);
    };
    connect(m_layers, &QTreeWidget::itemExpanded, this, [remember](QTreeWidgetItem *it) { remember(it, true); });
    connect(m_layers, &QTreeWidget::itemCollapsed, this, [remember](QTreeWidgetItem *it) { remember(it, false); });
    connect(m_engine, &Engine::snapshotsChanged, this, &SnapshotPanel::refresh);
    connect(m_engine, &Engine::snapshotRecalled, this, [this](int i) {
        const int previous = m_active;
        m_active = i;
        m_activeId = i >= 0 && i < m_engine->snapshotCount() ? m_engine->snapshot(i).id : 0;
        // Playback moves a marker; it does not replace the list or the parameter inspector.
        for (int row : {previous, m_active}) if (auto *item = itemOf(row)) {
            const bool active = row == m_active;
            item->setText(0, QString::number(row+1));
            item->setData(0, ActiveRole, active);
            auto font = item->font(1); font.setBold(active);
            for (int column=0; column<3; ++column) {
                item->setFont(column,font);
                item->setForeground(column,active ? kLiveSnapshot : palette().color(QPalette::Text));
            }
        }
    });
    refresh();
}

int SnapshotPanel::selected() const { return indexOf(m_list->currentItem()); }

int SnapshotPanel::indexOf(QTreeWidgetItem *it) const
{
    if (!it || it->data(0, GroupRole).toULongLong()) return -1;
    return m_engine->indexOfSnapshot(it->data(0, SnapshotRole).toULongLong());
}

QTreeWidgetItem *SnapshotPanel::itemOf(int i) const
{
    const quint64 id = m_engine->snapshot(i).id;
    if (!id) return nullptr;
    for (QTreeWidgetItemIterator it(m_list); *it; ++it)
        if ((*it)->data(0, SnapshotRole).toULongLong() == id) return *it;
    return nullptr;
}

// The snapshots' tree changed by `fn`, one undo step (nothing when it is the same)
QWidget *SnapshotPanel::listPanel() const { return m_modeListStack; }
QWidget *SnapshotPanel::valuesPanel() const { return m_valuesPanel; }

void SnapshotPanel::setMode(int mode)
{
    mode = std::clamp(mode, 0, 1);
    if (m_middle->currentIndex() == mode) return;
    m_middle->setCurrentIndex(mode);
    if (mode == 0) {
        showInspector(selected());
    } else {
        showPreset();
        showPresetDetail(m_presetValues->currentItem());
    }
    emit modeChanged(mode);
}

void SnapshotPanel::clearActive()
{
    m_activeId = 0;
    refresh();
}

void SnapshotPanel::refresh()
{
    // The marker follows its snapshot, wherever it went (added before it, moved, undone, removed: none)
    m_active = m_activeId ? m_engine->indexOfSnapshot(m_activeId) : -1;
    if (m_applying) return; // our own edit: the panel already shows it
    const QString keep = m_list->nodeKey(m_list->currentItem());
    m_filling = true;
    m_list->clear();
    QTreeWidgetItem *current = nullptr;
    std::function<void(const std::vector<Engine::SnapshotNode> &, QTreeWidgetItem *)> add =
        [&](const std::vector<Engine::SnapshotNode> &nodes, QTreeWidgetItem *parent) {
            for (const Engine::SnapshotNode &node : nodes) {
                QTreeWidgetItem *it = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_list);
                if (node.preset) {
                    const int i = m_engine->indexOfPreset(node.preset);
                    const Engine::Preset p = m_engine->preset(i);
                    it->setText(0, QStringLiteral("P%1").arg(i + 1));
                    it->setForeground(0, theme::cueColor(theme::CueKind::Preset)); // as in the sequences' rail: the kind by its colour
                    it->setText(1, p.name);
                    it->setText(2, QStringLiteral("%1 s").arg(p.fade, 0, 'f', 1));
                    it->setData(0, PresetRole, p.id);
                    it->setData(1, MetaRole, QStringLiteral("preset · %1 s · %2 values").arg(p.fade, 0, 'g', 4).arg(p.values.size()));
                    it->setData(1, UsesRole, LibraryRail::usesOf(m_engine, LibraryRail::Presets, p.id));
                    it->setTextAlignment(0, Qt::AlignRight | Qt::AlignVCenter);
                    it->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
                    it->setToolTip(1, QStringLiteral("Preset: %1 value(s)").arg(p.values.size()));
                    it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable | Qt::ItemIsDragEnabled);
                } else if (!node.snapshot) {
                    LibraryGroups::styleGroup(it, node, GroupRole, QStringLiteral("snapshots and presets"));
                    add(node.children, it);
                    it->setExpanded(node.open);
                } else {
                    const int i = m_engine->indexOfSnapshot(node.snapshot);
                    const Engine::Snapshot m = m_engine->snapshot(i);
                    it->setText(0, QString::number(i + 1));
                    it->setForeground(0, theme::cueColor(theme::CueKind::Snapshot));
                    it->setText(1, m.name);
                    if (!m.thumbnail.isNull()) it->setIcon(1, QIcon(thumbnail(m.thumbnail))); // the picture taken when it was stored
                    it->setText(2, QStringLiteral("%1 s").arg(m.fade, 0, 'f', 1));
                    it->setData(0, SnapshotRole, m.id);
                    it->setData(1, MetaRole, QStringLiteral("%1 s · %2 values").arg(m.fade, 0, 'g', 4).arg(m_engine->stepTiming(m, StepFade()).rows.size()));
                    it->setData(1, UsesRole, LibraryRail::usesOf(m_engine, LibraryRail::Snapshots, m.id));
                    it->setTextAlignment(0, Qt::AlignRight | Qt::AlignVCenter);
                    it->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
                    it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable | Qt::ItemIsDragEnabled);
                    if (i == m_active) { // last recalled: ▶, bold, green — not the accent, which is the selection's
                        it->setData(0, ActiveRole, true);
                        QFont f = it->font(1);
                        f.setBold(true);
                        for (int c = 0; c < 3; ++c) {
                            it->setFont(c, f);
                            it->setForeground(c, kLiveSnapshot);
                        }
                    }
                }
                if (m_list->nodeKey(it) == keep) current = it;
            }
        };
    add(m_engine->libraryTree(), nullptr);
    if (current) m_list->setCurrentItem(current);
    m_list->applyFilter();
    m_filling = false;
    // Only the inspector shown: the two share the pane on the right, and one emptying it must not take the other's
    if (m_middle->currentIndex() == 1) showPreset();
    else showInspector(selected());
    refreshDiffs();
    updateButtons();
    refreshStatus();
    applyChangedOnly(); // the filter still holds over the rows made again
}

void SnapshotPanel::updateButtons()
{
}

// How far each row of the library is from the show: the number of its values that differ (read twice a second)
void SnapshotPanel::refreshDiffs()
{
    bool changed = false;
    for (QTreeWidgetItemIterator x(m_list); *x; ++x) {
        const quint64 preset = (*x)->data(0, PresetRole).toULongLong(), snapshot = (*x)->data(0, SnapshotRole).toULongLong();
        if (!(preset || snapshot)) continue;
        const int n = contentLiveDifferences(m_engine, preset != 0, preset ? preset : snapshot);
        if (!(*x)->data(0, DiffRole).isValid() || (*x)->data(0, DiffRole).toInt() != n) {
            (*x)->setData(0, DiffRole, n);
            changed = true;
        }
    }
    if (!changed) return;
    m_list->viewport()->update();
}

void SnapshotPanel::showInspector(int i)
{
    if (auto *editor = PresetEditor::instance()) editor->selectSnapshot(i >= 0 ? m_engine->snapshot(i).id : 0);
    m_filling = true;
    m_fields.clear();
    const bool valid = i >= 0 && i < m_engine->snapshotCount();
    for (QWidget *w : std::initializer_list<QWidget *>{m_layers, m_go, m_update, m_delete}) w->setEnabled(valid);
    m_layers->clear();
    if (!valid) {
        m_filling = false;
        showDetail(nullptr);
        return;
    }
    const Engine::Snapshot m = m_engine->snapshot(i);
    QTreeWidgetItem *current = nullptr;
    fillComposition(m.composition);
    fillInteractions(m.interactions);
    fillFixtures(m.fixtures);
    fillTimelines(m.timelines);
    // The first time a snapshot with a few layers is looked at, they are open: its values are what one comes for (the sheet is not
    // a table of contents). What the user then folds stays folded
    if (m.layers.size() <= 6 && !m_openedOnce.contains(m.id)) {
        m_openedOnce.insert(m.id);
        for (const QJsonValue &v : m.layers) m_expanded.insert(QStringLiteral("L") + v.toObject().value("id").toString());
    }
    for (int row = 0; row < m.layers.size(); ++row) {
        const QJsonObject o = m.layers[row].toObject();
        auto *it = new QTreeWidgetItem(
            m_layers, {(o.contains("parent") ? QStringLiteral("    ") : QString()) +
                           o.value("name").toString(
                               o.value("_label").toString(QStringLiteral("Layer %1").arg(o.value("id").toString()))),
                       (o.value("enable").toBool(true) ? QStringLiteral("✓ ") : QStringLiteral("— ")) +
                           QStringLiteral("%1%").arg(
                               std::lround(o.value("params").toObject().value("opacity").toDouble(1) * 100))});
        it->setData(0, IdRole, o.value("id").toString().toULongLong());
        it->setData(0, KeyRole, QStringLiteral("L") + o.value("id").toString());
        it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        it->setCheckState(0, o.value("included").toBool(true) ? Qt::Checked : Qt::Unchecked);
        if (m_engine->indexOfId(it->data(0, IdRole).toULongLong()) < 0) {
            it->setForeground(0, QColor(255, 180, 90));
            it->setToolTip(0, QStringLiteral("Not in the composition any more: recreated by the recall"));
        }
        fillLayer(it, row, o);
        it->setExpanded(m_expanded.contains(it->data(0, KeyRole).toString()));
    }
    // The value selected before the refresh, if it is still there
    if (!m_selectedKey.isEmpty()) {
        std::function<QTreeWidgetItem *(QTreeWidgetItem *)> find = [&](QTreeWidgetItem *p) -> QTreeWidgetItem * {
            for (int k = 0; k < p->childCount(); ++k) {
                QTreeWidgetItem *c = p->child(k);
                if (c->data(0, KeyRole).toString() == m_selectedKey) return c;
                if (QTreeWidgetItem *d = find(c)) return d;
            }
            return nullptr;
        };
        current = find(m_layers->invisibleRootItem());
        if (current) m_layers->setCurrentItem(current);
    }
    m_filling = false;
    showDetail(current);
}

QTreeWidgetItem *SnapshotPanel::addField(QTreeWidgetItem *parent, const MemField &f, const QJsonValue &value)
{
    auto *it = new QTreeWidgetItem(parent, {f.label, valueText(f, value)});
    it->setForeground(ColName, QColor(165, 165, 172));
    it->setData(0, FieldRole, int(m_fields.size()));
    it->setData(0, KeyRole, QStringLiteral("%1/%2").arg(f.row).arg(f.path.join('/')));
    it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    if (f.kind == MemField::Info) it->setForeground(ColValue, QColor(140, 140, 146));
    m_fields.push_back(f);
    if (!f.timeKey.isEmpty()) showTime(it, f);
    showDelay(it, f);
    return it;
}

// The time of a value in its row: its own (bright), its group's (↑), or the snapshot's fade (Follow)
// Only the values actually dispatched through a Parameter can have a delayed
// start. Other structural fields (source/FX chain/visibility) must not pretend
// to have a delay until their state-transition schedulers support it.
static QString delayAddress(const MemField &f)
{
    if (f.path.size() >= 2 && f.path[0] == QLatin1String("params")) return f.path[1];
    if (f.row < 0 && !f.timeKey.isEmpty()) return f.timeKey; // composition / interactions
    return {};
}

void SnapshotPanel::showDelay(QTreeWidgetItem *it, const MemField &f)
{
    const QString address = delayAddress(f);
    if (address.isEmpty()) return;
    const Engine::Snapshot m = m_engine->snapshot(selected());
    const QJsonObject delays = rowObject(m, f.row).value("delay").toObject();
    const double seconds = delays.value(Engine::timingKeyOf(delays, address)).toDouble(0);
    it->setText(ColDelay, seconds > 0 ? QStringLiteral("%1 s").arg(seconds, 0, 'f', 1) : QStringLiteral("0 s"));
}

void SnapshotPanel::showTime(QTreeWidgetItem *it, const MemField &f)
{
    const Engine::Snapshot m = m_engine->snapshot(selected());
    QString from;
    const QJsonValue t = timingValue(rowObject(m, f.row), f.timeKey, &from);
    it->setText(ColTime, timeText(t, !from.isEmpty() && from != f.timeKey));
    it->setForeground(ColTime, from == f.timeKey ? QColor(230, 230, 233) : QColor(130, 130, 136));
}

// Values and times shown in the tree, after an edit of the selected snapshot (the tree is not rebuilt)
// A stored parameter as it is now: a layer's, the composition's (its level, its volume); the rest is not compared
QJsonValue SnapshotPanel::liveValue(const MemField &f) const
{
    const int i = selected();
    if (i < 0 || f.path.isEmpty()) return QJsonValue(QJsonValue::Undefined);
    if (f.row >= 0 && f.path.size() == 2 && f.path[0] == QLatin1String("params")) {
        if (Engine::isRecallAction(f.path[1])) return QJsonValue(QJsonValue::Undefined); // an action: no live state to compare or take
        const quint64 layer = rowObject(m_engine->snapshot(i), f.row).value("id").toString().toULongLong();
        return layer ? m_engine->parameterValue(layer, f.path[1]) : QJsonValue(QJsonValue::Undefined);
    }
    if (f.row == -1 && f.path.size() == 1) return m_engine->captureComposition().value(f.path[0]);
    return QJsonValue(QJsonValue::Undefined);
}

static bool sameValue(const QJsonValue &a, const QJsonValue &b)
{
    if (a.isDouble() && b.isDouble()) return std::abs(a.toDouble() - b.toDouble()) <= 1e-6 * std::max(1.0, std::abs(a.toDouble()));
    return a == b;
}

int SnapshotPanel::markChanged()
{
    m_changedCount = 0;
    const int i = selected();
    if (i < 0) return 0;
    const Engine::Snapshot m = m_engine->snapshot(i);
    for (QTreeWidgetItemIterator x(m_layers); *x; ++x) {
        const QVariant fi = (*x)->data(0, FieldRole);
        if (!fi.isValid()) continue;
        const MemField &f = m_fields[size_t(fi.toInt())];
        const QJsonValue live = liveValue(f);
        const bool changed = !live.isUndefined() && !sameValue(live, jsonAt(rowObject(m, f.row), f.path));
        const QBrush ink = changed ? QBrush(QColor(255, 159, 10)) : QBrush();
        if ((*x)->foreground(0) != ink) (*x)->setForeground(0, ink);
        (*x)->setData(0, ChangedRole, changed);
        m_changedCount += changed ? 1 : 0;
    }
    return m_changedCount;
}

// A preset's values against the show, as a snapshot's: orange, counted
int SnapshotPanel::markPresetChanged()
{
    m_changedCount = 0;
    const int i = selectedPreset();
    if (i < 0) return 0;
    const Engine::Preset preset = m_engine->preset(i);
    for (QTreeWidgetItemIterator x(m_presetValues); *x; ++x) {
        const QString path = (*x)->data(0, KeyRole).toString();
        if (path.isEmpty() || path.startsWith(QLatin1Char('@'))) continue;
        const quint64 layer = (*x)->data(0, IdRole).toULongLong();
        const int k = preset.indexOf(layer, path);
        if (k < 0 || Engine::isRecallAction(path)) continue;
        const QJsonValue live = m_engine->presetValue(layer, path).value;
        const bool changed = !live.isUndefined() && !sameValue(live, preset.values[size_t(k)].value);
        const QBrush ink = changed ? QBrush(QColor(255, 159, 10)) : QBrush();
        if ((*x)->foreground(0) != ink) (*x)->setForeground(0, ink);
        (*x)->setData(0, ChangedRole, changed);
        m_changedCount += changed ? 1 : 0;
    }
    return m_changedCount;
}

// Only the values that are not the show's, when asked, and those whose name or address holds what is typed: a group holding
// none is out too
void SnapshotPanel::applyChangedOnly()
{
    const bool only = m_changedOnly && m_changedOnly->isChecked();
    const QString needle = m_valuesFilter ? m_valuesFilter->text().trimmed().toCaseFolded() : QString();
    QTreeWidget *tree = m_middle->currentIndex() == 1 ? m_presetValues : m_layers;
    auto realChildren = [](QTreeWidgetItem *item) { // the editor opened under a value is not one of its values
        int n = 0;
        for (int k = 0; k < item->childCount(); ++k) n += !item->child(k)->data(0, DetailRowRole).toBool();
        return n;
    };
    std::function<bool(QTreeWidgetItem *)> walk = [&](QTreeWidgetItem *item) {
        bool any = false;
        if (item->data(0, DetailRowRole).toBool()) return true;
        if (realChildren(item) == 0) {
            const bool changed = !only || item->data(0, ChangedRole).toBool();
            const bool named = needle.isEmpty() || item->text(0).toCaseFolded().contains(needle) || item->toolTip(0).toCaseFolded().contains(needle);
            any = changed && named;
        } else {
            for (int k = 0; k < item->childCount(); ++k) any = walk(item->child(k)) || any;
        }
        item->setHidden((only || !needle.isEmpty()) && !any);
        return any;
    };
    for (int k = 0; k < tree->topLevelItemCount(); ++k) walk(tree->topLevelItem(k));
}

void SnapshotPanel::selectContent(bool preset, quint64 id)
{
    const int role = preset ? PresetRole : SnapshotRole;
    for (QTreeWidgetItemIterator it(m_list); *it; ++it)
        if ((*it)->data(0, role).toULongLong() == id) {
            for (QTreeWidgetItem *p = (*it)->parent(); p; p = p->parent()) p->setExpanded(true); // its group open
            m_list->scrollToItem(*it);
            m_list->setCurrentItem(*it);
            return;
        }
}

void SnapshotPanel::revealValue(const QString &owner, const QString &path)
{
    const bool preset = m_middle->currentIndex() == 1;
    QTreeWidget *tree = preset ? m_presetValues : m_layers;
    // The owner's part of the sheet: its layer (or the composition), when the sheet has one
    QTreeWidgetItem *scope = nullptr;
    const quint64 layerId = owner.startsWith(QLatin1String("layer:")) ? owner.mid(6).toULongLong() : 0;
    for (int k = 0; k < tree->topLevelItemCount() && !scope; ++k) {
        QTreeWidgetItem *top = tree->topLevelItem(k);
        const QString key = top->data(0, KeyRole).toString();
        if (layerId && top->data(0, IdRole).toULongLong() == layerId && (preset ? key.isEmpty() : key == QStringLiteral("L%1").arg(layerId))) scope = top;
        else if (owner == QLatin1String("composition") && (preset ? (key.isEmpty() && !top->data(0, IdRole).toULongLong()) : key == QLatin1String("composition"))) scope = top;
    }
    QTreeWidgetItem *found = nullptr;
    std::function<void(QTreeWidgetItem *)> search = [&](QTreeWidgetItem *parent) {
        for (int k = 0; k < parent->childCount() && !found; ++k) {
            QTreeWidgetItem *child = parent->child(k);
            const bool match = !path.isEmpty() && (preset ? child->data(0, KeyRole).toString() == path : child->toolTip(0) == path);
            if (match && (child->childCount() == 0 || (child->childCount() == 1 && child->child(0)->data(0, DetailRowRole).toBool()))) found = child;
            else search(child);
        }
    };
    if (scope) search(scope);
    else
        for (int k = 0; k < tree->topLevelItemCount() && !found; ++k) search(tree->topLevelItem(k));
    QTreeWidgetItem *target = found ? found : scope; // the value, or failing that its owner
    if (!target) return;
    for (QTreeWidgetItem *p = target->parent(); p; p = p->parent()) p->setExpanded(true);
    if (!found) target->setExpanded(true);
    tree->scrollToItem(target);
    tree->setCurrentItem(target);
    if (found) openDetail(found);
    emit valueSelected(); // (already the one chosen: nothing changed above, and the values must still come forward)
}

// The first field of the editor of the value chosen takes the focus
void SnapshotPanel::focusDetail()
{
    QTreeWidget *sheet = m_middle->currentIndex() == 1 ? m_presetValues : m_layers;
    if (QTreeWidgetItem *it = sheet->currentItem())
        if (QWidget *cell = sheet->itemWidget(it, ColValue)) {
            // A number alone: ready to be typed
            if (auto *number = cell->findChild<QAbstractSpinBox *>()) {
                number->setAttribute(Qt::WA_TransparentForMouseEvents, false);
                number->setFocus(Qt::TabFocusReason);
                number->selectAll();
                return;
            }
            if (cell->focusPolicy() == Qt::NoFocus)
                for (QWidget *w : cell->findChildren<QWidget *>())
                    if (w->focusPolicy() != Qt::NoFocus) { cell = w; break; }
            cell->setFocus(Qt::TabFocusReason);
            return;
        }
    focusPanel(); // a row without a field of its own
}

void SnapshotPanel::focusPanel()
{
    QTreeWidget *sheet = m_middle->currentIndex() == 1 ? m_presetValues : m_layers;
    if (!m_detail) openDetail(sheet->currentItem());
    if (!m_detail) return;
    for (QWidget *w : m_detail->findChildren<QWidget *>())
        if (w->focusPolicy() != Qt::NoFocus && w->isEnabled() && w->isVisibleTo(m_detail) && !qobject_cast<QLabel *>(w)) {
            w->setFocus(Qt::TabFocusReason);
            return;
        }
}

QString SnapshotPanel::detailKey(const QTreeWidgetItem *it) const
{
    if (!it) return {};
    const bool preset = it->treeWidget() == m_presetValues;
    const int i = preset ? selectedPreset() : selected();
    const quint64 content = i < 0 ? 0 : preset ? m_engine->preset(i).id : m_engine->snapshot(i).id;
    return QStringLiteral("%1:%2:%3:%4").arg(preset ? 'P' : 'S').arg(content).arg(it->data(0, IdRole).toULongLong())
        .arg(it->data(0, KeyRole).toString());
}

void SnapshotPanel::openDetail(QTreeWidgetItem *it)
{
    if (!it) return;
    QTreeWidget *sheet = it->treeWidget();
    m_detailFor = detailKey(it);
    if (sheet->currentItem() != it) sheet->setCurrentItem(it); // which shows it
    else if (sheet == m_presetValues) showPresetDetail(it);
    else showDetail(it);
}

void SnapshotPanel::toggleDetail(QTreeWidgetItem *it)
{
    if (!it) return;
    if (m_detail && detailKey(it) == m_detailFor) closeDetail();
    else openDetail(it);
}

void SnapshotPanel::closeDetail()
{
    m_detailFor.clear();
    clearDetail();
}

// The Time and Delay fields of a preset's row: a click (not a drag) asks for the row's panel, a second one closes it
void SnapshotPanel::watchTimingCell(QWidget *cell)
{
    cell->installEventFilter(this);
    for (QWidget *w : cell->findChildren<QWidget *>()) w->installEventFilter(this);
}

bool SnapshotPanel::eventFilter(QObject *watched, QEvent *event)
{
    if ((watched == m_layers || watched == m_presetValues) &&
        (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        const auto *key = static_cast<QKeyEvent *>(event);
        const Qt::KeyboardModifiers modifiers = key->modifiers() & ~Qt::KeypadModifier;
        const bool ask = modifiers == Qt::ShiftModifier && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter);
        const bool close = m_detail && modifiers == Qt::NoModifier && key->key() == Qt::Key_Escape;
        if (ask || close) {
            if (event->type() == QEvent::ShortcutOverride) event->accept(); // ours: the key press follows
            else if (ask) focusPanel();
            else closeDetail();
            return true;
        }
    }
    const bool press = event->type() == QEvent::MouseButtonPress, twice = event->type() == QEvent::MouseButtonDblClick;
    if (press || twice || event->type() == QEvent::MouseButtonRelease) {
        const auto *w = qobject_cast<QWidget *>(watched);
        const auto *mouse = static_cast<QMouseEvent *>(event);
        if (w && mouse->button() == Qt::LeftButton && m_presetValues->isAncestorOf(w)) {
            QTreeWidgetItem *item = m_presetValues->itemAt(w->mapTo(m_presetValues->viewport(), w->rect().center()));
            if (press || twice) {
                if (press && item && m_presetValues->currentItem() != item) m_presetValues->setCurrentItem(item);
                m_timingPressed = true;
                m_timingDouble = twice;
                m_timingPress = mouse->globalPosition().toPoint();
            } else if (m_timingPressed) {
                m_timingPressed = false;
                // (the release of a double-click, to type, does not close what its first click opened)
                if (!m_timingDouble && (mouse->globalPosition().toPoint() - m_timingPress).manhattanLength() < QApplication::startDragDistance())
                    toggleDetail(item);
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

// How the sheet stands against the show, and who uses it
void SnapshotPanel::refreshStatus()
{
    if (!m_statusLabel) return;
    const bool preset = m_middle->currentIndex() == 1;
    const int index = preset ? selectedPreset() : selected();
    const bool have = index >= 0;
    for (QPushButton *b : {m_updateAll, m_updateSelected, m_changedOnly, m_compare}) b->setEnabled(have);
    if (!have) {
        m_statusLabel->setText(QStringLiteral("Select a snapshot or a preset in the library."));
        m_statusLabel->setStyleSheet(QStringLiteral("font-size:11px; color:#8f8f8f;"));
        m_usageLabel->hide();
        return;
    }
    if (m_changedCount > 0) {
        m_statusLabel->setText(QStringLiteral("● %1 value(s) differ from the show").arg(m_changedCount));
        m_statusLabel->setStyleSheet(QStringLiteral("font-size:11px; font-weight:600; color:#ff9f0a;"));
    } else if (!preset && !m_driftReason.isEmpty()) {
        m_statusLabel->setText(QStringLiteral("● Differs from the show: %1").arg(m_driftReason));
        m_statusLabel->setStyleSheet(QStringLiteral("font-size:11px; font-weight:600; color:#ff9f0a;"));
    } else {
        m_statusLabel->setText(QStringLiteral("● Matches the show"));
        m_statusLabel->setStyleSheet(QStringLiteral("font-size:11px; font-weight:600; color:#4cd964;"));
    }
    const quint64 id = preset ? m_engine->preset(index).id : m_engine->snapshot(index).id;
    const int uses = LibraryRail::usesOf(m_engine, preset ? LibraryRail::Presets : LibraryRail::Snapshots, id);
    m_usageLabel->setVisible(uses > 0);
    m_usageLabel->setText(uses == 1 ? QStringLiteral("· used in 1 step: a change here applies to it")
                                    : QStringLiteral("· used in %1 steps: a change here applies to all of them").arg(uses));
}

QDialog *SnapshotPanel::showComparison(bool otherPreset, quint64 otherId)
{
    const bool mine = m_middle->currentIndex() == 1;
    const int index = mine ? selectedPreset() : selected();
    const int otherIndex = otherPreset ? m_engine->indexOfPreset(otherId) : m_engine->indexOfSnapshot(otherId);
    if (index < 0 || otherIndex < 0) return nullptr;
    const QString nameA = mine ? m_engine->preset(index).name : m_engine->snapshot(index).name;
    const QString nameB = otherPreset ? m_engine->preset(otherIndex).name : m_engine->snapshot(otherIndex).name;
    int count = 0;
    auto *table = contentDifferenceTable(m_engine, contentAsPreset(m_engine, mine, mine ? m_engine->preset(index).id : m_engine->snapshot(index).id),
                                         contentAsPreset(m_engine, otherPreset, otherId), nameA, nameB, &count);
    auto *dialog = new QDialog(this);
    dialog->setObjectName(QStringLiteral("comparisonDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("%1  ↔  %2").arg(nameA, nameB));
    auto *layout = new QVBoxLayout(dialog);
    auto *summary = new QLabel(count == 0 ? QStringLiteral("No difference in the values.")
                                          : QStringLiteral("%1 value(s) differ. A dash: the value is not in it.").arg(count));
    summary->setObjectName(QStringLiteral("comparisonSummary"));
    layout->addWidget(summary);
    table->setParent(dialog);
    layout->addWidget(table, 1);
    dialog->resize(640, 420);
    dialog->show();
    return dialog;
}

// The values selected in a preset take the show's: each its live value
void SnapshotPanel::updatePresetSelected()
{
    const int i = selectedPreset();
    if (i < 0) return;
    const quint64 id = m_engine->preset(i).id;
    std::vector<std::pair<quint64, QString>> chosen;
    for (QTreeWidgetItem *it : m_presetValues->selectedItems()) {
        const QString path = it->data(0, KeyRole).toString();
        if (!path.isEmpty() && !path.startsWith(QLatin1Char('@'))) chosen.push_back({it->data(0, IdRole).toULongLong(), path});
    }
    if (chosen.empty()) return;
    cmd::editPresets(m_undo, m_engine, QStringLiteral("Update Preset Values"), [&](std::vector<Engine::Preset> &all) {
        for (Engine::Preset &p : all) {
            if (p.id != id) continue;
            for (const auto &[layer, path] : chosen) {
                const int k = p.indexOf(layer, path);
                if (k < 0 || Engine::isRecallAction(path)) continue;
                const QJsonValue now = m_engine->presetValue(layer, path).value;
                if (!now.isUndefined()) p.values[size_t(k)].value = now;
            }
        }
    });
    emit edited();
}

void SnapshotPanel::updateWithLive()
{
    const int i = selected();
    if (i < 0) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    bool any = false;
    for (QTreeWidgetItem *it : m_layers->selectedItems()) {
        const QVariant fi = it->data(0, FieldRole);
        if (!fi.isValid()) continue;
        const MemField &f = m_fields[size_t(fi.toInt())];
        const QJsonValue live = liveValue(f);
        if (live.isUndefined()) continue;
        any |= setRowObject(m, f.row, jsonWith(rowObject(m, f.row), f.path, live).toObject());
    }
    if (!any) return;
    m_applying = true;
    m_engine->setSnapshot(i, m);
    m_applying = false;
    emit edited();
    refreshRows();
    markChanged();
}

void SnapshotPanel::refreshRows()
{
    const int i = selected();
    if (i < 0) return;
    const Engine::Snapshot m = m_engine->snapshot(i);
    std::function<void(QTreeWidgetItem *)> walk = [&](QTreeWidgetItem *p) {
        for (int k = 0; k < p->childCount(); ++k) {
            QTreeWidgetItem *c = p->child(k);
            const QVariant fi = c->data(0, FieldRole);
            if (fi.isValid()) {
                const MemField &f = m_fields[size_t(fi.toInt())];
                const QJsonObject o = rowObject(m, f.row);
                c->setText(ColValue, f.kind == MemField::Info ? c->text(ColValue) : valueText(f, jsonAt(o, f.path)));
                if (!f.timeKey.isEmpty()) showTime(c, f);
                showDelay(c, f);
            }
            walk(c);
        }
    };
    walk(m_layers->invisibleRootItem());
    if (m_layerCells) m_layerCells->refresh();
}

// The selected value: what the snapshot holds (editable), and how it gets there at the recall
void SnapshotPanel::clearDetail()
{
    for (QTreeWidget *tree : {m_layers, m_presetValues}) {
        QList<QTreeWidgetItem *> rows;
        for (QTreeWidgetItemIterator x(tree); *x; ++x)
            if ((*x)->data(0, DetailRowRole).toBool()) rows.push_back(*x);
        qDeleteAll(rows); // the editor goes with its row
    }
    m_detail = nullptr;
    m_detailLayout = nullptr;
}

// A new editor, not on the sheet yet: its widgets are put in m_detailLayout, then attachDetail opens it under the row
void SnapshotPanel::beginDetail()
{
    clearDetail();
    m_detail = new QWidget;
    m_detail->setObjectName(QStringLiteral("valueEditor"));
    m_detail->setAutoFillBackground(true);
    // Esc in the editor: back to the sheet
    auto *back = new QShortcut(QKeySequence(Qt::Key_Escape), m_detail);
    back->setContext(Qt::WidgetWithChildrenShortcut);
    // Queued: closing deletes the editor, and this shortcut with it
    connect(back, &QShortcut::activated, this, [this] {
        closeDetail();
        (m_middle->currentIndex() == 1 ? m_presetValues : m_layers)->setFocus(Qt::TabFocusReason);
    }, Qt::QueuedConnection);
    m_detailLayout = new QVBoxLayout(m_detail);
    m_detailLayout->setContentsMargins(26, 6, 12, 10);
    m_detailLayout->setSpacing(6);
}

// The editor opens right under its value, a row of the sheet that spans it and is not selectable
void SnapshotPanel::attachDetail(QTreeWidget *tree, QTreeWidgetItem *it)
{
    if (!m_detail) return;
    if (!it || m_detailLayout->isEmpty()) {
        delete m_detail;
        m_detail = nullptr;
        m_detailLayout = nullptr;
        return;
    }
    auto *row = new QTreeWidgetItem;
    row->setData(0, DetailRowRole, true);
    row->setFlags(Qt::ItemIsEnabled);
    it->addChild(row);
    it->setExpanded(true);
    row->setFirstColumnSpanned(true);
    const int width = std::max(200, tree->viewport()->width() - 24);
    row->setSizeHint(0, QSize(width, m_detailLayout->totalHeightForWidth(width)));
    tree->setItemWidget(row, 0, m_detail);
    tree->scrollToItem(row);
}

void SnapshotPanel::showDetail(QTreeWidgetItem *it)
{
    beginDetail();
    auto hint = [this](const QString &t) {
        auto *l = new QLabel(t);
        l->setWordWrap(true);
        l->setStyleSheet("color:#888; font-size:11px;");
        m_detailLayout->addWidget(l);
    };
    if (!it || detailKey(it) != m_detailFor) {
        attachDetail(m_layers, nullptr);
        return;
    }
    const int mi = selected();
    const QVariant fi = it ? it->data(0, FieldRole) : QVariant();
    if (mi < 0 || !fi.isValid()) {
        if (it && it->data(0, IdRole).isValid()) {
            auto *title = new QLabel(QStringLiteral("<b>%1</b>").arg(it->text(0).trimmed().toHtmlEscaped()));
            m_detailLayout->addWidget(title);
            hint(it->checkState(0) == Qt::Checked
                     ? QStringLiteral("In the snapshot: the recall takes this layer to the values below.")
                     : QStringLiteral("Left out: the recall leaves this layer as it is."));
            attachDetail(m_layers, it);
        } else { // nothing to show: no row opens
            attachDetail(m_layers, nullptr);
        }
        return;
    }
    const MemField f = m_fields[size_t(fi.toInt())];
    const Engine::Snapshot m = m_engine->snapshot(mi);
    const QJsonObject o = rowObject(m, f.row);
    const QJsonValue value = jsonAt(o, f.path);

    // Where it is: layer › section › value
    QStringList where{f.label};
    for (QTreeWidgetItem *p = it->parent(); p; p = p->parent()) where.prepend(p->text(0).trimmed());
    auto *title = new QLabel(QStringLiteral("<b>%1</b>").arg(where.join(QStringLiteral(" › ")).toHtmlEscaped()));
    title->setWordWrap(true);
    m_detailLayout->addWidget(title);

    if (f.kind == MemField::Info) { // what has no widget in its row, in full
        auto *l = new QLabel(it->text(ColValue));
        l->setWordWrap(true);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->setToolTip(it->toolTip(ColValue));
        m_detailLayout->addWidget(l);
    }
    hint(QStringLiteral("The snapshot changes, the composition does not, until the snapshot is recalled."));
    const QString delayKey = delayAddress(f);
    if (!delayKey.isEmpty()) {
        const QJsonObject storedDelays = o.value("delay").toObject();
        auto *label = new QLabel(QStringLiteral("Delay before execution"));
        auto *delay = new NumberBox;
        delay->setObjectName(QStringLiteral("snapshotParameterDelay"));
        delay->setRange(0.0, 600.0);
        delay->setDecimals(2);
        delay->setSingleStep(0.1);
        delay->setSuffix(QStringLiteral(" s"));
        delay->setKeyboardTracking(false);
        delay->setToolTip(QStringLiteral("0: executes with the snapshot; otherwise begins after this delay."));
        delay->setValue(storedDelays.value(Engine::timingKeyOf(storedDelays, delayKey)).toDouble(0));
        auto *r = new QHBoxLayout;
        r->addWidget(label);
        r->addWidget(delay);
        m_detailLayout->addLayout(r);
        connect(delay, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [this, row = f.row, delayKey](double v) { applyDelay(row, delayKey, v); });
    }


    // How it gets there
    if (!f.timeKey.isEmpty()) {
        const QJsonObject timing = o.value("timing").toObject(), easing = o.value("easing").toObject();
        const QJsonValue t = timing.value(f.timeKey); // its own
        QString groupKey;
        const QJsonValue inherited = timingValue(o, f.timeKey, &groupKey);
        auto *box = new QWidget;
        auto *bv = new QVBoxLayout(box);
        bv->setContentsMargins(0, 10, 0, 0);
        bv->addWidget(new QLabel(f.timeKey == "file"           ? QStringLiteral("<b>Transition of the source</b>")
                                 : f.timeKey == "text/content" ? QStringLiteral("<b>Typing (typewriter)</b>")
                                                               : QStringLiteral("<b>Transition</b>")));
        auto *row = new QHBoxLayout;
        auto *group = new QButtonGroup(box);
        const char *names[] = {"CUT", "FOLLOW", "TIME"};
        const int mode = !t.isDouble() ? 1 : t.toDouble() <= 0 ? 0 : 2;
        for (int k = 0; k < 3; ++k) {
            auto *b = new QPushButton(QString::fromLatin1(names[k]));
            b->setCheckable(true);
            b->setChecked(k == mode);
            b->setStyleSheet(QStringLiteral("QPushButton:checked { background:%1; color:%2; font-weight:bold; }")
                                 .arg(theme::css(), theme::onAccent().name()));
            group->addButton(b, k);
            row->addWidget(b);
        }
        auto *secs = new NumberBox;
        secs->setRange(0.1, 600);
        secs->setDecimals(1);
        secs->setSingleStep(0.5);
        secs->setSuffix(QStringLiteral(" s"));
        secs->setKeyboardTracking(false);
        secs->setValue(mode == 2 ? t.toDouble() : std::max(0.1, m.fade > 0 ? m.fade : 1.0));
        secs->setEnabled(mode == 2);
        row->addWidget(secs);
        bv->addLayout(row);
        // FOLLOW: the time of the group it is in when it has one, else the snapshot's fade
        const QString follows = !groupKey.isEmpty() && groupKey != f.timeKey
                                    ? QStringLiteral("%1's time (%2)").arg(groupKey, timeText(inherited))
                                    : QStringLiteral("the snapshot's fade (%1 s)").arg(m.fade, 0, 'f', 1);
        auto *note = new QLabel(QStringLiteral("CUT: at once · FOLLOW: %1 · TIME: its own time%2")
                                    .arg(follows, f.kind == MemField::Info && f.timeKey != "file" && f.timeKey != "text/content" &&
                                                          f.timeKey != "mesh" && f.timeKey != "viewports" && f.timeKey != "masks"
                                                      ? QStringLiteral(", for all its values that have none")
                                                      : QString()));
        note->setWordWrap(true);
        note->setStyleSheet("color:#888; font-size:11px;");
        bv->addWidget(note);
        m_detailLayout->addWidget(box);
        const int row0 = f.row;
        const QString key = f.timeKey;
        connect(group, &QButtonGroup::idClicked, this, [this, row0, key, secs](int id) {
            secs->setEnabled(id == 2);
            applyTime(row0, key, id == 0 ? 0.0 : id == 1 ? -1.0 : secs->value());
        });
        connect(secs, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [this, row0, key](double v) { applyTime(row0, key, v); });

        // Its easing: its own, its group's, or the default one
        auto *curveBox = new QWidget;
        auto *curveLay = new QHBoxLayout(curveBox);
        curveLay->setContentsMargins(0, 0, 0, 0);
        auto *curveCombo = new QComboBox;
        const QStringList curves = Engine::easingKeys(), curveNames = Engine::easingNames();
        for (int k = 0; k < curves.size(); ++k) curveCombo->addItem(curveNames[k], curves[k]);
        const QString easingKey = Engine::timingKeyOf(easing, f.timeKey);
        const QString stored = easing.value(easingKey).toString();
        const QString shown = curves.contains(stored) ? stored : Engine::defaultEasing(f.timeKey);
        curveCombo->setCurrentIndex(std::max(0, int(curves.indexOf(shown))));
        curveLay->addWidget(new ResetLabel(QStringLiteral("Easing"), [this, row0 = f.row, key = f.timeKey] {
            applyEasingCurve(row0, key, QString()); // back to its group's, or the default one
        }));
        curveLay->addWidget(curveCombo);
        curveLay->addStretch();
        bv->addWidget(curveBox);

        connect(curveCombo, qOverload<int>(&QComboBox::activated), this, [this, row0, key, curveCombo]() {
            applyEasingCurve(row0, key, curveCombo->currentData().toString());
        });
    }
    attachDetail(m_layers, it);
}

// Everything the snapshot stores for this layer, as editable rows: what it is (its source, its mesh, its routing), then
// its parameters by category (as their labels name them), the numbers of one address together (x y, r g b a…). A
// value that fades has a time; so has a group of them, for all of its values that have none of their own.
void SnapshotPanel::fillLayer(QTreeWidgetItem *parent, int row, const QJsonObject &o)
{
    const QString lkey = QStringLiteral("L") + o.value("id").toString();
    const quint64 id = o.value("id").toString().toULongLong();
    const bool group = o.value("group").toBool();
    const QJsonObject src = o.value("source").toObject();
    const QJsonObject params = o.value("params").toObject();
    const QString type = src.value("type").toString();

    auto expand = [&](QTreeWidgetItem *it) { it->setExpanded(m_expanded.contains(it->data(0, KeyRole).toString())); };
    // A node of the tree: a section, or a group of values with a time of its own
    auto node = [&](QTreeWidgetItem *p, const QString &label, const QString &key, const QString &timeKey) {
        QTreeWidgetItem *it;
        if (timeKey.isEmpty()) {
            it = new QTreeWidgetItem(p, {label});
            it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        } else {
            MemField f;
            f.row = row;
            f.label = label;
            f.timeKey = timeKey;
            it = addField(p, f, QJsonValue(QString()));
            it->setForeground(ColName, QColor(200, 200, 206));
        }
        it->setData(0, KeyRole, lkey + "/" + key);
        QFont font = it->font(0);
        font.setItalic(true);
        it->setFont(0, font);
        if (timeKey.isEmpty()) it->setForeground(0, QColor(200, 200, 206));
        return it;
    };
    auto info = [&](QTreeWidgetItem *p, const QString &label, const QString &text, const QString &tip = QString(),
                    const QString &timeKey = QString()) {
        MemField f; // Info: shown, not editable
        f.row = row;
        f.label = label;
        f.timeKey = timeKey;
        if (timeKey == "mesh" || timeKey == "masks" || timeKey == "viewports")
            f.path = {timeKey};
        if (label == "Transition")
            f.path = {QStringLiteral("source"), QStringLiteral("transition")};
        auto *it = addField(p, f, QJsonValue(text));
        if (!tip.isEmpty()) it->setToolTip(1, tip);
        return it;
    };
    auto flag = [&](QTreeWidgetItem *p, const QString &label, const QStringList &path) {
        MemField f;
        f.kind = MemField::Bool;
        f.row = row;
        f.path = path;
        f.label = label;
        return addField(p, f, jsonAt(o, path));
    };

    if (o.contains("enable"))
        flag(parent, QStringLiteral("Visible"), {"enable"});
    if (o.contains("locked"))
        flag(parent, QStringLiteral("Locked"), {"locked"});
    if (!group && o.contains("source")) {
        QTreeWidgetItem *what = nullptr;
        if (type == "none" || type.isEmpty()) {
            what = info(parent, QStringLiteral("Source"), QStringLiteral("—"));
        } else if (type == "layer") {
            const Layer *from = m_engine->layer(m_engine->indexOfId(src.value("layer").toString().toULongLong()));
            what = info(parent, QStringLiteral("Source"), from ? from->name : QStringLiteral("(gone)"));
        } else if (type == "text") {
            what = info(parent, QStringLiteral("Source"), QStringLiteral("Text"));
        } else {
            what = info(parent, type == "isf" ? QStringLiteral("Shader") : QStringLiteral("File"),
                        QFileInfo(src.value("path").toString()).fileName(), src.value("path").toString());
        }
        // Another source than the layer's at the recall: its transition, over this time
        m_fields[size_t(what->data(0, FieldRole).toInt())].timeKey = QStringLiteral("file");
        m_fields[size_t(what->data(0, FieldRole).toInt())].path = {QStringLiteral("source")};
        showTime(what, m_fields[size_t(what->data(0, FieldRole).toInt())]);
        const QString tr = src.value("transition").toString();
        info(parent, QStringLiteral("Transition"), tr.isEmpty() ? QStringLiteral("Default") : QFileInfo(tr).completeBaseName(), tr);
    }
    if (o.contains("viewports"))
        info(parent, QStringLiteral("Viewports"),
             o.value("viewports").toObject().isEmpty() ? QStringLiteral("All") : QStringLiteral("Routed"),
             QStringLiteral("How much of it each viewport shows"), QStringLiteral("viewports"));
    if (o.contains("mesh")) {
        const QJsonObject mesh = o.value("mesh").toObject();
        info(parent, QStringLiteral("Mesh"), QStringLiteral("%1 × %2").arg(mesh.value("cols").toInt(4)).arg(mesh.value("rows").toInt(4)),
             QStringLiteral("Its warp's points"), QStringLiteral("mesh"));
    }
    if (o.contains("masks")) {
        const int n = o.value("masks").toArray().size();
        info(parent, QStringLiteral("Masks"), n ? QString::number(n) : QStringLiteral("None"),
             QStringLiteral("Its masks: the same shapes move there (points, handles, soft edge), others are set at once"),
             QStringLiteral("masks"));
    }

    // Its animations: the recall gives them these settings and this transport
    const QJsonArray anims = o.value("anims").toArray();
    if (!anims.isEmpty()) {
        QTreeWidgetItem *sec = node(parent, QStringLiteral("Animations (%1)").arg(anims.size()), QStringLiteral("anims"), QString());
        sec->setData(0, ContentRole, QVariantMap{{"row", row}, {"path", QStringList{"anims"}}});
        for (const QJsonValue &v : anims) {
            const QJsonObject a = v.toObject();
            const QString state = a.value("state").toString(QStringLiteral("playing"));
            const QString what = a.contains("oscillator") ? a.value("oscillator").toObject().value("wave").toString() : QStringLiteral("keys");
            const QString transport = state == "paused"
                ? QStringLiteral("paused at %1 s").arg(a.value("clock").toDouble(), 0, 'f', 2) : state;
            const QString tooltip = QStringLiteral("%1 · %2 s · %3")
                .arg(what).arg(a.value("duration").toDouble(), 0, 'g', 4).arg(a.value("loop").toString());
            auto *animation = info(sec, a.value("param").toString(), transport, tooltip);
            showStoredSettings(animation, QStringLiteral("Settings"), a)->setExpanded(true);
        }
        expand(sec);
    }

    // Its parameters: what they are, from the layer when it is still there (else from their values)
    std::vector<ParamInfo> list;
    {
        QSet<QString> known;
        for (const ParamInfo &i : m_engine->parameters(id))
            if (params.contains(qs(i.path))) {
                list.push_back(i);
                known.insert(qs(i.path));
            }
        QStringList rest;
        for (auto it = params.constBegin(); it != params.constEnd(); ++it)
            if (!known.contains(it.key())) rest << it.key();
        std::sort(rest.begin(), rest.end());
        for (const QString &path : rest) {
            ParamInfo i;
            i.path = i.label = ss(path);
            const QJsonValue v = params.value(path);
            i.type = v.isBool() ? ParamInfo::Type::Bool : v.isDouble() ? ParamInfo::Type::Float : ParamInfo::Type::Text;
            i.ramp = v.isDouble() ? ParamInfo::Ramp::Linear : ParamInfo::Ramp::Cut;
            i.min = i.lo = -1e6;
            i.max = i.hi = 1e6;
            list.push_back(i);
        }
    }
    static const QString kSep = QStringLiteral(" › ");
    auto categoryOf = [](const ParamInfo &i) {
        const int cut = qs(i.label).lastIndexOf(kSep);
        return cut < 0 ? QString() : qs(i.label).left(cut);
    };
    auto parentOf = [](const QString &path) {
        const int cut = path.lastIndexOf('/');
        return cut < 0 ? QString() : path.left(cut);
    };
    // The address all the values of a category share ("roi", "fx/blur"), if they share one: the key of its time
    QHash<QString, QStringList> pathsIn; // category (and the categories above it) → addresses
    for (const ParamInfo &i : list) {
        QString c = categoryOf(i);
        while (!c.isEmpty()) {
            pathsIn[c] << qs(i.path);
            const int cut = c.lastIndexOf(kSep);
            c = cut < 0 ? QString() : c.left(cut);
        }
    }
    auto sharedAddress = [&](const QStringList &paths) {
        if (paths.size() < 2) return QString();
        QStringList common = paths.front().split('/');
        common.removeLast();
        for (const QString &p : paths) {
            const QStringList seg = p.split('/');
            int k = 0;
            while (k < common.size() && k < seg.size() - 1 && common[k] == seg[k]) ++k;
            common = common.mid(0, k);
        }
        return common.join('/');
    };
    QHash<QString, QTreeWidgetItem *> categories;
    std::function<QTreeWidgetItem *(const QString &)> categoryNode = [&](const QString &c) -> QTreeWidgetItem * {
        if (c.isEmpty()) return parent;
        if (QTreeWidgetItem *it = categories.value(c)) return it;
        const int cut = c.lastIndexOf(kSep);
        QTreeWidgetItem *up = categoryNode(cut < 0 ? QString() : c.left(cut));
        QTreeWidgetItem *it = node(up, cut < 0 ? c : c.mid(cut + kSep.size()), QStringLiteral("cat/") + c, sharedAddress(pathsIn.value(c)));
        if (c == "FX")
            it->setData(0, ContentRole, QVariantMap{{"row", row}, {"path", QStringList{"fx"}}});
        categories.insert(c, it);
        return it;
    };
    // The values of one address together ("position": x y), unless that is their whole category's
    QHash<QString, int> siblings; // category + address → how many values
    for (const ParamInfo &i : list) ++siblings[categoryOf(i) + '\n' + parentOf(qs(i.path))];
    QHash<QString, ParamInfo> colors; // by the address above their channels
    for (const ParamInfo &color : m_engine->animatableColors(o.value("id").toString().toULongLong()))
        if (params.contains(qs(color.path) + "/r") && params.contains(qs(color.path) + "/g") && params.contains(qs(color.path) + "/b"))
            colors.insert(qs(color.path), color);
    QHash<QString, QTreeWidgetItem *> groups;
    for (const ParamInfo &i : list) {
        const QString c = categoryOf(i), up = parentOf(qs(i.path));
        QTreeWidgetItem *p = categoryNode(c);
        const QString gk = c + '\n' + up;
        if (!up.isEmpty() && (colors.contains(up) || (siblings.value(gk) >= 2 && up != sharedAddress(pathsIn.value(c))))) {
            QTreeWidgetItem *&g = groups[gk];
            if (!g) {
                // Its name: what its values' names share ("Position X", "Position Y": "Position")
                QString name;
                bool first = true;
                for (const ParamInfo &x : list)
                    if (categoryOf(x) == c && parentOf(qs(x.path)) == up) {
                        const QString other = qs(x.name());
                        if (first) name = other;
                        first = false;
                        int k = 0;
                        while (k < name.size() && k < other.size() && name[k] == other[k]) ++k;
                        name.truncate(k);
                    }
                name = name.trimmed();
                if (colors.contains(up)) name = qs(colors.value(up).name());
                g = node(p, name.isEmpty() ? up.section('/', -1) : name, QStringLiteral("addr/") + up, up);
                if (colors.contains(up)) g->setData(0, ColorRole, QVariantMap{{"row", row}, {"path", up}});
            }
            p = g;
        }
        MemField f;
        f.row = row;
        f.path = {QStringLiteral("params"), qs(i.path)};
        f.label = qs(i.name());
        const QJsonValue v = params.value(qs(i.path));
        switch (i.type) {
        case ParamInfo::Type::Float:
        case ParamInfo::Type::Int:
            f.kind = MemField::Number;
            f.min = i.min;
            f.max = i.max;
            f.step = i.step > 0 ? i.step : 0.01;
            f.decimals = f.step >= 1 ? 0 : std::clamp(int(std::ceil(-std::log10(f.step))), 0, 6);
            break;
        case ParamInfo::Type::Bool: f.kind = MemField::Bool; break;
        case ParamInfo::Type::Choice:
            f.kind = MemField::Choice;
            f.keys = f.labels = qsList(i.choices);
            break;
        case ParamInfo::Type::Text: f.kind = MemField::Text; break;
        default: f.kind = MemField::Info; break; // shown
        }
        if ((i.isNumber() && i.ramp != ParamInfo::Ramp::Cut) || i.ramp == ParamInfo::Ramp::Typed) f.timeKey = qs(i.path);
        QTreeWidgetItem *it = addField(p, f, v);
        it->setToolTip(0, qs(i.path)); // its address
    }
    for (QTreeWidgetItem *it : std::as_const(groups)) expand(it);
    for (QTreeWidgetItem *it : std::as_const(categories)) expand(it);
}

// Writes a value into the selected snapshot: what the recall will apply changes, the composition does not move.
void SnapshotPanel::editSnapshot(const Engine::Snapshot &m, const QString &text, const QString &merge)
{
    const int i = selected();
    if (i < 0) return;
    m_applying = true;
    cmd::editSnapshotLibrary(m_undo, m_engine, text, [&] { m_engine->setSnapshot(i, m); }, merge);
    m_applying = false;
    emit edited();
    refreshRows();
}

void SnapshotPanel::applyField(const MemField &f, const QJsonValue &value, const QString &merge)
{
    const int i = selected();
    if (i < 0) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    const QJsonObject before = rowObject(m, f.row), after = jsonWith(before, f.path, value).toObject();
    if (after == before || !setRowObject(m, f.row, after)) return;
    editSnapshot(m, QStringLiteral("Snapshot Value"),
                 merge.isEmpty() ? QString() : QStringLiteral("%1:%2:%3").arg(merge).arg(f.row).arg(f.path.join('/')));
}

// The time of a stored value, in the selected snapshot (< 0: FOLLOW, the snapshot's fade; 0: CUT)
void SnapshotPanel::applyTime(int row, const QString &key, double seconds)
{
    const int i = selected();
    if (i < 0 || key.isEmpty()) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    if (row >= m.layers.size()) return;
    QJsonObject o = rowObject(m, row);
    QJsonObject timing = o.value("timing").toObject();
    if (seconds < 0) timing.remove(key);
    else timing[key] = seconds;
    if (timing.isEmpty()) o.remove("timing");
    else o["timing"] = timing;
    setRowObject(m, row, o);
    editSnapshot(m, QStringLiteral("Snapshot Time"));
}

void SnapshotPanel::applyDelay(int row, const QString &key, double seconds)
{
    const int i = selected();
    if (i < 0 || key.isEmpty()) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    if (row >= m.layers.size()) return;
    QJsonObject o = rowObject(m, row);
    QJsonObject delays = o.value("delay").toObject();
    const double d = std::clamp(seconds, 0.0, 600.0);
    delays.insert(key, d); // explicit zero overrides an inherited group delay
    if (delays.isEmpty()) o.remove("delay");
    else o.insert("delay", delays);
    if (!setRowObject(m, row, o)) return;
    editSnapshot(m, QStringLiteral("Snapshot Delay"));
}

// The easing of a value (or of a group of values) in the selected snapshot (empty: none of its own)
void SnapshotPanel::applyEasingCurve(int row, const QString &key, const QString &curveKey)
{
    const int i = selected();
    if (i < 0 || key.isEmpty()) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    if (row >= m.layers.size()) return;
    QJsonObject o = rowObject(m, row);
    QJsonObject easing = o.value("easing").toObject();
    if (curveKey.isEmpty()) easing.remove(key);
    else easing[key] = curveKey;
    if (easing.isEmpty()) o.remove("easing");
    else o["easing"] = easing;
    setRowObject(m, row, o);
    editSnapshot(m, QStringLiteral("Snapshot Easing"));
    showDetail(m_layers->currentItem());
}

void SnapshotPanel::store()
{
    const Engine::Snapshot m = m_engine->captureSnapshot();
    const int sel = selected();
    const int i = m_engine->addSnapshot(m, sel >= 0 ? sel + 1 : -1); // after the selected one, in its group
    if (QTreeWidgetItem *it = itemOf(i)) m_list->setCurrentItem(it);
    emit edited();
}

void SnapshotPanel::recall(int i, double fadeOverride)
{
    StepFade fade;
    fade.seconds = fadeOverride;
    recall(i, fade);
}

void SnapshotPanel::recall(int i, const StepFade &fade)
{
    if (i < 0 || i >= m_engine->snapshotCount()) return;
    m_undo->push(new cmd::RecallSnapshot(m_engine, i, fade));
    emit recalled();
}

void SnapshotPanel::updateSnapshot(int i)
{
    if (i < 0 || i >= m_engine->snapshotCount()) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    // Layers left out stay out; the times given to values are kept
    QSet<quint64> excluded;
    QHash<quint64, QJsonValue> timing, easings, delays;
    QHash<quint64, QJsonObject> actions; // Rewind, as the snapshot holds it
    for (const QJsonValue &v : m.layers) {
        const QJsonObject o = v.toObject();
        const quint64 id = o.value("id").toString().toULongLong();
        if (!o.value("included").toBool(true)) excluded.insert(id);
        const QJsonObject held = o.value("params").toObject();
        for (auto p = held.begin(); p != held.end(); ++p)
            if (Engine::isRecallAction(p.key())) actions[id].insert(p.key(), p.value());
        if (o.contains("timing")) timing.insert(id, o.value("timing"));
        if (o.contains("easing")) easings.insert(id, o.value("easing"));
        if (o.contains("delay")) delays.insert(id, o.value("delay"));
    }
    QJsonArray layers = m_engine->captureLayers();
    for (int k = 0; k < layers.size(); ++k) {
        QJsonObject o = layers[k].toObject();
        const quint64 id = o.value("id").toString().toULongLong();
        if (excluded.contains(id)) o["included"] = false;
        if (actions.contains(id)) { // what the snapshot holds, not the live value (always off)
            QJsonObject params = o.value("params").toObject();
            const QJsonObject held = actions.value(id);
            for (auto p = held.begin(); p != held.end(); ++p)
                if (params.contains(p.key())) params[p.key()] = p.value();
            o["params"] = params;
        }
        if (timing.contains(id)) o["timing"] = timing.value(id);
        if (easings.contains(id)) o["easing"] = easings.value(id);
        if (delays.contains(id)) o["delay"] = delays.value(id);
        layers[k] = o;
    }
    m.layers = layers;
    // The composition: left out stays out, its times are kept
    QJsonObject comp = m_engine->captureComposition();
    if (!m.composition.isEmpty()) {
        comp["included"] = m.composition.value("included").toBool(true);
        if (m.composition.contains("timing")) comp["timing"] = m.composition.value("timing");
        if (m.composition.contains("easing")) comp["easing"] = m.composition.value("easing");
        if (m.composition.contains("delay")) comp["delay"] = m.composition.value("delay");
    }
    m.composition = comp;
    // The interactions: those left out stay out, the times given to their values are kept
    {
        QHash<QString, QJsonObject> before;
        for (const QJsonValue &v : m.interactions) before.insert(v.toObject().value("id").toString(), v.toObject());
        QJsonArray now = m_engine->captureInteractions();
        for (int k = 0; k < now.size(); ++k) {
            QJsonObject o = now[k].toObject();
            const auto b = before.constFind(o.value("id").toString());
            if (b != before.constEnd()) {
                o["included"] = b->value("included").toBool(true);
                if (b->contains("timing")) o["timing"] = b->value("timing");
                if (b->contains("easing")) o["easing"] = b->value("easing");
                if (b->contains("delay")) o["delay"] = b->value("delay");
            }
            now[k] = o;
        }
        m.interactions = now;
    }
    // The fixtures: the same
    {
        QHash<QString, QJsonObject> before;
        for (const QJsonValue &v : m.fixtures) before.insert(v.toObject().value("id").toString(), v.toObject());
        QJsonArray now = m_engine->captureFixtures();
        for (int k = 0; k < now.size(); ++k) {
            QJsonObject o = now[k].toObject();
            const auto b = before.constFind(o.value("id").toString());
            if (b != before.constEnd()) {
                o["included"] = b->value("included").toBool(true);
                for (const char *key : {"timing", "easing", "delay"})
                    if (b->contains(QLatin1String(key))) o[QLatin1String(key)] = b->value(QLatin1String(key));
            }
            now[k] = o;
        }
        m.fixtures = now;
    }
    if (QSettings().value(QStringLiteral("snapshots/views"), false).toBool()) m.views = m_engine->currentViews();
    m.thumbnail = m_engine->grabOutput().scaled(kThumb * 2, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    cmd::editSnapshotLibrary(m_undo, m_engine, QStringLiteral("Update Snapshot"), [&] { m_engine->setSnapshot(i, m); });
    emit edited();
}

void SnapshotPanel::removeSnapshot(int i)
{
    if (i < 0 || i >= m_engine->snapshotCount()) return;
    cmd::editSnapshotLibrary(m_undo, m_engine, QStringLiteral("Delete Snapshot"), [&] { m_engine->removeSnapshot(i); });
    emit edited();
}

void SnapshotPanel::setCompositionIncluded(int i, bool included)
{
    if (i < 0) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    if (m.composition.isEmpty()) m.composition = m_engine->captureComposition();
    m.composition["included"] = included;
    m_applying = true;
    m_engine->setSnapshot(i, m);
    m_applying = false;
    emit edited();
}

// The composition in the snapshot: its opacity and the sound volume (none: the recall leaves them)
void SnapshotPanel::fillComposition(const QJsonObject &c)
{
    if (c.isEmpty()) return;
    auto *top = new QTreeWidgetItem(m_layers, {QStringLiteral("Composition"),
                                               QStringLiteral("%1%").arg(std::lround(c.value("opacity").toDouble(1) * 100))});
    top->setData(0, KeyRole, QStringLiteral("composition"));
    QFont bold = top->font(0);
    bold.setBold(true);
    top->setFont(0, bold);
    top->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
    top->setCheckState(0, c.value("included").toBool(true) ? Qt::Checked : Qt::Unchecked);
    auto num = [&](const QString &label, const QString &key, double hi, const QString &tip) {
        MemField f;
        f.kind = MemField::Number;
        f.row = -1;
        f.path = {key};
        f.min = 0;
        f.max = hi;
        f.scale = 100;
        f.decimals = 0;
        f.suffix = QStringLiteral(" %");
        f.step = 0.01;
        f.label = label;
        f.timeKey = key;
        if (!c.contains(key))
            return;
        addField(top, f, c.value(key))->setToolTip(0, tip);
    };
    num(QStringLiteral("Opacity"), QStringLiteral("opacity"), 1, QStringLiteral("The composition fader (the blackout stays apart)"));
    num(QStringLiteral("Volume"), QStringLiteral("volume"), 2, QStringLiteral("Volume of the composition sound"));
    top->setExpanded(m_expanded.contains(QStringLiteral("composition")));
}

// The interactions in the snapshot: each one (by its name now), included or not, and its values — the numbers with their
// times as a layer's
void SnapshotPanel::fillInteractions(const QJsonArray &interactions)
{
    if (interactions.isEmpty()) return;
    auto *top = new QTreeWidgetItem(m_layers, {QStringLiteral("Interactions"), QStringLiteral("%1").arg(interactions.size())});
    top->setData(0, KeyRole, QStringLiteral("interactions"));
    QFont bold = top->font(0);
    bold.setBold(true);
    top->setFont(0, bold);
    top->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    QHash<quint64, QString> names{{0, QStringLiteral("Interaction graph")}}; // their names now (renamed since: the new one)
    for (const Interaction &x : m_engine->interactions()) names.insert(x.id, qs(x.name));
    for (int k = 0; k < interactions.size(); ++k) {
        const QJsonObject o = interactions[k].toObject();
        const quint64 id = o.value("id").toString().toULongLong();
        const QJsonObject params = o.value("params").toObject();
        const bool gone = !names.contains(id);
        auto *it = new QTreeWidgetItem(top, {gone ? o.value("name").toString() : names.value(id),
                                             (params.value("enable").toBool(true) ? QStringLiteral("✓ ") : QStringLiteral("— ")) +
                                                 QStringLiteral("%1%").arg(std::lround(params.value("master").toDouble(1) * 100))});
        it->setData(0, IdRole, id);
        it->setData(0, KeyRole, QStringLiteral("I%1").arg(id));
        it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        it->setCheckState(0, o.value("included").toBool(true) ? Qt::Checked : Qt::Unchecked);
        if (gone) {
            it->setForeground(0, QColor(255, 180, 90));
            it->setToolTip(0, QStringLiteral("Removed since: made again by the recall"));
        }
        const int row = -2 - k;
        QSet<QString> displayed;
        auto field = [&](MemField::Kind kind, const QString &key, const QString &label) -> MemField {
            displayed.insert(key);
            MemField f;
            f.kind = kind;
            f.row = row;
            f.path = {QStringLiteral("params"), key};
            f.label = label;
            return f;
        };
        auto number = [&](const QString &key, const QString &label, double lo, double hi, double scale, const QString &suffix) {
            if (!params.contains(key)) return;
            MemField f = field(MemField::Number, key, label);
            f.min = lo;
            f.max = hi;
            f.scale = scale;
            f.decimals = scale > 1 ? 0 : 2;
            f.suffix = suffix;
            f.step = (hi - lo) / 100.0;
            f.timeKey = key; // fades in its time
            addField(it, f, params.value(key));
        };
        auto flag = [&](const QString &key, const QString &label) {
            if (params.contains(key)) addField(it, field(MemField::Bool, key, label), params.value(key));
        };
        auto choice = [&](const QString &key, const QString &label, const QStringList &keys, const QStringList &labels) {
            if (!params.contains(key)) return;
            MemField f = field(MemField::Choice, key, label);
            f.keys = keys;
            f.labels = labels;
            addField(it, f, params.value(key));
        };
        // What it is: shown as it reads (set at once by the recall, which makes it again when it was removed)
        auto info = [&](const QString &key, const QString &label, const QString &shown) {
            if (params.contains(key)) addField(it, field(MemField::Info, key, label), QJsonValue(shown));
        };
        auto refText = [&](const QString &ref) { // "<layer id>:<address>": its layer's name › its value's
            const int colon = ref.indexOf(QLatin1Char(':'));
            if (colon < 0) return QStringLiteral("—");
            const quint64 layer = ref.left(colon).toULongLong();
            const QString path = ref.mid(colon + 1);
            QString owner = QStringLiteral("Composition");
            if (layer) {
                Engine::Lock lk(&m_engine->mutex());
                const Layer *l = m_engine->layer(m_engine->indexOfId(layer));
                owner = l ? l->name : QStringLiteral("(gone)");
            }
            ParamInfo pi;
            return owner + QStringLiteral(" › ") + (m_engine->parameterInfo(layer, path, &pi) ? qs(pi.name()) : path);
        };
        info(QStringLiteral("name"), QStringLiteral("Name"), params.value("name").toString());
        choice(QStringLiteral("source/kind"), QStringLiteral("Source"),
               {QStringLiteral("keyboard"), QStringLiteral("midi"), QStringLiteral("osc"), QStringLiteral("internal"), QStringLiteral("audio")},
               {QStringLiteral("Keyboard"), QStringLiteral("MIDI"), QStringLiteral("OSC"), QStringLiteral("Internal"), QStringLiteral("Audio")});
        const QString kind = params.value("source/kind").toString();
        if (kind == QLatin1String("keyboard")) info(QStringLiteral("source/key"), QStringLiteral("Key"), params.value("source/key").toString());
        if (kind == QLatin1String("midi")) {
            const QString in = params.value("source/midi/input").toString();
            info(QStringLiteral("source/midi/input"), QStringLiteral("MIDI Input"), in.isEmpty() ? QStringLiteral("Any") : in);
            const int ch = params.value("source/midi/channel").toInt();
            info(QStringLiteral("source/midi/channel"), QStringLiteral("MIDI Channel"), ch ? QString::number(ch) : QStringLiteral("Any"));
            info(QStringLiteral("source/midi/message"), QStringLiteral("MIDI Message"), params.value("source/midi/message").toString());
            info(QStringLiteral("source/midi/number"), QStringLiteral("MIDI Number"), QString::number(params.value("source/midi/number").toInt()));
        }
        if (kind == QLatin1String("osc")) {
            info(QStringLiteral("source/osc/address"), QStringLiteral("OSC Address"), params.value("source/osc/address").toString());
            info(QStringLiteral("source/osc/argument"), QStringLiteral("OSC Argument"), QString::number(params.value("source/osc/argument").toInt()));
        }
        if (kind == QLatin1String("internal"))
            info(QStringLiteral("source/internal"), QStringLiteral("Follows"), refText(params.value("source/internal").toString()));
        if (kind == QLatin1String("audio")) {
            info(QStringLiteral("source/audio/input"), QStringLiteral("Audio Source"), params.value("source/audio/input").toString());
            info(QStringLiteral("source/audio/feature"), QStringLiteral("Audio Measure"), params.value("source/audio/feature").toString());
            number(QStringLiteral("source/audio/low"), QStringLiteral("Audio Low"), 20, 20000, 1, QStringLiteral(" Hz"));
            number(QStringLiteral("source/audio/high"), QStringLiteral("Audio High"), 20, 20000, 1, QStringLiteral(" Hz"));
            number(QStringLiteral("source/audio/sensitivity"), QStringLiteral("Hit Sensitivity"), 0, 1, 100, QStringLiteral(" %"));
            number(QStringLiteral("source/audio/gap"), QStringLiteral("Minimum Hit Gap"), 0.04, 2, 1, QStringLiteral(" s"));
        }
        flag(QStringLiteral("color/map_alpha"), QStringLiteral("Map Color Alpha"));
        info(QStringLiteral("target"), QStringLiteral("Target"), refText(params.value("target").toString()));
        flag(QStringLiteral("enable"), QStringLiteral("On"));
        number(QStringLiteral("master"), QStringLiteral("Master Level"), 0, 1, 100, QStringLiteral(" %"));
        choice(QStringLiteral("takeover"), QStringLiteral("Takeover"), {QStringLiteral("pickup"), QStringLiteral("jump")},
               {QStringLiteral("Pick-up"), QStringLiteral("Jump")});
        // Its filters: what they are (all together), then each one's on / off and settings
        if (params.contains("filters")) {
            const std::vector<InteractionStage> stages = interactionFiltersFromJson(
                QJsonObject{{"filters", QJsonDocument::fromJson(params.value("filters").toString().toUtf8()).array()}});
            QStringList kinds;
            for (const InteractionStage &s : stages) kinds << interactionFilterName(s.kind);
            info(QStringLiteral("filters"), QStringLiteral("Filters"), kinds.isEmpty() ? QStringLiteral("None") : kinds.join(QStringLiteral(" → ")));
            for (size_t k = 0; k < stages.size(); ++k) {
                const QString base = QStringLiteral("filters/%1/").arg(k + 1);
                const QString name = QStringLiteral("Filter %1 %2").arg(k + 1).arg(interactionStageName(stages[k]));
                flag(base + QStringLiteral("enable"), name);
                auto extra = interactionStageToJson(stages[k]);
                for (const char *key : {"type", "name", "enabled", "a", "b", "c", "d"}) extra.remove(key);
                if (!extra.isEmpty()) showStoredSettings(it, name + QStringLiteral(" › Details"), extra);
                for (int which = 0; which < kFilterSettingCount; ++which) {
                    const FilterSetting set = interactionFilterSetting(stages[k].kind, which);
                    if (set.name.isEmpty()) continue;
                    number(base + QChar('a' + which), name + QStringLiteral(" › ") + set.name, set.min, set.max, 1, set.suffix);
                }
            }
        }
        for (auto setting = params.constBegin(); setting != params.constEnd(); ++setting) {
            if (displayed.contains(setting.key())) continue;
            const auto json = QJsonDocument::fromJson(setting.value().toString().toUtf8());
            const auto value = json.isObject() ? QJsonValue(json.object())
                             : json.isArray() ? QJsonValue(json.array()) : setting.value();
            showStoredSettings(it, setting.key(), value);
        }
        if (o.contains("definition"))
            showStoredSettings(it, QStringLiteral("Definition"), o.value("definition"));
        it->setExpanded(m_expanded.contains(it->data(0, KeyRole).toString()));
    }
    top->setExpanded(!m_expanded.contains(QStringLiteral("!interactions"))); // shown unless folded
}

// The fixtures in the snapshot (pixel mapping): each one (by its name now), included or not, on / off, solo and its
// intensity — which fades in its time as a layer's number
// The timelines the snapshot holds: each one included or left alone by the recall, its transport (playing, paused where
// it was, or stopped), its settings and a delay before the recall applies it, all editable; each track switched on or
// off, with what it holds shown under it
void SnapshotPanel::fillTimelines(const QJsonArray &timelines)
{
    if (timelines.isEmpty()) return;
    auto *top = new QTreeWidgetItem(m_layers, {QStringLiteral("Timelines"), QStringLiteral("%1").arg(timelines.size())});
    top->setData(0, KeyRole, QStringLiteral("timelines"));
    QFont bold = top->font(0);
    bold.setBold(true);
    top->setFont(0, bold);
    top->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    for (int k = 0; k < timelines.size(); ++k) {
        const QJsonObject o = timelines[k].toObject();
        const quint64 id = o.value("id").toString().toULongLong();
        const QString state = o.value("state").toString(QStringLiteral("stopped"));
        const QString shown = state == QLatin1String("playing")  ? QStringLiteral("▶ Playing")
                              : state == QLatin1String("paused") ? QStringLiteral("❚❚ Paused")
                                                                 : QStringLiteral("■ Stopped");
        auto *it = new QTreeWidgetItem(top, {o.value("name").toString(), shown});
        it->setData(0, IdRole, id);
        it->setData(0, KeyRole, QStringLiteral("T%1").arg(id));
        it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        it->setCheckState(0, o.value("included").toBool(true) ? Qt::Checked : Qt::Unchecked);
        it->setToolTip(0, QStringLiteral("Unchecked: the recall leaves this timeline as it is"));
        auto field = [&](MemField::Kind kind, const QStringList &path, const QString &label) {
            MemField f;
            f.kind = kind;
            f.row = kTimelineRow - k;
            f.path = path;
            f.label = label;
            return f;
        };
        auto number = [&](const QString &key, const QString &label, double lo, double hi, double step, int decimals,
                          const QString &suffix, double byDefault) {
            MemField f = field(MemField::Number, {key}, label);
            f.min = lo;
            f.max = hi;
            f.step = step;
            f.decimals = decimals;
            f.suffix = suffix;
            addField(it, f, o.value(key).toDouble(byDefault));
        };
        MemField transport = field(MemField::Choice, {QStringLiteral("state")}, QStringLiteral("State"));
        transport.keys = {QStringLiteral("playing"), QStringLiteral("paused"), QStringLiteral("stopped")};
        transport.labels = {QStringLiteral("Playing"), QStringLiteral("Paused"), QStringLiteral("Stopped")};
        addField(it, transport, state);
        const double duration = o.value("duration").toDouble(4);
        number(QStringLiteral("clock"), QStringLiteral("Position"), 0, std::max(duration, 0.0), 0.1, 2, QStringLiteral(" s"), 0);
        number(QStringLiteral("delay"), QStringLiteral("Delay"), 0, 600, 0.1, 2, QStringLiteral(" s"), 0);
        number(QStringLiteral("duration"), QStringLiteral("Duration"), 0.05, 36000, 0.5, 2, QStringLiteral(" s"), 4);
        number(QStringLiteral("speed"), QStringLiteral("Speed"), 0, 10, 0.01, 2, QString(), 1);
        MemField loop = field(MemField::Choice, {QStringLiteral("loop")}, QStringLiteral("Loop"));
        loop.keys = {QStringLiteral("once"), QStringLiteral("loop"), QStringLiteral("pingpong")};
        loop.labels = {QStringLiteral("Once"), QStringLiteral("Loop"), QStringLiteral("Ping-pong")};
        addField(it, loop, o.value("loop").toString(QStringLiteral("loop")));
        number(QStringLiteral("repeat"), QStringLiteral("Passes (0: ∞)"), 0, 100000, 1, 0, QString(), 0);
        const QJsonArray tracks = o.value("tracks").toArray();
        auto *tracksItem = new QTreeWidgetItem(it, {QStringLiteral("Tracks"), QStringLiteral("%1").arg(tracks.size())});
        tracksItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        for (int t = 0; t < tracks.size(); ++t) {
            const QJsonObject track = tracks[t].toObject();
            const QString name = track.value("name").toString();
            const QString param = track.value("param").toString();
            auto *trackItem = new QTreeWidgetItem(tracksItem, {QStringLiteral("%1 · %2").arg(t + 1).arg(name.isEmpty() ? param : name)});
            trackItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            addField(trackItem, field(MemField::Bool, {QStringLiteral("tracks"), QString::number(t), QStringLiteral("enable")}, QStringLiteral("On")),
                     track.value("enable").toBool(true));
            showStoredSettings(trackItem, QStringLiteral("Settings"), track);
        }
    }
}

void SnapshotPanel::fillFixtures(const QJsonArray &fixtures)
{
    if (fixtures.isEmpty()) return;
    auto *top = new QTreeWidgetItem(m_layers, {QStringLiteral("Fixtures"), QStringLiteral("%1").arg(fixtures.size())});
    top->setData(0, KeyRole, QStringLiteral("fixtures"));
    QFont bold = top->font(0);
    bold.setBold(true);
    top->setFont(0, bold);
    top->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    const FixturePatch patch = m_engine->fixturePatch();
    for (int k = 0; k < fixtures.size(); ++k) {
        const QJsonObject o = fixtures[k].toObject();
        const quint64 id = o.value("id").toString().toULongLong();
        const QJsonObject params = o.value("params").toObject();
        const Fixture *now = patch.findFixture(id);
        auto *it = new QTreeWidgetItem(top, {now ? now->name : o.value("name").toString(),
                                             (params.value("enable").toBool(true) ? QStringLiteral("✓ ") : QStringLiteral("— ")) +
                                                 QStringLiteral("%1%").arg(std::lround(params.value("intensity").toDouble(1) * 100))});
        it->setData(0, IdRole, id);
        it->setData(0, KeyRole, QStringLiteral("F%1").arg(id));
        it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        it->setCheckState(0, o.value("included").toBool(true) ? Qt::Checked : Qt::Unchecked);
        if (!now) {
            it->setForeground(0, QColor(255, 180, 90));
            it->setToolTip(0, QStringLiteral("Removed since: left out by the recall"));
        }
        auto field = [&](MemField::Kind kind, const QString &key, const QString &label) {
            MemField f;
            f.kind = kind;
            f.row = kFixtureRow - k;
            f.path = {QStringLiteral("params"), key};
            f.label = label;
            return f;
        };
        for (const auto &[key, label] : {std::pair{"enable", "On"}, std::pair{"solo", "Solo"}})
            if (params.contains(QLatin1String(key)))
                addField(it, field(MemField::Bool, QLatin1String(key), QLatin1String(label)), params.value(QLatin1String(key)));
        if (params.contains(QLatin1String("intensity"))) {
            MemField f = field(MemField::Number, QStringLiteral("intensity"), QStringLiteral("Intensity"));
            f.min = 0;
            f.max = 1;
            f.scale = 100;
            f.decimals = 0;
            f.suffix = QStringLiteral(" %");
            f.step = 0.01;
            f.timeKey = QStringLiteral("intensity"); // fades in its time
            addField(it, f, params.value(QLatin1String("intensity")));
        }
        it->setExpanded(m_expanded.contains(it->data(0, KeyRole).toString()));
    }
    top->setExpanded(!m_expanded.contains(QStringLiteral("!fixtures"))); // shown unless folded
}

void SnapshotPanel::setTimelineIncluded(int i, quint64 id, bool included)
{
    if (i < 0) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    for (int k = 0; k < m.timelines.size(); ++k) {
        QJsonObject o = m.timelines[k].toObject();
        if (o.value("id").toString().toULongLong() != id) continue;
        o["included"] = included;
        m.timelines[k] = o;
    }
    m_applying = true;
    m_engine->setSnapshot(i, m);
    m_applying = false;
    emit edited();
}

void SnapshotPanel::setFixtureIncluded(int i, quint64 id, bool included)
{
    if (i < 0) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    for (int k = 0; k < m.fixtures.size(); ++k) {
        QJsonObject o = m.fixtures[k].toObject();
        if (o.value("id").toString().toULongLong() != id) continue;
        o["included"] = included;
        m.fixtures[k] = o;
    }
    m_applying = true;
    m_engine->setSnapshot(i, m);
    m_applying = false;
    emit edited();
}

void SnapshotPanel::setInteractionIncluded(int i, quint64 id, bool included)
{
    if (i < 0) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    for (int k = 0; k < m.interactions.size(); ++k) {
        QJsonObject o = m.interactions[k].toObject();
        if (o.value("id").toString().toULongLong() != id) continue;
        o["included"] = included;
        m.interactions[k] = o;
    }
    m_applying = true;
    m_engine->setSnapshot(i, m);
    m_applying = false;
    emit edited();
}

void SnapshotPanel::setInclusion(int i, quint64 id, bool included)
{
    if (i < 0) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    for (int k = 0; k < m.layers.size(); ++k) {
        QJsonObject o = m.layers[k].toObject();
        if (o.value("id").toString().toULongLong() != id) continue;
        o["included"] = included;
        m.layers[k] = o;
    }
    m_applying = true;
    m_engine->setSnapshot(i, m);
    m_applying = false;
    emit edited();
}

// ---------------------------------------------------------------------------
// Presets

namespace {
QString presetValueText(const QJsonValue &v)
{
    if (v.isBool()) return v.toBool() ? QStringLiteral("On") : QStringLiteral("Off");
    if (v.isDouble()) return QString::number(v.toDouble(), 'g', 5);
    if (v.isString()) return v.toString();
    return QStringLiteral("—");
}
} // namespace

QString contentValueText(const QJsonValue &value) { return presetValueText(value); }

QString contentValueName(Engine *engine, quint64 layer, const QString &path)
{
    QString owner = layer ? QStringLiteral("(gone)") : QStringLiteral("Composition");
    if (layer) {
        Engine::Lock lk(&engine->mutex());
        if (const Layer *l = engine->layer(engine->indexOfId(layer))) owner = l->name;
    }
    ParamInfo info;
    const QString label = engine->parameterInfo(layer, path, &info) ? qs(info.label) : path;
    return owner + QStringLiteral(" › ") + label;
}

Engine::Preset contentAsPreset(Engine *engine, bool preset, quint64 id, QString *name)
{
    if (preset) {
        const int i = engine->indexOfPreset(id);
        if (i < 0) return {};
        if (name) *name = engine->preset(i).name;
        return engine->preset(i);
    }
    const int i = engine->indexOfSnapshot(id);
    if (i < 0) return {};
    if (name) *name = engine->snapshot(i).name;
    return StoredContent::toPreset(engine->snapshot(i));
}

void contentAgainstLive(Engine *engine, const Engine::Preset &content, Engine::Preset *stored, Engine::Preset *live)
{
    *stored = content;
    *live = content;
    stored->values.clear();
    live->values.clear();
    for (const Engine::PresetValue &v : content.values) {
        if (Engine::isRecallAction(v.path)) continue;
        const QJsonValue now = engine->presetValue(v.layer, v.path).value;
        if (now.isUndefined()) continue; // not a value the show has: nothing to compare
        stored->values.push_back(v);
        Engine::PresetValue shown = v;
        shown.value = now;
        live->values.push_back(shown);
    }
}

std::vector<ContentRow> contentRows(Engine *engine, const Engine::Preset &a, const Engine::Preset &b)
{
    std::vector<ContentRow> rows;
    for (const Engine::PresetValue &v : a.values) {
        if (Engine::isRecallAction(v.path)) continue;
        ContentRow r;
        r.layer = v.layer;
        r.path = v.path;
        r.name = contentValueName(engine, v.layer, v.path);
        r.a = presetValueText(v.value);
        const int k = b.indexOf(v.layer, v.path);
        if (k >= 0) {
            r.b = presetValueText(b.values[size_t(k)].value);
            r.differs = !sameValue(v.value, b.values[size_t(k)].value);
        } else {
            r.b = QStringLiteral("—");
            r.differs = true;
        }
        rows.push_back(r);
    }
    for (const Engine::PresetValue &w : b.values) {
        if (Engine::isRecallAction(w.path) || a.indexOf(w.layer, w.path) >= 0) continue;
        ContentRow r;
        r.layer = w.layer;
        r.path = w.path;
        r.name = contentValueName(engine, w.layer, w.path);
        r.a = QStringLiteral("—");
        r.b = presetValueText(w.value);
        r.differs = true;
        rows.push_back(r);
    }
    return rows;
}

int contentLiveDifferences(Engine *engine, bool preset, quint64 id)
{
    const Engine::Preset content = contentAsPreset(engine, preset, id);
    if (content.values.empty()) return 0;
    Engine::Preset stored, live;
    contentAgainstLive(engine, content, &stored, &live);
    int count = 0;
    for (size_t i = 0; i < stored.values.size(); ++i)
        if (!sameValue(stored.values[i].value, live.values[i].value)) ++count;
    return count;
}

QTableWidget *contentDifferenceTable(Engine *engine, const Engine::Preset &first, const Engine::Preset &second,
                                     const QString &nameFirst, const QString &nameSecond, int *count)
{
    const auto differences = StoredContent::differences(first, second);
    if (count) *count = int(differences.size());
    auto *table = new QTableWidget(int(differences.size()), 3);
    table->setObjectName(QStringLiteral("comparisonTable"));
    table->setHorizontalHeaderLabels({QStringLiteral("Value"), nameFirst, nameSecond});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setStretchLastSection(true);
    table->setColumnWidth(0, 260);
    for (int row = 0; row < int(differences.size()); ++row) {
        const StoredContent::Difference &d = differences[size_t(row)];
        table->setItem(row, 0, new QTableWidgetItem(contentValueName(engine, d.layer, d.path)));
        table->setItem(row, 1, new QTableWidgetItem(d.inFirst ? presetValueText(d.first) : QStringLiteral("—")));
        table->setItem(row, 2, new QTableWidgetItem(d.inSecond ? presetValueText(d.second) : QStringLiteral("—")));
    }
    return table;
}

QWidget *SnapshotPanel::buildPresetView()
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(6, 0, 0, 0);
    m_presetUpdate = new QPushButton(QStringLiteral("Update Values"));
    m_presetUpdate->setToolTip(QStringLiteral("Its values as they are now (the same values: none added, none taken out)"));
    m_presetDelete = new QPushButton(QStringLiteral("Delete"));
    m_presetValues = new QTreeWidget;
    m_presetValues->setObjectName(QStringLiteral("presetValues"));
    m_presetValues->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_presetValues->setColumnCount(4);
    m_presetValues->setHeaderLabels({QStringLiteral("Layer / value"), QStringLiteral("Value"), QStringLiteral("Time"), QStringLiteral("Delay")});
    m_presetValues->setRootIsDecorated(true);
    m_presetValues->setIndentation(12);
    m_presetValues->setAlternatingRowColors(true);
    m_presetValues->header()->setStretchLastSection(false);
    m_presetValues->setColumnWidth(1, 96);
    m_presetValues->setColumnWidth(2, 53);
    m_presetValues->setColumnWidth(3, 53);
    new FittedTableHeader(m_presetValues, m_presetValues->header(), 0);
    m_presetValues->setContextMenuPolicy(Qt::CustomContextMenu);
    m_presetValues->setToolTip(QStringLiteral("What the preset holds. Time: Follow (the preset's fade), 0 (a cut) or seconds "
                                              "of its own. Delete: takes the value out.\nValues are changed in their row: drag a number sideways "
                                              "or double-click to type it. Click Time or Delay (Shift+Return) for CUT, FOLLOW and the easing."));
    v->addWidget(m_presetValues, 1);
    return w;
}

// A preset's values as they are now: the same values (none added, none taken out)
void SnapshotPanel::takeLiveValues(Engine::Preset &p) const
{
    for (auto it = p.categories.begin(); it != p.categories.end(); ++it) {
        const int index = m_engine->indexOfId(it.key().section(':', 0, 0).toULongLong());
        if (index < 0) continue;
        const auto live = m_engine->layerJson(index);
        auto category = it.value().toObject();
        for (auto field = category.begin(); field != category.end(); ++field) field.value() = live.value(field.key());
        it.value() = category;
    }
    for (auto it = p.geometry.begin(); it != p.geometry.end(); ++it) {
        Engine::Lock lock(&m_engine->mutex());
        if (const Layer *layer = m_engine->layer(m_engine->indexOfId(it.key().toULongLong()))) it.value() = layer->mapping.meshJson();
    }
    for (auto &animation : p.animations) if (!animation.tracks.empty()) {
        Animation live;
        if (m_engine->layerAnim(animation.tracks.front().holder, qs(animation.tracks.front().path), &live)) animation = live;
    }
    for (auto &interaction : p.interactions)
        for (const auto &live : m_engine->interactions()) if (live.id == interaction.id) interaction = live;
    {
        const QJsonArray now = m_engine->captureTimelines(); // the timelines it holds, as they are now (a gone one stays)
        for (int k = 0; k < p.timelines.size(); ++k)
            for (const QJsonValue &live : now)
                if (live.toObject().value("id") == p.timelines[k].toObject().value("id")) p.timelines[k] = live;
    }
    for (Engine::PresetValue &v : p.values) {
        if (Engine::isRecallAction(v.path)) continue; // an action: what the preset holds stays
        const QJsonValue now = m_engine->presetValue(v.layer, v.path).value;
        if (!now.isUndefined()) v.value = now;
    }
}

void SnapshotPanel::updatePreset(int i)
{
    if (i < 0 || i >= m_engine->presetCount()) return;
    const quint64 id = m_engine->preset(i).id;
    cmd::editPresets(m_undo, m_engine, QStringLiteral("Update Preset"), [&](std::vector<Engine::Preset> &all) {
        for (Engine::Preset &p : all)
            if (p.id == id) takeLiveValues(p);
    });
    emit edited();
}

// The buttons painted in the rows act on a click of their own: PLAY recalls, Update takes the show as it is now. A click
// elsewhere in the row only selects; a double-click on a button is not a double-click on the row.
namespace {
class RowButtonClicks : public QObject
{
public:
    using Hit = std::function<bool(const QPoint &pos, bool release)>;
    RowButtonClicks(Hit hit, QObject *parent) : QObject(parent), m_hit(std::move(hit)) {}
    bool eventFilter(QObject *, QEvent *e) override
    {
        if (e->type() == QEvent::MouseMove) return false;
        if (e->type() != QEvent::MouseButtonRelease && e->type() != QEvent::MouseButtonDblClick) return false;
        auto *m = static_cast<QMouseEvent *>(e);
        if (m->button() != Qt::LeftButton) return false;
        if (e->type() == QEvent::MouseButtonDblClick) return m_hit(m->position().toPoint(), false) ? (m_swallow = true) : false;
        if (m_swallow) { m_swallow = false; return true; }
        return m_hit(m->position().toPoint(), true);
    }

private:
    Hit m_hit;
    bool m_swallow = false;
};
}

void SnapshotPanel::installRowButtons()
{
    auto find = [this](const QPoint &pos, bool *onPlay, bool *onUpdate, bool *isPreset, quint64 *id) {
        QTreeWidgetItem *it = m_list->itemAt(pos);
        if (!it) return false;
        const quint64 preset = it->data(0, PresetRole).toULongLong(), snapshot = it->data(0, SnapshotRole).toULongLong();
        if (!(preset || snapshot)) return false;
        const QModelIndex idx = m_list->indexFromItem(it, 1);
        const QRect row = m_list->visualRect(idx);
        const int diff = it->data(0, DiffRole).isValid() ? it->data(0, DiffRole).toInt() : -1;
        const RowButtons b = libraryRowButtons(row, diff);
        *onPlay = b.play.contains(pos);
        *onUpdate = diff > 0 && b.update.contains(pos);
        *isPreset = preset != 0;
        *id = preset ? preset : snapshot;
        return *onPlay || *onUpdate;
    };
    auto *filter = new RowButtonClicks(
        [this, find](const QPoint &pos, bool release) {
            bool play = false, update = false, isPreset = false;
            quint64 id = 0;
            if (!find(pos, &play, &update, &isPreset, &id)) return false;
            if (!release) return true;
            if (play) playContent(isPreset, id);
            else updateContent(isPreset, id);
            return true;
        },
        this);
    m_list->viewport()->installEventFilter(filter);
}

// From the sequences' library rail: the snapshot or the preset with this id takes the show as it is now
void SnapshotPanel::playContent(bool preset, quint64 id)
{
    if (preset) recallPreset(m_engine->indexOfPreset(id));
    else recall(m_engine->indexOfSnapshot(id));
}

void SnapshotPanel::updateContent(bool preset, quint64 id)
{
    if (preset) updatePreset(m_engine->indexOfPreset(id));
    else updateSnapshot(m_engine->indexOfSnapshot(id));
}

int SnapshotPanel::selectedPreset() const
{
    QTreeWidgetItem *it = m_presets->currentItem();
    return it ? m_engine->indexOfPreset(it->data(0, PresetRole).toULongLong()) : -1;
}

void SnapshotPanel::connectPresets()
{
    PresetEditor *pe = PresetEditor::instance();
    connect(m_engine, &Engine::presetsChanged, this, &SnapshotPanel::refreshPresets);
    // The steps that use them (×N on a row) change with the sequences
    connect(&m_engine->sequencer(), &Sequencer::changed, this, &SnapshotPanel::refreshUses);
    connect(m_presetNew, &QPushButton::clicked, this, [this] {
        quint64 id = 0;
        cmd::editPresets(m_undo, m_engine, QStringLiteral("New Preset"), [&](std::vector<Engine::Preset> &all) {
            Engine::Preset p;
            for (const Engine::Preset &x : all) id = std::max(id, x.id);
            p.id = ++id;
            p.name = QStringLiteral("Preset %1").arg(all.size() + 1);
            all.push_back(p);
        });
        selectPreset(id);
        emit edited();
    });
    connect(m_presetGo, &QPushButton::clicked, this, [this] { recallPreset(selectedPreset()); });
    connect(m_presetValues, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *it) {
        if (m_filling) return;
        m_presetCurrent = it ? qMakePair(it->data(0, IdRole).toULongLong(), it->data(0, KeyRole).toString())
                             : qMakePair(quint64(0), QString());
        if (it && detailKey(it) != m_detailFor) m_detailFor.clear();
        showPresetDetail(it);
        if (it) emit valueSelected();
    });
    if (pe) {
        connect(m_presetEdit, &QPushButton::toggled, pe, &PresetEditor::setEditing);
        connect(pe, &PresetEditor::editingChanged, this, [this](bool on) {
            QSignalBlocker b(m_presetEdit);
            m_presetEdit->setChecked(on);
        });
        connect(pe, &PresetEditor::selectedChanged, this, [this](quint64 id) {
            if (m_engine->indexOfPreset(id) >= 0) selectPreset(id);
        });
    } else {
        m_presetEdit->setEnabled(false);
    }
    auto edit = [this](const QString &text, const QString &merge, const std::function<void(Engine::Preset &)> &fn) {
        const int i = selectedPreset();
        if (i < 0 || m_filling) return;
        const quint64 id = m_engine->preset(i).id;
        cmd::editPresets(
            m_undo, m_engine, text,
            [&](std::vector<Engine::Preset> &all) {
                for (Engine::Preset &p : all)
                    if (p.id == id) fn(p);
            },
            merge);
        emit edited();
    };
    connect(m_presetUpdate, &QPushButton::clicked, this, [this, edit] {
        edit(QStringLiteral("Update Preset"), QString(), [this](Engine::Preset &p) { takeLiveValues(p); });
    });
    // A value taken out (Delete, or its menu); its easing
    auto removeValues = [this] { deleteContents(true); };
    m_presetValues->setSelectionMode(QAbstractItemView::ExtendedSelection);
    for (auto key : {QKeySequence(QKeySequence::Delete), QKeySequence(Qt::Key_Backspace)}) {
        auto *del = new QShortcut(key, m_presetValues, nullptr, nullptr, Qt::WidgetShortcut);
        connect(del, &QShortcut::activated, this, removeValues);
    }
    connect(m_presetValues, &QTreeWidget::customContextMenuRequested, this, [this, edit, removeValues](const QPoint &pos) {
        QTreeWidgetItem *it = m_presetValues->itemAt(pos);
        if (it && !it->isSelected())
            m_presetValues->setCurrentItem(it);
        QMenu menu;
        menu.addAction(QStringLiteral("Copy elements"), this, [this] { copyContents(true); });
        menu.addAction(QStringLiteral("Cut elements"), this, [this] { copyContents(true, true); });
        menu.addAction(QStringLiteral("Paste elements"), this, [this] { pasteContents(true); })
            ->setEnabled(QApplication::clipboard()->mimeData() && QApplication::clipboard()->mimeData()->hasFormat("application/x-nyxmap-stored-content"));
        menu.addSeparator();
        if (!it) {
            menu.exec(m_presetValues->viewport()->mapToGlobal(pos));
            return;
        }
        const QString path = it->data(0, KeyRole).toString();
        if (!path.isEmpty() && !path.startsWith(QLatin1Char('@'))) {
            const quint64 layer = it->data(0, IdRole).toULongLong();
            QMenu *ease = menu.addMenu(QStringLiteral("Easing"));
            const QStringList keys = Engine::easingKeys(), names = Engine::easingNames();
            const QString current = it->data(1, KeyRole).toString();
            for (int k = -1; k < keys.size(); ++k) {
                const QString key = k < 0 ? QString() : keys[k];
                QAction *a = ease->addAction(k < 0 ? QStringLiteral("Default") : names[k], this, [edit, layer, path, key] {
                    edit(QStringLiteral("Preset Easing"), QString(), [&](Engine::Preset &p) {
                        const int i = p.indexOf(layer, path);
                        if (i >= 0) p.values[size_t(i)].easing = key;
                    });
                });
                a->setCheckable(true);
                a->setChecked(key == current);
            }
        }
        menu.addAction(QStringLiteral("Remove from Preset"), this, removeValues);
        menu.exec(m_presetValues->viewport()->mapToGlobal(pos));
    });
    refreshPresets();
}

void SnapshotPanel::selectPreset(quint64 id)
{
    for (QTreeWidgetItemIterator it(m_presets); *it; ++it)
        if ((*it)->data(0, PresetRole).toULongLong() == id) {
            if (m_presets->currentItem() != *it) m_presets->setCurrentItem(*it);
            return;
        }
}

// The ×N of the rows, read again in place (the rows, their selection and a rename under way stay as they are)
void SnapshotPanel::refreshUses()
{
    auto walk = [this](QTreeWidget *list, int role, LibraryRail::Kind kind) {
        for (QTreeWidgetItemIterator it(list); *it; ++it)
            if (const quint64 id = (*it)->data(0, role).toULongLong())
                (*it)->setData(1, UsesRole, LibraryRail::usesOf(m_engine, kind, id));
        list->viewport()->update();
    };
    if (m_list) {
        walk(m_list, SnapshotRole, LibraryRail::Snapshots);
        walk(m_list, PresetRole, LibraryRail::Presets);
    }
}

void SnapshotPanel::refreshPresets() { refresh(); } // the presets are rows of the one list

void SnapshotPanel::removePreset(int i)
{
    if (i < 0) return;
    const quint64 id = m_engine->preset(i).id;
    cmd::editPresets(m_undo, m_engine, QStringLiteral("Delete Preset"), [id](std::vector<Engine::Preset> &all) {
        all.erase(std::remove_if(all.begin(), all.end(), [id](const Engine::Preset &p) { return p.id == id; }), all.end());
    });
    emit edited();
}

void SnapshotPanel::showPreset()
{
    const int i = selectedPreset();
    m_filling = true;
    m_presetValues->clear();
    const bool valid = i >= 0;
    for (QWidget *w : std::initializer_list<QWidget *>{m_presetValues, m_presetGo, m_presetUpdate, m_presetDelete})
        w->setEnabled(valid);
    m_presetDelete->setEnabled(valid || (m_presets->currentItem() && m_presets->currentItem()->data(0, GroupRole).toULongLong())); // − takes a group away too
    if (!valid) {
        m_filling = false;
        return;
    }
    const Engine::Preset p = m_engine->preset(i);
    // By layer, in the order of the list; the composition first; an interaction's values under its name
    std::map<QString, QTreeWidgetItem *> layers;
    QHash<quint64, QString> interactionNames;
    for (const Interaction &x : m_engine->interactions()) interactionNames.insert(x.id, qs(x.name));
    for (const Interaction &x : p.interactions) interactionNames.insert(x.id, qs(x.name));
    auto layerItem = [&](quint64 id, const QString &path) {
        const bool interaction = !id && path.startsWith(QLatin1String("interaction/"));
        const quint64 iid = interaction ? path.section('/', 1, 1).toULongLong() : 0;
        const QString key = interaction ? QStringLiteral("I%1").arg(iid) : QStringLiteral("L%1").arg(id);
        auto found = layers.find(key);
        if (found != layers.end()) return found->second;
        QString name;
        if (interaction) {
            name = QStringLiteral("Interaction › ") + interactionNames.value(iid, QStringLiteral("(gone)"));
        } else if (!id) {
            name = QStringLiteral("Composition");
        } else {
            Engine::Lock lk(&m_engine->mutex());
            const Layer *l = m_engine->layer(m_engine->indexOfId(id));
            name = l ? l->name : QStringLiteral("(gone)");
        }
        auto *it = new QTreeWidgetItem(m_presetValues, {name});
        QFont f = it->font(0);
        f.setBold(true);
        it->setFont(0, f);
        it->setData(0, IdRole, id);
        it->setExpanded(true);
        layers[key] = it;
        return it;
    };
    // The channels of a color under one row, which shows it
    QHash<QString, QString> colorNames; // "layer:address" of the colors the preset holds whole
    QHash<quint64, QList<ParamInfo>> colorsOf;
    for (const Engine::PresetValue &v : p.values) {
        if (!v.path.endsWith(QLatin1String("/r"))) continue;
        const QString up = v.path.chopped(2);
        if (p.indexOf(v.layer, up + "/g") < 0 || p.indexOf(v.layer, up + "/b") < 0) continue;
        if (!colorsOf.contains(v.layer)) colorsOf.insert(v.layer, [&] {
            QList<ParamInfo> list;
            for (const ParamInfo &c : m_engine->animatableColors(v.layer)) list << c;
            return list;
        }());
        for (const ParamInfo &c : std::as_const(colorsOf[v.layer]))
            if (c.path == up) colorNames.insert(QStringLiteral("%1:%2").arg(v.layer).arg(up), qs(c.name()));
    }
    QHash<QString, QTreeWidgetItem *> colorRows;
    auto parentOfValue = [&](const Engine::PresetValue &v) {
        QTreeWidgetItem *top = layerItem(v.layer, v.path);
        const QString up = v.path.section('/', 0, -2), key = QStringLiteral("%1:%2").arg(v.layer).arg(up);
        const QString channel = v.path.section('/', -1);
        if (!colorNames.contains(key) || (channel != "r" && channel != "g" && channel != "b")) return top;
        QTreeWidgetItem *&row = colorRows[key];
        if (!row) {
            row = new QTreeWidgetItem(top, {colorNames.value(key)});
            row->setData(0, IdRole, v.layer);
            row->setData(0, ColorRole, up);
            row->setToolTip(0, up);
        }
        return row;
    };
    for (const Engine::PresetValue &v : p.values) {
        ParamInfo info;
        const bool known = m_engine->parameterInfo(v.layer, v.path, &info);
        const bool interaction = !v.layer && v.path.startsWith(QLatin1String("interaction/"));
        const QString label = known ? (interaction ? qs(info.name()) : qs(info.label)) : v.path;
        auto *it = new QTreeWidgetItem(parentOfValue(v), {label, presetValueText(v.value)});
        it->setData(0, IdRole, v.layer);
        it->setData(0, KeyRole, v.path);
        it->setData(1, KeyRole, v.easing);
        it->setToolTip(0, v.path);
        if (interaction && v.path.endsWith(QLatin1String("/filters"))) {
            const auto filters = QJsonDocument::fromJson(v.value.toString().toUtf8());
            if (filters.isArray()) showStoredSettings(it, QStringLiteral("Settings"), QJsonValue(filters.array()));
        }
        if (!known) it->setForeground(0, QColor(255, 180, 90));
        auto *time = new NumberBox;
        time->setRange(-1, 600);
        time->setDecimals(1);
        time->setSingleStep(0.5);
        time->setSpecialValueText(QStringLiteral("Follow"));
        time->setSuffix(QStringLiteral(" s"));
        time->setKeyboardTracking(false);
        time->setValue(v.time < 0 ? -1 : v.time);
        time->setToolTip(QStringLiteral("Follow: the preset's fade · 0: a cut · or seconds of its own"));
        const quint64 layer = v.layer, id = p.id;
        const QString path = v.path;
        connect(time, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, layer, id, path](double t) {
            m_applying = true;
            cmd::editPresets(
                m_undo, m_engine, QStringLiteral("Preset Value Time"),
                [&](std::vector<Engine::Preset> &all) {
                    for (Engine::Preset &x : all) {
                        if (x.id != id) continue;
                        const int k = x.indexOf(layer, path);
                        if (k >= 0) x.values[size_t(k)].time = t < 0 ? -1 : t;
                    }
                },
                QStringLiteral("presetTime:%1:%2").arg(layer).arg(path));
            m_applying = false;
            if (m_detail) showPresetDetail(m_presetValues->currentItem());
            emit edited();
        });
        watchTimingCell(time);
        m_presetValues->setItemWidget(it, 2, time);
        auto *delay = new NumberBox;
        delay->setRange(0, 600);
        delay->setDecimals(2);
        delay->setSingleStep(0.1);
        delay->setSuffix(QStringLiteral(" s"));
        delay->setKeyboardTracking(false);
        delay->setValue(v.delay);
        delay->setToolTip(QStringLiteral("Delay before this preset value starts changing (0 = immediately)"));
        connect(delay, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, layer, id, path](double d) {
            m_applying = true;
            cmd::editPresets(m_undo, m_engine, QStringLiteral("Preset Value Delay"),
                [&](std::vector<Engine::Preset> &all) {
                    for (Engine::Preset &x : all) {
                        if (x.id != id) continue;
                        const int k = x.indexOf(layer, path);
                        if (k >= 0) x.values[size_t(k)].delay = d;
                    }
                }, QStringLiteral("presetDelay:%1:%2").arg(layer).arg(path));
            m_applying = false;
            if (m_detail) showPresetDetail(m_presetValues->currentItem());
            emit edited();
        });
        watchTimingCell(delay);
        m_presetValues->setItemWidget(it, 3, delay);
    }
    auto extra = [&](quint64 layer, const QString &key, const QString &label, const QString &summary) {
        auto *item = new QTreeWidgetItem(layerItem(layer, key.startsWith("@interaction/")
                                                              ? QStringLiteral("interaction/%1/").arg(key.mid(13))
                                                              : QString()),
                                         {label, summary});
        item->setData(0, IdRole, layer);
        item->setData(0, KeyRole, key);
        item->setToolTip(0, QStringLiteral("Stored definition; right-click to remove from preset"));
        return item;
    };
    if (!p.views.isEmpty())
        extra(0, QStringLiteral("@views"), QStringLiteral("Views"),
              QStringLiteral("%1 view(s), their sources and zoom").arg(p.views.value("count").toInt(1)));
    for (auto it = p.geometry.begin(); it != p.geometry.end(); ++it)
        extra(it.key().toULongLong(), QStringLiteral("@geometry/") + it.key(), QStringLiteral("Geometry › Mesh"), QStringLiteral("Topology and points"));
    for (auto it = p.categories.begin(); it != p.categories.end(); ++it) {
        const int part = it.key().section(':', 1).toInt();
        const QString category = part == Engine::PartSource ? QStringLiteral("Source") : part == Engine::PartEffects ? QStringLiteral("FX")
                               : part == Engine::PartMasks ? QStringLiteral("Masks") : QStringLiteral("Viewports");
        extra(it.key().section(':', 0, 0).toULongLong(), QStringLiteral("@category/") + it.key(), category, QStringLiteral("Complete category"));
    }
    for (const auto &animation : p.animations) if (!animation.tracks.empty()) {
        const auto &track = animation.tracks.front();
        auto *item = extra(track.holder, QStringLiteral("@animation/") + qs(track.path), QStringLiteral("Animation › ") + qs(track.path),
                           track.oscillating ? QStringLiteral("Oscillator") : QStringLiteral("Keys"));
        showStoredSettings(item, QStringLiteral("Settings"), layerAnimToJson(animation))->setExpanded(true);
    }
    for (const auto &interaction : p.interactions) {
        auto *item = extra(0, QStringLiteral("@interaction/%1").arg(interaction.id), QStringLiteral("Definition"), qs(interaction.name));
        showStoredSettings(item, QStringLiteral("Settings"), interactionToJson(interaction))->setExpanded(true);
    }
    for (const QJsonValue &v : p.timelines) {
        const QJsonObject t = v.toObject();
        const QString state = t.value("state").toString();
        auto *item = extra(0, QStringLiteral("@timeline/") + t.value("id").toString(),
                           QStringLiteral("Timeline › ") + t.value("name").toString(),
                           state == QLatin1String("playing") ? QStringLiteral("Plays") : state == QLatin1String("paused") ? QStringLiteral("Paused") : QStringLiteral("Stopped"));
        showStoredSettings(item, QStringLiteral("Settings"), t)->setExpanded(false);
    }
    // The value shown on the right, selected again (its pane rebuilt, unless the edit came from it)
    QTreeWidgetItem *current = nullptr;
    for (QTreeWidgetItemIterator x(m_presetValues); *x && !m_presetCurrent.second.isEmpty(); ++x)
        if ((*x)->data(0, IdRole).toULongLong() == m_presetCurrent.first && (*x)->data(0, KeyRole).toString() == m_presetCurrent.second)
            current = *x;
    if (current) m_presetValues->setCurrentItem(current);
    m_filling = false;
    if (m_middle->currentIndex() == 1) showPresetDetail(current); // the editor lives in the sheet: made again with it
}

void SnapshotPanel::editPresetValue(quint64 layer, const QString &path, const QString &text, const QString &merge,
                                    const std::function<void(Engine::PresetValue &)> &fn)
{
    const int i = selectedPreset();
    if (i < 0) return;
    const quint64 id = m_engine->preset(i).id;
    cmd::editPresets(
        m_undo, m_engine, text,
        [&](std::vector<Engine::Preset> &all) {
            for (Engine::Preset &p : all) {
                if (p.id != id) continue;
                const int k = p.indexOf(layer, path);
                if (k >= 0) fn(p.values[size_t(k)]);
            }
        },
        merge);
    emit edited();
}

// A preset's value on the right, as a snapshot's: what it is set to (by the kind of value), its delay, how it gets
// there (CUT, FOLLOW the preset's fade, or a TIME of its own) and its easing
void SnapshotPanel::showPresetDetail(QTreeWidgetItem *it)
{
    beginDetail();
    auto hint = [this](const QString &t) {
        auto *l = new QLabel(t);
        l->setWordWrap(true);
        l->setStyleSheet("color:#888; font-size:11px;");
        m_detailLayout->addWidget(l);
    };
    if (!it || detailKey(it) != m_detailFor) {
        attachDetail(m_presetValues, nullptr);
        return;
    }
    const int pi = selectedPreset();
    const QString path = it ? it->data(0, KeyRole).toString() : QString();
    if (pi < 0 || path.isEmpty() || path.startsWith(QLatin1Char('@'))) {
        attachDetail(m_presetValues, nullptr); // nothing to show: no row opens
        return;
    }
    const quint64 layer = it->data(0, IdRole).toULongLong();
    const Engine::Preset p = m_engine->preset(pi);
    const int k = p.indexOf(layer, path);
    if (k < 0) {
        attachDetail(m_presetValues, nullptr);
        return;
    }
    const Engine::PresetValue v = p.values[size_t(k)];
    ParamInfo info;
    const bool known = m_engine->parameterInfo(layer, path, &info);
    QStringList where{it->text(0)};
    if (it->parent()) where.prepend(it->parent()->text(0));
    auto *title = new QLabel(QStringLiteral("<b>%1</b>").arg(where.join(QStringLiteral(" › ")).toHtmlEscaped()));
    title->setWordWrap(true);
    m_detailLayout->addWidget(title);
    const QString merge = QStringLiteral("presetDetail:%1:%2:").arg(layer).arg(path);
    if (!known) {
        auto *l = new QLabel(it->text(1));
        l->setWordWrap(true);
        m_detailLayout->addWidget(l);
    }
    hint(QStringLiteral("The preset changes, the composition does not, until the preset is recalled."));

    // Its delay
    auto *delay = new NumberBox;
    delay->setObjectName(QStringLiteral("presetParameterDelay"));
    delay->setRange(0.0, 600.0);
    delay->setDecimals(2);
    delay->setSingleStep(0.1);
    delay->setSuffix(QStringLiteral(" s"));
    delay->setKeyboardTracking(false);
    delay->setToolTip(QStringLiteral("0: with the preset; otherwise it begins after this delay."));
    delay->setValue(v.delay);
    auto *delayRow = new QHBoxLayout;
    delayRow->addWidget(new QLabel(QStringLiteral("Delay before execution")));
    delayRow->addWidget(delay);
    m_detailLayout->addLayout(delayRow);
    connect(delay, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, layer, path, merge](double d) {
        editPresetValue(layer, path, QStringLiteral("Preset Value Delay"), merge + QStringLiteral("delay"),
                        [&](Engine::PresetValue &x) { x.delay = d; });
    });

    // How it gets there: a number through its values, a text typed in; a switch, a choice, at once
    const bool fades = known && ((info.isNumber() && info.ramp != ParamInfo::Ramp::Cut) || info.ramp == ParamInfo::Ramp::Typed);
    if (fades) {
        auto *box = new QWidget;
        auto *bv = new QVBoxLayout(box);
        bv->setContentsMargins(0, 10, 0, 0);
        bv->addWidget(new QLabel(info.ramp == ParamInfo::Ramp::Typed ? QStringLiteral("<b>Typing (typewriter)</b>")
                                                                     : QStringLiteral("<b>Transition</b>")));
        auto *row = new QHBoxLayout;
        auto *group = new QButtonGroup(box);
        const char *names[] = {"CUT", "FOLLOW", "TIME"};
        const int mode = v.time < 0 ? 1 : v.time <= 0 ? 0 : 2;
        for (int b = 0; b < 3; ++b) {
            auto *button = new QPushButton(QString::fromLatin1(names[b]));
            button->setCheckable(true);
            button->setChecked(b == mode);
            button->setStyleSheet(QStringLiteral("QPushButton:checked { background:%1; color:%2; font-weight:bold; }")
                                      .arg(theme::css(), theme::onAccent().name()));
            group->addButton(button, b);
            row->addWidget(button);
        }
        auto *secs = new NumberBox;
        secs->setRange(0.1, 600);
        secs->setDecimals(1);
        secs->setSingleStep(0.5);
        secs->setSuffix(QStringLiteral(" s"));
        secs->setKeyboardTracking(false);
        secs->setValue(mode == 2 ? v.time : std::max(0.1, p.fade > 0 ? p.fade : 1.0));
        secs->setEnabled(mode == 2);
        row->addWidget(secs);
        bv->addLayout(row);
        auto *note = new QLabel(QStringLiteral("CUT: at once · FOLLOW: the preset's fade (%1 s) · TIME: its own time")
                                    .arg(p.fade, 0, 'f', 1));
        note->setWordWrap(true);
        note->setStyleSheet("color:#888; font-size:11px;");
        bv->addWidget(note);
        auto setTime = [this, layer, path, merge](double t) {
            editPresetValue(layer, path, QStringLiteral("Preset Value Time"), merge + QStringLiteral("time"),
                            [&](Engine::PresetValue &x) { x.time = t; });
        };
        connect(group, &QButtonGroup::idClicked, this, [setTime, secs](int id) {
            secs->setEnabled(id == 2);
            setTime(id == 0 ? 0.0 : id == 1 ? -1.0 : secs->value());
        });
        connect(secs, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [setTime](double t) { setTime(t); });

        // Its easing: its own, or the default one
        auto *curveRow = new QHBoxLayout;
        auto *curve = new QComboBox;
        curve->setObjectName(QStringLiteral("presetParameterEasing"));
        const QStringList keys = Engine::easingKeys(), names2 = Engine::easingNames();
        for (int c = 0; c < keys.size(); ++c) curve->addItem(names2[c], keys[c]);
        const QString shown = keys.contains(v.easing) ? v.easing : Engine::defaultEasing(path);
        curve->setCurrentIndex(std::max(0, int(keys.indexOf(shown))));
        auto setEasing = [this, layer, path](const QString &key) {
            editPresetValue(layer, path, QStringLiteral("Preset Easing"), QString(),
                            [&](Engine::PresetValue &x) { x.easing = key; });
        };
        curveRow->addWidget(new ResetLabel(QStringLiteral("Easing"), [setEasing] { setEasing(QString()); }));
        curveRow->addWidget(curve);
        curveRow->addStretch();
        bv->addLayout(curveRow);
        connect(curve, qOverload<int>(&QComboBox::activated), this, [setEasing, curve] { setEasing(curve->currentData().toString()); });
        m_detailLayout->addWidget(box);
    }
    attachDetail(m_presetValues, it);
}

void SnapshotPanel::recallPreset(int i)
{
    if (i < 0 || i >= m_engine->presetCount()) return;
    m_undo->push(new cmd::RecallPreset(m_engine, m_engine->preset(i).id));
    emit recalled();
}

std::vector<StoredContent::Selection> SnapshotPanel::snapshotSelection() const
{
    using Owner = StoredContent::Owner;
    std::vector<StoredContent::Selection> result;
    const auto snapshot = m_engine->snapshot(selected());
    auto forRow = [&](int row, const QStringList &path) {
        if (row <= kTimelineRow) return; // a timeline is edited in place, not copied
        const auto object = rowObject(snapshot, row);
        const auto owner = row <= kFixtureRow ? Owner::Fixture
                           : row <= -2        ? Owner::Interaction
                           : row < 0          ? Owner::Composition
                                              : Owner::Layer;
        result.push_back({owner, object.value("id").toString(), path});
    };
    std::function<void(QTreeWidgetItem *)> collect = [&](QTreeWidgetItem *item) {
        const auto key = item->data(0, KeyRole).toString();
        if (item->parent() == nullptr && key.startsWith('L')) {
            for (int row = 0; row < snapshot.layers.size(); ++row)
                if (snapshot.layers[row].toObject().value("id").toString() == key.mid(1))
                    forRow(row, {});
            return;
        }
        if (key == "composition") {
            forRow(-1, {});
            return;
        }
        if (item->data(0, IdRole).isValid() && (key.startsWith('I') || key.startsWith('F'))) {
            const auto &list = key.startsWith('I') ? snapshot.interactions : snapshot.fixtures;
            for (int row = 0; row < list.size(); ++row)
                if (list[row].toObject().value("id").toString() == key.mid(1))
                    forRow(key.startsWith('I') ? -2 - row : kFixtureRow - row, {});
            return;
        }
        const auto data = item->data(0, ContentRole).toMap();
        if (!data.isEmpty())
            forRow(data.value("row").toInt(), data.value("path").toStringList());
        const auto field = item->data(0, FieldRole);
        if (field.isValid()) {
            const auto &f = m_fields[size_t(field.toInt())];
            if (!f.path.isEmpty())
                forRow(f.row, f.path);
        }
        for (int child = 0; child < item->childCount(); ++child)
            collect(item->child(child));
    };
    for (auto *item : m_layers->selectedItems()) {
        bool nested = false;
        for (auto *parent = item->parent(); parent; parent = parent->parent())
            if (parent->isSelected())
                nested = true;
        if (!nested)
            collect(item);
    }
    return result;
}
std::vector<StoredContent::PresetSelection> SnapshotPanel::presetSelection() const
{
    std::vector<StoredContent::PresetSelection> result;
    std::function<void(QTreeWidgetItem *)> collect = [&](QTreeWidgetItem *item) {
        const auto key = item->data(0, KeyRole).toString();
        if (!key.isEmpty())
            result.push_back({item->data(0, IdRole).toULongLong(), key});
        for (int c = 0; c < item->childCount(); ++c)
            collect(item->child(c));
    };
    for (auto *item : m_presetValues->selectedItems()) {
        bool nested = false;
        for (auto *p = item->parent(); p; p = p->parent())
            if (p->isSelected())
                nested = true;
        if (!nested)
            collect(item);
    }
    return result;
}
void SnapshotPanel::copyContents(bool preset, bool cut)
{
    Engine::Snapshot fragment;
    if (preset) {
        const int index = selectedPreset();
        if (index < 0)
            return;
        auto items = presetSelection();
        if (items.empty())
            return;
        fragment = StoredContent::fromPreset(StoredContent::select(m_engine->preset(index), items));
    } else {
        if (selected() < 0)
            return;
        auto items = snapshotSelection();
        if (items.empty())
            return;
        fragment = StoredContent::select(m_engine->snapshot(selected()), items);
    }
    auto *mime = new QMimeData;
    const auto bytes = StoredContent::encode(fragment);
    mime->setData("application/x-nyxmap-stored-content", bytes);
    mime->setText(QString::fromUtf8(bytes));
    QApplication::clipboard()->setMimeData(mime);
    if (cut)
        deleteContents(preset);
}
void SnapshotPanel::pasteContents(bool preset)
{
    Engine::Snapshot fragment;
    if (!StoredContent::decode(QApplication::clipboard()->mimeData()->data("application/x-nyxmap-stored-content"),
                               &fragment))
        return;
    if (preset) {
        const int index = selectedPreset();
        if (index < 0)
            return;
        const auto id = m_engine->preset(index).id;
        const auto added = StoredContent::toPreset(fragment);
        cmd::editPresets(m_undo, m_engine, QStringLiteral("Paste Preset Elements"), [&](auto &all) {
            for (auto &p : all)
                if (p.id == id)
                    StoredContent::merge(p, added);
        });
    } else {
        const int index = selected();
        if (index < 0)
            return;
        auto snapshot = m_engine->snapshot(index);
        Engine::Snapshot live; // what a few pasted values of something the snapshot lacks are completed with
        live.layers = m_engine->captureLayers();
        live.composition = m_engine->captureComposition();
        live.interactions = m_engine->captureInteractions();
        live.fixtures = m_engine->captureFixtures();
        StoredContent::merge(snapshot, fragment, &live);
        cmd::editSnapshotLibrary(m_undo, m_engine, QStringLiteral("Paste Snapshot Elements"),
                                 [&] { m_engine->setSnapshot(index, snapshot); });
    }
    emit edited();
}
void SnapshotPanel::deleteContents(bool preset)
{
    if (preset) {
        const int index = selectedPreset();
        if (index < 0)
            return;
        const auto items = presetSelection();
        if (items.empty())
            return;
        const auto id = m_engine->preset(index).id;
        cmd::editPresets(m_undo, m_engine, QStringLiteral("Remove Preset Elements"), [&](auto &all) {
            for (auto &p : all)
                if (p.id == id)
                    StoredContent::remove(p, items);
        });
    } else {
        const int index = selected();
        if (index < 0)
            return;
        const auto items = snapshotSelection();
        if (items.empty())
            return;
        // A single value taken out: the snapshot is no longer the whole scene, what is left is a preset's
        if (std::any_of(items.begin(), items.end(), [](const auto &item) { return !item.path.isEmpty(); })) {
            convertToPreset(index, items);
            return;
        }
        auto snapshot = m_engine->snapshot(index);
        const auto before = snapshot;
        StoredContent::remove(snapshot, items); // whole layers, interactions, fixtures: the snapshot stays the whole scene
        if (snapshot.layers == before.layers && snapshot.composition == before.composition &&
            snapshot.interactions == before.interactions && snapshot.fixtures == before.fixtures)
            return;
        cmd::editSnapshotLibrary(m_undo, m_engine, QStringLiteral("Remove Snapshot Elements"),
                                 [&] { m_engine->setSnapshot(index, snapshot); });
    }
    emit edited();
}
// A snapshot with some of its values taken out becomes a preset, in its place in the library, one undo step. The steps of the
// sequences that recalled it recall the preset
void SnapshotPanel::convertToPreset(int index, const std::vector<StoredContent::Selection> &items)
{
    if (index < 0 || index >= m_engine->snapshotCount()) return;
    const Engine::Snapshot snapshot = m_engine->snapshot(index);
    Engine::Preset preset = StoredContent::presetWithout(snapshot, items);
    const quint64 oldId = snapshot.id;
    quint64 newId = 0;
    QStringList taken; // a preset of that name is there: this one is numbered, as a duplicate is ("Cue A 2")
    for (const Engine::Preset &p : m_engine->presets()) {
        newId = std::max(newId, p.id);
        taken << p.name;
    }
    preset.id = ++newId;
    if (taken.contains(preset.name)) preset.name = numberedName(preset.name, taken);
    const auto treeBefore = m_engine->libraryTree();
    // The steps that recalled the snapshot recall the preset (and back, undone)
    auto relink = [this](quint64 from, quint64 to, bool toPreset) {
        Sequencer &sequencer = m_engine->sequencer();
        for (int i = 0; i < sequencer.count(); ++i) {
            Sequencer::Sequence s = sequencer.sequence(i);
            bool changed = false;
            std::function<void(std::vector<Sequencer::Step> &)> walk = [&](std::vector<Sequencer::Step> &steps) {
                for (Sequencer::Step &st : steps) {
                    if (toPreset && st.snapshot == from && !st.timeline && !st.preset) {
                        st.snapshot = 0;
                        st.preset = to;
                        changed = true;
                    } else if (!toPreset && st.preset == from && !st.snapshot) {
                        st.preset = 0;
                        st.snapshot = to;
                        changed = true;
                    }
                    walk(st.actions);
                }
            };
            walk(s.steps);
            if (changed) sequencer.setSequence(i, s);
        }
    };
    m_undo->beginMacro(QStringLiteral("Remove Values (the Snapshot becomes a Preset)"));
    cmd::editSnapshotLibrary(m_undo, m_engine, QStringLiteral("Remove Snapshot"), [&] { m_engine->removeSnapshot(index); });
    cmd::editPresets(m_undo, m_engine, QStringLiteral("New Preset"), [&](std::vector<Engine::Preset> &all) { all.push_back(preset); });
    m_undo->push(new FunctionCommand([relink, oldId, newId] { relink(newId, oldId, false); },
                                     [relink, oldId, newId] { relink(oldId, newId, true); }, QStringLiteral("Steps")));
    { // in its place: where the snapshot was
        auto placed = treeBefore;
        std::function<bool(std::vector<Engine::SnapshotNode> &)> replace = [&](std::vector<Engine::SnapshotNode> &nodes) {
            for (Engine::SnapshotNode &n : nodes) {
                if (n.snapshot == oldId) {
                    n = Engine::SnapshotNode();
                    n.preset = newId;
                    return true;
                }
                if (!n.snapshot && !n.preset && replace(n.children)) return true;
            }
            return false;
        };
        replace(placed);
        m_undo->push(new cmd::SetLibraryTree([e = m_engine](const LibraryGroups::Tree &tree) { e->setLibraryTree(tree); },
                                             m_engine->libraryTree(), placed, QStringLiteral("Place")));
    }
    m_undo->endMacro();
    selectPreset(newId);
    emit edited();
}

void SnapshotPanel::duplicateSelected(bool preset)
{
    if (preset) {
        const int index = selectedPreset();
        if (index < 0)
            return;
        const auto before = m_engine->presets();
        auto copy = m_engine->preset(index);
        copy.id = 0;
        QStringList taken;
        for (const auto &other : before) taken << other.name;
        copy.name = numberedName(copy.name, taken);
        const int added = m_engine->addPreset(copy, index + 1);
        const auto id = m_engine->preset(added).id;
        if (m_undo)
            m_undo->push(
                new cmd::SetPresets(m_engine, before, m_engine->presets(), QStringLiteral("Duplicate Preset")));
        selectPreset(id);
    } else {
        const int index = selected();
        if (index < 0)
            return;
        auto copy = m_engine->snapshot(index);
        copy.id = 0;
        QStringList taken;
        for (int k = 0; k < m_engine->snapshotCount(); ++k) taken << m_engine->snapshot(k).name;
        copy.name = numberedName(copy.name, taken);
        int added = -1;
        cmd::editSnapshotLibrary(m_undo, m_engine, QStringLiteral("Duplicate Snapshot"),
                                 [&] { added = m_engine->addSnapshot(copy, index + 1); });
        if (auto *item = itemOf(added))
            m_list->setCurrentItem(item);
    }
    emit edited();
}
void SnapshotPanel::setupContentEditing()
{
    m_layers->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_layers->setContextMenuPolicy(Qt::CustomContextMenu);
    m_layers->setToolTip(QStringLiteral("Checked: included on recall. Unchecked: retained but left alone. Delete "
                                        "removes stored elements. Copy / Cut / Paste preserve their timing.\nValues are changed in their row: drag a "
                                        "number sideways or double-click to type it. Click Time or Delay (Shift+Return) for how it gets there."));
    connect(m_layers, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &point) {
        if (auto *item = m_layers->itemAt(point); item && !item->isSelected())
            m_layers->setCurrentItem(item);
        QMenu menu;
        menu.addAction(QStringLiteral("Copy elements"), this, [this] { copyContents(false); })
            ->setEnabled(!snapshotSelection().empty());
        menu.addAction(QStringLiteral("Cut elements"), this, [this] { copyContents(false, true); })
            ->setEnabled(!snapshotSelection().empty());
        menu.addAction(QStringLiteral("Paste elements"), this, [this] { pasteContents(false); })
            ->setEnabled(QApplication::clipboard()->mimeData() && QApplication::clipboard()->mimeData()->hasFormat("application/x-nyxmap-stored-content"));
        menu.addSeparator();
        bool live = false;
        for (QTreeWidgetItem *it : m_layers->selectedItems())
            if (const QVariant fi = it->data(0, FieldRole); fi.isValid() && !liveValue(m_fields[size_t(fi.toInt())]).isUndefined())
                live = true;
        menu.addAction(QStringLiteral("Update with Current Value"), this, [this] { updateWithLive(); })->setEnabled(live);
        {
            const auto removed = snapshotSelection();
            const bool single = std::any_of(removed.begin(), removed.end(), [](const auto &item) { return !item.path.isEmpty(); });
            menu.addAction(single ? QStringLiteral("Remove from Snapshot (it becomes a preset)") : QStringLiteral("Remove from Snapshot"), this,
                           [this] { deleteContents(false); })
                ->setEnabled(!removed.empty());
        }
        menu.addSeparator();
        menu.addAction(QStringLiteral("Expand all"), m_layers, &QTreeWidget::expandAll);
        menu.addAction(QStringLiteral("Collapse all"), m_layers, &QTreeWidget::collapseAll);
        menu.exec(m_layers->viewport()->mapToGlobal(point));
    });
    for (bool preset : {false, true}) {
        auto *tree = preset ? m_presetValues : m_layers;
        for (auto entry : {std::pair<QKeySequence::StandardKey, int>{QKeySequence::Copy, 0},
                           {QKeySequence::Cut, 1},
                           {QKeySequence::Paste, 2}}) {
            auto *shortcut = new QShortcut(QKeySequence(entry.first), tree);
            shortcut->setContext(Qt::WidgetShortcut);
            connect(shortcut, &QShortcut::activated, this, [this, preset, action = entry.second] {
                if (action == 2)
                    pasteContents(preset);
                else
                    copyContents(preset, action == 1);
            });
        }
        if (!preset)
            for (auto key : {QKeySequence(QKeySequence::Delete), QKeySequence(Qt::Key_Backspace)}) {
                auto *shortcut = new QShortcut(key, tree);
                shortcut->setContext(Qt::WidgetShortcut);
                connect(shortcut, &QShortcut::activated, this, [this] { deleteContents(false); });
            }
    }
}

// A value's widget, by its kind. `read` gives it as stored; `write` is told a new one, and whether more of the same drag may follow
ValueCell SnapshotPanel::fieldCell(const MemField &f, std::function<QJsonValue()> read, std::function<void(const QJsonValue &, bool)> write)
{
    const double scale = f.scale != 0 ? f.scale : 1;
    switch (f.kind) {
    case MemField::Number: {
        auto *cell = new QWidget;
        auto *h = new QHBoxLayout(cell);
        h->setContentsMargins(0, 0, 0, 0);
        if (f.max - f.min < 1e5) {
            auto *field = new SliderField;
            field->setObjectName(QStringLiteral("cellNumber"));
            field->setRange(f.min * f.scale, f.max * f.scale);
            field->setDecimals(f.decimals);
            field->setSuffix(f.suffix);
            field->setSingleStep(f.step * f.scale);
            field->setCompact(true);
            field->setNumberOnly(true);
            h->addWidget(field);
            const auto shown = std::make_shared<double>(0);
            // Once, when the drag is let go or the number typed: one step to undo
            connect(field, &SliderField::editingFinished, this, [write, shown, scale](double v) {
                if (std::abs(v - *shown) < 1e-12) return;
                *shown = v;
                write(QJsonValue(v / scale), false);
            });
            return {cell, [field, shown, read, factor = f.scale] {
                if (field->isEditing()) return;
                field->setValue(read().toDouble() * factor);
                *shown = field->value();
            }};
        }
        auto *box = new NumberBox;
        box->setObjectName(QStringLiteral("cellNumber"));
        box->setRange(f.min * f.scale, f.max * f.scale);
        box->setDecimals(f.decimals);
        box->setSingleStep(f.step * f.scale);
        box->setSuffix(f.suffix);
        box->setKeyboardTracking(false);
        h->addWidget(box);
        connect(box, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [write, scale](double v) { write(QJsonValue(v / scale), true); });
        return {cell, [box, read, factor = f.scale] {
            if (box->hasFocus()) return;
            const QSignalBlocker block(box);
            box->setValue(read().toDouble() * factor);
        }};
    }
    case MemField::Bool: {
        auto *check = new FlagBox(QString());
        check->setObjectName(QStringLiteral("cellSwitch"));
        connect(check, &QCheckBox::toggled, this, [write](bool on) { write(QJsonValue(on), false); });
        return {check, [check, read] {
            const QSignalBlocker block(check);
            check->setChecked(read().toBool());
        }};
    }
    case MemField::Choice: {
        auto *combo = new QComboBox;
        combo->setObjectName(QStringLiteral("cellMenu"));
        combo->setProperty("compact", true); // its item alone (the theme)
        combo->setFrame(false);
        for (int k = 0; k < f.keys.size(); ++k) combo->addItem(f.labels.value(k, f.keys[k]), f.keys[k]);
        connect(combo, qOverload<int>(&QComboBox::activated), this,
                [write, combo](int k) { write(QJsonValue(combo->itemData(k).toString()), false); });
        return {combo, [combo, read] { combo->setCurrentIndex(combo->findData(read().toString())); }};
    }
    case MemField::Text: {
        auto *edit = new QLineEdit;
        edit->setObjectName(QStringLiteral("cellText"));
        edit->setFrame(false);
        connect(edit, &QLineEdit::editingFinished, this, [write, edit] { write(QJsonValue(edit->text()), false); });
        return {edit, [edit, read] {
            if (!edit->hasFocus()) edit->setText(read().toString());
        }};
    }
    default: return {};
    }
}

ValueCell SnapshotPanel::colorCell(std::function<QColor()> read, std::function<void(const QColor &)> write)
{
    auto *cell = new QWidget;
    auto *h = new QHBoxLayout(cell);
    h->setContentsMargins(0, 0, 0, 0);
    auto *chip = new ColorChip(false);
    chip->setObjectName(QStringLiteral("cellColor"));
    h->addWidget(chip);
    h->addStretch(1);
    connect(chip, &ColorChip::colorEdited, this, write);
    return {cell, [chip, read] { chip->setColor(read()); }};
}

static QColor colorOf(double r, double g, double b)
{
    const auto level = [](double v) { return float(std::clamp(v, 0.0, 1.0)); };
    return QColor::fromRgbF(level(r), level(g), level(b));
}

void SnapshotPanel::setSnapshotColor(int row, const QString &path, const QColor &color)
{
    const int i = selected();
    if (i < 0) return;
    Engine::Snapshot m = m_engine->snapshot(i);
    QJsonObject o = rowObject(m, row);
    QJsonObject params = o.value("params").toObject();
    params[path + "/r"] = double(color.redF());
    params[path + "/g"] = double(color.greenF());
    params[path + "/b"] = double(color.blueF());
    o["params"] = params;
    if (o == rowObject(m, row) || !setRowObject(m, row, o)) return;
    editSnapshot(m, QStringLiteral("Snapshot Color"), QStringLiteral("color:%1:%2").arg(row).arg(path));
}

ValueCell SnapshotPanel::snapshotCell(QTreeWidgetItem *it)
{
    const auto stored = [this](int row) {
        const int i = selected();
        return i < 0 ? QJsonObject() : rowObject(m_engine->snapshot(i), row);
    };
    const QVariantMap color = it->data(0, ColorRole).toMap();
    if (!color.isEmpty()) {
        const int row = color.value("row").toInt();
        const QString path = color.value("path").toString();
        return colorCell(
            [stored, row, path] {
                const QJsonObject params = stored(row).value("params").toObject();
                return colorOf(params.value(path + "/r").toDouble(), params.value(path + "/g").toDouble(),
                               params.value(path + "/b").toDouble());
            },
            [this, row, path](const QColor &c) { setSnapshotColor(row, path, c); });
    }
    const QVariant fi = it->data(0, FieldRole);
    if (!fi.isValid()) return {};
    const MemField f = m_fields[size_t(fi.toInt())];
    return fieldCell(
        f, [stored, f] { return jsonAt(stored(f.row), f.path); },
        [this, f](const QJsonValue &v, bool more) { applyField(f, v, more ? QStringLiteral("drag") : QString()); });
}

// Several values of one layer in the selected preset, written where the sheet already shows them
void SnapshotPanel::setPresetValues(quint64 layer, const std::vector<std::pair<QString, QJsonValue>> &values, const QString &merge)
{
    const int i = selectedPreset();
    if (i < 0) return;
    const Engine::Preset before = m_engine->preset(i);
    if (std::all_of(values.begin(), values.end(), [&](const auto &v) {
            const int k = before.indexOf(layer, v.first);
            return k < 0 || before.values[size_t(k)].value == v.second;
        }))
        return;
    m_applying = true;
    cmd::editPresets(
        m_undo, m_engine, QStringLiteral("Preset Value"),
        [&](std::vector<Engine::Preset> &all) {
            for (Engine::Preset &p : all) {
                if (p.id != before.id) continue;
                for (const auto &[path, value] : values)
                    if (const int k = p.indexOf(layer, path); k >= 0) p.values[size_t(k)].value = value;
            }
        },
        merge);
    m_applying = false;
    emit edited();
    for (QTreeWidgetItemIterator x(m_presetValues); *x; ++x)
        for (const auto &[path, value] : values)
            if ((*x)->data(0, IdRole).toULongLong() == layer && (*x)->data(0, KeyRole).toString() == path)
                (*x)->setText(ColValue, presetValueText(value));
    markPresetChanged();
    if (m_presetCells) m_presetCells->refresh();
}

ValueCell SnapshotPanel::presetCell(QTreeWidgetItem *it)
{
    const quint64 layer = it->data(0, IdRole).toULongLong();
    const auto stored = [this, layer](const QString &path) {
        const int i = selectedPreset();
        if (i < 0) return QJsonValue(QJsonValue::Undefined);
        const Engine::Preset p = m_engine->preset(i);
        const int k = p.indexOf(layer, path);
        return k < 0 ? QJsonValue(QJsonValue::Undefined) : p.values[size_t(k)].value;
    };
    const QString color = it->data(0, ColorRole).toString();
    if (!color.isEmpty())
        return colorCell(
            [stored, color] {
                return colorOf(stored(color + "/r").toDouble(), stored(color + "/g").toDouble(), stored(color + "/b").toDouble());
            },
            [this, layer, color](const QColor &c) {
                setPresetValues(layer, {{color + "/r", double(c.redF())}, {color + "/g", double(c.greenF())}, {color + "/b", double(c.blueF())}},
                                QStringLiteral("presetColor:%1:%2").arg(layer).arg(color));
            });
    const QString path = it->data(0, KeyRole).toString();
    ParamInfo info;
    if (path.isEmpty() || path.startsWith(QLatin1Char('@')) || stored(path).isUndefined() || !m_engine->parameterInfo(layer, path, &info))
        return {};
    MemField f;
    if (info.isNumber()) {
        f.kind = MemField::Number;
        f.min = info.max - info.min < 1e5 ? info.min : info.lo;
        f.max = info.max - info.min < 1e5 ? info.max : info.hi;
        f.step = info.step > 0 ? info.step : 0.01;
        f.decimals = info.type == ParamInfo::Type::Int ? 0 : 3;
    } else if (info.type == ParamInfo::Type::Bool) {
        f.kind = MemField::Bool;
    } else if (info.type == ParamInfo::Type::Choice) {
        f.kind = MemField::Choice;
        f.keys = f.labels = qsList(info.choices);
    } else if (info.type == ParamInfo::Type::Text) {
        f.kind = MemField::Text;
    } else {
        return {};
    }
    const QString merge = QStringLiteral("presetCell:%1:%2").arg(layer).arg(path);
    return fieldCell(f, [stored, path] { return stored(path); }, [this, layer, path, merge](const QJsonValue &v, bool more) {
        setPresetValues(layer, {{path, v}}, more ? merge : QString());
    });
}

