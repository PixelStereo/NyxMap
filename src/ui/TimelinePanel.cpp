#include <pxs/DeviceTargetMenu.h>
#include "InteractionOutput.h"
#include "Naming.h"
#include "TimelinePanel.h"
#include <pxs/LibraryRail.h>
#include "ShowMenus.h"
#include "FittedTableHeader.h"
#include "Commands.h"
#include "Engine.h"
#include "PresetEditor.h"
#include "Widgets.h"

#include <QApplication>
#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QPointer>
#include <QHeaderView>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QPainter>
#include <QTimer>
#include "TimelineActivity.h"
#include <QUndoStack>
#include <QVBoxLayout>

static const QColor kPlaying(76, 217, 100);

namespace {
constexpr int kPlayZone = 20; // px at the left of the number: the small play
// The small ▶ at the left of a timeline's row: clicking it plays the timeline, as in the steps of a sequence
class TimelineRowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override
    {
        QStyledItemDelegate::paint(p, opt, index);
        if (index.column() != 0 || !index.data(TimelineList::TimelineRole).toULongLong()) return;
        const bool live = index.data(Qt::ForegroundRole).value<QBrush>().color() == kPlaying;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRectF r(opt.rect.left() + 6, opt.rect.center().y() - 5, 9, 10);
        QPolygonF tri;
        tri << r.topLeft() << r.bottomLeft() << QPointF(r.right(), r.center().y());
        p->setPen(Qt::NoPen);
        p->setBrush(live ? kPlaying : QColor(150, 150, 158));
        p->drawPolygon(tri);
        p->restore();
    }
};
} // namespace

void TimelineWindow::fillParameterMenu(QMenu *menu, Engine *engine, QUndoStack *undo, quint64 layer,
                                      const QStringList &paths, QWidget *anchor)
{
    QStringList targets;
    for (const auto &path : paths) {
        ParamInfo info;
        if (engine->parameterInfo(layer, path, &info) && info.animatable) targets << path;
    }
    if (targets.isEmpty()) return;
    QMenu *animate = nullptr;
    for (auto *action : menu->actions()) if (action->text() == QLatin1String("Animate")) animate = action->menu();
    if (!animate) animate = menu->addMenu(QStringLiteral("Animate"));
    fillValueMenu(animate->addMenu(QStringLiteral("Timeline")), engine, undo, layer, targets, anchor);
}

void TimelineWindow::fillValueMenu(QMenu *menu, Engine *engine, QUndoStack *undo, quint64 layer,
                                  const QStringList &paths, QWidget *anchor)
{
    const QPointer<QWidget> widget = anchor;
    for (int i = 0; i < engine->animationCount(); ++i) {
        const auto a = engine->animation(i);
        if (std::none_of(a.tracks.begin(), a.tracks.end(), [&](const auto &t) {
                return t.holder == layer &&
                       std::any_of(paths.begin(), paths.end(), [&](const auto &p) { return t.drives(ss(p)); });
            }))
            continue;
        menu->addAction(QStringLiteral("Go to timeline driver · %1").arg(qs(a.name)), menu, [widget, id = a.id] {
            QWidget *root = widget;
            while (root && root->parentWidget())
                root = root->parentWidget();
            if (auto *window = root ? root->findChild<TimelineWindow *>() : nullptr) {
                window->selectTimeline(id);
                emit window->showRequested();
            }
        });
    }
    auto add = [engine, undo, layer, paths, widget](quint64 id) {
        if (layer && engine->isLocked(engine->indexOfId(layer))) return;
        const int index = engine->indexOfAnimation(id);
        if (id && index < 0) return; // a target deleted while the menu was open
        const Animation before = index >= 0 ? engine->animation(index) : Animation();
        Animation after = before;
        if (!id) after.name = ss(QStringLiteral("Timeline %1").arg(engine->animationCount() + 1));
        bool changed = false;
        const auto numbers = engine->animatableParams(layer);
        const auto colors = engine->animatableColors(layer);
        const auto points = engine->animatablePoints(layer);
        for (const auto &path : paths) {
            const bool color = std::any_of(colors.begin(), colors.end(), [&](const auto &p) { return p.path == path; });
            const bool point = std::any_of(points.begin(), points.end(), [&](const auto &p) { return p.path == path; });
            if (!color && !point && std::none_of(numbers.begin(), numbers.end(), [&](const auto &p) { return p.path == path; })) continue;
            if (std::any_of(after.tracks.begin(), after.tracks.end(), [&](const pxanim::Track &t) {
                return t.holder == layer && t.path == path && t.color == color && t.isPoint() == point;
            })) continue;
            const auto created = engine->makeLayerAnim(layer, path, -1);
            pxanim::Track track = created.tracks.front();
            for (auto &key : track.keys) key.t *= after.duration / created.duration;
            for (auto &axis : track.axes) for (auto &key : axis.keys) key.t *= after.duration / created.duration;
            if (!track.isPoint()) for (auto &existing : after.tracks)
                if (existing.holder == layer && existing.isPoint())
                    for (auto &axis : existing.axes) if (axis.path == path) axis.enabled = false;
            after.tracks.erase(std::remove_if(after.tracks.begin(), after.tracks.end(), [&](const pxanim::Track &t) {
                const auto driven = track.drivenPaths();
                return t.holder == layer && std::any_of(driven.begin(), driven.end(), [&](const auto &p) { return t.drives(p); });
            }), after.tracks.end());
            after.tracks.push_back(track);
            changed = true;
        }
        if (!id && !changed) return;
        if (!id) {
            auto *command = new cmd::AddAnimation(engine, after, engine->animationCount(), QStringLiteral("New Timeline from Parameter"));
            if (undo) undo->push(command); else command->redo();
            id = command->animationId();
            if (!undo) delete command;
        } else if (changed) {
            if (undo) undo->push(new cmd::SetAnimation(engine, id, before, after, QStringLiteral("Add Parameter to Timeline")));
            else engine->setAnimation(index, after);
        }
        QWidget *root = widget.data();
        while (root && root->parentWidget()) root = root->parentWidget();
        if (auto *window = root ? root->findChild<TimelineWindow *>() : nullptr) {
            window->selectTimeline(id);
            emit window->showRequested();
        }
    };
    menu->addAction(QStringLiteral("New Timeline"), menu, [add] { add(0); });
    if (engine->animationCount()) menu->addSeparator();
    for (int i = 0; i < engine->animationCount(); ++i) {
        const auto timeline = engine->animation(i);
        menu->addAction(qs(timeline.name), menu, [add, id = timeline.id] { add(id); });
    }
}

// ---------------------------------------------------------------------------
// TimelineList

TimelineList::TimelineList()
    : pxs::sequenceview::LibraryList(TimelineRole, GroupRole, "application/x-nyxmap-timeline-node", {QString::fromLatin1(pxs::sequenceview::timelineMime)})
{
    carry = [](QMimeData *m, QTreeWidgetItem *it) { // onto a step of a sequence
        m->setData(pxs::sequenceview::timelineMime, QByteArray::number(it->data(0, TimelineRole).toULongLong()));
        m->setText(it->text(1));
    };
}

// ---------------------------------------------------------------------------
// A timeline's track: on or off, the layer (or the composition) and the number it drives, then the common settings

static pxtime::Key initialKey(double value, int curve)
{
    pxtime::Key key;
    key.v = value;
    key.curve = curve;
    return key;
}

class TimelineTrackRow : public TrackRow
{
public:
    TimelineTrackRow(TimelineEditor *editor, int index) : TrackRow(editor, index), m_undo(editor->m_undoStack) {}
    void fill() override;

protected:
    void buildHeader(QGridLayout *g) override;

private:
    void fillParams(); // the menu of the values it can drive
    void fillOwner(QMenu *into, const showmenu::Owner &owner);
    void selectParam(const QString &path);
    void selectColor(const QString &path);
    void selectPoint(const QString &path);
    void selectEvent(const QString &path);
    QPushButton *m_param = nullptr; // its menu: the categories, each one a sub-menu of its numbers
    QUndoStack *m_undo = nullptr;   // the show's: an address declared from the menu is one step
};

void TimelineTrackRow::buildHeader(QGridLayout *g)
{
    m_param = new QPushButton;
    m_param->setObjectName(QStringLiteral("timelineParameter"));
    m_param->setToolTip(QStringLiteral("Choose a point (XY), color (RGB), individual numeric parameter, an action (fired by flags), or a switch or value to set"));
    m_param->setMenu(new QMenu(m_param));
    m_param->setStyleSheet(QStringLiteral("QPushButton { text-align:left; padding-left:6px; }"));
    g->addWidget(m_param, g->rowCount(), 0, 1, 4);

    // One menu, as every picker of a value of the show has it: the composition, viewports, layers, interactions, timelines
    connect(m_param->menu(), &QMenu::aboutToShow, this, [this] { fillParams(); });
}

void TimelineTrackRow::fillParams()
{
    QMenu *menu = m_param->menu();
    showmenu::clearMenu(menu);
    showmenu::fillOwners(menu, m_e, [this](QMenu *into, const showmenu::Owner &owner) { fillOwner(into, owner); });
    const auto current = InteractionOutput::fromPath(qs(track().path));
    m_e->devices().startDiscovery();
    pxs::devices::addDeviceTargets(menu->addMenu(QStringLiteral("Devices")), m_e->devices(), this,
        [this](quint64 id, const ParamInfo &p) {
            const InteractionOutput output{QStringLiteral("device"), QString::number(id), qs(p.path), {}};
            auto &t = track();
            t.holder = 0;
            t.path = ss(output.path());
            t.color = false;
            t.mode = pxanim::Mode::Interpolated;
            t.axes.clear();
            t.oscillator.center = (p.lo + p.hi) / 2;
            t.oscillator.amplitude = (p.hi - p.lo) / 2;
            double value = t.oscillator.center;
            m_e->animParamValue(0, qs(t.path), &value);
            t.keys = {initialKey(value, 3)};
            fill();
            changed();
        }, current.destination.toULongLong(), current.address, pxs::devices::declareOnDevices(&m_e->devices(), m_undo));
}

// What a track can drive of one owner: the actions its flags fire, the values they set, the points, the colors, the numbers
void TimelineTrackRow::fillOwner(QMenu *menu, const showmenu::Owner &owner)
{
    const quint64 layer = owner.layer();
    const auto mine = [&](const std::vector<Engine::AnimParam> &all) { return showmenu::ofOwner(all, owner); };
    // The track is made for that owner's value: its layer first, then what the choice does
    const auto choose = [this, layer](const std::function<void(const QString &)> &select, const QString &path) {
        track().holder = layer;
        select(path);
    };
    const bool here = track().holder == layer;
    const auto events = mine(m_e->triggerParams(layer));
    if (!events.empty()) {
        // A sequence's actions (GO, GO Back, Launch Step, Load as Next) are its own entries, not a submenu
        QMenu *eventMenu = owner.kind == showmenu::Owner::Kind::Sequence ? menu : menu->addMenu(QStringLiteral("Actions"));
        addParamMenu(eventMenu, events, [&](QMenu *into, const Engine::AnimParam &p, const QString &text) {
            auto *a = into->addAction(text, this, [this, choose, path = qs(p.path)] { choose([this](const QString &x) { selectEvent(x); }, path); });
            a->setCheckable(true);
            a->setChecked(here && track().mode != pxanim::Mode::Interpolated && p.path == track().path);
        });
    }
    // Keys that set a switch, a choice or a number a curve does not drive (Play, Blend Mode, Seek To…)
    const auto settable = mine(m_e->settableParams(layer));
    if (!settable.empty()) {
        auto *setMenu = menu->addMenu(QStringLiteral("Set a Value"));
        addParamMenu(setMenu, settable, [&](QMenu *into, const Engine::AnimParam &p, const QString &text) {
            auto *a = into->addAction(text, this, [this, choose, path = qs(p.path)] { choose([this](const QString &x) { selectEvent(x); }, path); });
            a->setCheckable(true);
            a->setChecked(here && track().mode != pxanim::Mode::Interpolated && p.path == track().path);
        });
    }
    const auto points = mine(m_e->animatablePoints(layer));
    if (!points.empty()) {
        auto *pointMenu = menu->addMenu(QStringLiteral("Points (XY)"));
        addParamMenu(pointMenu, points, [&](QMenu *into, const Engine::AnimParam &p, const QString &text) {
            into->addAction(text, this, [this, choose, path = qs(p.path)] { choose([this](const QString &x) { selectPoint(x); }, path); });
        });
    }
    const auto colors = mine(m_e->animatableColors(layer));
    if (!colors.empty()) {
        auto *colorMenu = menu->addMenu(QStringLiteral("Colors (RGB)"));
        addParamMenu(colorMenu, colors, [&](QMenu *into, const Engine::AnimParam &p, const QString &text) {
            auto *a = into->addAction(text, this, [this, choose, path = qs(p.path)] { choose([this](const QString &x) { selectColor(x); }, path); });
            a->setCheckable(true);
            a->setChecked(here && track().color && p.path == track().path);
        });
        menu->addSeparator();
    }
    std::vector<Engine::AnimParam> numbers;
    for (const auto &p : animationMenuParams(m_e, layer))
        if (owner.owns(qs(p.path))) numbers.push_back(p);
    addParamMenu(menu, showmenu::ofOwner(numbers, owner), [&](QMenu *into, const Engine::AnimParam &p, const QString &text) {
        const bool color = std::any_of(colors.begin(), colors.end(), [&](const auto &c) { return c.path == p.path; });
        const bool point = std::any_of(points.begin(), points.end(), [&](const auto &c) { return c.path == p.path; });
        QAction *a = into->addAction(text, this, [this, choose, path = qs(p.path), color, point] {
            choose([this, color, point](const QString &x) { if (point) selectPoint(x); else if (color) selectColor(x); else selectParam(x); }, path);
        });
        a->setCheckable(true);
        a->setChecked(here && color == track().color && point == track().isPoint() && p.path == track().path);
    }, true);
}

void TimelineTrackRow::selectParam(const QString &path)
{
    track().color = false;
    track().mode = pxanim::Mode::Interpolated;
    track().axes.clear();
    track().path = ss(path);
    track().keys = {initialKey(currentValue(), 3)};
    m_e->waveAround(track().holder, path, &track().oscillator.center, &track().oscillator.amplitude);
    fill();
    changed();
}

void TimelineTrackRow::selectColor(const QString &path)
{
    auto &t = track();
    t.path = ss(path);
    t.color = true;
    t.mode = pxanim::Mode::Interpolated;
    t.axes.clear();
    t.oscillating = false;
    pxtime::Key key;
    m_e->animColorValue(t.holder, path, &key.rgb);
    t.keys = {key};
    fill();
    changed();
}

void TimelineTrackRow::selectPoint(const QString &path)
{
    const bool enabled = track().enabled;
    const auto created = m_e->makeLayerAnim(track().holder, path, -1);
    track() = created.tracks.front();
    track().enabled = enabled;
    for (auto &axis : track().axes) for (auto &key : axis.keys) key.t *= m_ed->valueDuration() / created.duration;
    fill();
    changed();
}

void TimelineTrackRow::selectEvent(const QString &path)
{
    auto &t = track();
    const bool wasDiscrete = t.mode != pxanim::Mode::Interpolated && !t.oscillating && !t.color && !t.isPoint();
    ParamInfo before, after;
    const bool hadTarget = wasDiscrete && m_e->parameterInfo(t.holder, qs(t.path), &before);
    m_e->parameterInfo(t.holder, path, &after);
    t.path = ss(path);
    // Flags at first; a track already not interpolated stays in steps where the target allows it
    const bool steps = wasDiscrete && t.mode == pxanim::Mode::Steps && m_e->trackModes(t.holder, path).hold;
    t.mode = steps ? pxanim::Mode::Steps : pxanim::Mode::Events;
    t.color = t.oscillating = false;
    t.axes.clear();
    // What a flag sets at first: a switch on, the first choice, nothing else (a number: 0, as the lane adds one)
    const double first = after.type == ParamInfo::Type::Bool ? 1 : 0;
    if (!wasDiscrete) t.keys = {initialKey(first, 0)}; // one flag at the start
    else if (!hadTarget || before.type != after.type || before.choices != after.choices) {
        // Another kind of value: the flags keep their times, not values that would mean something else here
        for (size_t k = 0; k < t.keys.size(); ++k)
            t.keys[k].v = after.type == ParamInfo::Type::Bool ? (k % 2 == 0 ? 1 : 0) : 0;
    }
    fill();
    changed();
}

void TimelineTrackRow::fill()
{
    m_filling = true;
    const pxanim::Track &t = track();
    QString label = t.path.empty() ? QStringLiteral("(choose a parameter)") : showmenu::valueLabel(m_e, t.holder, qs(t.path), QString());
    if (!t.holder && qs(t.path).startsWith(QLatin1String("output/device/"))) {
        const auto output = InteractionOutput::fromPath(qs(t.path));
        const auto name = m_e->devices().nameOf(output.destination.toULongLong());
        label = QStringLiteral("%1 › %2").arg(name.isEmpty() ? QStringLiteral("Unknown device") : name, output.address);
    }
    if (t.isEvents() && !t.path.empty()) label = QStringLiteral("⚑ ") + label;
    m_param->setText(label);
    m_filling = false;
    TrackRow::fill();
}

// ---------------------------------------------------------------------------
// TimelineEditor

TimelineEditor::TimelineEditor(Engine *engine, QUndoStack *undo, QWidget *parent)
    : AnimEditor(engine, undo, Layout::Side, true, parent), m_undoStack(undo)
{
    auto *bottom = new QHBoxLayout;
    m_addTrack = new QPushButton(QStringLiteral("+ Track"));
    m_addTrack->setToolTip(QStringLiteral("A track for the layer selected in the layer list"));
    bottom->addWidget(m_addTrack);
    auto *how = new QLabel(QStringLiteral("Color lane: click to add · drag to move · double-click to edit color · right-click for transitions.\n"
                                          "Curve lane: click or draw keys · double-click to delete · right-click for curve and value.\n"
                                          "Flags (Interpolate and Hold unchecked): click to add one (sent as the playhead reaches it) · drag to move · double-click to delete."));
    how->setWordWrap(true);
    how->setStyleSheet("color:#8a8a90; font-size:11px;");
    bottom->addWidget(how, 1);
    auto *filters = filterPanel();
    mainLayout()->addWidget(filters);
    filters->show();
    mainLayout()->addLayout(bottom);

    connect(m_addTrack, &QPushButton::clicked, this, [this] {
        if (!m_has) return;
        pxanim::Track t;
        quint64 layer = m_currentLayer;
        if (m_engine->indexOfId(layer) < 0) { // none selected: the first layer that is not a viewport
            layer = 0;
            Engine::Lock lk(&m_engine->mutex());
            for (int i = 0; i < m_engine->layerCount() && !layer; ++i)
                if (!m_engine->layer(i)->isViewport) layer = m_engine->layer(i)->id;
        }
        t.holder = layer;
        t.path = ss(QStringLiteral("opacity"));
        double v = 1;
        m_engine->animParamValue(t.holder, qs(t.path), &v);
        t.keys = {initialKey(v, 3)};
        m_edit.tracks.push_back(t);
        commit(QStringLiteral("Add Track"));
        rebuildRows();
        applyView();
    });
    auto refreshTargets = [this] {
        if (QApplication::mouseButtons() & Qt::LeftButton) return;
        forgetParams(); // a layer's numbers (another source, another effect)
        if (isVisible()) rebuildTargets();
        else m_targetsStale = true; // when it is next seen
    };
    connect(m_engine, &Engine::layersChanged, this, refreshTargets);
    connect(m_engine, &Engine::interactionsChanged, this, refreshTargets);
}

// What its rows show of the rest of the project: the names and the numbers of the layers it moves, the interactions. All its
// rows made again cost a lot in a long timeline: only when one of these has changed
QByteArray TimelineEditor::targetsKey() const
{
    QByteArray key;
    QSet<quint64> seen;
    Engine::Lock lk(&m_engine->mutex());
    for (const auto &track : m_edit.tracks) {
        if (seen.contains(track.holder)) continue;
        seen.insert(track.holder);
        key += QByteArray::number(track.holder) + ':';
        if (const Layer *l = m_engine->layer(m_engine->indexOfId(track.holder))) {
            key += l->name.toUtf8() + ':' + QByteArray::number(int(l->type)) + ':' + l->sourcePath.toUtf8() + ':';
            // Its FX, each one: one removed and another added keeps their number, not their numbers
            for (const auto &fx : l->effects) key += QByteArray::number(quintptr(fx.get())) + '/' + fx->name().toUtf8() + ';';
        }
        key += '\n';
    }
    for (const Interaction &it : m_engine->interactions()) key += QByteArray::number(it.id) + QByteArray::fromStdString(it.name) + '\n';
    return key;
}

void TimelineEditor::rebuildTargets()
{
    m_targetsStale = false;
    const QByteArray key = targetsKey();
    if (key == m_targetsKey) return;
    m_targetsKey = key;
    rebuildRows();
    applyView();
}

void TimelineEditor::showEvent(QShowEvent *e)
{
    AnimEditor::showEvent(e);
    if (m_targetsStale) rebuildTargets();
}

void TimelineEditor::setTimeline(quint64 id)
{
    if (id != m_id) forgetView(); // another timeline: seen whole
    m_id = id;
    reload();
}

bool TimelineEditor::fetch(Animation *a) const
{
    const int i = m_engine->indexOfAnimation(m_id);
    if (i < 0) return false;
    *a = m_engine->animation(i);
    return true;
}

void TimelineEditor::store(const Animation &before, const Animation &after, const QString &text, const QString &mergeKey)
{
    Animation a = after;
    a.name = before.name; // its name is the list's (renamed meanwhile)
    if (m_undo) m_undo->push(new cmd::SetAnimation(m_engine, m_id, before, a, text, mergeKey));
    else m_engine->setAnimation(m_engine->indexOfAnimation(m_id), a);
}

void TimelineEditor::control(pxtime::Action action, double time) { m_engine->controlAnimation(m_id, action, time); }

TrackRow *TimelineEditor::makeRow(int index) { return new TimelineTrackRow(this, index); }

// ---------------------------------------------------------------------------
// TimelineWindow

TimelineWindow::TimelineWindow(Engine *engine, QUndoStack *undo, QWidget *parent)
    : QWidget(parent, Qt::Tool | Qt::WindowStaysOnTopHint), m_engine(engine), m_undo(undo)
{
    setWindowTitle(QStringLiteral("Timelines"));
    resize(1120, 560);
    auto *h = new QHBoxLayout(this);

    // The list
    m_listPanel = new QWidget;
    auto *left = new QVBoxLayout(m_listPanel);
    left->setContentsMargins(0, 0, 0, 0);
    auto *lb = new QHBoxLayout; // as the snapshots' and the presets'
    lb->setSpacing(4);
    lb->addStretch();
    m_overview = new QPushButton(QStringLiteral("Fold all"));
    m_overview->setObjectName(QStringLiteral("timelinesOverview"));
    m_overview->setCheckable(true);
    m_overview->setToolTip(QStringLiteral("Fold all the timelines: each one's run on a line, with its time and its transport. "
                                          "Double-click one to edit it"));
    m_group = new QPushButton(QStringLiteral("▤"));
    symbolButton(m_group);
    m_group->setObjectName(QStringLiteral("timelineGroup"));
    m_group->setToolTip(QStringLiteral("A new group of timelines: drag timelines (and groups) into it"));
    m_add = new QPushButton(QStringLiteral("+"));
    m_add->setObjectName(QStringLiteral("timelineNew"));
    m_add->setToolTip(QStringLiteral("New timeline"));
    symbolButton(m_add);
    m_del = new QPushButton(QStringLiteral("−"));
    m_del->setObjectName(QStringLiteral("timelineDelete"));
    m_del->setToolTip(QStringLiteral("Delete the timeline (the steps that drive it then do nothing)"));
    symbolButton(m_del);
    m_dup = new QPushButton(QStringLiteral("⧉"));
    m_dup->setObjectName(QStringLiteral("timelineDuplicate"));
    m_dup->setToolTip(QStringLiteral("Duplicate timeline"));
    symbolButton(m_dup);
    m_go = new QPushButton(QStringLiteral("PLAY ▶"));
    m_go->setObjectName(QStringLiteral("timelinePlay"));
    m_go->setStyleSheet("QPushButton { font-weight:bold; background:#2f6b3a; color:white; padding:3px 8px; }");
    m_go->setToolTip(QStringLiteral("Play the selected timeline"));
    for (QPushButton *b : {m_overview, m_group, m_add, m_del, m_dup, m_go}) lb->addWidget(b);
    left->addLayout(lb);
    m_list = new TimelineList;
    m_list->setObjectName(QStringLiteral("timelineList"));
    m_list->setColumnCount(3);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setHeaderLabels({QStringLiteral("#"), QStringLiteral("Name"), QStringLiteral("Length")});
    m_list->setRootIsDecorated(true);
    m_list->setIndentation(12);
    m_list->setUniformRowHeights(true);
    m_list->setAlternatingRowColors(true);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers); // a double-click renames
    m_list->setExpandsOnDoubleClick(false);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->header()->setStretchLastSection(false);
    m_list->setColumnWidth(0, 54); // room for the groups' indentation
    m_list->setColumnWidth(2, 58);
    new FittedTableHeader(m_list, m_list->header(), 1);
    m_list->setItemDelegate(new TimelineRowDelegate(m_list));
    connect(m_list, &QTreeWidget::itemPressed, this, [this](QTreeWidgetItem *it, int column) {
        const quint64 id = it->data(0, TimelineList::TimelineRole).toULongLong();
        if (column != 0 || !id) return;
        const QRect r = m_list->visualItemRect(it);
        const int x = m_list->viewport()->mapFromGlobal(QCursor::pos()).x();
        if (x >= r.left() && x < r.left() + kPlayZone && m_engine->indexOfAnimation(id) >= 0)
            m_engine->controlAnimation(id, pxtime::Action::Play); // the small play
    });
    m_list->setToolTip(QStringLiteral("Drag a timeline onto a step of a sequence (Play by default: the step can also pause, stop, rewind, "
                                      "seek or change its loop), or into a group\n"
                                      "Double-click or Return: rename · ⌘Return: play · Delete: delete · ⌘D: duplicate · ⌘G: new group"));
    left->addWidget(new pxs::sequenceview::LibraryFilter(m_list, QStringLiteral("timelineFilter"), [this] { refreshList(); }));
    left->addWidget(m_list, 1);
    new pxs::sequenceview::ListKeys(m_list, {[this] {
                              if (QTreeWidgetItem *it = m_list->currentItem())
                                  m_list->editItem(it, it->data(0, TimelineList::GroupRole).toULongLong() ? 0 : 1);
                          },
                          [this] { m_go->click(); }, [this] { m_del->click(); }, [this] { m_dup->click(); },
                          [this] { m_group->click(); }});
    m_groups = std::make_unique<pxs::sequenceview::LibraryGroups>(m_list, QStringLiteral("Timelines"), pxs::sequenceview::LibraryGroups::Access{
        [this] { return m_engine->timelineTree(); },
        [this](const pxs::sequenceview::LibraryGroups::Tree &before, const pxs::sequenceview::LibraryGroups::Tree &after, const QString &text) {
            auto set = [e = m_engine](const pxs::sequenceview::LibraryGroups::Tree &tree) { e->setTimelineTree(tree); };
            if (m_undo) {
                m_undo->push(new cmd::SetLibraryTree(set, before, after, text));
            } else {
                set(after);
            }
            emit edited();
        },
        [this](const pxs::sequenceview::LibraryGroups::Tree &tree) { // a group folded: the list and the editor stay
            m_renaming = true;
            m_engine->setTimelineTree(tree);
            m_renaming = false;
            emit edited();
        },
        [this] { return m_filling; },
        [this] { return m_engine->newSnapshotGroupId(); }});
    connect(m_group, &QPushButton::clicked, this, [this] { m_groups->newGroup(); });
    connect(m_go, &QPushButton::clicked, this, [this] {
        if (m_engine->indexOfAnimation(m_current) >= 0) m_engine->controlAnimation(m_current, pxtime::Action::Play);
    });
    connect(m_list, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *row = m_list->itemAt(pos);
        if (row) m_list->setCurrentItem(row);
        QMenu menu;
        menu.addAction(QStringLiteral("New Timeline"), m_add, &QPushButton::click);
        menu.addAction(QStringLiteral("New Group"), this, [this] { m_groups->newGroup(); });
        // Its transport as actions of a preset: recalling the preset plays it, stops it…
        if (const quint64 timeline = row ? row->data(0, TimelineList::TimelineRole).toULongLong() : 0) {
            if (PresetEditor *presets = PresetEditor::instance()) {
                QMenu *sub = menu.addMenu(QStringLiteral("Add to Preset"));
                const bool selected = presets->selected() != 0;
                for (const auto &[key, label] : std::vector<std::pair<QString, QString>>{
                         {"play", "Play"}, {"pause", "Pause"}, {"stop", "Stop"}, {"rewind", "Rewind"}}) {
                    const QString path = QStringLiteral("timeline/%1/%2").arg(timeline).arg(key);
                    QAction *a = sub->addAction(label + (selected ? QStringLiteral(" (selected preset)") : QStringLiteral(" (new preset)")), this,
                                                [presets, path, selected] {
                                                    if (selected) presets->addToSelected(0, {path});
                                                    else presets->addToNew(0, {path});
                                                });
                    a->setCheckable(selected);
                    a->setChecked(selected && presets->inSelected(0, {path}));
                }
            }
        }
        m_groups->fillMenu(menu, row);
        menu.exec(m_list->viewport()->mapToGlobal(pos));
    });
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *it) {
        m_list->editItem(it, it->data(0, TimelineList::GroupRole).toULongLong() ? 0 : 1);
    });
    h->addWidget(m_listPanel, 1);

    // The one selected
    m_editor = new TimelineEditor(engine, undo);
    m_activity = new TimelineActivity(engine);
    m_activity->setCompact(true);
    m_workspace = new QStackedWidget;
    m_workspace->setObjectName(QStringLiteral("timelineWorkspace"));
    m_workspace->addWidget(m_editor);
    m_workspace->addWidget(m_activity);

    m_activity->setSummary(true);
    m_foldedPage = new QWidget;
    auto *foldedLayout = new QVBoxLayout(m_foldedPage);
    auto *expand = new QPushButton(QStringLiteral("Expand timeline"));
    expand->setObjectName(QStringLiteral("timelineExpand"));
    foldedLayout->addWidget(expand, 0, Qt::AlignLeft);
    m_foldedActivity = new TimelineActivity(engine);
    m_foldedActivity->setCompact(true);
    m_foldedActivity->setSummary(true);
    foldedLayout->addWidget(m_foldedActivity, 1);
    m_workspace->addWidget(m_foldedPage);
    auto *fold = new QPushButton(QStringLiteral("Fold timeline"));
    fold->setObjectName(QStringLiteral("timelineFold"));
    if (auto *editorLayout = dynamic_cast<QVBoxLayout *>(m_editor->QWidget::layout()))
        editorLayout->insertWidget(0, fold, 0, Qt::AlignLeft);
    connect(fold, &QPushButton::clicked, this, [this] {
        if (!m_current) return;
        m_foldedActivity->setOnlyTimeline(m_current);
        m_workspace->setCurrentWidget(m_foldedPage);
    });
    connect(expand, &QPushButton::clicked, this, [this] { m_workspace->setCurrentWidget(m_editor); });
    connect(m_foldedActivity, &TimelineActivity::editRequested, this, [this](quint64) { m_workspace->setCurrentWidget(m_editor); });
    h->addWidget(m_workspace, 4);
    connect(m_overview, &QPushButton::toggled, this, [this](bool all) { m_workspace->setCurrentWidget(all ? static_cast<QWidget *>(m_activity) : m_editor); });
    connect(m_activity, &TimelineActivity::editRequested, this, [this](quint64 id) {
        selectTimeline(id);
        m_overview->setChecked(false);
    });
    connect(m_editor, &AnimEditor::edited, this, &TimelineWindow::edited);

    connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *it) {
        if (m_filling) return;
        m_current = it ? it->data(0, TimelineList::TimelineRole).toULongLong() : 0;
        showCurrent();
    });
    connect(m_list, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *it, int column) {
        if (m_filling || column != 1) return;
        const int i = m_engine->indexOfAnimation(it->data(0, TimelineList::TimelineRole).toULongLong());
        if (i < 0) return;
        const Animation before = m_engine->animation(i);
        if (before.name == it->text(1)) return;
        Animation a = before;
        a.name = ss(it->text(1));
        m_renaming = true;
        if (m_undo) m_undo->push(new cmd::SetAnimation(m_engine, a.id, before, a, QStringLiteral("Rename Timeline")));
        else m_engine->setAnimation(i, a);
        m_renaming = false;
        emit edited();
    });
    auto add = [this](const Animation &a, int at, const QString &text) {
        auto *c = new cmd::AddAnimation(m_engine, a, at, text);
        if (m_undo) m_undo->push(c);
        else c->redo();
        m_current = c->animationId();
        if (!m_undo) delete c;
        refreshList();
        showCurrent();
        emit edited();
    };
    connect(m_add, &QPushButton::clicked, this, [this, add] {
        Animation a;
        a.name = ss(QStringLiteral("Timeline %1").arg(m_engine->animationCount() + 1));
        add(a, m_engine->animationCount(), QStringLiteral("New Timeline"));
    });
    connect(m_dup, &QPushButton::clicked, this, [this, add] {
        const int i = m_engine->indexOfAnimation(m_current);
        if (i < 0) return;
        Animation a = m_engine->animation(i);
        a.id = 0;
        QStringList taken;
        for (int k = 0; k < m_engine->animationCount(); ++k) taken << qs(m_engine->animation(k).name);
        a.name = ss(numberedName(qs(a.name), taken));
        add(a, i + 1, QStringLiteral("Duplicate Timeline"));
    });
    connect(m_del, &QPushButton::clicked, this, [this] {
        const QTreeWidgetItem *row = m_list->currentItem();
        if (const quint64 group = row ? row->data(0, TimelineList::GroupRole).toULongLong() : 0) {
            m_groups->removeGroup(group);
            return;
        }
        const int i = m_engine->indexOfAnimation(m_current);
        if (i < 0) return;
        if (m_undo) {
            m_undo->push(new cmd::RemoveAnimation(m_engine, i));
        } else {
            m_engine->removeAnimation(i);
        }
        emit edited();
    });
    connect(m_engine, &Engine::animationsChanged, this, [this] {
        if (m_renaming || m_editor->isCommitting()) return; // its own edit: the rows (a key dragged) stay
        refreshList();
        showCurrent();
    });
    auto *timer = new QTimer(this);
    timer->setInterval(100);
    connect(timer, &QTimer::timeout, this, &TimelineWindow::pollList);
    timer->start();
    refreshList();
    showCurrent();
}

void TimelineWindow::refreshList()
{
    QTreeWidgetItem *was = m_list->currentItem();
    const quint64 keptGroup = was ? was->data(0, TimelineList::GroupRole).toULongLong() : 0;
    m_filling = true;
    m_list->clear();
    if (!keptGroup && m_engine->indexOfAnimation(m_current) < 0) m_current = m_engine->animationCount() > 0 ? m_engine->animation(0).id : 0;
    QTreeWidgetItem *current = nullptr;
    int number = 0;
    std::function<void(const std::vector<Engine::SnapshotNode> &, QTreeWidgetItem *)> add =
        [&](const std::vector<Engine::SnapshotNode> &nodes, QTreeWidgetItem *parent) {
            for (const Engine::SnapshotNode &node : nodes) {
                QTreeWidgetItem *it = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_list);
                if (!node.snapshot) {
                    pxs::sequenceview::LibraryGroups::styleGroup(it, node, TimelineList::GroupRole, QStringLiteral("timelines"));
                    add(node.children, it);
                    it->setExpanded(node.open);
                    if (node.group == keptGroup) current = it;
                    continue;
                }
                const Animation a = m_engine->animation(m_engine->indexOfAnimation(node.snapshot));
                it->setText(0, QString::number(++number));
                it->setText(1, qs(a.name));
                it->setText(2, QStringLiteral("%1 s").arg(a.duration, 0, 'f', 1));
                it->setData(0, TimelineList::TimelineRole, QVariant::fromValue<quint64>(a.id));
                it->setTextAlignment(0, Qt::AlignRight | Qt::AlignVCenter);
                it->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
                it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable | Qt::ItemIsDragEnabled);
                if (a.id == m_current && !keptGroup) current = it;
            }
        };
    add(m_engine->timelineTree(), nullptr);
    if (current) m_list->setCurrentItem(current);
    m_list->applyFilter();
    m_filling = false;
}

void TimelineWindow::showCurrent()
{
    const bool has = m_engine->indexOfAnimation(m_current) >= 0;
    const QTreeWidgetItem *row = m_list->currentItem();
    m_dup->setEnabled(has);
    m_go->setEnabled(has);
    m_del->setEnabled(has || (row && row->data(0, TimelineList::GroupRole).toULongLong()));
    m_editor->setTimeline(has ? m_current : 0);
    if (m_foldedActivity) m_foldedActivity->setOnlyTimeline(has ? m_current : 0);
}

void TimelineWindow::pollList()
{
    if (!isVisible()) return;
    std::vector<Engine::AnimationPlayback> playback;
    if (!m_engine->sampleAnimations(&playback)) return;
    for (QTreeWidgetItemIterator row(m_list); *row; ++row) {
        QTreeWidgetItem *it = *row;
        const quint64 id = it->data(0, TimelineList::TimelineRole).toULongLong();
        if (!id) continue;
        const auto found = std::find_if(playback.begin(), playback.end(), [id](const auto &a) { return a.id == id; });
        if (found == playback.end()) continue;
        const QBrush b = found->state == pxtime::State::Playing ? QBrush(kPlaying) : QBrush();
        if (it->foreground(1) != b) {
            const QSignalBlocker blocker(m_list); // not a rename
            it->setForeground(1, b);
        }
    }
}


bool TimelineEditor::samplePlayback(Engine::AnimationPlayback *a) const { return m_engine->sampleAnimation(m_id, 0, {}, a); }


void TimelineWindow::selectTimeline(quint64 id) {
    if (m_engine->indexOfAnimation(id) < 0) return;
    m_current = id;
    for (QTreeWidgetItemIterator it(m_list); *it; ++it)
        if ((*it)->data(0, TimelineList::TimelineRole).toULongLong() == id) m_list->setCurrentItem(*it);
    showCurrent();
}

QWidget *TimelineWindow::workspace() const { return m_workspace; }
