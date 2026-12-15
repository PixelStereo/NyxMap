// The show's own actions as the composition's parameters: GO, a snapshot or a preset recalled, a timeline played,
// the blackout, the pause — so that an interaction (a key, a MIDI note, another value of the show) or an event of a
// timeline reaches them as it reaches any value, without OSC in between. Made again when the snapshots, the presets,
// the timelines or the sequences change (each is addressed by its stable id). Never saved: they are actions, or
// states of the show that a cue does not hold.
//
// A parameter is written with the engine's lock held, from the interface, a timeline (the render thread) or an
// interaction: what it does runs just after, on the engine's thread, as a button of the interface would.
#include "EngineInternal.h"

#include <QRegularExpression>

namespace {
QString named(const QString &name, quint64 id) { return name.isEmpty() ? QString::number(id) : name; }
} // namespace

void Engine::later(std::function<void()> f)
{
    QMetaObject::invokeMethod(this, std::move(f), Qt::QueuedConnection);
}

const std::vector<std::unique_ptr<Parameter>> &Engine::showParams()
{
    // What they are made from: the ids and names of what they act on (a hash: asked for at each frame an Internal
    // interaction follows one of them, without building anything)
    const auto sequences = this->sequences();
    quint64 key = sequences->revision;
    auto mix = [&key](quint64 tag, quint64 id, const QString &name) {
        key = (key ^ (tag + id * 0x9e3779b97f4a7c15ULL)) * 0x100000001b3ULL;
        key ^= qHash(name, size_t(id));
    };
    for (const Snapshot &s : m_snapshots) mix(1, s.id, s.name);
    for (const Preset &p : m_presets) mix(2, p.id, p.name);
    for (const Animation &a : m_animations) {
        mix(3, a.id, qs(a.name));
        for (size_t k = 0; k < a.tracks.size(); ++k) mix(7, a.id * 64 + k, qs(a.tracks[k].path) + (a.tracks[k].oscillating ? QStringLiteral("~") : QString()));
    }
    key = (key ^ (m_controlsRevision + 0x51ed270b)) * 0x100000001b3ULL; // the controls' definitions
    if (key == m_showParamsKey && !m_showParams.empty()) return m_showParams;
    m_showParamsKey = key;
    m_showParams.clear();
    m_showParamIndex.clear();
    using T = Parameter::Type;
    auto add = [this](const QString &path, const QString &label, T type) -> Parameter & {
        m_showParams.push_back(std::make_unique<Parameter>(parameter(path, label, type)));
        return *m_showParams.back();
    };
    auto action = [&](const QString &path, const QString &label, const QString &what, std::function<void()> f) {
        add(path, label, T::Trigger).bind(qget(nullptr), qset([this, what, f](const QVariant &) {
            journal(QStringLiteral("show"), what);
            later(f);
        }));
    };

    // The blackout (its own fade) and the pause, as the transport bar's switches
    add("show/blackout", "Show › Blackout", T::Bool)
        .ramp(Parameter::Ramp::Cut)
        .byDefault(false)
        .transient()
        .bind(qget([this] { return QVariant(m_blackTarget < 0.5); }),
              qset([this](const QVariant &v) {
                  const bool on = v.toBool();
                  journal(QStringLiteral("show"), on ? QStringLiteral("blackout on") : QStringLiteral("blackout off"));
                  later([this, on] { setBlackout(on); });
              }));
    // The pointer over the preview (setMousePosition): read-only, as the pointer is
    add("mouse/x", "Mouse › X", T::Float).range(0, 1).readOnly().bind(
        qget([this] { return QVariant(m_mouseX); }), qset(nullptr));
    add("mouse/y", "Mouse › Y", T::Float).range(0, 1).readOnly().bind(
        qget([this] { return QVariant(m_mouseY); }), qset(nullptr));
    add("show/pause", "Show › Pause", T::Bool)
        .ramp(Parameter::Ramp::Cut)
        .byDefault(false)
        .transient()
        .bind(qget([this] { return QVariant(m_paused.load()); }),
              qset([this](const QVariant &v) {
                  const bool on = v.toBool();
                  journal(QStringLiteral("show"), on ? QStringLiteral("pause on") : QStringLiteral("pause off"));
                  later([this, on] { setPaused(on); });
              }));

    // Stop All: the waits of every sequence, every timeline and play. GO, GO Back and Stop belong to each sequence (below)
    action("show/stop_all", "Composition › Stop All", QStringLiteral("stop all"), [this] { onSequencer([](auto &sq) { sq.stopAll(); }); });

    // Each sequence, whatever is selected
    for (int i = 0; i < sequences->count(); ++i) {
        const quint64 id = sequences->items[std::size_t(i)].id;
        const QString base = QStringLiteral("sequence/%1/").arg(id);
        const QString cat = QStringLiteral("Sequence · %1 › ").arg(named(qs(sequences->items[std::size_t(i)].sequence.name), i + 1));
        action(base + "go", cat + "GO", QStringLiteral("sequence %1 go").arg(id), [this, id] { onSequencer([id](auto &sq) { sq.goById(id); }); });
        action(base + "back", cat + "GO Back", QStringLiteral("sequence %1 back").arg(id),
               [this, id] { onSequencer([id](auto &sq) { sq.backById(id); }); });
        action(base + "stop", cat + "Stop", QStringLiteral("sequence %1 stop").arg(id),
               [this, id] { onSequencer([id](auto &sq) { sq.stopById(id); }); });
        // Load as Next: the step (1 = first) GO plays next, the show left as it is — a key, a MIDI note, a control, a
        // timeline sets it as any value. Written only: read, it would ask the sequencer under the engine's lock
        const int steps = std::max(1, int(sequences->items[std::size_t(i)].sequence.steps.size()));
        // Launch Step: the step (1 = first) played now, as a GO to it
        add(base + "launch", cat + "Launch Step", T::Int)
            .range(1, steps)
            .limits(1, steps)
            .step(1)
            .transient()
            .bind(qget(nullptr), qset([this, id](const QVariant &v) {
                const int step = int(std::lround(v.toDouble())) - 1;
                journal(QStringLiteral("show"), QStringLiteral("sequence %1 launch %2").arg(id).arg(step + 1));
                later([this, id, step] {
                    const int index = m_sequencer->indexOfSequence(id);
                    if (index >= 0) m_sequencer->goToStepOf(index, step);
                });
            }));
        add(base + "next", cat + "Load as Next", T::Int)
            .range(1, steps)
            .limits(1, steps)
            .step(1)
            .transient()
            .bind(qget(nullptr), qset([this, id](const QVariant &v) {
                const int step = int(std::lround(v.toDouble())) - 1;
                journal(QStringLiteral("show"), QStringLiteral("sequence %1 load next %2").arg(id).arg(step + 1));
                later([this, id, step] {
                    const int index = m_sequencer->indexOfSequence(id);
                    if (index >= 0) m_sequencer->loadAsNext(index, step);
                });
            }));
    }

    // Each snapshot and each preset, recalled (with its fade)
    for (const Snapshot &s : m_snapshots)
        action(QStringLiteral("snapshot/%1/recall").arg(s.id), QStringLiteral("Snapshots › %1").arg(named(s.name, s.id)),
               QStringLiteral("snapshot %1 recall").arg(s.id), [this, id = s.id] { recallSnapshotById(id); });
    for (const Preset &p : m_presets)
        action(QStringLiteral("preset/%1/recall").arg(p.id), QStringLiteral("Presets › %1").arg(named(p.name, p.id)),
               QStringLiteral("preset %1 recall").arg(p.id), [this, id = p.id] {
                   const int i = indexOfPreset(id);
                   if (i >= 0) recallPreset(i);
               });

    // Each timeline: its transport, and whether it plays, its pass and its position (for an Internal interaction
    // to follow)
    for (const Animation &a : m_animations) {
        const QString base = QStringLiteral("timeline/%1/").arg(a.id);
        const QString cat = QStringLiteral("Timeline · %1 › ").arg(named(qs(a.name), a.id));
        const quint64 id = a.id;
        const std::pair<const char *, pxtime::Action> transport[] = {
            {"play", pxtime::Action::Play}, {"pause", pxtime::Action::Pause}, {"stop", pxtime::Action::Stop}, {"rewind", pxtime::Action::Rewind}};
        const char *const labels[] = {"Play", "Pause", "Stop", "Rewind"};
        for (int k = 0; k < 4; ++k) {
            const pxtime::Action act = transport[k].second;
            action(base + transport[k].first, cat + labels[k], QStringLiteral("timeline %1 %2").arg(id).arg(transport[k].first),
                   [this, id, act] { controlAnimation(id, act); });
        }
        auto read = [this, id](std::function<QVariant(const Animation &)> f, QVariant none) {
            return [this, id, f, none] {
                for (const Animation &x : m_animations)
                    if (x.id == id) return f(x);
                return none;
            };
        };
        // Its speed and its loop mode, as its card has them (a speed change goes on from where it is: no jump)
        // These are for an interaction to drive (and the values to follow), not for a timeline to animate: not animatable
        add(base + "speed", cat + "Speed", T::Float).range(0, 10).limits(0, 10).step(0.01).byDefault(1.0).animatable(false).bind(
            qget(read([](const Animation &x) { return QVariant(x.speed); }, 1.0)),
            qset([this, id](const QVariant &v) {
                for (Animation &x : m_animations)
                    if (x.id == id) { controlLocked(&x, pxtime::Action::Speed, v.toDouble(), x.loop, x.repeat); return; }
            }));
        {
            const QStringList modes{QStringLiteral("once"), QStringLiteral("loop"), QStringLiteral("ping-pong")};
            add(base + "loop", cat + "Loop Mode", T::Choice).choices(utf8List(modes)).byDefault(pxs::convert::toValue(modes[1])).ramp(Parameter::Ramp::Cut).bind(
                qget(read([modes](const Animation &x) { return QVariant(modes.value(int(x.loop))); }, modes[1])),
                qset([this, id, modes](const QVariant &v) {
                    const int mode = int(modes.indexOf(v.toString()));
                    if (mode < 0) return;
                    for (Animation &x : m_animations)
                        if (x.id == id) { controlLocked(&x, pxtime::Action::LoopMode, 0, pxtime::Loop(mode), x.repeat); return; }
                }));
        }
        // Each track: the value it gives now (to follow), and an oscillator's period, how far it goes, around what, from which
        // point of the wave
        for (size_t k = 0; k < a.tracks.size(); ++k) {
            const pxanim::Track &track = a.tracks[k];
            if (track.isEvents() || track.color || track.isPoint()) continue;
            // The driven number's range and name (not asked of a value of the show itself: its list is being made). A track with no
            // destination is there too: its value is its own, for an interaction to follow
            double lo = 0, hi = 1;
            QString what = !track.path.empty() ? qs(track.path) : !track.name.empty() ? qs(track.name) : QStringLiteral("(no destination)");
            if (!track.path.empty() && !isShowParam(qs(track.path)))
                if (const Parameter *target = findParameter(track.holder, qs(track.path)); target && target->isNumber()) {
                    lo = target->info().min;
                    hi = target->info().max;
                    what = qs(target->info().name());
                }
            const QString tbase = base + QStringLiteral("track/%1/").arg(k + 1);
            const QString tcat = cat + QStringLiteral("Track %1 · %2 › ").arg(k + 1).arg(what);
            add(tbase + "value", tcat + "Value", T::Float).range(lo, hi).limits(-1e9, 1e9).readOnly().animatable(false).bind(
                qget([this, id, k] {
                    // After its filters, as last played (what its destination got); not played yet: its curve where the timeline is
                    if (const auto kept = m_trackValues.find(id); kept != m_trackValues.end() && k < kept->second.size() &&
                                                                 std::isfinite(kept->second[k]))
                        return QVariant(kept->second[k]);
                    for (const Animation &x : m_animations)
                        if (x.id == id && k < x.tracks.size()) {
                            const double v = x.tracks[k].valueAt(x.position(), x.played());
                            return std::isfinite(v) ? QVariant(v) : QVariant();
                        }
                    return QVariant();
                }),
                qset(nullptr));
            if (!track.oscillating) continue;
            auto numberOf = [&](const QString &name, const QString &label, double from, double to, double def, double pxtime::Oscillator::*field) {
                add(tbase + name, tcat + label, T::Float).range(from, to).limits(-1e9, 1e9).step((to - from) / 100.0).byDefault(def).animatable(false).bind(
                    qget([this, id, k, field] {
                        for (const Animation &x : m_animations)
                            if (x.id == id && k < x.tracks.size()) return QVariant(x.tracks[k].oscillator.*field);
                        return QVariant();
                    }),
                    qset([this, id, k, field](const QVariant &v) {
                        for (Animation &x : m_animations)
                            if (x.id == id && k < x.tracks.size()) { x.tracks[k].oscillator.*field = v.toDouble(); return; }
                    }));
            };
            numberOf("period", "Period (s)", 0.05, 60, 1, &pxtime::Oscillator::period);
            numberOf("amplitude", "Amplitude", 0, hi - lo, 0.5 * (hi - lo), &pxtime::Oscillator::amplitude);
            numberOf("center", "Center", lo, hi, 0.5 * (lo + hi), &pxtime::Oscillator::center);
            numberOf("phase", "Phase", 0, 1, 0, &pxtime::Oscillator::phase);
        }
        add(base + "playing", cat + "Playing", T::Bool).readOnly().bind(
            qget(read([](const Animation &x) { return QVariant(x.state == pxtime::State::Playing); }, false)), qset(nullptr));
        // The pass it is in (1, 2…, as its card shows it; 0 stopped) and where it is within it (0..1, backwards on
        // a ping-pong's way back)
        add(base + "pass", cat + "Pass", T::Int).range(0, 100).readOnly().bind(
            qget(read([](const Animation &x) { return QVariant(x.state == pxtime::State::Stopped ? 0 : x.pass()); }, 0)), qset(nullptr));
        add(base + "position", cat + "Position", T::Float).range(0, 1).readOnly().bind(
            qget(read([](const Animation &x) { return QVariant(x.progress()); }, 0.0)), qset(nullptr));
    }
    // The operator's controls: control/<key>, a color as control/<key>/r, g, b. Their values live in the list; they are never
    // stored by a cue (the operator's, not the scene's) and saved with the project by their own (Controls.cpp)
    for (const ShowControl &control : m_controls) {
        if (!control.boundParam.empty()) continue; // a view of a parameter: its address is the parameter's own
        const quint64 id = control.id;
        const QString path = QStringLiteral("control/") + qs(control.key);
        const QString label = QStringLiteral("Controls › ") + qs(control.name);
        auto read = [this, id](std::function<QVariant(const ShowControl &)> f, QVariant none) {
            return [this, id, f, none] {
                const ShowControl *c = controlLocked(id);
                return c ? f(*c) : none;
            };
        };
        auto write = [this, id](std::function<void(ShowControl &, const QVariant &)> f) {
            return [this, id, f](const QVariant &v) {
                if (ShowControl *c = controlLocked(id)) f(*c, v);
            };
        };
        switch (control.kind) {
        case ShowControl::Kind::Slider:
            add(path, label, T::Float)
                .range(control.min, control.max)
                .step(control.step)
                .byDefault(control.def)
                .animatable()
                .transient()
                .bind(qget(read([](const ShowControl &c) { return QVariant(c.value); }, 0.0)),
                      qset(write([](ShowControl &c, const QVariant &v) { c.value = c.clamped(v.toDouble()); })));
            break;
        case ShowControl::Kind::Toggle:
        case ShowControl::Kind::Button:
            add(path, label, T::Bool)
                .ramp(Parameter::Ramp::Cut)
                .byDefault(false)
                .transient()
                .bind(qget(read([](const ShowControl &c) { return QVariant(c.value >= 0.5); }, false)),
                      qset(write([](ShowControl &c, const QVariant &v) { c.value = v.toBool() ? 1.0 : 0.0; })));
            break;
        case ShowControl::Kind::Choice: {
            QStringList keys;
            for (const std::string &choice : control.choices) keys << qs(choice).toLower();
            add(path, label, T::Choice)
                .choices(utf8List(keys))
                .byDefault(pxs::convert::toValue(keys.value(0)))
                .transient()
                .bind(qget(read([](const ShowControl &c) { const int k = int(c.value);
                    return QVariant(k >= 0 && k < int(c.choices.size()) ? qs(c.choices[std::size_t(k)]).toLower() : QString()); }, QString())),
                      qset(write([](ShowControl &c, const QVariant &v) {
                          for (std::size_t k = 0; k < c.choices.size(); ++k)
                              if (qs(c.choices[k]).compare(v.toString(), Qt::CaseInsensitive) == 0) {
                                  c.value = double(k);
                                  break;
                              }
                      })));
            break;
        }
        case ShowControl::Kind::Group: break; // a frame of the page, not a value
        case ShowControl::Kind::Points:
            for (int i = 0; i < control.count; ++i)
                for (int axis = 0; axis < 2; ++axis)
                    add(path + QStringLiteral("/p%1/%2").arg(i + 1).arg(axis == 0 ? 'x' : 'y'),
                        label + QStringLiteral(" %1 %2").arg(i + 1).arg(axis == 0 ? 'X' : 'Y'), T::Float)
                        .range(control.min, control.max)
                        .step(control.step)
                        .byDefault(control.def)
                        .animatable()
                        .transient()
                        .pointComponent(axis)
                        .bind(qget(read([i, axis](const ShowControl &c) { return QVariant(i < int(c.points.size()) ? c.points[size_t(i)][size_t(axis)] : c.def); }, 0.0)),
                              qset(write([i, axis](ShowControl &c, const QVariant &v) {
                                  if (i < int(c.points.size())) c.points[size_t(i)][size_t(axis)] = std::clamp(v.toDouble(), std::min(c.min, c.max), std::max(c.min, c.max));
                              })));
            break;
        case ShowControl::Kind::Multi:
            for (int i = 0; i < control.count; ++i)
                add(path + QLatin1Char('/') + QString::number(i + 1), label + QStringLiteral(" ") + QString::number(i + 1), T::Float)
                    .range(control.min, control.max)
                    .step(control.step)
                    .byDefault(control.def)
                    .animatable()
                    .transient()
                    .bind(qget(read([i](const ShowControl &c) { return QVariant(i < int(c.multi.size()) ? c.multi[size_t(i)] : c.def); }, 0.0)),
                          qset(write([i](ShowControl &c, const QVariant &v) {
                              if (i < int(c.multi.size())) c.multi[size_t(i)] = std::clamp(v.toDouble(), std::min(c.min, c.max), std::max(c.min, c.max));
                          })));
            break;
        case ShowControl::Kind::Adsr:
            for (int i = 0; i < 4; ++i) {
                static const double fallback[4] = {0.05, 0.2, 0.7, 0.4};
                static const char *const names[4] = {" Attack", " Decay", " Sustain", " Release"};
                add(path + QLatin1Char('/') + QLatin1String(ShowControl::kAdsrKeys[i]), label + QLatin1String(names[i]), T::Float)
                    .range(0, i == 2 ? 1.0 : std::max(0.1, control.max))
                    .step(0.01)
                    .byDefault(fallback[i])
                    .animatable()
                    .transient()
                    .bind(qget(read([i](const ShowControl &c) { return QVariant(c.adsr[size_t(i)]); }, 0.0)),
                          qset(write([i](ShowControl &c, const QVariant &v) { c.adsr[size_t(i)] = std::clamp(v.toDouble(), 0.0, i == 2 ? 1.0 : std::max(0.1, c.max)); })));
            }
            break;
        case ShowControl::Kind::Pad:
            for (int axis = 0; axis < 2; ++axis)
                add(path + (axis == 0 ? "/x" : "/y"), label + (axis == 0 ? " X" : " Y"), T::Float)
                    .range(control.min, control.max)
                    .step(control.step)
                    .byDefault(control.def)
                    .animatable()
                    .transient()
                    .pointComponent(axis)
                    .bind(qget(read([axis](const ShowControl &c) { return QVariant(axis == 0 ? c.value : c.value2); }, 0.0)),
                          qset(write([axis](ShowControl &c, const QVariant &v) { (axis == 0 ? c.value : c.value2) = c.clamped(v.toDouble()); })));
            break;
        case ShowControl::Kind::Color:
            for (int k = 0; k < 3; ++k)
                add(path + (k == 0 ? "/r" : k == 1 ? "/g" : "/b"), label + (k == 0 ? " (red)" : k == 1 ? " (green)" : " (blue)"), T::Float)
                    .range(0, 1)
                    .byDefault(1.0)
                    .animatable()
                    .transient()
                    .colorComponent(k)
                    .bind(qget(read([k](const ShowControl &c) { return QVariant(c.rgb[size_t(k)]); }, 1.0)),
                          qset(write([k](ShowControl &c, const QVariant &v) { c.rgb[size_t(k)] = std::clamp(v.toDouble(), 0.0, 1.0); })));
            break;
        case ShowControl::Kind::Text:
            // Text controls are display content, not animatable show parameters.
            break;
        }
    }
    for (const auto &p : m_showParams) m_showParamIndex.insert(qs(p->path()), p.get());
    return m_showParams;
}

// Each sequence that follows a clock: the steps its clock passed since the last frame get their GO, in order. A jump
// (backwards, or more than a second ahead: a seek, a rewind, a loop of the soundtrack) chases: only the last step at or
// before where the clock landed. A clock that stands still does nothing.
void Engine::followSequenceClocks()
{
    const auto view = sequences();
    if (view->revision != m_sequenceClocksRevision) {
        m_sequenceClocksRevision = view->revision;
        std::vector<SequenceClock> clocks;
        for (const SequencesView::Item &item : view->items) {
            const Sequencer::Sequence &s = item.sequence;
            if (s.clockParam.empty()) continue;
            SequenceClock c{item.id, s.clockLayer, qs(s.clockParam), {}};
            c.muted = s.editMode;
            for (const Sequencer::Step &st : s.steps)
                if (st.at >= 0) c.cues.emplace_back(st.at, st.runtimeId);
            std::stable_sort(c.cues.begin(), c.cues.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
            for (const SequenceClock &old : m_sequenceClocks) // where its clock was, when it is the same clock
                if (old.sequence == c.sequence && old.layer == c.layer && old.param == c.param && old.muted == c.muted)
                    c.last = old.last;
            if (!c.cues.empty()) clocks.push_back(std::move(c));
        }
        m_sequenceClocks = std::move(clocks);
    }
    for (SequenceClock &c : m_sequenceClocks) {
        const Parameter *p = findParameter(c.layer, c.param);
        const double t = p ? p->asNumber() : std::numeric_limits<double>::quiet_NaN();
        if (!std::isfinite(t)) continue;
        const double last = std::exchange(c.last, t);
        if (c.muted)
            continue;
        if (!std::isfinite(last) || t == last) continue; // its first reading, or standing still
        // Stopped (Stop all, the emergency Escape): its clock is read, so that it goes on from where it is, but no step is
        // fired. A step's action takes the show out of the stop (resumeAfterStop): one fired by a clock that jumped as it was
        // stopped (a soundtrack that rewinds, a loop) would start everything again
        if (m_emergencyHeld) continue;
        if (t > last && t - last <= 1.0) {
            for (const auto &[at, step] : c.cues)
                if (at > last && at <= t) onSequencer([id = c.sequence, step = step](auto &seq) { seq.cueById(id, step); });
            continue;
        }
        const auto landed = std::upper_bound(c.cues.begin(), c.cues.end(), t, [](double v, const auto &q) { return v < q.first; });
        if (landed != c.cues.begin())
            onSequencer([id = c.sequence, step = std::prev(landed)->second](auto &seq) { seq.cueById(id, step); });
    }
}

bool Engine::isShowParam(const QString &path)
{
    for (const char *prefix : {"show/", "sequence/", "snapshot/", "preset/", "timeline/", "control/", "mouse/"})
        if (path.startsWith(QLatin1String(prefix))) return true;
    return false;
}
