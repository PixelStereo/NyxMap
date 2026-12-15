#pragma once
// The editor of an animation is pxs-qt's (pxs/TimelineEditor.h, pxs::timelineview: the transport, the ruler and zoom, a row per track),
// on what the Engine answers as a TimelineHost. NyxMap's editors (TimelineEditor, in the Timelines window; ParamAnimEditor, in the
// Anim tab and its floating window) derive from these, which add the Engine for what they do besides (undo, layers, sequences).
#include "Engine.h"
#include "ShowMenus.h"

#include <QLineEdit>
#include <pxs/TimelineEditor.h>

using pxs::timelineview::addParamMenu;
using pxs::timelineview::animCurveName;
using pxs::timelineview::animWaveName;
using pxs::timelineview::ColorLane;
using pxs::timelineview::CurveLane;
using pxs::timelineview::EventLane;
using pxs::timelineview::sameAnimation;
using pxs::timelineview::TimeRuler;
using pxs::timelineview::XyPathPreview;

// What a track is called while the operator has not named it: what it drives ("Layer 1 › FX › Pixelate › Size (px)")
inline QString trackDestinationName(Engine *engine, const pxanim::Track &track)
{
    return showmenu::valueLabel(engine, track.holder, qs(track.path), QStringLiteral("(choose a parameter)"));
}

// Keep a whole color beside its component entries in the same Source / Color / FX category
inline std::vector<Engine::AnimParam> animationMenuParams(Engine *engine, quint64 layer)
{
    return pxs::timelineview::animationMenuParams(engine->animationHost(), layer);
}

class AnimEditor : public pxs::timelineview::AnimEditor
{
public:
    // `host`: what the editor asks (the engine, by default)
    AnimEditor(Engine *engine, QUndoStack *undo, Layout layout, bool scrollTracks, QWidget *parent = nullptr, pxanim::Host *host = nullptr)
        : pxs::timelineview::AnimEditor(host ? host : engine->animationHost(), undo, layout, scrollTracks, parent), m_engine(engine)
    {
    }
    Engine *engine() const { return m_engine; }

protected:
    // In the editor's lists of its tracks (the overlay, the track picked): its name, or what it drives
    QString trackLabel(const pxanim::Track &track) const override
    {
        return track.name.empty() ? trackDestinationName(m_engine, track) : qs(track.name);
    }
    // Where the engine says it is, as the editor shows it
    virtual bool samplePlayback(Engine::AnimationPlayback *a) const = 0;
    bool fetchPlayback(pxs::timeline::AnimationPlayback *out) const final
    {
        Engine::AnimationPlayback p;
        if (!samplePlayback(&p)) return false;
        *out = {p.id,       p.name,  p.state,     p.loop,  p.position, p.duration, p.clock,       p.played,
                p.speed,    p.length, p.backwards, p.tracks, p.pass,   p.captured, p.capturedRgb, p.capturedXy};
        return true;
    }
    Engine *m_engine;
};

class TrackRow : public pxs::timelineview::TrackRow
{
public:
    TrackRow(AnimEditor *editor, int index) : pxs::timelineview::TrackRow(editor, index), m_e(editor->engine()) {}
    // Its name field, empty, shows the name of what it drives (not written in the track: it follows the destination)
    void fill() override
    {
        pxs::timelineview::TrackRow::fill();
        const QString destination = trackDestinationName(m_e, track());
        if (m_trackName->placeholderText() != destination) {
            m_trackName->setPlaceholderText(destination);
            m_trackName->setToolTip(QStringLiteral("The track's name. Not renamed, it is named after what it drives: %1").arg(destination));
        }
    }

protected:
    Engine *m_e;
};
