#include "ParamAnimPanel.h"
#include "AnimationDrivers.h"
#include "Commands.h"
#include "InteractionPanel.h"
#include "PresetEditor.h"
#include "TimelinePanel.h"
#include "Widgets.h"

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QUndoStack>
#include <QVBoxLayout>
#include <optional>

static const QColor kPlaying(76, 217, 100);

// The number's own name, without its category ("Rotation (°)")
static QString shortLabel(const QString &label)
{
    const int cut = label.lastIndexOf(QStringLiteral(" › "));
    return cut < 0 ? label : label.mid(cut + 3);
}

static const Animation *findAnim(const std::vector<Animation> &list, const QString &param)
{
    for (const Animation &a : list)
        if (!a.tracks.empty() && a.tracks.front().path == param) return &a;
    return nullptr;
}

// ---------------------------------------------------------------------------
// ParamAnimEditor

ParamAnimEditor::ParamAnimEditor(Engine *engine, QUndoStack *undo, quint64 layer, const QString &param, Layout layout,
                                 QWidget *parent)
    : ParamAnimEditor(std::make_unique<LayerAnimHost>(engine, param), engine, undo, layer, param, layout, parent)
{
}

ParamAnimEditor::ParamAnimEditor(std::unique_ptr<LayerAnimHost> host, Engine *engine, QUndoStack *undo, quint64 layer, const QString &param,
                                 Layout layout, QWidget *parent)
    : AnimEditor(engine, undo, layout, false, parent, host.get()), m_animHost(std::move(host)), m_layer(layer), m_param(param)
{
    connect(engine, &Engine::layerAnimsChanged, this, [this](quint64 l) {
        if (l == m_layer && !m_committing) reload();
    });
    reload();
}

bool ParamAnimEditor::fetch(Animation *a) const { return m_engine->layerAnim(m_layer, m_param, a); }

void ParamAnimEditor::store(const Animation &before, const Animation &after, const QString &text, const QString &mergeKey)
{
    if (m_engine->isLocked(m_engine->indexOfId(m_layer))) { // locked meanwhile: the edit is not made
        QTimer::singleShot(0, this, [this] {
            forgetView();
            reload();
        });
        return;
    }
    if (m_undo) m_undo->push(new cmd::SetLayerAnim(m_engine, m_layer, m_param, before, after, text, mergeKey));
    else m_engine->setLayerAnim(m_layer, m_param, &after);
}

void ParamAnimEditor::bindDriverWidget(QWidget *widget, int axis, const QString &suffix)
{
    const QString path = animationDriverPrefix(m_param, axis) + suffix;
    if (widget->property("driverPath").toString() == path) return;
    if (auto *old = widget->findChild<QObject *>("driverMenu", Qt::FindDirectChildrenOnly)) delete old;
    widget->setProperty("driverPath", path);
    auto *menu = new AnimateMenu(
        m_engine, m_undo, m_layer,
        [this, anchor = QPointer<QWidget>(widget)](const QString &target) {
            if (anchor) paramanim::openWindow(m_engine, m_undo, m_layer, target, anchor);
        },
        widget);
    menu->setObjectName("driverMenu");
    menu->attach(widget, {path});
}

void ParamAnimEditor::syncDrivenValues()
{
    if (m_committing) return;
    Animation live;
    if (!fetch(&live) || live.tracks.size() != m_edit.tracks.size()) return;
    m_edit.tracks = live.tracks;
    m_edit.duration = live.duration;
    m_edit.speed = live.speed;
    for (auto *child : findChildren<QWidget *>()) {
        auto *widget = dynamic_cast<NumberBox *>(child);
        if (!widget) continue;
        const auto path = widget->property("driverPath").toString();
        if (path.isEmpty() || widget->hasFocus() || widget->isAncestorOf(QApplication::focusWidget())) continue;
        double value = 0;
        if (m_engine->animParamValue(m_layer, path, &value)) {
            const QSignalBlocker block(widget);
            widget->setValue(value);
        }
    }
}

void ParamAnimEditor::loaded()
{
    // A locked layer: its animations are shown, not edited (they play on)
    setEditorEnabled(m_has && !m_engine->isLocked(m_engine->indexOfId(m_layer)));
    if (m_has) {
        bindDriverWidget(m_duration, -1, "duration");
        bindDriverWidget(m_speed, -1, "speed");
    }
}

void ParamAnimEditor::control(pxtime::Action action, double time) { m_engine->controlLayerAnim(m_layer, m_param, action, time); }

// ---------------------------------------------------------------------------
// Making, switching, removing

namespace {
// A layer's animation in a window of its own, in front, bigger than in the Anim tab
class ParamAnimWindow : public QWidget
{
public:
    ParamAnimWindow(Engine *e, QUndoStack *undo, quint64 layer, const QString &param, QWidget *parent)
        : QWidget(parent, Qt::Tool | Qt::WindowStaysOnTopHint), m_e(e), m_layer(layer), m_param(param)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        resize(980, 400);
        auto *v = new QVBoxLayout(this);
        auto *head = new QHBoxLayout;
        m_on = new FlagBox(QStringLiteral("On"));
        m_on->setToolTip(QStringLiteral("On: it plays and drives its number; off: the number stays where it is"));
        m_title = new QLabel;
        theme::setRole(m_title, "strong");
        head->addWidget(m_on);
        head->addWidget(m_title, 1);
        v->addLayout(head);
        m_editor = new ParamAnimEditor(e, undo, layer, param, AnimEditor::Layout::Side, this);
        v->addWidget(m_editor, 1);
        std::array<double, 3> rgb;
        const bool color = e->animColorValue(layer, param, &rgb);
        auto *how = new QLabel(color ? QStringLiteral("Color lane: click to add · drag to move in time · double-click to edit color · right-click for transitions") :
                               QStringLiteral("Lane: click: a key · drag a key: move it (Shift: one axis) · drag elsewhere: draw · "
                                              "double-click a key: delete · right-click: curve (Bézier…), value · "
                                              "⌘/Ctrl+wheel: zoom time · Alt+wheel: zoom values"));
        theme::setRole(how, "hint");
        v->addWidget(how);
        if (undo) { // undo / redo from this window too: the main window's, which refresh the whole UI afterwards
            QAction *u = nullptr, *r = nullptr;
            for (QWidget *w : QApplication::topLevelWidgets()) {
                if (!u) u = w->findChild<QAction *>(QStringLiteral("editUndo"));
                if (!r) r = w->findChild<QAction *>(QStringLiteral("editRedo"));
            }
            if (!u || !r) { // no main window: the stack's own
                u = undo->createUndoAction(this);
                u->setShortcut(QKeySequence::Undo);
                r = undo->createRedoAction(this);
                r->setShortcut(QKeySequence::Redo);
            }
            addActions({u, r});
        }
        connect(m_on, &QCheckBox::toggled, this, [this, undo](bool on) {
            if (!m_filling) paramanim::setOn(m_e, undo, m_layer, m_param, on);
        });
        auto check = [this] { // gone (the layer, or its animation): closed
            if (!m_e->layerAnim(m_layer, m_param, nullptr)) close();
            else fill();
        };
        connect(e, &Engine::layerAnimsChanged, this, [check, this](quint64 l) {
            if (l == m_layer) check();
        });
        connect(e, &Engine::layersChanged, this, [check, this] {
            check();
            if (m_editor && !m_editor->isCommitting()) m_editor->reload(); // locked or unlocked meanwhile
        });
        fill();
    }

private:
    void fill()
    {
        Animation a;
        if (!m_e->layerAnim(m_layer, m_param, &a)) return;
        QString layerName;
        {
            Engine::Lock lk(&m_e->mutex());
            if (const Layer *l = m_e->layer(m_e->indexOfId(m_layer))) layerName = l->name;
        }
        const QString label = paramanim::label(m_e, m_layer, m_param);
        setWindowTitle(QStringLiteral("%1 — %2").arg(layerName, label));
        m_title->setText(QStringLiteral("%1 › %2").arg(layerName.toHtmlEscaped(), label.toHtmlEscaped()));
        m_filling = true;
        m_on->setChecked(a.tracks.front().enabled);
        m_filling = false;
        m_on->setEnabled(!m_e->isLocked(m_e->indexOfId(m_layer))); // a locked layer: shown, not edited
    }
    Engine *m_e;
    quint64 m_layer;
    QString m_param;
    FlagBox *m_on;
    QLabel *m_title;
    ParamAnimEditor *m_editor;
    bool m_filling = false;
};

QHash<QString, QPointer<ParamAnimWindow>> &windows()
{
    static QHash<QString, QPointer<ParamAnimWindow>> w;
    return w;
}
} // namespace

namespace paramanim {

QString label(Engine *e, quint64 layer, const QString &param)
{
    for (const auto &p : e->animatableColors(layer))
        if (p.path == param) return qs(p.label);
    for (const auto &p : e->animatablePoints(layer))
        if (p.path == param) return qs(p.label);
    for (const Engine::AnimParam &p : e->animatableParams(layer))
        if (p.path == param) return qs(p.label);
    return param;
}

// One animation replaced, added or removed (absent), as an undo step; nothing on a locked layer
static void setAnim(Engine *e, QUndoStack *undo, quint64 layer, const QString &param, std::optional<Animation> before,
                    std::optional<Animation> after, const QString &text)
{
    if (e->isLocked(e->indexOfId(layer))) return;
    if (undo) undo->push(new cmd::SetLayerAnim(e, layer, param, std::move(before), std::move(after), text));
    else e->setLayerAnim(layer, param, after ? &*after : nullptr);
}

void animate(Engine *e, QUndoStack *undo, quint64 layer, const QString &param, int wave)
{
    if (e->layerAnim(layer, param, nullptr)) return; // one animation per target
    if (e->isLocked(e->indexOfId(layer))) return;
    Animation created = e->makeLayerAnim(layer, param, wave);
    const QString text = QStringLiteral("Animate %1").arg(shortLabel(label(e, layer, param)));
    const auto before = e->layerAnims(layer);
    auto after = before;
    // One local driver per RGB channel: choosing a color replaces its separate R/G/B animations,
    // and explicitly animating one RGB channel replaces the grouped color. Alpha remains independent.
    const auto &target = created.tracks.front();
    bool splitPoint = false;
    if (!target.isPoint()) for (auto &animation : after) {
        if (animation.tracks.empty() || !animation.tracks.front().isPoint()) continue;
        for (auto &axis : animation.tracks.front().axes) if (axis.path == target.path && axis.enabled) {
            axis.enabled = false;
            splitPoint = true;
        }
    }
    after.erase(std::remove_if(after.begin(), after.end(), [&](const Animation &a) {
        if (a.tracks.empty()) return false;
        const auto &t = a.tracks.front();
        const auto driven = target.drivenPaths();
        return std::any_of(driven.begin(), driven.end(), [&](const auto &p) { return t.drives(p); });
    }), after.end());
    if (!splitPoint && after.size() == before.size()) {
        setAnim(e, undo, layer, param, std::nullopt, created, text);
        return;
    }
    created.state = pxtime::State::Playing;
    after.push_back(created);
    class ReplaceDrivers final : public QUndoCommand {
    public:
        ReplaceDrivers(Engine *engine, quint64 id, std::vector<Animation> before, std::vector<Animation> after,
                       const QString &text)
            : QUndoCommand(text), e(engine), layer(id), previous(std::move(before)), next(std::move(after)) {}
        void undo() override { e->restoreLayerAnims(layer, previous); }
        void redo() override { e->restoreLayerAnims(layer, next); }
    private:
        Engine *e;
        quint64 layer;
        std::vector<Animation> previous, next;
    };
    if (undo) undo->push(new ReplaceDrivers(e, layer, before, after, text));
    else e->restoreLayerAnims(layer, after);
}

void setOn(Engine *e, QUndoStack *undo, quint64 layer, const QString &param, bool on)
{
    Animation a;
    if (!e->layerAnim(layer, param, &a) || a.tracks.front().enabled == on) return;
    const Animation before = a;
    a.tracks.front().enabled = on;
    setAnim(e, undo, layer, param, before, a, on ? QStringLiteral("Animation On") : QStringLiteral("Animation Off"));
}

void remove(Engine *e, QUndoStack *undo, quint64 layer, const QString &param)
{
    Animation a;
    if (!e->layerAnim(layer, param, &a)) return;
    setAnim(e, undo, layer, param, a, std::nullopt, QStringLiteral("Remove Animation"));
}

void openWindow(Engine *e, QUndoStack *undo, quint64 layer, const QString &param, QWidget *anchor)
{
    const QString key = QStringLiteral("%1/%2").arg(layer).arg(param);
    QPointer<ParamAnimWindow> &w = windows()[key];
    QWidget *top = anchor ? anchor->window() : QApplication::activeWindow();
    if (!w) w = new ParamAnimWindow(e, undo, layer, param, top);
    w->show();
    w->raise();
    w->activateWindow();
}

void fillMenu(QMenu *menu, Engine *e, QUndoStack *undo, quint64 layer, const QString &param, QWidget *widget,
              const std::function<void(const QString &)> &edit)
{
    const QPointer<QWidget> anchor = widget; // the menu may outlive it (the inspector rebuilt meanwhile)
    Animation a;
    if (e->layerAnim(layer, param, &a)) {
        menu->addAction(QStringLiteral("Edit Animation"), menu, [edit, param] {
            if (edit) edit(param);
        });
        menu->addAction(QStringLiteral("Open Animation in a Window"), menu,
                        [e, undo, layer, param, anchor] { openWindow(e, undo, layer, param, anchor.data()); });
        QAction *on = menu->addAction(QStringLiteral("Animation On"), menu,
                                      [e, undo, layer, param](bool checked) { setOn(e, undo, layer, param, checked); });
        on->setCheckable(true);
        on->setChecked(a.tracks.front().enabled);
        menu->addAction(QStringLiteral("Remove Animation"), menu, [e, undo, layer, param] { remove(e, undo, layer, param); });
        return;
    }
    auto make = [=](int wave) {
        return [=] {
            animate(e, undo, layer, param, wave);
            if (edit) edit(param);
        };
    };
    const auto colors = e->animatableColors(layer);
    if (std::any_of(colors.begin(), colors.end(), [&](const auto &p) { return p.path == param; })) {
        // A color is a vector of keys, never a scalar oscillator.
        menu->addAction(QStringLiteral("Animate Color (RGB)"), menu, make(-1));
        return;
    }
    QMenu *sub = menu;
    for (int w = 0; w < pxtime::kWaveCount; ++w) sub->addAction(animWaveName(pxtime::Wave(w)), menu, make(w));
    sub->addSeparator();
    sub->addAction(QStringLiteral("Keys (draw the curve)"), menu, make(-1));
}

} // namespace paramanim

// ---------------------------------------------------------------------------
// AnimateMenu

AnimateMenu::AnimateMenu(Engine *e, QUndoStack *undo, quint64 layer, std::function<void(const QString &)> edit, QObject *parent)
    : QObject(parent), m_e(e), m_undo(undo), m_layer(layer), m_edit(std::move(edit))
{
    m_colors = e->animatableColors(layer);
    m_points = e->animatablePoints(layer);
    for (const Engine::AnimParam &p : e->animatableParams(layer)) m_animatable << qs(p.path);
    for (const Animation &a : e->layerAnims(layer))
        if (!a.tracks.empty()) m_animated << qs(a.tracks.front().path);
    for (const Animation &a : e->captureAnimationTargets(layer).timelines)
        for (const pxanim::Track &t : a.tracks) {
            if (t.holder == layer) m_timelined << qs(t.path);
        }
}

void AnimateMenu::attach(QWidget *w, const QStringList &paths)
{
    if (!w) return;
    // Any stored value can go in a preset; the numbers declared animatable on this layer (Parameter.h) can be animated
    if (PresetEditor *pe = PresetEditor::instance()) pe->track(w, m_layer, paths);
    QStringList offered;
    for (const QString &p : paths)
        if (m_animatable.contains(p)) offered << p;
    QString colorPath;
    for (const auto &color : m_colors) {
        if (paths.contains(color.path) || (paths.contains(color.path + "/r") && paths.contains(color.path + "/g") &&
                                          paths.contains(color.path + "/b"))) {
            colorPath = qs(color.path);
            break;
        }
    }
    if (colorPath.isEmpty()) for (const auto &point : m_points)
        if (paths.contains(point.path) || (paths.contains(point.path + "/x") && paths.contains(point.path + "/y"))) {
            colorPath = qs(point.path);
            break;
        }
    w->setProperty("valuePaths", paths);
    w->setProperty("animPaths", offered);
    w->setProperty("animGroupPath", colorPath);
    const bool rgb = std::any_of(m_colors.begin(), m_colors.end(), [&](const auto &c) { return c.path == colorPath; });
    w->setProperty("animColorPath", rgb ? colorPath : QString());
    w->setProperty("animPointPath", rgb ? QString() : colorPath);
    w->installEventFilter(this);
    for (QWidget *c : w->findChildren<QWidget *>()) c->installEventFilter(this);
    auto *label = qobject_cast<QLabel *>(w);
    if (!label || (offered.isEmpty() && colorPath.isEmpty())) return;
    QString tip = label->toolTip();
    if (!colorPath.isEmpty()) offered.prepend(colorPath);
    // Its state by its name, one sign each: ∿ (violet) its own animation, ▸ (blue) a timeline drives it
    for (const QString &p : offered)
        if (m_animated.contains(p)) {
            label->setText(label->text() + QStringLiteral(" <span style='color:#a598cf'>∿</span>"));
            tip += QStringLiteral("\nAnimated (Anim tab)");
            break;
        }
    for (const QString &p : offered)
        if (m_timelined.contains(p)) {
            label->setText(label->text() + QStringLiteral(" <span style='color:#7ba2d8'>▸</span>"));
            tip += QStringLiteral("\nDriven by a timeline");
            break;
        }
    label->setToolTip(tip + QStringLiteral("\nRight-click: animate, presets"));
}

void AnimateMenu::attach(std::initializer_list<QWidget *> ws, const QStringList &paths)
{
    for (QWidget *w : ws) attach(w, paths);
}

bool AnimateMenu::eventFilter(QObject *o, QEvent *e)
{
    if (e->type() != QEvent::ContextMenu) return false;
    auto *w = qobject_cast<QWidget *>(o);
    while (w && !w->property("valuePaths").isValid()) w = w->parentWidget();
    if (!w || !w->isEnabled()) return false;
    const QStringList paths = w->property("animPaths").toStringList(), values = w->property("valuePaths").toStringList();
    const QString color = w->property("animGroupPath").toString();
    // Shown without waiting here (no event loop inside this event): the menu goes with the widget, should the
    // inspector be rebuilt meanwhile
    auto *menu = new QMenu(w);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    if (PresetEditor *pe = PresetEditor::instance()) pe->fillMenu(menu, m_layer, values);
    for (const auto &a : m_e->layerAnims(m_layer)) {
        if (a.tracks.empty()) continue;
        const auto &t = a.tracks.front();
        if (std::none_of(values.begin(), values.end(), [&](const auto &path) { return t.drives(ss(path)); })) continue;
        menu->addAction(
            QStringLiteral("Go to animation driver · %1%2")
                .arg(paramanim::label(m_e, m_layer, qs(t.path)), t.enabled ? QString() : QStringLiteral(" (off)")),
            menu, [engine = m_e, undo = m_undo, layer = m_layer, target = t.path, anchor = QPointer<QWidget>(w)] {
                if (anchor) paramanim::openWindow(engine, undo, layer, qs(target), anchor);
            });
    }
    auto *animate = (!paths.isEmpty() || !color.isEmpty()) ? menu->addMenu(QStringLiteral("Animate")) : nullptr;
    auto *local = animate ? animate->addMenu(QStringLiteral("Layer Animation")) : nullptr;
    if (!color.isEmpty()) {
        paramanim::fillMenu(local, m_e, m_undo, m_layer, color, w, m_edit);
        if (!paths.isEmpty()) {
            auto *channels = local->addMenu(QStringLiteral("Individual Channels"));
            for (const QString &path : paths) {
                auto *sub = channels->addMenu(shortLabel(paramanim::label(m_e, m_layer, path)));
                paramanim::fillMenu(sub, m_e, m_undo, m_layer, path, w, m_edit);
            }
        }
    } else if (paths.size() == 1) {
        paramanim::fillMenu(local, m_e, m_undo, m_layer, paths.front(), w, m_edit);
    } else { // a sub-menu for each number (X, Y; R, G, B…)
        for (const QString &p : paths) {
            QMenu *sub = local->addMenu(shortLabel(paramanim::label(m_e, m_layer, p)) +
                                       (m_animated.contains(p) ? QStringLiteral("  ∿") : QString()));
            paramanim::fillMenu(sub, m_e, m_undo, m_layer, p, w, m_edit);
        }
    }
    if (animate) {
        auto *timeline = animate->addMenu(QStringLiteral("Timeline"));
        TimelineWindow::fillValueMenu(timeline, m_e, m_undo, m_layer, color.isEmpty() ? paths : QStringList{color}, w);
        if (!color.isEmpty()) {
            auto *channels = timeline->addMenu(QStringLiteral("Individual Channels"));
            for (const auto &path : paths)
                TimelineWindow::fillValueMenu(channels->addMenu(shortLabel(paramanim::label(m_e, m_layer, path))),
                                               m_e, m_undo, m_layer, {path}, w);
        }
    }
    InteractionPanel::fillValueMenu(menu, m_e, m_layer, values); // its OSC address, Learn Interaction
    if (menu->isEmpty()) {
        delete menu;
        return false;
    }
    menu->popup(static_cast<QContextMenuEvent *>(e)->globalPos());
    return true;
}

// ---------------------------------------------------------------------------
// ParamAnimPanel::Card

class ParamAnimPanel::Card : public QFrame
{
public:
    Card(ParamAnimPanel *panel, const Animation &a)
        : m_panel(panel), m_param(qs(a.tracks.front().path)), m_pinned(panel->m_engine->layerAnimView(panel->m_layer, m_param).pinned)
    {
        Engine *e = panel->m_engine;
        QUndoStack *undo = panel->m_undo;
        const quint64 layer = panel->m_layer;
        setObjectName("animCard");
        auto *v = new QVBoxLayout(this);
        v->setContentsMargins(6, 4, 6, 6);
        v->setSpacing(4);
        auto *head = new QHBoxLayout;
        head->setSpacing(4);
        m_fold = new QToolButton;
        m_fold->setAutoRaise(true);
        m_fold->setToolTip(QStringLiteral("Fold / unfold"));
        m_on = new FlagBox;
        m_on->setToolTip(QStringLiteral("On: it plays and drives its number; off: the number stays where it is"));
        m_title = new QLabel(paramanim::label(e, layer, m_param));
        theme::setRole(m_title, "strong");
        m_title->setToolTip(m_param);
        m_title->setCursor(Qt::PointingHandCursor);
        m_title->installEventFilter(this);
        m_summary = new QLabel;
        theme::setRole(m_summary, "hint");
        auto *pin = new QToolButton;
        pin->setText(QStringLiteral("Pin"));
        pin->setCheckable(true);
        pin->setChecked(m_pinned);
        pin->setToolTip(QStringLiteral("Pinned: stays at the top of the tab, above the ones that scroll"));
        theme::setRole(pin, "toggle");
        auto *window = new QToolButton;
        window->setText(QStringLiteral("↗"));
        window->setToolTip(QStringLiteral("Open in a window (bigger, in front)"));
        auto *del = new QToolButton;
        del->setText(QStringLiteral("✕"));
        del->setToolTip(QStringLiteral("Remove the animation (the number stays where it is)"));
        head->addWidget(m_fold);
        head->addWidget(m_on);
        head->addWidget(m_title, 1);
        m_title->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_title, &QWidget::customContextMenuRequested, this, [this, layer](const QPoint &point) {
            if (auto *preset = PresetEditor::instance()) {
                QMenu menu(this);
                preset->fillMenu(&menu, layer, {m_param});
                menu.exec(m_title->mapToGlobal(point));
            }
        });
        head->addWidget(m_summary);
        head->addWidget(pin);
        head->addWidget(window);
        head->addWidget(del);
        v->addLayout(head);
        editor = new ParamAnimEditor(e, undo, layer, m_param, AnimEditor::Layout::Stacked, this);
        v->addWidget(editor);
        auto *filters = editor->filterPanel();
        v->addWidget(filters);
        filters->show();
        setFolded(e->layerAnimView(layer, m_param).folded, false);
        refresh(a);

        connect(m_fold, &QToolButton::clicked, this, [this] { setFolded(!m_folded, true); });
        connect(m_on, &QCheckBox::toggled, this, [this, e, undo, layer](bool on) {
            if (!m_filling) paramanim::setOn(e, undo, layer, m_param, on);
        });
        connect(pin, &QToolButton::toggled, this, [this, e, layer](bool on) {
            m_pinned = on;
            const QString param = m_param;
            const bool folded = m_folded;
            QTimer::singleShot(0, m_panel, [p = m_panel, e, layer, param, on, folded] { // the card moves: not from inside it
                e->setLayerAnimView(layer, param, on, folded);
                emit p->projectEdited();
            });
        });
        connect(window, &QToolButton::clicked, this, [this, e, undo, layer] { paramanim::openWindow(e, undo, layer, m_param, this); });
        connect(del, &QToolButton::clicked, this, [this, e, undo, layer] {
            const QString param = m_param;
            QTimer::singleShot(0, m_panel, [e, undo, layer, param] { paramanim::remove(e, undo, layer, param); });
        });
    }
    const QString &param() const { return m_param; }
    bool folded() const { return m_folded; }
    void setFolded(bool f, bool save)
    {
        m_folded = f;
        m_fold->setText(f ? QStringLiteral("▸") : QStringLiteral("▾"));
        editor->setVisible(!f);
        editor->filterPanel()->setVisible(!f);
        if (!save) return;
        m_panel->m_engine->setLayerAnimView(m_panel->m_layer, m_param, m_pinned, f);
        emit m_panel->projectEdited();
    }
    // The header from the animation: on, what drives it, whether it plays
    void refresh(const Animation &a)
    {
        const pxanim::Track &t = a.tracks.front();
        m_filling = true;
        m_on->setChecked(t.enabled);
        m_filling = false;
        const QString what = t.isPoint() ? QStringLiteral("XY · %1 s · independent axes").arg(a.duration, 0, 'g', 3)
                            : t.color ? QStringLiteral("Color Keys · %1 s").arg(a.duration, 0, 'g', 3)
                            : t.oscillating ? QStringLiteral("%1 · %2 s").arg(animWaveName(t.oscillator.wave)).arg(t.oscillator.period, 0, 'g', 3)
                                          : QStringLiteral("Keys · %1 s").arg(a.duration, 0, 'g', 3);
        const bool playing = a.state == pxtime::State::Playing && t.enabled;
        const bool currentStart = (!t.oscillating && !t.keys.empty() && t.keys.front().isCurrentValue) ||
            std::any_of(t.axes.begin(), t.axes.end(), [](const auto &axis) { return !axis.oscillating && !axis.keys.empty() && axis.keys.front().isCurrentValue; });
        const QString current = currentStart ?
            QStringLiteral(" <span style='background-color:#f6c453; color:#19191d; font-weight:bold'> ↗ CURRENT </span>") : QString();
        m_summary->setText(QStringLiteral("%1%2 <span style='color:%3'>●</span>").arg(what, current, playing ? kPlaying.name() : QStringLiteral("#55555c")));
        m_summary->setToolTip(playing ? QStringLiteral("Playing") : QStringLiteral("Not playing"));
    }
    ParamAnimEditor *editor;

protected:
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (o == m_title && e->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent *>(e)->button() == Qt::LeftButton) {
            setFolded(!m_folded, true);
            return true;
        }
        return QFrame::eventFilter(o, e);
    }

private:
    ParamAnimPanel *m_panel;
    QString m_param;
    bool m_pinned, m_folded = false, m_filling = false;
    QToolButton *m_fold;
    FlagBox *m_on;
    QLabel *m_title, *m_summary;
};

// ---------------------------------------------------------------------------
// ParamAnimPanel

ParamAnimPanel::ParamAnimPanel(Engine *engine, QUndoStack *undo, quint64 layer, QWidget *parent)
    : QWidget(parent), m_engine(engine), m_undo(undo), m_layer(layer)
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(6);
    auto *top = new QHBoxLayout;
    auto *add = new QPushButton(QStringLiteral("+ Animate"));
    add->setToolTip(QStringLiteral("Animate a color or number of this layer (also: right-click a parameter in the other tabs)"));
    auto *menu = new QMenu(add);
    add->setMenu(menu);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] {
        qDeleteAll(menu->findChildren<QMenu *>(QString(), Qt::FindDirectChildrenOnly)); // the sub-menus of the last time
        menu->clear();
        const auto colors = m_engine->animatableColors(m_layer);
        if (!colors.empty()) {
            auto *group = menu->addMenu(QStringLiteral("Colors (RGB)"));
            addParamMenu(group, colors, [this](QMenu *into, const Engine::AnimParam &p, const QString &text) {
                auto *sub = into->addMenu(text);
                paramanim::fillMenu(sub, m_engine, m_undo, m_layer, qs(p.path), this,
                                    [this](const QString &param) { reveal(param); });
            });
            menu->addSeparator();
        }
        addParamMenu(menu, animationMenuParams(m_engine, m_layer), [this](QMenu *into, const Engine::AnimParam &p, const QString &text) {
            QMenu *sub = into->addMenu(text);
            paramanim::fillMenu(sub, m_engine, m_undo, m_layer, qs(p.path), this, [this](const QString &param) { reveal(param); });
        });
    });
    auto *foldAll = new QPushButton(QStringLiteral("Fold All"));
    auto *unfoldAll = new QPushButton(QStringLiteral("Unfold All"));
    foldAll->setToolTip(QStringLiteral("Every card folded: the list of the animations"));
    top->addWidget(add);
    top->addStretch();
    top->addWidget(foldAll);
    top->addWidget(unfoldAll);
    v->addLayout(top);
    m_empty = new QLabel(QStringLiteral("No animation yet. Right-click a parameter (Opacity, Rotation, a shader's "
                                        "parameter…) › Animate, and choose a wave or keys — or use + Animate."));
    m_empty->setWordWrap(true);
    theme::setRole(m_empty, "secondary");
    v->addWidget(m_empty);
    // The pinned cards above, the others below: each part scrolls, the line between them is dragged
    auto scrolled = [](QVBoxLayout **list) {
        auto *area = new QScrollArea;
        area->setWidgetResizable(true);
        area->setFrameShape(QFrame::NoFrame);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto *host = new QWidget;
        *list = new QVBoxLayout(host);
        (*list)->setContentsMargins(0, 0, 0, 0);
        (*list)->setSpacing(4);
        (*list)->addStretch();
        area->setWidget(host);
        return area;
    };
    m_pinnedArea = scrolled(&m_pinned);
    m_scroll = scrolled(&m_list);
    m_split = new QSplitter(Qt::Vertical);
    m_split->setChildrenCollapsible(false);
    m_split->addWidget(m_pinnedArea);
    m_split->addWidget(m_scroll);
    m_split->setStretchFactor(0, 1);
    m_split->setStretchFactor(1, 1);
    v->addWidget(m_split, 1);

    auto foldEvery = [this](bool f) {
        for (Card *c : m_cards)
            if (c->folded() != f) c->setFolded(f, true);
    };
    connect(foldAll, &QPushButton::clicked, this, [foldEvery] { foldEvery(true); });
    connect(unfoldAll, &QPushButton::clicked, this, [foldEvery] { foldEvery(false); });
    connect(engine, &Engine::layerAnimsChanged, this, [this](quint64 l) {
        if (l != m_layer) return;
        if (signature() != m_signature) {
            QTimer::singleShot(0, this, [this] { // not from inside a card that is going
                if (signature() != m_signature) rebuild();
            });
            return;
        }
        const std::vector<Animation> list = m_engine->layerAnims(m_layer);
        for (Card *c : m_cards)
            if (const Animation *a = findAnim(list, c->param())) c->refresh(*a);
    });
    auto *timer = new QTimer(this); // whether each one plays
    timer->setInterval(250);
    connect(timer, &QTimer::timeout, this, [this] {
        if (!isVisible()) return;
        const std::vector<Animation> list = m_engine->layerAnims(m_layer);
        for (Card *c : m_cards)
            if (const Animation *a = findAnim(list, c->param())) c->refresh(*a);
    });
    timer->start();
    rebuild();
}

QString ParamAnimPanel::signature() const
{
    QString s;
    for (const Animation &a : m_engine->layerAnims(m_layer))
        if (!a.tracks.empty()) {
            const QString path = qs(a.tracks.front().path);
            s += path + (m_engine->layerAnimView(m_layer, path).pinned ? QStringLiteral("*") : QString()) + QLatin1Char('\n');
        }
    return s;
}

void ParamAnimPanel::rebuild()
{
    for (Card *c : m_cards) {
        c->hide();
        c->deleteLater();
    }
    m_cards.clear();
    m_signature = signature();
    int pinned = 0;
    const std::vector<Animation> list = m_engine->layerAnims(m_layer);
    for (const Animation &a : list) {
        if (a.tracks.empty()) continue;
        auto *c = new Card(this, a);
        const bool isPinned = m_engine->layerAnimView(m_layer, qs(a.tracks.front().path)).pinned;
        QVBoxLayout *into = isPinned ? m_pinned : m_list;
        into->insertWidget(into->count() - 1, c); // before the stretch
        pinned += isPinned ? 1 : 0;
        m_cards.push_back(c);
    }
    m_pinnedArea->setVisible(pinned > 0);
    m_empty->setVisible(m_cards.empty());
    m_scroll->setVisible(int(m_cards.size()) > pinned);
    m_split->setVisible(!m_cards.empty());
}

void ParamAnimPanel::reveal(const QString &param)
{
    if (signature() != m_signature) rebuild(); // just made
    for (Card *c : m_cards)
        if (c->param() == param) {
            if (c->folded()) c->setFolded(false, true);
            QTimer::singleShot(0, this, [this, card = QPointer<Card>(c)] {
                if (!card) return;
                for (QScrollArea *area : {m_pinnedArea, m_scroll})
                    if (card->parentWidget() && card->parentWidget()->parentWidget() == area->viewport()) area->ensureWidgetVisible(card);
            });
        }
}


bool ParamAnimEditor::samplePlayback(Engine::AnimationPlayback *a) const { return m_engine->sampleAnimation(0, m_layer, m_param, a); }
