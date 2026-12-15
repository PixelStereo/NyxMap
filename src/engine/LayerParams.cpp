// The parameters a layer instantiates (Layer::parameters)
#include "AnimationDrivers.h"
#include "OscQt.h"
#include "ColorInfo.h"
#include "EngineInternal.h"
#include "Osc.h"

#include <QHash>
#include <cmath>

namespace {

QStringList blendKeys()
{
    QStringList k;
    for (BlendMode m : kBlendModes) k << blendModeKey(m);
    return k;
}

// What the parameters are made from: when it changes, they are made again. A hash, without allocating: it is
// computed on every look-up (each OSC message, each animated value, each frame of a fade)
quint64 keyOf(const Layer &l)
{
    quint64 h = 1469598103934665603ULL; // FNV-1a over 64-bit words
    auto mix = [&h](quint64 v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    const QSize c = l.compSize ? *l.compSize : QSize(1920, 1080);
    for (quint64 v :
         {quint64(l.type), quint64(l.hasTransport()), quint64(bool(l.audio)), quint64(l.isViewport),
          quint64(quintptr(l.audio.get())), quint64(l.isGroup), quint64(c.width()), quint64(c.height()),
          quint64(quintptr(l.generator.get())), quint64(l.effects.size()), quint64(std::llround(l.duration() * 1000)),
          quint64(l.hasPicture()), quint64(bool(l.tcClock)), quint64(quintptr(l.clockGen.get())),
          // the played range: the playhead's (an Internal interaction takes its range from it)
          quint64(std::llround(l.inPoint * 1000)), quint64(std::llround(l.outPoint * 1000)), quint64(l.scene3d), quint64(l.merge3d),
          quint64(quintptr(l.model.get()))}) // another model: a primitive has its material
        mix(v);
    // An allocator can reuse a replaced generator's address. Its kind changes
    // which parameters exist even when the pointer and text source stay equal.
    if (l.clockGen) mix(quint64(l.clockGen->kind()));
    for (const Fx3dEntry &e : l.fx3d) { // its 3D FX: which, in what order (their parameters are by id)
        mix(e.id);
        mix(quint64(e.kind));
    }
    if (l.audioEffects)
        mix(l.audioEffects->revision());
    auto inputs = [&mix](const IsfInstance *i) {
        if (!i) return;
        mix(quint64(i->isValid()));
        mix(i->inputSchemaHash());
    };
    mix(quint64(quintptr(l.material.get())));
    mix(quint64(quintptr(l.toxPlayer.get())));
    if (l.toxPlayer) mix(l.toxPlayer->revision());
    inputs(l.generator.get());
    for (const auto &fx : l.effects) {
        mix(quint64(quintptr(fx.get())));
        mix(qHash(fx->name()));
        inputs(fx.get());
    }
    for (const auto &a : l.anims)
        if (!a.tracks.empty()) {
            const auto &t = a.tracks.front();
            mix(qHash(t.path));
            mix(t.axes.size());
            auto filters = [&](const pxanim::Track &track) {
                mix(track.filters.size());
                for (const InteractionStage &f : track.filters)
                    mix(qHash(interactionFilterKey(f.kind)));
            };
            filters(t);
            for (const auto &axis : t.axes)
                filters(axis);
        }
    return h;
}

} // namespace

const std::vector<Parameter *> &Layer::parameters()
{
    const quint64 key = keyOf(*this);
    if (key == paramKey && !paramList.empty()) {
        if (paramList.front()->holder() != id) // a layer made from another keeps its list: the values say whose they are
            for (Parameter *p : paramList) p->holder(id);
        return paramList;
    }
    paramKey = key;
    paramStore.clear();
    paramList.clear();
    using T = Parameter::Type;
    Layer *self = this;
    const QSize *comp = compSize;
    auto C = [comp] { return comp ? *comp : QSize(1920, 1080); };
    auto add = [this](const QString &path, const QString &label, T type) -> Parameter & {
        paramStore.push_back(std::make_unique<Parameter>(::parameter(path, label, type)));
        return *paramStore.back();
    };
    auto num = [&](const QString &path, const QString &label, double lo, double hi, double def, std::function<double()> get,
                   std::function<void(double)> set) -> Parameter & {
        return add(path, label, T::Float)
            .range(lo, hi)
            .byDefault(def)
            .bind(qget([get] { return QVariant(get()); }), qset([set](const QVariant &v) { set(v.toDouble()); }));
    };
    auto flag = [&](const QString &path, const QString &label, bool def, bool *field) -> Parameter & {
        return add(path, label, T::Bool).byDefault(def).bind(qget([field] { return QVariant(*field); }),
                                                             qset([field](const QVariant &v) { *field = v.toBool(); }));
    };
    const bool picture = hasPicture();

    // On / off and solo, as the layer list's switches: driven by an interaction or a timeline, never saved in a
    // snapshot or a preset (a snapshot shows and hides its layers itself, with its fades)
    flag("enable", "Layer › Visible", true, &enabled).ramp(Parameter::Ramp::Cut).transient();
    flag("solo", "Layer › Solo", false, &solo).ramp(Parameter::Ramp::Cut).transient();
    // Its own animations, all at once (off: their values hold); not itself animated
    flag("anim/enable", "Anim › Enable", true, &animsEnabled).ramp(Parameter::Ramp::Cut).animatable(false);

    if (picture) {
        num("opacity", "Opacity", 0, 1, 1.0, [self] { return double(self->opacity); },
            [self](double v) { self->opacity = float(v); });
        if (!isViewport)
            add("blend_mode", "Blend Mode", T::Choice)
                .choices(utf8List(blendKeys()))
                .byDefault(pxs::convert::toValue(blendModeKey(BlendMode::Normal)))
                .bind(qget([self] { return QVariant(blendModeKey(self->blend)); }),
                      qset([self](const QVariant &v) { self->blend = blendModeFromKey(v.toString()); }));

        // Where it is (Mapping.h): the center of its rectangle, its size, its rotation about its pivot, the pins of its
        // corners — each one a value of its own. Position (from the composition's center) and size are in pixels; the
        // pivot and the pins are in % of the layer: they move with it
        Mapping *m = &mapping;
        auto touch = [m] { ++m->revision; };
        num("rotation", "Spatial › Rotation (°)", -180, 180, 0.0, [m] { return m->rotation; },
            [m, touch](double v) {
                m->rotation = v;
                touch();
            })
            .limits(-1e9, 1e9)
            .step(0.1)
            .ramp(Parameter::Ramp::Angle);
        for (int axis = 0; axis < 2; ++axis) { // the center of the rotation: where it is in the layer (moving it moves the layer)
            const bool x = axis == 0;
            num(x ? "pivot/x" : "pivot/y", x ? "Spatial › Pivot X (%)" : "Spatial › Pivot Y (%)", 0, 100, 50.0,
                [m, x] { return (x ? m->pivot.x() : m->pivot.y()) * 100.0; },
                [m, x, touch](double v) {
                    (x ? m->pivot.rx() : m->pivot.ry()) = v / 100.0;
                    touch();
                })
                .limits(-1000, 1000)
                .step(0.1).pointComponent(axis);
        }
        for (int axis = 0; axis < 2; ++axis) {
            const bool x = axis == 0;
            const double size = x ? C().width() : C().height();
            // Pixels from the composition's center: what holds a value keeps its place when the composition is resized
            num(x ? "position/x" : "position/y", x ? "Spatial › Position X" : "Spatial › Position Y", -4.5 * size, 4.5 * size, 0.0,
                [m, C, x] { return ((x ? m->position.x() : m->position.y()) - 0.5) * (x ? C().width() : C().height()); },
                [m, C, x, touch](double v) {
                    (x ? m->position.rx() : m->position.ry()) = 0.5 + v / (x ? C().width() : C().height());
                    touch();
                })
                .limits(-1e6, 1e6) // the range is the sliders': a place outside it (a smaller composition) is kept
                .step(1).pointComponent(axis);
        }
        for (int axis = 0; axis < 2; ++axis) {
            const bool x = axis == 0;
            auto get = [m, x] { return x ? m->size.width() : m->size.height(); };
            auto put = [m, x, touch](double v) {
                if (x) m->size.setWidth(v);
                else m->size.setHeight(v);
                touch();
            };
            if (isViewport) // its rectangle, in pixels
                num(x ? "width" : "height", x ? "Spatial › Width" : "Spatial › Height", 1, 10000, x ? C().width() : C().height(),
                    [get, C, x] { return get() * (x ? C().width() : C().height()); },
                    [put, C, x](double v) { put(v / (x ? C().width() : C().height())); })
                    .limits(1, 100000)
                    .step(1);
            else { // its size, in pixels of the composition
                const double whole = x ? C().width() : C().height();
                num(x ? "size/x" : "size/y", x ? "Spatial › Width" : "Spatial › Height", 1, 4 * whole, whole,
                    [get, C, x] { return get() * (x ? C().width() : C().height()); },
                    [put, C, x](double v) { put(v / (x ? C().width() : C().height())); })
                    .limits(1, 100000)
                    .step(1).pointComponent(axis);
            }
        }
        if (!isViewport) { // a viewport is a rectangle: no pins, no mesh
            static const char *const kCorners[] = {"top_left", "top_right", "bottom_right", "bottom_left"};
            static const char *const kCornerNames[] = {"Top Left", "Top Right", "Bottom Right", "Bottom Left"};
            for (int k = 0; k < 4; ++k)
                for (int axis = 0; axis < 2; ++axis) { // how far the corner is pulled, in % of the layer
                    const bool x = axis == 0;
                    num(QStringLiteral("corner/%1/%2").arg(QLatin1String(kCorners[k]), x ? "x" : "y"),
                        QStringLiteral("Spatial › %1 %2 (%)").arg(QLatin1String(kCornerNames[k]), x ? "X" : "Y"), -100, 100, 0.0,
                        [m, k, x] { return (x ? m->pins[k].x() : m->pins[k].y()) * 100.0; },
                        [m, k, x, touch](double v) {
                            (x ? m->pins[k].rx() : m->pins[k].ry()) = v / 100.0;
                            touch();
                        })
                        .limits(-1000, 1000)
                        .step(0.01).pointComponent(axis);
                }
        }
        // ROI: the part of the source used (normalized, origin top left); its sides never cross
        static const char *const kRoi[] = {"left", "top", "right", "bottom"};
        static const char *const kRoiNames[] = {"Left", "Top", "Right", "Bottom"};
        for (int side = 0; side < 4; ++side)
            num(QStringLiteral("roi/") + kRoi[side], QStringLiteral("ROI › ") + kRoiNames[side], 0, 1, side < 2 ? 0.0 : 1.0,
                [self, side] {
                    const double v[4] = {self->roi.left(), self->roi.top(), self->roi.right(), self->roi.bottom()};
                    return v[side];
                },
                [self, side](double x) {
                    double v[4] = {self->roi.left(), self->roi.top(), self->roi.right(), self->roi.bottom()};
                    v[side] = x;
                    const double minSize = 0.002;
                    if (side == 0) v[0] = std::min(v[0], v[2] - minSize);
                    if (side == 2) v[2] = std::max(v[2], v[0] + minSize);
                    if (side == 1) v[1] = std::min(v[1], v[3] - minSize);
                    if (side == 3) v[3] = std::max(v[3], v[1] + minSize);
                    self->roi = QRectF(QPointF(v[0], v[1]), QPointF(v[2], v[3])) & Layer::fullRoi();
                })
                .step(0.001);

        const QStringList roiModes{QStringLiteral("rectangle"), QStringLiteral("triangle"), QStringLiteral("quad")};
        add("roi/mode", "ROI › Shape", T::Choice).choices(utf8List(roiModes)).byDefault(pxs::convert::toValue(roiModes.front())).ramp(Parameter::Ramp::Cut)
            .bind(qget([self, roiModes] { return QVariant(roiModes.value(self->roiMode)); }),
                  qset([self, roiModes](const QVariant &v) { self->roiMode = std::max(0, int(roiModes.indexOf(v.toString()))); }));
        for (int point = 0; point < 4; ++point)
            for (int axis = 0; axis < 2; ++axis)
                num(QStringLiteral("roi/point/%1/%2").arg(point + 1).arg(axis ? "y" : "x"),
                    QStringLiteral("ROI › Point %1 %2").arg(point + 1).arg(axis ? "Y" : "X"),
                    0, 1, axis ? (point >= 2 ? 1 : 0) : (point == 1 || point == 2 ? 1 : 0),
                    [self, point, axis] { return axis ? self->roiPoints[point].y() : self->roiPoints[point].x(); },
                    [self, point, axis](double v) {
                        (axis ? self->roiPoints[point].ry() : self->roiPoints[point].rx()) = std::clamp(v, 0.0, 1.0);
                    }).step(0.001).pointComponent(axis);

        // Color: the section's switch, the balance, the colors removed and added (each with its switch)
        flag("color/enable", "Color › Enable", true, &color.enabled);
        const double T_ = ColorAdjust::kTempRange, N = ColorAdjust::kTintRange;
        num("temp", "Color › Temperature", -T_, T_, 0.0, [self] { return double(self->color.temp); },
            [self](double v) { self->color.temp = float(v); })
            .step(1);
        flag("temp/enable", "Color › Temperature Enable", true, &color.tempOn);
        num("tint", "Color › Tint", -N, N, 0.0, [self] { return double(self->color.tint); },
            [self](double v) { self->color.tint = float(v); })
            .step(0.1);
        flag("tint/enable", "Color › Tint Enable", true, &color.tintOn);
        for (int which = 0; which < 2; ++which) {
            const QString key = which ? QStringLiteral("remove") : QStringLiteral("add");
            const QString name = which ? QStringLiteral("Remove") : QStringLiteral("Add");
            for (int c = 0; c < 3; ++c)
                num(key + "/" + QChar("rgb"[c]), QStringLiteral("Color › %1 %2").arg(name).arg(QChar("RGB"[c])), 0, 1, 0.0,
                    [self, which, c] { return double((which ? self->color.remove : self->color.add)[c]); },
                    [self, which, c](double v) { (which ? self->color.remove : self->color.add)[c] = float(v); }).colorComponent(c);
            flag(key + "/enable", QStringLiteral("Color › %1 Enable").arg(name), true, which ? &color.removeOn : &color.addOn);
        }
        flag("mask/invert", "Color › Invert Mask", false, &color.maskInvert);
        flag("fx/enable", "FX › Enable", true, &effectsEnabled);
        flag("masks/enable", "Masks › Enable", true, &masksEnabled);
        if (!isViewport) {
            flag("composite/enable", "Composite › Enable", true, &compositeEnabled);
            flag("spatial/enable", "Spatial › Enable", true, &spatialEnabled);
        }
    }

    if (!isViewport && !isGroup && type != SourceType::Layer && picture) {
        add("source/color_space", "Source › Color Space", T::Choice)
            .choices(utf8List(sourceColorSpaceKeys())).byDefault("auto").animatable(false)
            .bind(qget([self] { return QVariant(self->sourceColorSpace); }),
                  qset([self](const QVariant &v) { self->sourceColorSpace = v.toString(); }));
    }
    if (isViewport) {
        add("output/input_space", "Output › Rendered Input Space", T::Choice)
            .choices(utf8List(outputColorSpaceKeys())).byDefault("srgb")
            .bind(qget([self] { return QVariant(self->outputInputSpace); }),
                  qset([self](const QVariant &v) { self->outputInputSpace = v.toString(); }));
        auto targets = outputColorSpaceKeys();
        targets.prepend("same");
        add("output/space", "Output › Color Space", T::Choice)
            .choices(utf8List(targets)).byDefault("same")
            .bind(qget([self] { return QVariant(self->outputSpace); }),
                  qset([self](const QVariant &v) { self->outputSpace = v.toString(); }));
        num("output/exposure", "Output › Exposure (EV)", -10, 10, 0,
            [self] { return self->outputExposure; }, [self](double v) { self->outputExposure = v; })
            .step(.01).animatable(false); // calibration belongs to the viewport, independent of cues
        // Warp: how far each corner of the output is pulled, in % of the output (its mesh is saved with the project)
        {
            Mapping *w = &warp;
            static const char *const kCorners[] = {"top_left", "top_right", "bottom_right", "bottom_left"};
            static const char *const kCornerNames[] = {"Top Left", "Top Right", "Bottom Right", "Bottom Left"};
            for (int k = 0; k < 4; ++k)
                for (int axis = 0; axis < 2; ++axis) {
                    const bool x = axis == 0;
                    num(QStringLiteral("warp/%1/%2").arg(QLatin1String(kCorners[k]), x ? "x" : "y"),
                        QStringLiteral("Spatial › Warp %1 %2 (%)").arg(QLatin1String(kCornerNames[k]), x ? "X" : "Y"), -100, 100, 0.0,
                        [w, k, x] { return (x ? w->pins[k].x() : w->pins[k].y()) * 100.0; },
                        [w, k, x](double v) {
                            (x ? w->pins[k].rx() : w->pins[k].ry()) = v / 100.0;
                            ++w->revision;
                        })
                        .limits(-1000, 1000)
                        .step(0.01).pointComponent(axis);
                }
        }
        // Flip and flop: what the projector shows, mirrored across or upside down
        flag("flip/x", "Spatial › Flip Horizontal", false, &flipX);
        flag("flip/y", "Spatial › Flip Vertical", false, &flipY);
        // Soft edge: the picture fades out towards a side, in pixels of the output, to blend into the next projector
        static const char *const kSoftSides[] = {"left", "right", "top", "bottom"};
        static const char *const kSoftNames[] = {"Left", "Right", "Top", "Bottom"};
        for (int k = 0; k < 4; ++k) {
            const QString base = QStringLiteral("soft_edge/%1/").arg(QLatin1String(kSoftSides[k]));
            const QString name = QStringLiteral("Spatial › Soft Edge %1 ").arg(QLatin1String(kSoftNames[k]));
            num(base + "width", name + "Width (px)", 0, 10000, 0.0, [self, k] { return self->softWidth[k]; },
                [self, k](double v) { self->softWidth[k] = v; })
                .limits(0, 100000)
                .step(1);
            num(base + "curve", name + "Curve", 0.2, 6, 2.0, [self, k] { return self->softCurve[k]; },
                [self, k](double v) { self->softCurve[k] = v; })
                .step(0.01);
        }
        num("soft_edge/gamma", "Spatial › Soft Edge Gamma", 1, 3, 2.2, [self] { return self->softGamma; },
            [self](double v) { self->softGamma = v; })
            .step(0.01);
        num("soft_edge/black", "Spatial › Soft Edge Black Level (%)", 0, 30, 0.0, [self] { return self->softBlack; },
            [self](double v) { self->softBlack = v; })
            .step(0.1);
        static const double kGuideDefault[3] = {0.2, 0.8, 1.0};
        for (int c = 0; c < 3; ++c)
            num(QStringLiteral("soft_edge/guide/") + QChar("rgb"[c]), QStringLiteral("Spatial › Soft Edge Guide ") + QChar("RGB"[c]), 0, 1,
                kGuideDefault[c], [self, c] { return self->guideColor[c]; }, [self, c](double v) { self->guideColor[c] = v; })
                .colorComponent(c);
    }

    // Playback: the media's (backwards below 0: it turns round where it is), or the pace of the shader's TIME
    if (audio) {
        if (audioEffects)
            for (const auto &effect : audioEffects->effects()) {
                const QString prefix = QStringLiteral("audio_fx/") + effect->id() + QStringLiteral("/");
                const QString label = QStringLiteral("Audio FX › ") + effect->name() + QStringLiteral(" › ");
                add(prefix + QStringLiteral("enabled"), label + QStringLiteral("Enabled"), T::Bool)
                    .byDefault(true)
                    .bind(qget([effect] { return QVariant(effect->enabled()); }),
                          qset([effect](const QVariant &v) { effect->setEnabled(v.toBool()); }));
                num(
                    prefix + QStringLiteral("wet"), label + QStringLiteral("Dry/Wet"), 0, 1, 1,
                    [effect] { return effect->wet(); }, [effect](double v) { effect->setWet(v); });
                const auto &controls = effect->parameters();
                for (size_t i = 0; i < controls.size(); ++i) {
                    const auto &p = controls[i];
                    num(
                        prefix + p.key, label + p.label, p.low, p.high, p.initial,
                        [effect, i] { return effect->value(int(i)); },
                        [effect, i](double v) { effect->setValue(int(i), v); });
                }
            }
        if (audioEffects)
            add(QStringLiteral("audio_fx/enable"), QStringLiteral("Audio FX › Enable"), T::Bool)
                .byDefault(true)
                .bind(qget([chain = audioEffects] { return QVariant(chain->enabled()); }),
                      qset([chain = audioEffects](const QVariant &v) { chain->setEnabled(v.toBool()); }));
        if (auto *synth = audio->generator()) {
            for (int i = 0; i < synth->parameterCount(); ++i) {
                const auto &p = synth->parameter(i);
                if (!synth->external() && i == AudioGenerator::Envelope) { // Faust's envelopes, by their names
                    add(QStringLiteral("synth/envelope"), QStringLiteral("Source › Synth › Envelope"), T::Choice)
                        .choices(utf8List(AudioGenerator::envelopeNames()))
                        .byDefault(pxs::convert::toValue(AudioGenerator::envelopeNames().value(0)))
                        .ramp(Parameter::Ramp::Cut)
                        .bind(qget([synth] { return QVariant(AudioGenerator::envelopeNames().value(int(synth->value(AudioGenerator::Envelope)))); }),
                              qset([synth](const QVariant &v) { synth->setValue(AudioGenerator::Envelope, std::max(0, int(AudioGenerator::envelopeNames().indexOf(v.toString())))); }));
                    continue;
                }
                num(
                    QStringLiteral("synth/") + p.key, QStringLiteral("Source › Synth › ") + p.label, p.low, p.high,
                    p.initial, [synth, i] { return synth->value(i); }, [synth, i](double v) { synth->setValue(i, v); });
            }
        }
        num("volume", "Source › Volume", 0, 2, 1.0, [self] { return double(self->volume); },
            [self](double v) { self->volume = float(v); });
        flag("mute", "Source › Mute", false, &muted);
    }
    if (hasTransport()) {
        num("speed", "Source › Speed", 0, 4, 1.0, [self] { return self->speed; }, [self](double v) { self->setSpeed(v); })
            .limits(-8, 8);
        add("play_mode", "Source › Play Mode", T::Choice)
            .choices({"oneshot", "loop", "pingpong", "stop"})
            .byDefault(pxs::convert::toValue(playModeKey(PlayMode::Loop)))
            .bind(qget([self] { return QVariant(playModeKey(self->mode)); }),
                  qset([self](const QVariant &v) { self->setPlayMode(playModeFromKey(v.toString())); }));
        // The played range, in seconds (out −1: the end of the media, whatever its length); set at once, not faded or
        // animated (each change repositions the media)
        const double d = std::max(0.0, duration()), hi = d > 0 ? d : 1e9;
        num("in", "Source › In (s)", 0, hi, 0.0, [self] { return self->inPoint; },
            [self](double v) { self->setInOut(v, self->outPoint); })
            .step(0.01)
            .ramp(Parameter::Ramp::Cut)
            .animatable(false);
        num("out", "Source › Out (s)", -1, hi, -1.0, [self] { return self->outPoint; },
            [self](double v) { self->setInOut(self->inPoint, v < 0 ? -1.0 : v); })
            .step(0.01)
            .ramp(Parameter::Ramp::Cut)
            .animatable(false);
        // Played or paused: held by the snapshots and the presets like any value (set at once). After the in / out
        // points: a recall that also changes them plays (or pauses) in the new range
        add("play", "Source › Play", T::Bool)
            .ramp(Parameter::Ramp::Cut)
            .byDefault(true)
            .bind(qget([self] { return QVariant(self->playing); }),
                  qset([self](const QVariant &v) {
                      const bool on = v.toBool();
                      if (on && !self->playing && self->atEnd()) startMedia(*self); // played to the end: from the start
                      self->playing = on;
                      if (on) self->ended = false;
                  }));
        // Back to the beginning (its out point backwards), played or paused as it was: an action (an event of a
        // timeline, OSC, a snapshot or a preset that holds it), not a value — a media played to its end in one shot starts again if it was playing
        add("rewind", "Source › Rewind", T::Trigger).bind(qget(nullptr), qset([self](const QVariant &) {
            self->ended = false;
            startMedia(*self);
        }));
        // To a time of the media (seconds), played or paused as it was: written by an interaction, an event of a
        // timeline, OSC; read back as Playhead below
        add("seek", "Source › Seek To (s)", T::Float)
            .range(0, hi)
            .ramp(Parameter::Ramp::Cut)
            .writeOnly()
            .bind(qget(nullptr), qset([self](const QVariant &v) { reposition(*self, v.toDouble(), self->dir); }));
        // Where it plays, driven: a curve, a random wave, an interaction (a Timecode it follows) writes it every frame. Unlike Seek To (an
        // action, once) it is a value: close to where the media is and moving as it plays, the media runs on; else it goes there, silent
        // (Engine::updateSource). Never saved, never in a snapshot or a preset (a state of the show)
        add("time", "Source › Time (s)", T::Float)
            .range(0, hi)
            .ramp(Parameter::Ramp::Cut)
            .transient()
            .animatable()
            .byDefault(0.0)
            .bind(qget([self] { return QVariant(self->position()); }),
                  qset([self](const QVariant &v) {
                      self->chase.target = v.toDouble();
                      self->chase.fresh = true;
                      self->chase.armed = true;
                  }));
        // Where it plays, read back for an Internal interaction to follow (never saved): in seconds of the media, and
        // from its in point (0) to its out point (1)
        // (its range: the played one, from the in point to the out point)
        const Timeline played = timeline();
        add("playhead", "Source › Playhead (s)", T::Float)
            .range(d > 0 ? played.lo() : 0, d > 0 ? played.hi() : 1)
            .readOnly()
            .bind(qget([self] { return QVariant(self->position()); }), qset(nullptr));
        add("progress", "Source › Progress", T::Float)
            .range(0, 1)
            .readOnly()
            .bind(qget([self] {
                const Timeline t = self->timeline();
                const double span = t.hi() - t.lo();
                return QVariant(span > 0 ? std::clamp((self->position() - t.lo()) / span, 0.0, 1.0) : 0.0);
            }), qset(nullptr));
    }

    // A Timecode generator's transport (its free run): played, paused, sought, its in / out points and play mode.
    // Values in seconds of timecode; set at once (each one repositions the clock). In a snapshot, the position of a
    // clock that plays there and plays already is left alone: it goes on (Engine::applyParams)
    if (tcClock) {
        // Keep the registry stable across configuration changes. Transport bindings resolve
        // the current clock so a recall can configure it and seek it in the same pass.
        auto clock = [self] { return self->tcClock; };
        if (engine && timecode) {
            auto config = [&](const QString &field, const QString &label, T type, const QVariant &def) -> Parameter & {
                return add("tc/" + field, "Timecode › " + label, type).byDefault(pxs::convert::toValue(def))
                    .ramp(Parameter::Ramp::Cut).animatable(false)
                    .bind(qget([self, field] { return self->timecode->toJson().value(field).toVariant(); }),
                          qset([self, field](const QVariant &value) {
                              QJsonObject settings = self->timecode->toJson();
                              settings[field] = QJsonValue::fromVariant(value);
                              const int row = t_layerBuild.layer == self ? kBuildSlot : self->engine->indexOfId(self->id);
                              self->engine->setLayerTimecode(row, TimecodeSettings::fromJson(settings));
                          }));
            };
            config("source", "Source", T::Choice, "internal").choices({"internal", "ltc", "mtc", "atc_ndi", "atc_decklink"});
            config("internal", "Clock", T::Choice, "time_of_day").choices({"time_of_day", "free_run"});
            config("rate", "Rate", T::Choice, "25").choices({"24", "25", "29.97df", "30"});
            config("offset", "Offset (frames)", T::Int, 0).range(-2592000, 2592000);
            config("input", "Input", T::Text, QString());
            config("output", "Output", T::Text, QStringLiteral("0"));
        }
        const double day = 24.0 * 3600.0;
        num("tc/in", "Timecode › In (s)", 0, day, 0.0, [clock] { return clock()->inPoint(); }, [clock](double v) { clock()->setInOut(v, clock()->outPoint()); })
            .step(0.04)
            .ramp(Parameter::Ramp::Cut)
            .animatable(false);
        num("tc/out", "Timecode › Out (s)", -1, day, -1.0, [clock] { return clock()->outPoint(); },
            [clock](double v) { clock()->setInOut(clock()->inPoint(), v < 0 ? -1.0 : v); })
            .step(0.04)
            .ramp(Parameter::Ramp::Cut)
            .animatable(false);
        add("tc/play_mode", "Timecode › Play Mode", T::Choice)
            .choices({"oneshot", "loop", "pingpong", "stop"})
            .byDefault(pxs::convert::toValue(QStringLiteral("loop")))
            .bind(qget([clock] { return QVariant(tcPlayModeKey(clock()->playMode())); }),
                  qset([clock](const QVariant &v) { clock()->setPlayMode(tcPlayModeFromKey(v.toString())); }));
        // What the clock shows, whatever its source (time of day, free run, LTC, MTC, ATC), offset included: seconds since 00:00:00:00. It is what
        // a sequence or a media follows (Position is the free run's transport only)
        add("tc/time", "Timecode › Time (s)", T::Float)
            .range(0, day)
            .readOnly()
            .bind(qget([clock] { return QVariant(clock()->shownSeconds()); }), qset(nullptr));
        num("tc/position", "Timecode › Position (s)", 0, day, 0.0, [clock] { return clock()->position(); }, [clock](double v) { clock()->seek(v); })
            .step(0.04)
            .ramp(Parameter::Ramp::Cut)
            .animatable(false);
        add("tc/play", "Timecode › Play", T::Bool)
            .ramp(Parameter::Ramp::Cut)
            .byDefault(true)
            .bind(qget([clock] { return QVariant(clock()->playing()); }), qset([clock](const QVariant &v) { clock()->setPlaying(v.toBool()); }));
        add("tc/rewind", "Timecode › Rewind", T::Trigger).bind(qget(nullptr), qset([clock](const QVariant &) { clock()->rewind(); }));
    }

    // A Countdown, Stopwatch or Clock generator: its settings, then its transport (countdown, stopwatch). Set at once,
    // not animated. In a snapshot, the elapsed time of one that runs there and runs already is left alone: it goes on
    // (Engine::applyParams). Its value and whether a countdown reached zero are read (an interaction can follow them)
    if (std::shared_ptr<ClockGenerator> c = clockGen) {
        ClockGenerator *k = c.get(); // the parameters are made again when the generator changes
        const ClockKind kind = k->kind();
        const ClockSettings def = ClockSettings::defaults(kind);
        auto setting = [&](const QString &path, const QString &label, T type, const QVariant &byDef,
                           std::function<QVariant(const ClockSettings &)> get,
                           std::function<void(ClockSettings &, const QVariant &)> set) -> Parameter & {
            return add(path, label, type)
                .ramp(Parameter::Ramp::Cut)
                .byDefault(pxs::convert::toValue(byDef))
                .bind(qget([k, get] { return get(k->settings()); }),
                      qset([k, set](const QVariant &v) { k->update([&](ClockSettings &s) { set(s, v); }); }));
        };
        auto secs = [&](const QString &path, const QString &label, double lo, double hi, double llo, double lhi, double byDef,
                        double ClockSettings::*m) -> Parameter & {
            return setting(path, label, T::Float, byDef, [m](const ClockSettings &s) { return QVariant(s.*m); },
                           [m](ClockSettings &s, const QVariant &v) { s.*m = v.toDouble(); })
                .range(lo, hi)
                .limits(llo, lhi)
                .step(0.1)
                .animatable(false);
        };
        auto text = [&](const QString &path, const QString &label, const QString &byDef, QString ClockSettings::*m) -> Parameter & {
            return setting(path, label, T::Text, byDef, [m](const ClockSettings &s) { return QVariant(s.*m); },
                           [m](ClockSettings &s, const QVariant &v) { s.*m = v.toString(); });
        };
        const double day = 24.0 * 3600.0, most = 100 * day;
        const QString name = clockKindName(kind);
        if (kind == ClockKind::Countdown) {
            setting("clock/target", name + " › Target", T::Choice, QStringLiteral("duration"),
                    [](const ClockSettings &s) {
                        return QVariant(s.target == ClockSettings::Target::TimeOfDay ? QStringLiteral("time_of_day")
                                                                                      : QStringLiteral("duration"));
                    },
                    [](ClockSettings &s, const QVariant &v) {
                        s.target = v.toString() == QLatin1String("time_of_day") ? ClockSettings::Target::TimeOfDay
                                                                                 : ClockSettings::Target::Duration;
                    })
                .choices({"duration", "time_of_day"});
            secs("clock/duration", name + " › Duration (s)", 0, day, 0, most, def.duration, &ClockSettings::duration).step(1);
            setting("clock/target_time", name + " › Target Time", T::Text, def.targetTime.toString(QStringLiteral("HH:mm:ss")),
                    [](const ClockSettings &s) { return QVariant(s.targetTime.toString(QStringLiteral("HH:mm:ss"))); },
                    [](ClockSettings &s, const QVariant &v) {
                        const QTime t = ClockGenerator::parseTime(v.toString());
                        if (t.isValid()) s.targetTime = t;
                    });
        }
        if (kind == ClockKind::Stopwatch)
            secs("clock/offset", name + " › Start At (s)", 0, day, -most, most, def.offset, &ClockSettings::offset).step(1);
        setting("clock/format", name + " › Format", T::Choice, def.format, [](const ClockSettings &s) { return QVariant(s.format); },
                [](ClockSettings &s, const QVariant &v) { s.format = v.toString(); })
            .choices(utf8List(kind == ClockKind::Clock ? ClockGenerator::clockFormats() : ClockGenerator::durationFormats()));
        text("clock/custom_format", name + " › Custom Format", QString(), &ClockSettings::customFormat);
        if (kind != ClockKind::Clock)
            setting("clock/fps", name + " › Frames per Second", T::Int, def.fps, [](const ClockSettings &s) { return QVariant(s.fps); },
                    [](ClockSettings &s, const QVariant &v) { s.fps = std::clamp(v.toInt(), 1, 1000); })
                .range(1, 120)
                .limits(1, 1000);
        if (kind == ClockKind::Countdown) {
            static const char *const kZero[] = {"stop", "text", "overtime"};
            setting("clock/at_zero", name + " › At Zero", T::Choice, QStringLiteral("stop"),
                    [](const ClockSettings &s) { return QVariant(QString::fromLatin1(kZero[int(s.atZero)])); },
                    [](ClockSettings &s, const QVariant &v) {
                        for (int z = 0; z < 3; ++z)
                            if (v.toString() == QLatin1String(kZero[z])) s.atZero = ClockSettings::AtZero(z);
                    })
                .choices({"stop", "text", "overtime"});
            text("clock/zero_text", name + " › Text at Zero", def.zeroText, &ClockSettings::zeroText);
            for (int q = 0; q < 4; ++q) {
                const QColor &dc = def.overtimeColor;
                const double d = q == 0 ? dc.redF() : q == 1 ? dc.greenF() : q == 2 ? dc.blueF() : dc.alphaF();
                setting(QStringLiteral("clock/overtime_color/") + QChar("rgba"[q]), name + " › Overtime Color " + QChar("RGBA"[q]),
                        T::Float, d,
                        [q](const ClockSettings &s) {
                            const QColor &x = s.overtimeColor;
                            return QVariant(q == 0 ? x.redF() : q == 1 ? x.greenF() : q == 2 ? x.blueF() : x.alphaF());
                        },
                        [q](ClockSettings &s, const QVariant &v) {
                            QColor &x = s.overtimeColor;
                            const float f = float(std::clamp(v.toDouble(), 0.0, 1.0));
                            if (q == 0) x.setRedF(f);
                            else if (q == 1) x.setGreenF(f);
                            else if (q == 2) x.setBlueF(f);
                            else x.setAlphaF(f);
                        })
                    .range(0, 1)
                    .colorComponent(q);
            }
        }
        if (kind == ClockKind::Clock) {
            setting("clock/seconds", name + " › Seconds", T::Bool, def.seconds, [](const ClockSettings &s) { return QVariant(s.seconds); },
                    [](ClockSettings &s, const QVariant &v) { s.seconds = v.toBool(); });
            setting("clock/date", name + " › Date", T::Bool, def.date, [](const ClockSettings &s) { return QVariant(s.date); },
                    [](ClockSettings &s, const QVariant &v) { s.date = v.toBool(); });
        }
        if (kind != ClockKind::Stopwatch) text("clock/zone", name + " › Time Zone", QString(), &ClockSettings::zone);
        if (k->hasTransport()) {
            // Where it is, then whether it runs: a recall that also sets where it is starts (or holds) it from there
            num("clock/elapsed", name + " › Elapsed (s)", 0, day, 0.0, [k] { return k->elapsed(); }, [k](double v) { k->setElapsed(v); })
                .limits(0, most)
                .step(0.1)
                .ramp(Parameter::Ramp::Cut)
                .animatable(false);
            add("clock/play", name + " › Run", T::Bool)
                .ramp(Parameter::Ramp::Cut)
                .byDefault(false)
                .bind(qget([k] { return QVariant(k->running()); }), qset([k](const QVariant &v) { k->setRunning(v.toBool()); }));
            // From its start, running: an action a snapshot or a preset can hold, as a media's rewind
            add("clock/rewind", name + " › Rewind", T::Trigger).bind(qget(nullptr), qset([k](const QVariant &) { k->rewind(); }));
            add("clock/start", name + " › Start", T::Trigger).bind(qget(nullptr), qset([k](const QVariant &) { k->start(); }));
            add("clock/pause", name + " › Pause", T::Trigger).bind(qget(nullptr), qset([k](const QVariant &) { k->pause(); }));
            add("clock/reset", name + " › Reset", T::Trigger).bind(qget(nullptr), qset([k](const QVariant &) { k->reset(); }));
        }
        add("clock/value", name + " › Value (s)", T::Float)
            .range(kind == ClockKind::Countdown ? -day : 0, day)
            .limits(-most, most)
            .readOnly()
            .bind(qget([k] { return QVariant(k->value()); }), qset(nullptr));
        if (kind == ClockKind::Countdown)
            add("clock/zero", name + " › Zero Reached", T::Bool).readOnly().bind(qget([k] { return QVariant(k->finished()); }), qset(nullptr));
    }

    // Text generator
    if (isText()) {
        TextSource *t = &text;
        auto textNum = [&](const QString &path, const QString &label, double lo, double hi, double llo, double lhi, double def,
                           float TextSource::*m) -> Parameter & {
            return num(path, label, lo, hi, def, [t, m] { return m ? double(t->*m) : double(t->size); },
                       [t, m](double v) {
                           if (m) t->*m = float(v);
                           else t->size = int(std::lround(v));
                       })
                .limits(llo, lhi);
        };
        const TextSource def;
        add("text/content", "Text › Content", T::Text)
            .ramp(Parameter::Ramp::Typed)
            .byDefault(pxs::convert::toValue(QString()))
            .bind(qget([t] { return QVariant(t->content); }), qset([t](const QVariant &v) { t->content = v.toString(); }));
        add("text/font", "Text › Font", T::Text).byDefault(pxs::convert::toValue(def.font)).bind(qget([t] { return QVariant(t->font); }), qset([t](const QVariant &v) {
            t->font = v.toString().isEmpty() ? QStringLiteral("Arial") : v.toString();
        }));
        static const char *const kH[] = {"left", "center", "right", "justify"};
        static const Qt::AlignmentFlag kHF[] = {Qt::AlignLeft, Qt::AlignHCenter, Qt::AlignRight, Qt::AlignJustify};
        static const char *const kV[] = {"top", "middle", "bottom"};
        static const Qt::AlignmentFlag kVF[] = {Qt::AlignTop, Qt::AlignVCenter, Qt::AlignBottom};
        add("text/align", "Text › Align", T::Choice)
            .choices({"left", "center", "right", "justify"})
            .byDefault(pxs::convert::toValue(QStringLiteral("center")))
            .bind(
                qget([t] {
                    for (int k = 0; k < 4; ++k)
                        if (t->align & kHF[k]) return QVariant(QString::fromLatin1(kH[k]));
                    return QVariant(QStringLiteral("left"));
                }),
                qset([t](const QVariant &v) {
                    for (int k = 0; k < 4; ++k)
                        if (v.toString() == QLatin1String(kH[k])) t->align = Qt::Alignment((t->align & Qt::AlignVertical_Mask) | kHF[k]);
                }));
        add("text/v_align", "Text › Vertical Align", T::Choice)
            .choices({"top", "middle", "bottom"})
            .byDefault(pxs::convert::toValue(QStringLiteral("middle")))
            .bind(
                qget([t] {
                    for (int k = 0; k < 3; ++k)
                        if (t->align & kVF[k]) return QVariant(QString::fromLatin1(kV[k]));
                    return QVariant(QStringLiteral("top"));
                }),
                qset([t](const QVariant &v) {
                    for (int k = 0; k < 3; ++k)
                        if (v.toString() == QLatin1String(kV[k])) t->align = Qt::Alignment((t->align & Qt::AlignHorizontal_Mask) | kVF[k]);
                }));
        if (!clockGen && !tcClock) { // written as by a pen
            num("text/write/progress", "Text › Writing", 0, 1, def.writeProgress, [t] { return double(t->writeProgress); },
                [t](double v) { t->writeProgress = float(std::clamp(v, 0.0, 1.0)); });
            num("text/write/duration", "Text › Writing Time (s)", 0.05, 120, def.writeDuration, [t] { return double(t->writeDuration); },
                [t](double v) { t->writeDuration = float(std::clamp(v, 0.05, 3600.0)); })
                .limits(0.05, 3600)
                .step(0.1)
                .animatable(false)
                .ramp(Parameter::Ramp::Cut);
            add("text/write/start", "Text › Write", T::Trigger).bind(qget(nullptr), qset([t](const QVariant &) { // from the start
                t->writeProgress = 0;
                t->writePlaying = true;
            }));
            add("text/write/pause", "Text › Pause Writing", T::Trigger).bind(qget(nullptr), qset([t](const QVariant &) { t->writePlaying = false; }));
            add("text/write/resume", "Text › Resume Writing", T::Trigger).bind(qget(nullptr), qset([t](const QVariant &) {
                if (t->writeProgress < 1.0f) t->writePlaying = true;
            }));
            add("text/write/reset", "Text › Reset Writing", T::Trigger).bind(qget(nullptr), qset([t](const QVariant &) { // nothing written, ready
                t->writePlaying = false;
                t->writeProgress = 0;
            }));
        }
        flag("text/bold", "Text › Bold", def.bold, &text.bold);
        flag("text/italic", "Text › Italic", def.italic, &text.italic);
        flag("text/underline", "Text › Underline", def.underline, &text.underline);
        flag("text/strike", "Text › Strikethrough", def.strike, &text.strike);
        for (int axis = 0; axis < 2; ++axis) { // the size of its picture
            int TextSource::*f = axis ? &TextSource::height : &TextSource::width;
            add(axis ? "text/height" : "text/width", axis ? "Text › Height (px)" : "Text › Width (px)", T::Int)
                .range(1, 16384)
                .ramp(Parameter::Ramp::Cut)
                .byDefault(axis ? def.height : def.width)
                .bind(qget([t, f] { return QVariant(t->*f); }), qset([t, f](const QVariant &v) { t->*f = std::clamp(v.toInt(), 1, 16384); }));
        }
        textNum("text/size", "Text › Size (px)", 1, 400, 1, 1000, def.size, nullptr).step(1);
        textNum("text/line_height", "Text › Line Height", 0.5, 3, 0.1, 10, def.lineHeight, &TextSource::lineHeight);
        textNum("text/letter_spacing", "Text › Letter Spacing (px)", -20, 100, -200, 500, def.letterSpacing, &TextSource::letterSpacing)
            .step(0.5);
        textNum("text/outline/width", "Text › Outline (px)", 0, 40, 0, 200, def.outline, &TextSource::outline).step(0.5);
        flag("text/shadow/enable", "Text › Shadow", def.shadow, &text.shadow);
        textNum("text/shadow/x", "Text › Shadow X (px)", -100, 100, -2000, 2000, def.shadowX, &TextSource::shadowX).step(1);
        textNum("text/shadow/y", "Text › Shadow Y (px)", -100, 100, -2000, 2000, def.shadowY, &TextSource::shadowY).step(1);
        struct Col {
            const char *path, *label;
            QColor TextSource::*member;
            QColor def;
        };
        for (const Col &c : {Col{"text/color", "Text › Color", &TextSource::color, def.color},
                             Col{"text/outline/color", "Text › Outline Color", &TextSource::outlineColor, def.outlineColor},
                             Col{"text/shadow/color", "Text › Shadow Color", &TextSource::shadowColor, def.shadowColor}})
            for (int k = 0; k < 4; ++k) {
                QColor TextSource::*m = c.member;
                const double d = k == 0 ? c.def.redF() : k == 1 ? c.def.greenF() : k == 2 ? c.def.blueF() : c.def.alphaF();
                num(QString::fromLatin1(c.path) + "/" + QChar("rgba"[k]), QString::fromUtf8(c.label) + " " + QChar("RGBA"[k]), 0, 1, d,
                    [t, m, k] {
                        const QColor &q = t->*m;
                        return k == 0 ? q.redF() : k == 1 ? q.greenF() : k == 2 ? q.blueF() : q.alphaF();
                    },
                    [t, m, k](double v) {
                        QColor &q = t->*m;
                        if (k == 0) q.setRedF(float(v));
                        else if (k == 1) q.setGreenF(float(v));
                        else if (k == 2) q.setBlueF(float(v));
                        else q.setAlphaF(float(v));
                    }).colorComponent(k);
            }
    }

    // 3D (Model3D.h): a scene's camera, ambient light, background and exposure; a model's place; a light
    auto f3 = [&](const QString &path, const QString &label, double lo, double hi, double def, float *field) -> Parameter & {
        return num(path, label, lo, hi, def, [field] { return double(*field); }, [field](double v) { *field = float(v); });
    };
    const QStringList xyz{QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("z")}, XYZ{QStringLiteral("X"), QStringLiteral("Y"), QStringLiteral("Z")};
    // One 3D FX of this layer (Layer::fx3d): its parameters are "fx3d/<id>/…", reached by its id so they stay with it when
    // the list changes. Its label says which it is when a kind comes several times ("Bend", "Bend 2")
    const auto fx3dParameters = [&](const Fx3dEntry &entry, int ordinal) {
        const quint64 id = entry.id;
        const QString at = QStringLiteral("fx3d/%1/").arg(id);
        const QString name = ordinal > 1 ? QStringLiteral("%1 %2").arg(fx3dName(entry.kind)).arg(ordinal) : fx3dName(entry.kind);
        const Fx3dSettings d = Fx3dSettings::defaults(entry.kind);
        add(at + QStringLiteral("enabled"), name + QStringLiteral(" › Enabled"), T::Bool)
            .byDefault(true)
            .ramp(Parameter::Ramp::Cut)
            .bind(qget([self, id] { const Fx3dEntry *e = self->fx3dById(id); return QVariant(e && e->enabled); }),
                  qset([self, id](const QVariant &v) { if (Fx3dEntry *e = self->fx3dById(id)) e->enabled = v.toBool(); }));
        const auto number = [&](const QString &key, const QString &label, double lo, double hi, float Fx3dSettings::*field, double step = 0.01) -> Parameter & {
            return add(at + key, name + QStringLiteral(" › ") + label, T::Float)
                .range(lo, hi)
                .byDefault(double(d.*field))
                .step(step)
                .bind(qget([self, id, field] { const Fx3dEntry *e = self->fx3dById(id); return QVariant(e ? double(e->s.*field) : 0.0); }),
                      qset([self, id, field](const QVariant &v) { if (Fx3dEntry *e = self->fx3dById(id)) e->s.*field = float(v.toDouble()); }));
        };
        const auto choice = [&](const QString &key, const QString &label, const QStringList &names, int Fx3dSettings::*field) -> Parameter & {
            return add(at + key, name + QStringLiteral(" › ") + label, T::Choice)
                .choices(utf8List(names))
                .byDefault(pxs::convert::toValue(names.value(d.*field)))
                .ramp(Parameter::Ramp::Cut)
                .bind(qget([self, id, field, names] { const Fx3dEntry *e = self->fx3dById(id); return QVariant(names.value(e ? e->s.*field : 0)); }),
                      qset([self, id, field, names](const QVariant &v) { if (Fx3dEntry *e = self->fx3dById(id)) e->s.*field = std::max(0, int(names.indexOf(v.toString()))); }));
        };
        static const QStringList kAxes{QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("z")}; // a choice's keys are lower case
        switch (entry.kind) {
        case Fx3d::Displace:
            number(QStringLiteral("amount"), QStringLiteral("Amount"), -2, 2, &Fx3dSettings::amount);
            number(QStringLiteral("mid"), QStringLiteral("Neutral Level"), 0, 1, &Fx3dSettings::mid);
            break;
        case Fx3d::Bend: number(QStringLiteral("amount"), QStringLiteral("Amount (°)"), -360, 360, &Fx3dSettings::amount, 0.1); break;
        case Fx3d::Twist:
            number(QStringLiteral("angle"), QStringLiteral("Angle (°, end to end)"), -720, 720, &Fx3dSettings::angle, 0.1).ramp(Parameter::Ramp::Angle);
            choice(QStringLiteral("axis"), QStringLiteral("Around Axis"), kAxes, &Fx3dSettings::axis);
            break;
        case Fx3d::Taper:
            number(QStringLiteral("amount"), QStringLiteral("Amount"), -1, 1, &Fx3dSettings::amount);
            choice(QStringLiteral("axis"), QStringLiteral("Along Axis"), kAxes, &Fx3dSettings::axis);
            break;
        case Fx3d::Wave:
            number(QStringLiteral("amount"), QStringLiteral("Amplitude"), 0, 1, &Fx3dSettings::amount, 0.001);
            number(QStringLiteral("length"), QStringLiteral("Length"), 0.02, 4, &Fx3dSettings::length);
            number(QStringLiteral("phase"), QStringLiteral("Phase (turns)"), -100, 100, &Fx3dSettings::phase);
            choice(QStringLiteral("axis"), QStringLiteral("Travels Along Axis"), kAxes, &Fx3dSettings::axis);
            break;
        case Fx3d::Noise: {
            static const QStringList kInterp{QStringLiteral("none (sharp)"), QStringLiteral("linear"), QStringLiteral("smooth")};
            number(QStringLiteral("amount"), QStringLiteral("Amount"), 0, 1, &Fx3dSettings::amount, 0.001);
            number(QStringLiteral("scale"), QStringLiteral("Scale (features per size)"), 0.1, 20, &Fx3dSettings::scale);
            number(QStringLiteral("rate"), QStringLiteral("Changes per Second (0: still)"), 0, 60, &Fx3dSettings::rate);
            choice(QStringLiteral("interp"), QStringLiteral("From One Value to the Next"), kInterp, &Fx3dSettings::interp);
            number(QStringLiteral("phase"), QStringLiteral("Phase (steps)"), -1000, 1000, &Fx3dSettings::phase);
            add(at + QStringLiteral("seed"), name + QStringLiteral(" › Seed"), T::Int).range(0, 99999).byDefault(1).ramp(Parameter::Ramp::Cut)
                .bind(qget([self, id] { const Fx3dEntry *e = self->fx3dById(id); return QVariant(e ? e->s.seed : 1); }),
                      qset([self, id](const QVariant &v) { if (Fx3dEntry *e = self->fx3dById(id)) e->s.seed = std::clamp(v.toInt(), 0, 99999); }));
            break;
        }
        case Fx3d::Transform:
            for (int a = 0; a < 3; ++a) {
                const QString axis = QString(QChar("xyz"[a])), axisName = QString(QChar("XYZ"[a]));
                add(at + QStringLiteral("position/") + axis, name + QStringLiteral(" › Position ") + axisName, T::Float).range(-10, 10).byDefault(0.0).step(0.01)
                    .bind(qget([self, id, a] { const Fx3dEntry *e = self->fx3dById(id); return QVariant(e ? double(e->s.move[size_t(a)]) : 0.0); }),
                          qset([self, id, a](const QVariant &v) { if (Fx3dEntry *e = self->fx3dById(id)) e->s.move[size_t(a)] = float(v.toDouble()); }));
                add(at + QStringLiteral("rotation/") + axis, name + QStringLiteral(" › Rotation ") + axisName, T::Float).range(-180, 180).byDefault(0.0).step(0.1)
                    .ramp(Parameter::Ramp::Angle)
                    .bind(qget([self, id, a] { const Fx3dEntry *e = self->fx3dById(id); return QVariant(e ? double(e->s.turn[size_t(a)]) : 0.0); }),
                          qset([self, id, a](const QVariant &v) { if (Fx3dEntry *e = self->fx3dById(id)) e->s.turn[size_t(a)] = float(v.toDouble()); }));
                add(at + QStringLiteral("scale/") + axis, name + QStringLiteral(" › Scale ") + axisName, T::Float).range(0.01, 10).byDefault(1.0).step(0.01)
                    .bind(qget([self, id, a] { const Fx3dEntry *e = self->fx3dById(id); return QVariant(e ? double(e->s.size[size_t(a)]) : 1.0); }),
                          qset([self, id, a](const QVariant &v) { if (Fx3dEntry *e = self->fx3dById(id)) e->s.size[size_t(a)] = float(v.toDouble()); }));
            }
            break;
        case Fx3d::Duplicate: {
            static const QStringList kAlign{QStringLiteral("as it is"), QStringLiteral("turned along the path")};
            choice(QStringLiteral("align"), QStringLiteral("Copies"), kAlign, &Fx3dSettings::align);
            number(QStringLiteral("scale"), QStringLiteral("Copy Size"), 0.01, 4, &Fx3dSettings::scale).limits(0.001, 100);
            number(QStringLiteral("random_scale"), QStringLiteral("Size Variation"), 0, 1, &Fx3dSettings::randomScale);
            number(QStringLiteral("random_rotation"), QStringLiteral("Turn Variation (°)"), 0, 180, &Fx3dSettings::randomRotation, 0.1);
            add(at + QStringLiteral("seed"), name + QStringLiteral(" › Seed"), T::Int).range(0, 99999).byDefault(1).ramp(Parameter::Ramp::Cut)
                .bind(qget([self, id] { const Fx3dEntry *e = self->fx3dById(id); return QVariant(e ? e->s.seed : 1); }),
                      qset([self, id](const QVariant &v) { if (Fx3dEntry *e = self->fx3dById(id)) e->s.seed = std::clamp(v.toInt(), 0, 99999); }));
            break;
        }
        case Fx3d::Spin:
            number(QStringLiteral("speed"), QStringLiteral("Speed (turns/s)"), -10, 10, &Fx3dSettings::speed, 0.001);
            number(QStringLiteral("angle"), QStringLiteral("Start Angle (°)"), -360, 360, &Fx3dSettings::angle, 0.1).ramp(Parameter::Ramp::Angle);
            choice(QStringLiteral("axis"), QStringLiteral("Around Axis"), kAxes, &Fx3dSettings::axis);
            choice(QStringLiteral("pivot"), QStringLiteral("Around"), QStringList{QStringLiteral("its own centre"), QStringLiteral("a point")}, &Fx3dSettings::align);
            for (int a = 0; a < 3; ++a) {
                const QString axis = QString(QChar("xyz"[a])), axisName = QString(QChar("XYZ"[a]));
                add(at + QStringLiteral("point/") + axis, name + QStringLiteral(" › Point ") + axisName, T::Float).range(-10, 10).byDefault(0.0).step(0.01)
                    .bind(qget([self, id, a] { const Fx3dEntry *e = self->fx3dById(id); return QVariant(e ? double(e->s.move[size_t(a)]) : 0.0); }),
                          qset([self, id, a](const QVariant &v) { if (Fx3dEntry *e = self->fx3dById(id)) e->s.move[size_t(a)] = float(v.toDouble()); }));
            }
            break;
        case Fx3d::FollowPath:
            number(QStringLiteral("position"), QStringLiteral("Position"), 0, 1, &Fx3dSettings::position, 0.001);
            number(QStringLiteral("speed"), QStringLiteral("Speed (turns/s)"), -2, 2, &Fx3dSettings::speed, 0.001);
            add(at + QStringLiteral("orient"), name + QStringLiteral(" › Turned Along It"), T::Bool).byDefault(false).ramp(Parameter::Ramp::Cut)
                .bind(qget([self, id] { const Fx3dEntry *e = self->fx3dById(id); return QVariant(e && e->s.orient); }),
                      qset([self, id](const QVariant &v) { if (Fx3dEntry *e = self->fx3dById(id)) e->s.orient = v.toBool(); }));
            break;
        }
    };
    if (scene3d) {
        SceneSettings *sc = &scene;
        const SceneSettings d;
        f3("camera/distance", "Camera › Distance", 0.1, 50, d.distance, &sc->distance).step(0.01);
        f3("camera/yaw", "Camera › Yaw (°)", -180, 180, d.yaw, &sc->yaw).step(0.1).ramp(Parameter::Ramp::Angle);
        f3("camera/pitch", "Camera › Pitch (°)", -89, 89, d.pitch, &sc->pitch).step(0.1);
        f3("camera/fov", "Camera › Field of View (°)", 5, 150, d.fov, &sc->fov).step(0.1);
        for (int a = 0; a < 3; ++a)
            f3("camera/target/" + xyz[a], "Camera › Target " + XYZ[a], -10, 10, 0, &sc->target[size_t(a)]).step(0.01);
        for (int c = 0; c < 3; ++c)
            f3(QStringLiteral("scene/ambient/") + QChar("rgb"[c]), QStringLiteral("Scene › Ambient ") + QChar("RGB"[c]), 0, 1, 1,
               &sc->ambient[size_t(c)]).colorComponent(c);
        f3("scene/ambient_intensity", "Scene › Ambient Intensity", 0, 5, d.ambientIntensity, &sc->ambientIntensity).step(0.01);
        f3("scene/exposure", "Scene › Exposure", 0, 10, d.exposure, &sc->exposure).step(0.01);
        f3("scene/studio", "Scene › Studio Light", 0, 5, d.studio, &sc->studio).step(0.01);
        f3("scene/ao", "Scene › Contact Shadows", 0, 3, d.ao, &sc->ao).step(0.01);
        f3("scene/ao_radius", "Scene › Contact Shadows Reach", 0.01, 5, d.aoRadius, &sc->aoRadius).step(0.01);
        f3("scene/reflections", "Scene › Reflections", 0, 1, d.reflections, &sc->reflections).step(0.01);
        f3("scene/glow", "Look › Glow", 0, 5, d.glow, &sc->glow).step(0.01);
        f3("scene/glow_threshold", "Look › Glow Threshold", 0, 10, d.glowThreshold, &sc->glowThreshold).step(0.01);
        f3("scene/glow_size", "Look › Glow Size", 0, 1, d.glowSize, &sc->glowSize).step(0.01);
        f3("scene/contrast", "Look › Contrast", 0, 2, d.contrast, &sc->contrast).step(0.01);
        f3("scene/saturation", "Look › Saturation", 0, 2, d.saturation, &sc->saturation).step(0.01);
        f3("scene/temperature", "Look › Temperature", -1, 1, d.temperature, &sc->temperature).step(0.01);
        f3("scene/vignette", "Look › Vignette", 0, 1, d.vignette, &sc->vignette).step(0.01);
        f3("scene/fog/density", "Fog › Density", 0, 2, d.fogDensity, &sc->fogDensity).step(0.001);
        f3("scene/fog/base", "Fog › Height", -20, 20, d.fogBase, &sc->fogBase).step(0.01);
        f3("scene/fog/falloff", "Fog › Thinning Above", 0, 5, d.fogFalloff, &sc->fogFalloff).step(0.01);
        f3("scene/fog/reach", "Fog › Reach", 0.1, 200, d.fogReach, &sc->fogReach).step(0.1);
        for (int c = 0; c < 3; ++c)
            f3(QStringLiteral("scene/fog/color/") + QChar("rgb"[c]), QStringLiteral("Fog › Color ") + QChar("RGB"[c]), 0, 1,
               d.fogColor[size_t(c)], &sc->fogColor[size_t(c)]).colorComponent(c);
        for (int c = 0; c < 4; ++c)
            f3(QStringLiteral("scene/background/") + QChar("rgba"[c]), QStringLiteral("Scene › Background ") + QChar("RGBA"[c]), 0, 1, 0,
               &sc->background[size_t(c)]).colorComponent(c);
        f3("scene/environment/intensity", "Environment › Intensity", 0, 10, d.envIntensity, &sc->envIntensity).step(0.01);
        f3("scene/environment/rotation", "Environment › Rotation (°)", -180, 180, 0, &sc->envRotation).step(0.1).ramp(Parameter::Ramp::Angle);
        flag("scene/environment/show", "Environment › Shown Behind", false, &sc->envShow).ramp(Parameter::Ramp::Cut);
        f3("scene/environment/blur", "Environment › Blur", 0, 1, 0, &sc->envBlur).step(0.01);
    }
    if (merge3d) { // where all it holds is in the scene
        ModelPlacement *mp = &modelPlacement;
        for (int a = 0; a < 3; ++a)
            f3("merge/position/" + xyz[a], "Merge 3D › Position " + XYZ[a], -10, 10, 0, &mp->position[size_t(a)]).step(0.01).limits(-10000, 10000);
        for (int a = 0; a < 3; ++a)
            f3("merge/rotation/" + xyz[a], "Merge 3D › Rotation " + XYZ[a] + " (°)", -180, 180, 0, &mp->rotation[size_t(a)]).step(0.1).ramp(Parameter::Ramp::Angle);
        f3("merge/scale/all", "Merge 3D › Scale", 0.01, 10, 1, &mp->scale).step(0.01).limits(0.001, 1000);
        for (int a = 0; a < 3; ++a)
            f3("merge/scale/" + xyz[a], "Merge 3D › Scale " + XYZ[a], 0.01, 10, 1, &mp->axisScale[size_t(a)]).step(0.01).limits(0.001, 1000);
    }
    if (type == SourceType::Model) {
        ModelPlacement *mp = &modelPlacement;
        flag("model/fit", "Model › Fit (centered, unit size)", true, &mp->fit).ramp(Parameter::Ramp::Cut);
        for (int a = 0; a < 3; ++a)
            f3("model/position/" + xyz[a], "Model › Position " + XYZ[a], -10, 10, 0, &mp->position[size_t(a)]).step(0.01);
        for (int a = 0; a < 3; ++a)
            f3("model/rotation/" + xyz[a], "Model › Rotation " + XYZ[a] + " (°)", -180, 180, 0, &mp->rotation[size_t(a)])
                .step(0.1)
                .ramp(Parameter::Ramp::Angle);
        f3("model/scale/all", "Model › Scale", 0.01, 10, 1, &mp->scale).step(0.01);
        flag("model/unlit", "Model › Unlit (its picture as it is)", false, &mp->unlit).ramp(Parameter::Ramp::Cut);
        static const QStringList kShading{QStringLiteral("as made"), QStringLiteral("smooth"), QStringLiteral("flat")};
        add("model/shading", "Model › Shading", T::Choice)
            .choices(utf8List(kShading))
            .byDefault(pxs::convert::toValue(kShading.value(0)))
            .ramp(Parameter::Ramp::Cut)
            .bind(qget([mp] { return QVariant(kShading.value(mp->shading)); }),
                  qset([mp](const QVariant &v) { mp->shading = std::max(0, int(kShading.indexOf(v.toString()))); }));
        add("model/detail", "Model › Mesh Detail", T::Int)
            .range(1, 8)
            .byDefault(1)
            .ramp(Parameter::Ramp::Cut)
            .bind(qget([mp] { return QVariant(mp->detail); }), qset([mp](const QVariant &v) { mp->detail = std::clamp(v.toInt(), 1, 8); }));
        if (instanceOf) // an Instance: its original's material, or its own colours
            flag("model/instance/own_material", "Instance › Own Material", false, &instanceOwnMaterial).ramp(Parameter::Ramp::Cut);
        if (instanceOf || material || (model && model->isPrimitive())) {
            auto *shared = instanceOf ? nullptr : material.get();
            for (int c = 0; c < 3; ++c)
                f3(QStringLiteral("model/material/color/") + QChar("rgb"[c]), QStringLiteral("Material › Color ") + QChar("RGB"[c]), 0, 1,
                   0.8, shared ? &shared->color[size_t(c)] : &mp->color[size_t(c)]).colorComponent(c);
            f3("model/material/metal", "Material › Metal", 0, 1, 0, shared ? &shared->metal : &mp->metal).step(0.01);
            f3("model/material/rough", "Material › Roughness", 0, 1, 0.6, shared ? &shared->rough : &mp->rough).step(0.01);
        }
        for (int a = 0; a < 3; ++a)
            f3("model/scale/" + xyz[a], "Model › Scale " + XYZ[a], 0.01, 10, 1, &mp->axisScale[size_t(a)]).step(0.01).limits(-100, 100);
    }
    if (type == SourceType::Model || type == SourceType::Camera || type == SourceType::Light || merge3d) { // 3D FX
        std::array<int, kFx3dCount> seen{};
        for (const Fx3dEntry &entry : fx3d) fx3dParameters(entry, ++seen[size_t(entry.kind)]);
    }
    if (type == SourceType::Camera) {
        CameraSettings *cm = &camera;
        const CameraSettings d;
        ModelPlacement *mp = &modelPlacement;
        for (int a = 0; a < 3; ++a)
            f3("camera3d/position/" + xyz[a], "Camera › Position " + XYZ[a], -20, 20, a == 0 ? 3 : a == 1 ? 2 : 4,
               &mp->position[size_t(a)]).step(0.01).limits(-10000, 10000);
        f3("camera3d/fov", "Camera › Field of View (°)", 5, 150, d.fov, &cm->fov).step(0.1);
        flag("camera3d/lookat", "Look At › On", d.lookAt, &cm->lookAt).ramp(Parameter::Ramp::Cut);
        for (int a = 0; a < 3; ++a)
            f3("camera3d/lookpoint/" + xyz[a], "Look At › Point " + XYZ[a], -20, 20, 0, &cm->lookPoint[size_t(a)]).step(0.01);
        f3("camera3d/yaw", "Camera › Yaw (°, without Look At)", -180, 180, d.yaw, &cm->yaw).step(0.1).ramp(Parameter::Ramp::Angle);
        f3("camera3d/pitch", "Camera › Pitch (°, without Look At)", -89, 89, d.pitch, &cm->pitch).step(0.1);
    }
    if (type == SourceType::Path) {
        Path3D *sh = &path3d;
        const Path3D d;
        ModelPlacement *mp = &modelPlacement;
        static const QStringList kinds = Path3D::kindNames();
        add("path/kind", "Path › Kind", T::Choice)
            .choices(utf8List(kinds))
            .byDefault(pxs::convert::toValue(kinds.value(d.kind)))
            .ramp(Parameter::Ramp::Cut)
            .bind(qget([sh] { return QVariant(kinds.value(sh->kind)); }),
                  qset([sh](const QVariant &v) { sh->kind = std::max(0, int(kinds.indexOf(v.toString()))); }));
        const auto count = [&](const QString &path, const QString &label, int lo, int hi, int def, int *field) {
            add(path, label, T::Int).range(lo, hi).byDefault(def).ramp(Parameter::Ramp::Cut)
                .bind(qget([field] { return QVariant(*field); }), qset([field, lo, hi](const QVariant &v) { *field = std::clamp(v.toInt(), lo, hi); }));
        };
        count("path/points", "Path › Points", 1, 4096, d.points, &sh->points);
        count("path/columns", "Path › Grid Columns", 1, 256, d.columns, &sh->columns);
        count("path/rows", "Path › Grid Rows", 1, 256, d.rows, &sh->rows);
        count("path/seed", "Path › Random Seed", 0, 99999, d.seed, &sh->seed);
        f3("path/width", "Path › Width", 0, 40, d.width, &sh->width).step(0.01).limits(0, 1000);
        f3("path/depth", "Path › Depth", 0, 40, d.depth, &sh->depth).step(0.01).limits(0, 1000);
        f3("path/height", "Path › Height", -40, 40, d.height, &sh->height).step(0.01).limits(-1000, 1000);
        f3("path/turns", "Path › Spiral Turns", 0, 32, d.turns, &sh->turns).step(0.01);
        flag("path/show", "Path › Shown in the 3D View", d.show, &sh->show).ramp(Parameter::Ramp::Cut);
        for (int a = 0; a < 3; ++a)
            f3("path/position/" + xyz[a], "Path › Position " + XYZ[a], -10, 10, 0, &mp->position[size_t(a)]).step(0.01).limits(-10000, 10000);
        for (int a = 0; a < 3; ++a)
            f3("path/rotation/" + xyz[a], "Path › Rotation " + XYZ[a] + " (°)", -180, 180, 0, &mp->rotation[size_t(a)]).step(0.1).ramp(Parameter::Ramp::Angle);
        f3("path/scale/all", "Path › Scale", 0.01, 10, 1, &mp->scale).step(0.01).limits(0.001, 1000);
        for (int a = 0; a < 3; ++a)
            f3("path/scale/" + xyz[a], "Path › Scale " + XYZ[a], 0.01, 10, 1, &mp->axisScale[size_t(a)]).step(0.01).limits(0.001, 1000);
    }
    if (type == SourceType::Light) {
        LightSettings *lt = &light;
        const LightSettings d;
        static const QStringList kinds{QStringLiteral("directional"), QStringLiteral("point"), QStringLiteral("spot"), QStringLiteral("area")};
        add("light/type", "Light › Type", T::Choice)
            .choices(utf8List(kinds))
            .byDefault(pxs::convert::toValue(kinds.value(d.type)))
            .ramp(Parameter::Ramp::Cut)
            .bind(qget([lt] { return QVariant(kinds.value(lt->type)); }),
                  qset([lt](const QVariant &v) { lt->type = std::max(0, int(kinds.indexOf(v.toString()))); }));
        for (int c = 0; c < 3; ++c)
            f3(QStringLiteral("light/color/") + QChar("rgb"[c]), QStringLiteral("Light › Color ") + QChar("RGB"[c]), 0, 1,
               d.color[size_t(c)], &lt->color[size_t(c)]).colorComponent(c);
        f3("light/intensity", "Light › Intensity", 0, 200, d.intensity, &lt->intensity).step(0.1);
        for (int a = 0; a < 3; ++a)
            f3("light/position/" + xyz[a], "Light › Position " + XYZ[a], -20, 20, d.position[size_t(a)], &lt->position[size_t(a)])
                .step(0.01);
        f3("light/yaw", "Light › Yaw (°)", -180, 180, d.yaw, &lt->yaw).step(0.1).ramp(Parameter::Ramp::Angle);
        f3("light/pitch", "Light › Pitch (°)", -90, 90, d.pitch, &lt->pitch).step(0.1);
        f3("light/angle", "Light › Spot Angle (°)", 1, 89, d.angle, &lt->angle).step(0.1);
        f3("light/falloff", "Light › Spot Falloff", 0, 1, d.falloff, &lt->falloff).step(0.01);
        flag("light/shadow", "Light › Shadows", d.shadow, &lt->shadow).ramp(Parameter::Ramp::Cut);
        f3("light/softness", "Light › Shadow Softness", 0, 16, d.softness, &lt->softness).step(0.1);
        f3("light/width", "Light › Area Width", 0.01, 40, d.width, &lt->width).step(0.01);
        f3("light/height", "Light › Area Height", 0.01, 40, d.height, &lt->height).step(0.01);
        f3("light/rays", "Light › In the Fog", 0, 10, d.rays, &lt->rays).step(0.01);
        num("light/level", "Light › Level", 0, 1, 1.0, [self] { return double(self->opacity); },
            [self](double v) { self->opacity = float(v); });
        flag("light/lookat", "Look At › On", d.lookAt, &lt->lookAt).ramp(Parameter::Ramp::Cut);
        for (int a = 0; a < 3; ++a)
            f3("light/lookpoint/" + xyz[a], "Look At › Point " + XYZ[a], -20, 20, d.lookPoint[size_t(a)], &lt->lookPoint[size_t(a)]).step(0.01);
    }

    if (type == SourceType::Tox && toxPlayer) {
        flag("tox/play", "TouchDesigner › Play", true, &tox.playing)
            .bind(qget([self] { return QVariant(self->tox.playing); }), qset([self](const QVariant &v) { self->tox.playing = v.toBool(); self->applyTox(); }));
        num("tox/fps", "TouchDesigner › Frame Rate", 1, 120, 30, [self] { return self->tox.fps; },
            [self](double v) { self->tox.fps = v; self->applyTox(); }).animatable(false);
        add("tox/output", "TouchDesigner › Output TOP", T::Text).byDefault(pxs::convert::toValue(QString())).bind(
            qget([self] { return QVariant(self->tox.output); }),
            qset([self](const QVariant &v) { self->tox.output = v.toString(); self->applyTox(); }));
        add("tox/reload", "TouchDesigner › Reload", T::Trigger).bind(qget(nullptr), qset([self](const QVariant &) { self->toxPlayer->reload(); }));
        for (const ToxControl &c : toxPlayer->controls()) {
            for (int k = 0; k < c.count; ++k) {
                Parameter &p = add(c.path(k), "TouchDesigner › " + c.label + (c.count > 1 ? " " + c.path(k).section('/', -1).toUpper() : QString()), c.type);
                if (c.type == T::Trigger) { p.bind(qget(nullptr), qset([self, c](const QVariant &) { self->toxPlayer->pulse(c.id); })); continue; }
                const double lo = k < int(c.minimum.size()) ? c.minimum[size_t(k)] : 0;
                const double hi = k < int(c.maximum.size()) ? c.maximum[size_t(k)] : 1;
                p.range(lo, std::max(lo, hi)).byDefault(pxs::convert::toValue(c.value(ToxSettings(), k)))
                    .bind(qget([self, c, k] { return c.value(self->tox, k); }),
                          qset([self, c, k](const QVariant &v) { c.setValue(self->tox, k, v); self->applyTox(); }));
                if (c.color && k < 4) p.colorComponent(k);
            }
        }
    }

    // Web Page generator (WebPage.h): each change goes to its page at once (a new URL loads it; the others keep it)
    if (type == SourceType::Web) {
        WebSource *w = &web;
        const WebSource def;
        add("web/url", "Web › URL", T::Text)
            .byDefault(pxs::convert::toValue(QString()))
            .bind(qget([w] { return QVariant(w->url); }),
                  qset([self](const QVariant &v) {
                      self->web.url = v.toString();
                      self->applyWeb();
                  }));
        for (int axis = 0; axis < 2; ++axis) { // the size of its picture: the composition's by default
            int WebSource::*f = axis ? &WebSource::height : &WebSource::width;
            add(axis ? "web/height" : "web/width", axis ? "Web › Height (px)" : "Web › Width (px)", T::Int)
                .range(16, 7680)
                .limits(1, WebSource::kMaxSize)
                .ramp(Parameter::Ramp::Cut)
                .animatable(false)
                .byDefault(qget([C, axis] { return QVariant(axis ? C().height() : C().width()); }))
                .bind(qget([w, f] { return QVariant(w->*f); }),
                      qset([self, f](const QVariant &v) {
                          self->web.*f = v.toInt();
                          self->applyWeb();
                          self->srcWidth = self->web.width;
                          self->srcHeight = self->web.height;
                      }));
        }
        num("web/fps", "Web › Frame Rate (fps)", WebSource::kMinFps, WebSource::kMaxFps, def.fps, [w] { return w->fps; },
            [self](double v) {
                self->web.fps = v;
                self->applyWeb();
            })
            .step(1)
            .ramp(Parameter::Ramp::Cut)
            .animatable(false);
        num("web/zoom", "Web › Zoom", WebSource::kMinZoom, WebSource::kMaxZoom, def.zoom, [w] { return w->zoom; },
            [self](double v) {
                self->web.zoom = v;
                self->applyWeb();
            })
            .step(0.05)
            .ramp(Parameter::Ramp::Cut)
            .animatable(false);
        add("web/transparent", "Web › Transparent Background", T::Bool)
            .byDefault(def.transparent)
            .bind(qget([w] { return QVariant(w->transparent); }),
                  qset([self](const QVariant &v) {
                      self->web.transparent = v.toBool();
                      self->applyWeb();
                  }));
        add("web/reload", "Web › Reload", T::Trigger).bind(qget(nullptr), qset([self](const QVariant &) {
            if (self->webPage) self->webPage->reload();
        }));
    }

    // The shaders: the generator's at the layer's top (its speed: the pace of its TIME), each effect under fx/<fx>/
    auto shader = [&](const IsfInstance &inst, const QString &prefix, const QString &title, bool effect) {
        for (Parameter p : inst.parameters(title)) {
            if (!effect && (p.path() == "enable" || p.path() == "mask/invert" || p.path() == "mask_only" || p.path() == "mix" || p.path().starts_with("channel/")))
                continue; // an effect's
            if (!effect && p.path() == "speed" && hasTransport()) continue;              // the media's speed instead
            paramStore.push_back(std::make_unique<Parameter>(p.prefixed(ss(prefix))));
        }
    };
    if (generator && generator->isValid() && !hasTransport()) shader(*generator, QString(), QStringLiteral("Source"), false);
    QStringList names;
    for (const auto &x : effects) names << x->name();
    const QStringList segs = oscUniqueSegments(names);
    for (size_t k = 0; k < effects.size(); ++k)
        shader(*effects[k], QStringLiteral("fx/%1/").arg(segs[int(k)]), QStringLiteral("FX › %1").arg(effects[k]->name()), true);

    // Look up the owner each time: editing a card can reallocate the animation vector.
    for (const auto &animation : anims)
        if (!animation.tracks.empty()) {
            const auto &root = animation.tracks.front();
            const QString target = qs(root.path);
            auto findAnimation = [self, target]() -> Animation * {
                for (auto &a : self->anims)
                    if (!a.tracks.empty() && a.tracks.front().path == target) return &a;
                return nullptr;
            };
            const QString transport = animationDriverPrefix(target);
            for (bool speed : {false, true}) {
                num(
                    transport + (speed ? "speed" : "duration"),
                    QStringLiteral("Animation › %1 › %2").arg(target, speed ? "Speed" : "Duration (s)"),
                    speed ? 0 : .05, speed ? 10 : 60, speed ? 1 : 4,
                    [findAnimation, speed] {
                        auto *a = findAnimation();
                        return a ? (speed ? a->speed : a->duration) : 0;
                    },
                    [findAnimation, speed](double v) {
                        if (auto *a = findAnimation()) (speed ? a->speed : a->duration) = v;
                    })
                    .limits(speed ? 0 : .05, speed ? 10 : 3600)
                    .animatable();
            }
            for (int axis = -1; axis < int(root.axes.size()); ++axis) {
                if (root.isPoint() && axis < 0) continue;
                const auto &track = axis < 0 ? root : root.axes[size_t(axis)];
                if (track.isEvents()) continue;
                const QString prefix = animationDriverPrefix(target, axis);
                const QString title =
                    QStringLiteral("Animation › %1%2 › ").arg(target, axis < 0 ? QString() : (axis ? " Y" : " X"));
                auto find = [self, target, axis] { return animationDriverTrack(self->anims, target, axis); };
                double lo = 0, hi = 1;
                const QString driven = axis < 0 ? target : target + (axis ? "/y" : "/x");
                for (const auto &p : paramStore)
                    if (p->path() == driven) {
                        lo = p->info().min;
                        hi = p->info().max;
                        break;
                    }
                const double span = std::max(1e-6, hi - lo);
                struct Field {
                    const char *key;
                    const char *label;
                    double &(*member)(pxanim::Track &);
                    double lo, hi, def;
                };
                const Field fields[] = {{"period", "Period (s)", [](pxanim::Track &t) -> double & { return t.oscillator.period; }, .01, 10, 1},
                                        {"center", "Center", [](pxanim::Track &t) -> double & { return t.oscillator.center; }, lo, hi, (lo + hi) / 2},
                                        {"amplitude", "Amplitude", [](pxanim::Track &t) -> double & { return t.oscillator.amplitude; }, 0, span, span / 2},
                                        {"phase", "Phase", [](pxanim::Track &t) -> double & { return t.oscillator.phase; }, 0, 1, 0}};
                for (const auto &field : fields)
                    num(
                        prefix + "wave/" + field.key, title + field.label, field.lo, field.hi, field.def,
                        [find, field] {
                            auto *t = find();
                            return t ? field.member(*t) : field.def;
                        },
                        [find, field](double v) {
                            if (auto *t = find()) field.member(*t) = v;
                        })
                        .limits(std::string_view(field.key) == "period" ? .001 : -1e9, 1e9)
                        .animatable();
                for (size_t k = 0; k < track.filters.size(); ++k) {
                    const InteractionStage &stage = track.filters[k];
                    const QString fp = prefix + QStringLiteral("filters/%1/").arg(k + 1);
                    const QString label =
                        title + QStringLiteral("Filter %1 %2 › ").arg(k + 1).arg(interactionFilterName(stage.kind));
                    // The filter as it is now (none: a default one), and an edit of it
                    auto get = [find, k] {
                        auto *t = find();
                        return t && k < t->filters.size() ? t->filters[k] : InteractionStage{};
                    };
                    auto edit = [find, k](const std::function<void(InteractionStage &)> &change) {
                        if (auto *t = find(); t && k < t->filters.size()) change(t->filters[k]);
                    };
                    add(fp + "enable", label + "On", T::Bool)
                        .byDefault(true)
                        .bind(qget([get] { return QVariant(get().enabled); }),
                              qset([edit](const QVariant &v) { edit([&v](InteractionStage &f) { f.enabled = v.toBool(); }); }));
                    if (stage.kind == InteractionFilter::Math) {
                        QStringList ops;
                        for (int n = 0; n < kMathOpCount; ++n)
                            ops << mathOpName(MathOp(n));
                        add(fp + "operation", label + "Operation", T::Choice)
                            .choices(utf8List(ops))
                            .byDefault(pxs::convert::toValue(ops[int(MathOp::Multiply)]))
                            .bind(qget([get, ops] { return QVariant(ops[int(get().op)]); }),
                                  qset([edit, ops](const QVariant &value) {
                                      const int op = int(ops.indexOf(value.toString()));
                                      if (op >= 0) edit([op](InteractionStage &f) { f.op = MathOp(op); });
                                  }));
                    }
                    for (int w = 0; w < kFilterSettingCount; ++w) {
                        const auto setting = interactionFilterSetting(stage.kind, w);
                        if (setting.name.isEmpty()) continue;
                        const QString key(QChar('a' + w));
                        num(
                            fp + key, label + setting.name, setting.min, setting.max, setting.def,
                            [get, w] { return get().value(w); },
                            [edit, w](double v) { edit([w, v](InteractionStage &f) { f.value(w) = v; }); })
                            .limits(-1e9, 1e9)
                            .animatable();
                    }
                }
            }
        }

    paramIndex.clear();
    for (auto &p : paramStore) {
        p->holder(id);
        paramList.push_back(p.get());
        paramIndex.insert(qs(p->path()), p.get());
    }
    // Values read from a file for parameters it did not have then (its media was missing): theirs now
    if (!extraParams.isEmpty()) pxs::convert::parametersFromJson(
paramList, QJsonObject(extraParams), &extraParams);
    return paramList;
}

Parameter *Layer::parameter(const QString &path)
{
    parameters();
    return paramIndex.value(path);
}

void Layer::setSpeed(double v)
{
    if (v == speed) return;
    const int d = v < 0 ? -1 : v > 0 ? 1 : dir;
    const double pos = position();
    speed = v;
    if (d != dir && hasTransport()) reposition(*this, pos, d); // the other way from the same place
}

void Layer::setPlayMode(PlayMode m)
{
    if (m == mode) return; // as it is (a Stop layer that ended stays so)
    const double pos = position();
    mode = m;
    ended = false;
    if (hasTransport()) reposition(*this, pos, dir); // same place, new mode
}

void Layer::setInOut(double in, double out)
{
    const double d = duration();
    in = std::max(0.0, in);
    if (d > 0) {
        in = std::min(in, d);
        if (out >= 0) out = std::clamp(out, 0.0, d);
        if (out >= d - 1e-6) out = -1; // up to the end: follows the media
    }
    if (out >= 0 && out < in + 0.01) out = in + 0.01; // at least a few milliseconds
    if (std::abs(inPoint - in) < 1e-9 && std::abs(outPoint - out) < 1e-9) return;
    const double pos = position();
    inPoint = in;
    outPoint = out;
    if (hasTransport()) reposition(*this, pos, dir); // clamped into the new range
}
