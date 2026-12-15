#pragma once
#include "PxsNames.h"
#include <QSurface>
#include "RealtimeTiming.h"
// Render engine: depends only on QtCore/QtGui and QRhi, no dependency on widgets.
//
// Two modes:
//  - dedicated thread (start()): a QThread owns the QRhi device, renders the composition and presents
//    it itself in the output window, locked to vertical sync. The UI may freeze
//    (dialog, loading) without the output stopping;
//  - manual (no start()): renderFrame() is called by the thread that owns the engine (tests, command-line rendering).
//
// Concurrency:
//  - composition data (layers, parameters, mapping, composition) is protected by mutex();
//    the UI takes Engine::Lock before reading or writing a Layer directly;
//  - anything touching the GPU (the QRhi device and its resources are the render thread's) goes through runGl(),
//    which runs it on the render thread. These tasks never take the lock: it is safe to wait
//    on a task while holding the lock, with no risk of deadlock.

#include "BeatClock.h"
#include "ShowControl.h"
#include "Sequencer.h"
#include <pxs/LoopPump.h>
#include "FrameTiming.h"
#include "AudioInput.h"
#include "AudioOutput.h"
#include "IsfLibrary.h"
#include "Layer.h"
#include "LayerTree.h"
#include "Publish.h"
#include "Publishing.h"
#include <pxs/DmxOut.h>
#include <pxs/Devices.h>
#include "EngineHosts.h"
#include "Fixtures.h"
#include <pxs/TimecodeOutputs.h>
#include "TimecodeClock.h"
#include "Interactions.h"
#include "InteractionGraph.h"
#include <Anim.h>

#include <QColor>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QObject>
#include <QRecursiveMutex>
#include <QHash>
#include "AnnotatedMutex.h"
#include <limits>
#include <QSet>
#include <QSize>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <set>
#include <array>
#include <functional>
#include <mutex>

class RhiRenderer;
class QOffscreenSurface;
class QSurface;
class QThread;
class QTimer;
class EngineSequencerHost;
class QWindow;

namespace pxs::midi {
class Inputs;
}


class Engine : public QObject
{
    Q_OBJECT
public:
    explicit Engine(QObject *parent = nullptr);
    ~Engine() override;

    using Mutex = Annotated<QRecursiveMutex>; // ThreadSanitizer sees what it orders (AnnotatedMutex.h)
    using Lock = QMutexLocker<Mutex>;
    Mutex &mutex() { return m_mutex; }

    bool initialize(QString *err);
    // False when QRhi could not start (nothing is drawn)
    bool rhiRendering() const { return !m_rhiFailed; }
    bool start();          // starts the render thread (returns false if the platform does not support it)
    void stop();
    // Emergency stop: cancel every sequence/WAIT, fade, running animation and media transport;
    // retain parameter values and source/effect frames. GO/Play/recall or releasing Pause resumes rendering.
    void stopShowPlayback();
    bool isThreaded() const { return m_threaded; }
    // The render thread could not start: nothing is rendered (start() again to retry)
    bool renderFailed() const
    {
        std::lock_guard<std::mutex> lk(m_taskMutex);
        return m_renderFailed;
    }
    static void failNextRenderStartForTests() { s_failRenderStart = true; }
    void shutdown();

    // Runs fn on the render thread (or immediately in manual mode).
    void runGl(std::function<void()> fn, bool wait = true);

    // --- Composition (take Lock to access Layer objects)
    QSize compositionSize() const;
    void setCompositionSize(QSize s); // as it is: what is placed keeps its fraction of it (a project being opened)
    // The size changed in a show: layers, viewports, fixtures and the composition's masks keep their pixels, from its center
    void resizeComposition(QSize s);

    int layerCount() const;
    Layer *layer(int i);
    int indexOf(const Layer *l) const;

    const Layer *mappingZoneFor(const Layer &layer) const; // caller holds the engine lock
    const Mapping &effectiveMapping(const Layer &layer) const;
    int addMappingZone(int from, const QString &name);
    bool setMappingZone(quint64 layer, quint64 zone, const Mapping &local);
    int addLayer(const QString &name = {}, int at = 0); // index 0 = top layer
    int addGroup(const QString &name = {}, int at = 0);  // empty group (members are moved in with setStructure)
    int sceneOfObject(int index) const;
    quint64 addMaterial(const QString &name = {});
    const std::map<quint64, std::shared_ptr<Material3D>> &materials() const { return m_materials; }
    void restoreMaterial(const Material3D &material);
    bool removeUnusedMaterial(quint64 id);
    bool setModelMaterial(int object, quint64 material);
    void resolveMaterials(); // lock-safe, called after hierarchy / project edits
    int addScene(const QString &name = {}, int at = 0);  // an empty 3D Scene (Model3D.h): a group of 3D objects
    Scene3DQuality quality3d() const { Lock lk(&m_mutex); return m_quality3d; } // the composition's, for all its 3D scenes
    // A 3D scene's triangles, in all its shown models; those its last frame computed in all its passes (shadows too)
    int sceneTriangles(int scene) const;
    int sceneTrianglesComputed(int scene) const;
    int addMerge3d(const QString &name = {}, int at = 0); // an empty Merge 3D: a transform for the 3D objects it holds
    bool setLayerLight(int index);                       // the layer becomes a light of a 3D scene
    bool setLayerPath(int index);                       // the layer becomes a Path of a 3D scene (Path3D.h)
    bool setLayerCamera(int index);                      // the layer becomes a camera of a 3D scene
    // The layer becomes an Instance of a model (of an instance: of its original); refused: what is not a model
    bool setLayerInstance(int index, quint64 original);
    const Layer *originalOf(const Layer &model) const;        // an Instance's original, a model's itself (lock held)
    std::shared_ptr<Model3D> modelOf(const Layer &model) const; // its model, or its original's (lock held)
    // The Camera object a scene is seen through (0: its own orbit camera); refused: what is not a camera of that scene
    bool setActiveCamera(int scene, quint64 camera);
    // The 3D object of its scene a camera looks at (0: its Look At point); refused: itself, or what is not in its scene
    bool setCameraLookAt(int camera, quint64 object);
    // The Path of its scene whose points a model or an Instance is copied on, in its Duplicate FX (0: none)
    bool setDuplicatePath(int index, quint64 path);
    // A model's frames with its Duplicate FX on: one per copy (its own transform applies within each); without it, just
    // `frame` (lock held)
    std::vector<QMatrix4x4> duplicateFrames(const Fx3dEntry &fx, const QMatrix4x4 &frame); // a Duplicate FX: a copy on each point of its Path
    // The Path of its scene a model, a Merge 3D, a camera or a light travels along in its Follow Path FX (0: none)
    bool setFollowPath(int index, quint64 path);
    // Where a 3D object's own transform starts: on its Path when it follows one (turned along it with Follow Orient),
    // otherwise under its Merge 3Ds (`parent`) (lock held)
    QMatrix4x4 followFrame(const Layer &object, const QMatrix4x4 &parent);                       // all its Follow Path FX, in order
    QMatrix4x4 followFrame(const Layer &object, const Fx3dEntry &fx, const QMatrix4x4 &parent); // one of them
    // A model's frames under its placement FX (Follow Path, Duplicate, Transform 3D), in the order they are listed; one
    // frame without `copies` (where it is, not its copies)
    std::vector<QMatrix4x4> placementFrames(const Layer &object, const QMatrix4x4 &parent, bool copies);
    QVector3D cameraPosition(const Layer &camera); // a camera object's place in its scene (lock held)
    // A camera object's view, as a scene's camera settings (the rest from `base`, its scene's) (lock held)
    SceneSettings cameraView(const Layer &camera, const SceneSettings &base);
    QMatrix4x4 mergesOf(const Layer &object);      // its Merge 3Ds' transforms, paths followed (lock held)
    // A Path's place in its scene: its own placement under its Merge 3Ds (lock held)
    QMatrix4x4 pathMatrix(const Layer &shape);
    // A scene's camera as it is drawn: along its path and looking at its object when it has them (lock held)
    SceneSettings placedCamera(const Layer &scene);
    bool setModelPicture(int index, quint64 picture, QString *err = nullptr); // a layer's picture on a 3D model
    bool setModelDisplace(int index, quint64 layer, QString *err = nullptr);  // the first Displace: a layer's luminance pushing its points
    bool setModelLayer(int index, quint64 layer, QString *err, int stage = -1); // the picture laid on a model
    bool feedsModel(const Layer &model, quint64 picture, QString *err);          // (lock held)
    quint64 addFx3d(int index, Fx3d kind);                    // a 3D FX at the end of its list, on: its id (0: it cannot have it)
    bool removeFx3d(int index, quint64 fx);                    // takes it out of the list (its settings go with it)
    quint64 fx3dOfKind(int index, Fx3d kind);                 // the first of that kind (0: none)
    bool setFx3dLayer(int index, quint64 fx, quint64 layer, QString *err = nullptr, int stage = -1); // Displace's picture, a Path
    // The 3D object of its scene a light looks at (0: its Look At's point); refused: itself, or what is not in its scene
    bool setLightLookAt(int index, quint64 object);
    // A light as its scene sees it (lock held): where its path and its Merge 3Ds put it, where it points; `target`: the
    // point it looks at, when it looks at one
    LightSettings placedLight(const Layer &light, const QMatrix4x4 &parent, QVector3D *target = nullptr);
    QVector3D placeOf3dObject(const Layer &object); // in its scene, through its Merge 3Ds (lock held)
    QVector3D lightPosition(const Layer &light, const QMatrix4x4 &parent); // its path's point, or its own (lock held)
    bool setSceneEnvironment(int index, quint64 layer, QString *err = nullptr, int stage = -1); // a 3D scene's HDRI
    // A layer's picture at a stage: -1 final, 0 its source (before its FX), k after its FX k, kStageHdrFile an HDR
    // image's file as read (linear, unclipped; its final picture when it has none) (render thread, lock held)
    static constexpr int kStageHdrFile = -2;
    // Removes a layer; a removed group's members go back to the top level.
    void removeLayer(int i);
    QList<int> removeLayers(const QList<int> &rows); // returns the original indices actually removed
    void moveLayer(int from, int to);
    // Duplicates a layer before itself (a group with its members); returns the index of the copy (the group's).
    int duplicateLayer(int i);
    int insertLayerCopies(int at, const std::vector<QJsonObject> &states);

    // --- Structure: order and groups (see LayerTree.h). Members immediately follow their group.
    quint64 layerId(int i) const;
    int indexOfId(quint64 id) const;
    LayerTree structure() const;
    void setStructure(const LayerTree &t); // reorders and regroups (no layer is created or destroyed)
    int groupIndexOf(int i) const;         // index of the group containing layer i, -1 at the top level
    QList<int> groupMembers(int group) const;
    bool isLocked(int i) const;            // locked itself, or member of a locked group
    // Solo: by index, the layers another layer's solo leaves out (none when nothing is soloed). Lock held.
    std::vector<bool> soloLeftOut() const;
    // All that refers to this layer: the layers that take its picture, how (as their source, a mask...), and what acts on it
    // or reads it (interactions, timelines, presets, a sequence's clock). `layer`: the layer that uses it, 0: not a layer
    struct LayerUse {
        quint64 layer = 0;
        QString what;
        bool asSource = false; // a layer whose whole picture is this one
    };
    std::vector<LayerUse> layerUses(quint64 id) const;
    // A layer's masks (Masks.h), by its id. Setting them redraws them.
    // A Line generator's lines (LineGenerator.h), in its own frame
    std::vector<LinePath> layerLines(quint64 id) const;
    void setLayerLines(quint64 id, const std::vector<LinePath> &lines);
    std::vector<Mask> layerMasks(quint64 id) const;
    void setLayerMasks(quint64 id, const std::vector<Mask> &m);
    // The frame a layer's surface masks are drawn in, in pixels (its picture; a group: the composition; a viewport:
    // its size)
    QSize maskFrame(quint64 id) const;

    // --- Viewports: windows onto the composition, each with its size in pixels, its screen and its
    // publishing. Placed in the composition by their Spatial (mapping bounds); never inside a group.
    int addViewport(const QString &name = {}, QSize size = {}); // index of the new viewport
    bool isViewport(int i) const;
    void setBlendGuide(quint64 viewport, int mode, bool onlyOverlap, bool withRamp); // the guide on a viewport's output (0: all of them); mode 0 off
    void setViewportProbe(quint64 viewport, QPointF at); // a cross on its output at `at` (normalized, origin top left; negative: none)
    QList<int> viewports() const;          // indices, in list order (they come first)
    quint64 mainViewportId() const;        // the first one
    void setViewportSize(int i, QSize size);
    void setViewportOutput(int i, const QString &screen, int mode); // mode: 0 hidden, 1 windowed, 2 fullscreen
    // An item at the top of the list can be left out of some viewports (shown everywhere by default)
    void setOpacityIn(int i, quint64 viewport, float opacity); // how much of the item a viewport shows (0..1)
    void ensureViewport(); // there is always at least one

    // JSON snapshot of a layer, and re-creation (undo / redo, duplicate)
    QJsonObject layerJson(int i) const;
    int insertLayerJson(int at, const QJsonObject &o);
    void replaceLayerJson(int i, const QJsonObject &o);
    // The viewport a Video Sonification instrument analyses: its id (0: the first viewport). False for a layer that is not
    // a sound, or an id that is not a viewport
    bool setLayerSonificationViewport(int i, quint64 viewportId);
    quint64 layerSonificationViewport(int i) const;
    QJsonArray audioEffectsJson(int i) const;
    std::vector<std::shared_ptr<class AudioEffect>> audioEffects(quint64 layerId) const; // the chain of a layer, in order
    bool setAudioEffectsJson(int i, const QJsonArray &state, QString *error = nullptr, bool keepUnavailable = false);
    QJsonArray effectsJson(int i) const;
    void setEffectsJson(int i, const QJsonArray &a);

    // Parts of a layer state (layerJson) that can be copied onto another layer
    enum LayerParts {
        PartSource = 1 << 0,      // media or generator, transport, sound (the media is opened again)
        PartRoi = 1 << 1,         // part of the source picture used
        PartColor = 1 << 2,       // balance, added / removed colors and their switches
        PartSpatial = 1 << 3,     // mapping: corners and mesh
        PartEffects = 1 << 4,     // ISF chain and its enable switch
        PartCompositing = 1 << 5, // opacity, blend mode
        PartMasks = 1 << 6,       // its shape masks (drawn in the preview)
        PartViewports = 1 << 7,   // how much of it each viewport shows
        PartAnimations = 1 << 8,  // the animations of its values
        PartTransport = 1 << 9,   // speed, play mode, in / out, played or paused, volume, mute (the media stays)
        PartAll = PartSource | PartRoi | PartColor | PartSpatial | PartEffects | PartCompositing | PartMasks |
                  PartViewports | PartAnimations | PartTransport,
    };
    // Copies the chosen parts of `o` (a layerJson, from any layer or project) onto layer i, leaving its
    // identity (id, name, group, place in the list) alone. False if the layer is missing or locked.
    static int partOf(const QString &path); // the part (Part…) a parameter of a layer belongs to, by its address
    bool applyLayerParts(int i, const QJsonObject &o, int parts);

    // A video file; an image sequence (path: its folder; without a pattern in `source`, the folder's numbered series is
    // found, at `source.fps`); a live stream (source.live, path: its URL — opened at once, connected by its decoder)
    bool setLayerVideo(int i, const QString &path, QString *err = nullptr, const VideoSource &source = VideoSource());
    // A live network stream (rtsp, rtmp, srt, udp, rtp, http(s)… URL); rtspTcp: RTSP over TCP rather than UDP
    bool setLayerStream(int i, const QString &url, bool rtspTcp = true, QString *err = nullptr);
    // An image sequence's frame rate, or a stream's RTSP transport: the media opened again, the rest of the layer kept
    bool setLayerVideoSource(int i, const VideoSource &source, QString *err = nullptr);
    // From a Photoshop file: all its layers (psdLayer -1), or one of them, by its index in the file checked against
    // its name (found again by its name when the file has changed; all of them, with the layer's error saying so,
    // when it is not there any more)
    bool setLayerImage(int i, const QString &path, QString *err = nullptr, int psdLayer = -1,
                       const QString &psdLayerName = QString());
    // The layer of its Photoshop file an image layer shows (-1 all of them), the rest of its source unchanged. False
    // with err when it cannot be read: the picture stays.
    bool setLayerPsdLayer(int i, int psdLayer, QString *err = nullptr);
    // What a shader that does not load (missing, does not compile) does to the layer:
    //  - Refuse (an operator replacing a source, live): nothing changes, the source shown stays; false and err;
    //  - KeepWithError (a project opened, an undo, a snapshot): it takes its place all the same, with its path, its
    //    values and its error (black, or the image passed through for an effect), so that nothing of the show is lost
    //    on the next save and it works again once the shader is there
    enum class IsfFailure { Refuse, KeepWithError };
    bool setLayerIsf(int i, const QString &path, QString *err = nullptr, IsfFailure onFailure = IsfFailure::Refuse);
    bool setLayerAudio(int i, const QString &path, QString *err = nullptr);
    // Video, image or audio according to the file: a video file without a picture becomes an audio layer.
    bool setLayerFile(int i, const QString &path, QString *err = nullptr);
    // Another layer of the composition as the source, tapped before or after its effect chain.
    // Refused (with err) for a group, for the layer itself, and whenever the picture would feed back on itself.
    bool setLayerSourceLayer(int i, quint64 sourceId, LayerTap tap, QString *err = nullptr);
    bool setLayerTap(int i, LayerTap tap);
    // True when the picture of layer `id` depends on layer `onId` (source references, members of a group).
    // The lock must be held.
    bool layerDependsOn(quint64 id, quint64 onId) const;
    // Drops the layer sources that point nowhere or would feed back (after a project is read)
    void fixLayerReferences(QStringList *warnings = nullptr);
    void clearLayerSource(int i);
    void setGeneratorSize(int i, int w, int h);

    void setLayerPlaying(int i, bool playing);
    void setLayerPlayMode(int i, PlayMode mode);
    void setLayerSpeed(int i, double speed); // negative: backwards (changing direction keeps the position)
    // In / out points (seconds; out < 0: end of the media). Playback, loops and ping-pong stay within them.
    void setLayerInOut(int i, double in, double out);
    // Color models shown by the Color tab of a new layer (preference); each layer then keeps its own
    // Mode given to a video or a sound when it is loaded into a layer (preference)
    void setDefaultPlayMode(PlayMode m) { m_defaultPlayMode = m; }

    // --- Rendering: frame rate and antialiasing. A project chooses them (Composition tab), or takes the machine's
    // defaults (Settings): -1 in a project means "the default".
    struct RenderSettings {
        static constexpr double UncappedFrameRate = -2;
        double frameRate = -1; // -1: machine default; 0: screen refresh; positive: fixed FPS
        int samples = -1;      // multisampling of the mapped edges: 0 / 1 off, 2, 4, 8
        int mipmaps = -1;      // smooth pictures drawn smaller than they are (mipmaps): 0 off, 1 on
        int depth = -1;        // bits per channel of the render: 10 (RGBA16, the default) or 8 (lighter)
    };
    void setRenderSettings(const RenderSettings &project); // saved with the project
    RenderSettings renderSettings() const;
    void setRenderDefaults(const RenderSettings &machine); // no -1 there
    RenderSettings renderDefaults() const;
    RenderSettings effectiveRender() const; // what is used: the project's, or the defaults
    void setScreenRefreshRate(double hz);   // of the main screen (the pace without a window shown)
    double screenRefreshRate() const;
    // Transition used when a snapshot gives a layer another source, for the layers that do not choose one
    // (ISF transition; empty: a crossfade)
    void setDefaultTransition(const QString &path);
    QString defaultTransition() const;
    bool isTransitioning(quint64 layer) const; // a source transition is running on it
    // The ISF shader the running transition of `layer` mixes with (empty: a crossfade, always for a sound)
    QString transitionShader(quint64 layer) const;
    // Mask of an effect: the picture of another layer (0: none) says where the effect applies. Refused for a
    // viewport, the layer itself, or a layer that already depends on this one (err says why).
    bool setEffectMask(int layer, int effect, quint64 maskLayer, bool invert, QString *err = nullptr);
    // A layer's matte (Layer.h): another layer's picture that sets where it shows (layer 0: none). Refused: a
    // viewport (either side), the layer itself, or a layer that already uses it (the picture would feed back).
    bool setLayerMatte(int layer, const LayerMatte &matte, QString *err = nullptr);
    // The mask's picture: -1 its final one, 0 its source, k after its effect k (its own layer: a stage above the effect)
    bool setEffectMaskStage(int layer, int effect, int stage);
    // Where the color section applies: another layer's picture (0: everywhere). Same rules as an effect's mask.
    bool setColorMask(int layer, quint64 maskLayer, bool invert, QString *err = nullptr);
    PlayMode defaultPlayMode() const { return m_defaultPlayMode; }
    void seekLayer(int i, double t);
    void setLayerVolume(int i, float volume);
    void setLayerMuted(int i, bool muted);

    // Text layer properties
    bool setLayerText(int i); // the layer's source becomes the Text generator
    bool setLayerCursive(int i); // or the Cursive generator: a text in a cursive font, to be written as by a pen
    // The Timecode generator: a text source that shows its clock (TimecodeClock.h). Setting it again with other
    // settings keeps its text style; its clock (and its devices) start again.
    bool setLayerTimecode(int i, const TimecodeSettings &s);
    std::optional<TimecodeSettings> layerTimecode(int i) const; // none: not a Timecode generator
    QString layerTimecodeStatus(int i) const;
    void restartLayerTimecode(int i); // free run: from its in point, playing
    std::shared_ptr<TimecodeClock> layerTimecodeClock(int i) const; // its transport
    // The Countdown, Stopwatch and Clock generators: a text source that shows its time (ClockGenerator.h). Its settings
    // and its transport are its parameters (clock/*). Another kind: made again, its text style kept
    bool setLayerClock(int i, ClockKind kind);
    std::shared_ptr<ClockGenerator> layerClock(int i) const; // none: not one of them
    int timecodeOutputUser(quint64 output) const; // the layer driving a timecode output (-1: none)

    // --- Timecode outputs (TimecodeOutputs.h): named outputs the Timecode layers drive, patched to destinations that
    // give the protocol (a MIDI output: MTC; an audio channel: LTC; a viewport: ATC in its NDI and DeckLink pictures). The
    // patch: named MIDI outputs given a port each, named audio channels given a device and a channel each
    std::vector<TimecodeOutput> timecodeOutputs() const;
    quint64 addTimecodeOutput(const QString &name = QString()); // "Timecode 1", "Timecode 2"… by default
    // Its name and its routes, by its id (false: no such). Routes to nothing, or to a destination another output
    // has, are left out
    bool setTimecodeOutput(const TimecodeOutput &o);
    void removeTimecodeOutput(quint64 id);                     // the layer driving it drives none
    QString timecodeOutputStatus(quint64 id) const;            // who drives it and where it goes
    QString routeName(const QString &route) const;             // the destination's name ("" : none)
    std::vector<MidiOutput> midiOutputs() const;
    quint64 addMidiOutput(const QString &name = QString());     // "MIDI 1"…, no port yet
    bool setMidiOutput(const MidiOutput &o);
    void removeMidiOutput(quint64 id);                         // and the routes to it
    QString midiOutputStatus(quint64 id) const;                // "Sending MTC", "Port not found"…
    std::vector<AudioChannelOutput> audioChannelOutputs() const;
    quint64 addAudioChannelOutput(const QString &name = QString()); // "LTC 1"…, no device yet
    bool setAudioChannelOutput(const AudioChannelOutput &o);
    void removeAudioChannelOutput(quint64 id);                 // and the routes to it
    QString audioChannelOutputStatus(quint64 id) const;        // "Sending LTC", "Channel 3: … has 2"…
    // --- Interactions (Interactions.h): values of the show driven by a key, a MIDI controller, an OSC message, or
    // another value of the show. Run each frame after the animations (they win over the snapshots' fades)
    InteractionGraph interactionGraph() const;
    bool setInteractionGraph(const InteractionGraph &graph, QString *error = nullptr);
    std::vector<Interaction> interactions() const;
    pxs::devices::Devices &devices() const { return *m_devices; } // on the Engine QObject thread
    void setInteractions(const std::vector<Interaction> &list); // the whole list (undo); ids 0 are given one; the groups stay
    // The folders of the list (InteractionGroup), with the list in one go (undo); a group with an unknown parent goes to the top level,
    // an interaction in an unknown group too; ids 0 are given one
    std::vector<InteractionGroup> interactionGroups() const;
    void setInteractions(const std::vector<Interaction> &list, const std::vector<InteractionGroup> &groups);
    quint64 addInteraction(const Interaction &it);              // its id
    // A media that follows a Timecode layer: an interaction from the Timecode's time (Timecode › Time) to the media's Source › Time. The media is
    // at its first frame when the timecode reads `start` (seconds since 00:00:00:00); before and after, it holds its first and last frame.
    // `tc` 0 takes it away. The list given, with that interaction made, changed or removed (a step to undo for the one who edits)
    struct TimecodeFollow { quint64 timecode = 0; double start = 0; };
    std::vector<Interaction> withTimecodeFollow(std::vector<Interaction> list, quint64 media, quint64 timecode, double start) const;
    std::optional<TimecodeFollow> timecodeFollowed(quint64 media) const; // what the media follows now
    bool setInteraction(const Interaction &it);                 // by its id
    void removeInteraction(quint64 id);
    // What it does now (shown): its source after the range and the toggle, and its result (0..1); false: nothing yet
    // curveIn: what enters its curve (after the filter)
    using InteractionLevel = InteractionTelemetry;
    // One nonblocking UI sample, sorted by id. Busy engine: keep the previous sample.
    bool sampleInteractionLevels(std::vector<InteractionLevel> *out) const;
    bool interactionLevels(quint64 id, double *level, double *output, double *curveIn = nullptr) const;
    void feedInteraction(const InteractionEvent &e); // a source's value (any thread)
    // An enabled OSC interaction listens on this exact address: it owns it. OSC then sends the message to the
    // interaction only, not to the native value of that address as well (one writer per value: an interaction that
    // preserves alpha is not undone by the direct write landing first). Any thread.
    bool oscAddressClaimed(const QString &address) const;
    void configureInteractionTarget(Interaction &it, quint64 layer, const QString &path) const;
    // Learn: the sources that come in are kept (of one kind, when given), for the interface to take once they have
    // settled — several moved together (a controller sending two messages): it asks which one. The interactions go on
    void setInteractionLearn(bool on, std::optional<InteractionSource> kind = std::nullopt);
    bool interactionLearning() const;
    // The distinct sources heard, once `settleMs` have passed since the first (none yet: empty); taken, they are cleared
    std::vector<InteractionEvent> takeLearnedInteractions(int settleMs = 300);

    // The hardware of this machine to patch to (looked up on each call)
    static QStringList midiPorts();        // MIDI outputs
    static QStringList midiInputPorts();   // MIDI inputs (MTC in)
    static bool midiVirtualPorts();        // virtual MIDI ports can be made (macOS, Linux)
    static QStringList audioOutputDevices();
    static QStringList audioInputDevices(); // (LTC in)
    TimecodeRouter &timecodeRouter() { return *m_tcRouter; }   // tests
    // A live input (LiveInput.h) as the layer's source: a camera, a screen or window, a DeckLink input, an NDI or OMT
    // source, a Syphon server, a Spout sender
    bool setLayerInput(int i, const QString &uri, QString *err = nullptr);
    // The Web Page generator (WebPage.h) as the layer's source, with these settings. Without a browser in this build
    // it is refused (`err` says why), unless `keepWithoutBrowser`: the layer is then one all the same, with that error
    // (a project made where there was one)
    bool setLayerWeb(int i, const WebSource &s, QString *err = nullptr, bool keepWithoutBrowser = false);
    void reloadLayerWeb(int i);
    QString layerWebStatus(int i) const; // what its page is doing (loading, failed…); empty: it is shown
    static std::vector<LiveInputInfo> liveInputs(const QString &libraryFolder = QString()) { return listLiveInputs(libraryFolder); }
    // The sound inputs (microphones, sound card inputs), the default one first: Audio > Inputs of the Media Bin.
    // Their URIs are input:audio:<device> (AudioCapture.h); kind "Audio"
    static std::vector<LiveInputInfo> audioInputs();
    void setLayerTextContent(int i, const QString &text);
    void editLayerText(int i, const std::function<void(Layer &)> &edit); // style (bold, outline, shadow…), under the lock

    // -1 when refused (see IsfFailure); with KeepWithError, a broken effect joins the chain and passes the image through
    int addEffect(int layerIndex, const QString &path, QString *err = nullptr, IsfFailure onFailure = IsfFailure::Refuse);
    void removeEffect(int layerIndex, int fx);
    void moveEffect(int layerIndex, int from, int to);
    bool setIsfImageInput(IsfInstance *inst, int input, const QString &path, QString *err = nullptr);
    // The image input `input` of a shader (a layer's generator or effect) shows another layer's picture, after its
    // effects, at every frame (0: back to its image file). Refused: a viewport, the layer itself, or a layer that
    // already uses it (the picture would feed back on itself).
    bool setIsfImageLayer(IsfInstance *inst, int input, quint64 layerId, QString *err = nullptr);
    // An ISF audio / audioFFT input: the live audio input's sound, or the program's (the mix the layers play)
    void setIsfAudioSource(IsfInstance *inst, int input, IsfInput::AudioSource source);
    int reloadIsfFile(const QString &path, QString *error = nullptr); // all live instances, transactional per shader
    bool reloadIsf(IsfInstance *inst); // reloads from disk (live editing)

    // --- Snapshots (cues, as in MadMapper): snapshots of the layers, recalled with a fade
    struct Snapshot {
        quint64 id = 0;     // stable (sequences refer to it); given by addSnapshot
        QString name;
        double fade = 1.0;  // seconds
        QImage thumbnail;   // output at the time it was stored
        QJsonArray layers;  // layerJson of the layers, with "included" (false: left alone by the recall)
        // The composition: its opacity and the sound volume, with "included" and "timing" as a layer's
        // (empty: left alone by the recall)
        QJsonObject composition;
        // The interactions: each one's values (on / off, master level, filters), by its id, with its
        // name, "included", "timing" and "easing" as a layer's: [{"id", "name", "included", "params", "timing",
        // "easing"}]
        // (one it does not hold, made since, is switched off by the recall)
        QJsonArray interactions;
        // The pixel mapping's fixtures: each one's values (on / off, solo, intensity), by its id, with its name,
        // "included", "timing", "easing" and "delay" as an interaction's: [{"id", "name", "included", "params"}]
        // (one made since, or one it leaves out, is left alone; one removed since is not made again)
        QJsonArray fixtures;
        // Every timeline: its definition and its transport (playing, paused or stopped, where it was), as the project
        // holds them; recalled as they were (a timeline it does not have is left as it is)
        QJsonArray timelines;
        // The interface's views (how many, what each shows, zoom, fixtures, the layer selected), held only when the
        // settings say snapshots hold them; empty: the views are left as they are
        QJsonObject views;
    };
    QJsonObject captureComposition() const;
    void applyComposition(const QJsonObject &c, double fade); // the recall's part for the composition
    QJsonArray captureInteractions() const; // every interaction's values, all included
    // The recall's part for the interactions: the numbers (master level, ranges, a filter's settings) fade in their
    // time, the rest is set at once; one removed since is made again; one left out is left alone; one made since
    // (not among them) is switched off
    void applyInteractions(const QJsonArray &states, double fade);
    // Values of one interaction (keys: "master", "enable"… — or their whole address "interaction/<id>/master"), faded
    // as a snapshot's (lock held)
    void applyInteractionValues(quint64 id, const QJsonObject &params, const QJsonObject &timing, const QJsonObject &easing,
                                double fade, const QJsonObject &delays = {});
    static QStringList interactionKeys(); // the keys of an interaction's values, in their order
    static QStringList interactionKeys(const Interaction &it); // and its filters' (filters/<n>/enable, a, b)
    QJsonArray captureFixtures() const;   // every fixture's values (enable, solo, intensity), all included
    QJsonArray captureTimelines() const;  // every timeline's definition and transport, as a snapshot holds them
    // A snapshot's timelines: each one included (its 'included' not false), after its 'delay' (seconds), gets its
    // definition, then its transport; a later recall drops the delayed ones of an earlier one
    // stopOthers: a whole scene (a snapshot): the timelines it does not hold are stopped; those it holds but leaves out stay as they are
    void recallTimelines(const QJsonArray &stored, bool stopOthers = false);
    void recallTimeline(const QJsonObject &o); // one of them, now
    // The recall's part for the fixtures: the intensity fades in its time, on / off and solo are set at once
    // disableOthers: a whole scene (a snapshot): the fixtures it does not hold are switched off
    void applyFixtures(const QJsonArray &states, double fade, bool disableOthers = false);
    static QStringList fixtureKeys();     // the keys of a fixture's values: "enable", "solo", "intensity"
    bool snapshotMatches(quint64 id, QString *reason = nullptr) const; // static state, ignores playheads and active drivers
    int snapshotCount() const;
    Snapshot snapshot(int i) const;
    void setSnapshot(int i, const Snapshot &m);
    int addSnapshot(const Snapshot &m, int at = -1);
    Snapshot captureSnapshot(); // the show as it is now, named after the next snapshot's number, not added yet
    void removeSnapshot(int i);
    // State of every layer, all included; for a snapshot, without the values their animations drive (the
    // animations, held with their state, give them); withAnimated: every value (the undo of a recall)
    QJsonArray captureLayers(bool withAnimated = false) const;
    // Undo snapshot recalls from the cue clock: serialize only existing layers
    // the recall can actually modify, rather than every layer in the show.
    QJsonArray captureRecallLayers(int snapshotIndex) const;
    QJsonArray captureRecallLayersById(quint64 snapshotId) const; // found and captured under one lock
    void restoreRecallLayers(const QJsonArray &states); // Undo: exact animation definitions and transport, too
    // Applies layer states (those not excluded): opacity, volume, roi, color, mapping and ISF numbers fade in
    // `fade` seconds, or in the time a state gives them ("timing": key → seconds, 0 a cut); sources and effect chains change at once; a layer that became visible fades in from 0,
    // one that becomes hidden fades out; layers removed since are recreated. Other layers are left alone, or with
    // hideOthers (a snapshot's recall: the picture as it was stored) faded out and hidden — not the viewports, not
    // the layers the state holds but leaves out ("included": false), not the locked ones.
    void applyLayers(const QJsonArray &layers, double fade, bool hideOthers = false);
    int indexOfSnapshot(quint64 id) const; // -1: none
    // How the library is arranged: groups (nested), snapshots and presets, in order. Each kind keeps its own numbering: the
    // snapshots' order (their indexes) and the presets' are this tree's, depth first, each among its own kind. A snapshot node
    // has `snapshot` (its id), a preset node `preset` (its id: the two kinds count their ids apart), a group `group` (its id)
    struct SnapshotNode {
        quint64 snapshot = 0;
        quint64 preset = 0;
        quint64 group = 0;
        QString name; // a group's
        bool open = true;
        std::vector<SnapshotNode> children;
        bool operator==(const SnapshotNode &o) const;
    };
    // The library as it is arranged, and rearranged (dragged, grouped): a group without an id gets one; a member missing from
    // it goes at the end, one it does not have is dropped; the snapshots' and the presets' order follow
    std::vector<SnapshotNode> libraryTree() const;
    void setLibraryTree(const std::vector<SnapshotNode> &tree);
    void setSnapshots(const std::vector<Snapshot> &all, const std::vector<SnapshotNode> &libraryTree);
    quint64 newSnapshotGroupId(); // for a group about to be put in the tree
    // The timelines' tree, a node's `snapshot` holding the timeline's id. A timeline missing from it comes at the end, one it
    // does not have is left out.
    std::vector<SnapshotNode> timelineTree() const;
    void setTimelineTree(const std::vector<SnapshotNode> &tree);

    // --- Presets: a few values of the layers (and of the composition), chosen one by one, recalled with a fade as a
    // snapshot's values are. By layer id (0: the composition) and address; each with its own time (< 0: the preset's
    // fade, 0: a cut) and easing (empty: the default)
    struct PresetValue {
        quint64 layer = 0;
        QString path;
        QJsonValue value;
        double time = -1;
        QString easing;
        double delay = 0; // seconds before the value begins to execute
    };
    struct Preset {
        quint64 id = 0;
        QString name;
        double fade = 1.0;
        std::vector<PresetValue> values;
        // Definitions captured with the selected values, not merely their current output.
        std::vector<::Animation> animations;
        std::vector<Interaction> interactions;
        QJsonObject categories; // layer:part -> structural source/FX/mask/routing state
        QJsonObject geometry; // layer id -> mesh topology/offsets; corner/position values are in values
        QJsonObject views;    // the interface's views it shows (how many, what each shows, zoom…); empty: none
        // Timelines as a snapshot holds them (definition and transport: playing, paused where it was, stopped): the preset
        // starts them at recall. A fixture's values are values here too ("fixture/<id>/intensity"…)
        QJsonArray timelines;
        int indexOf(quint64 layer, const QString &path) const; // -1: not in it
    };
    int presetCount() const;
    std::vector<Preset> presets() const;
    void setPresets(const std::vector<Preset> &all); // as they are (an undo)
    Preset preset(int i) const;
    void setPreset(int i, const Preset &p);
    int addPreset(const Preset &p, int at = -1); // returns where it went
    void removePreset(int i);
    int indexOfPreset(quint64 id) const;
    void recallPreset(int i, double fadeOverride = -1);
    double presetDuration(quint64 id, double fadeOverride = -1) const;
    void recallPreset(int i, const StepFade &fade); // as a step times it (applyStepFade)
    double presetDuration(quint64 id, const StepFade &fade) const;
    void cancelParameterRecall(quint64 layer, const QString &path); // undo of an outstanding preset recall
    // A value as it is now, to put in a preset (an undefined value: it has none at that address)
    PresetValue presetValue(quint64 layer, const QString &path) const;
    // Rewind (a media's, a shader's, a clock generator's): an action a recall makes, not a state. It has no live
    // value, so what a snapshot or a preset holds of it is never taken from one: a new one holds it as "do it", an
    // update keeps what is held.
    static bool isRecallAction(const QString &path)
    {
        return path == QLatin1String("rewind") || path == QLatin1String("clock/rewind");
    }

    // --- Timelines: values of the layers (and of the composition) drawn over time, played on their own clock,
    // outside the sequences — the sequences only drive their transport (play, pause, stop, rewind, seek, loop).
    // Called animations here (a Timeline is a media's transport); the interface names them timelines.
    //
    // A timeline has a duration and tracks, each driving one number: a curve (keys over the duration, each
    // eased towards the next one — the pattern repeats when the timeline loops) or an oscillator (a wave of its
    // own period, on the time played so that it goes on without a jump across the loops). Values are absolute.
    // While a timeline plays, its values are set every frame after the snapshots' fades: they win over them.
    // Paused or stopped, it leaves its values where they are. Several timelines play side by side.
    // The types are pxs-core's (PxsNames.h): a layer holds animations of its own numbers too
    using Animation = pxs::core::animation::Animation;
    using AnimParam = ParamInfo; // a number a timeline can drive (Parameter.h)
    // UI telemetry deliberately excludes tracks/keyframes; a busy engine leaves the last UI sample in place.
    // What the timeline editor is asked: the targets of a track, their values and ranges
    pxanim::Host *animationHost() const { return &m_animationHost; }
    struct AnimationPlayback { // where a timeline is, for the editor
        quint64 id = 0;
        QString name;
        pxtime::State state = pxtime::State::Stopped;
        pxtime::Loop loop = pxtime::Loop::Once;
        double position = 0, duration = 0, clock = 0, played = 0, speed = 1, length = 0;
        bool backwards = false;
        int tracks = 0, pass = 1;
        std::vector<double> captured;
        std::vector<std::array<double, 3>> capturedRgb;
        std::vector<std::array<double, 2>> capturedXy;
    };
    bool sampleAnimations(std::vector<AnimationPlayback> *out) const;
    bool sampleAnimation(quint64 timeline, quint64 layer, const QString &param, AnimationPlayback *out) const;
    int animationCount() const;
    Animation animation(int i) const;
    int indexOfAnimation(quint64 id) const; // -1: none
    int addAnimation(const Animation &a, int at = -1);
    void setAnimation(int i, const Animation &a); // its contents; where it is stays
    void removeAnimation(int i);
    // The transport: Play (from where it is; from the start once stopped), Pause, Stop (back to the start,
    // its values left as they are), Rewind (to the start), Seek (to `time`, values set at once even when not
    // playing), LoopMode (`loop` and `repeat`), Speed (`time` is the speed, 0 to 10: it plays on from where it is)
    void controlAnimation(quint64 id, pxtime::Action action, double time = 0, pxtime::Loop loop = pxtime::Loop::Loop, int repeat = 0);
    // The numbers of a layer (0: the composition) a timeline can drive, with their ranges
    std::vector<AnimParam> animatableParams(quint64 layer) const;
    std::vector<AnimParam> animatableColors(quint64 layer) const; // grouped RGB targets, path without /r,g,b
    std::vector<AnimParam> animatablePoints(quint64 layer) const; // grouped XY targets, components remain addressable
    std::vector<AnimParam> triggerParams(quint64 layer) const; // the actions a track's flags can fire (Source › Rewind…)
    // What a track's keys can also set, not interpolated: switches, choices, and the numbers a curve does not drive
    // (Seek To, In / Out, a clock's elapsed time…)
    std::vector<AnimParam> settableParams(quint64 layer) const;
    static bool isEventTarget(const ParamInfo &p); // an action, or a value no curve drives
    // How a target can be driven by keys (pxs-core's animation::Host)
    pxanim::TrackModes trackModes(quint64 layer, const QString &path) const;
    // Sets a value as an event does (a timeline's flag, an interaction's Action): fires an action, a switch from 0 / 1,
    // a choice from its index, a number; a locked layer is left alone; release: a fade running on it lets go (lock held)
    bool setEventValue(quint64 layer, const QString &param, double v, bool release);
    bool setHeldValue(quint64 layer, const QString &param, double v); // a step on a switch or a choice (lock held)
    bool animColorValue(quint64 layer, const QString &path, std::array<double, 3> *value) const;
    struct AnimationTargetState {
        quint64 layer = 0;
        std::vector<Animation> layerAnimations;
        std::vector<Animation> timelines; // only timelines touching this layer; definitions, with runtime retained on restore
    };
    AnimationTargetState captureAnimationTargets(quint64 layer) const;
    void restoreAnimationTargets(const AnimationTargetState &state);
    // The parameters of a layer (0: the composition), as they declare themselves (Parameter.h)
    std::vector<ParamInfo> parameters(quint64 layer) const;
    bool parameterInfo(quint64 layer, const QString &path, ParamInfo *p) const; // false: it has none at that address
    bool animParamValue(quint64 layer, const QString &path, double *value) const;
    std::optional<std::pair<double, double>> externalAnimationRange(quint64 layer, const QString &path) const;
    // One value, by its layer's id (0: the composition) and its address: every edit by hand (the interface and its
    // undo) goes through here. Set, a fade that drives it lets go. Undefined / false: it has none at that address
    QJsonValue parameterValue(quint64 layer, const QString &path) const;
    bool setParameter(quint64 layer, const QString &path, const QJsonValue &v);
    // Where a layer's shader keeps its values: "" its generator (slot -1), "fx/<fx>/" an effect
    QString shaderPrefix(quint64 layer, int slot) const;
    void stepAnimations(double dt); // the layers' animations, then the timelines, move on and set their values (lock held)

    // --- Animations of a layer's numbers (Layer::anims, the Anim tab of the inspector): each one drives one number of
    // its layer (its single track, on that layer) with its own duration, loop, speed and transport. One that is on
    // plays from the moment it is made (and when the project is opened); off, it leaves its number where it is. They
    // are set every frame after the snapshots' fades and before the timelines (a timeline playing the same number
    // wins), on a locked layer too (they are its content). They belong to the layer (saved, duplicated, undone with
    // it), not to the snapshots: a recall leaves them as they are.
    std::vector<Animation> layerAnims(quint64 layer) const;
    bool layerAnim(quint64 layer, const QString &param, Animation *a) const; // false: that number is not animated
    // The layer's whole list: an animation already there (the same number) goes on from where it is; one that is new,
    // or turned on, starts from the beginning; one turned off stops
    void setLayerAnims(quint64 layer, const std::vector<Animation> &anims);
    void restoreLayerAnims(quint64 layer, std::vector<Animation> anims); // Undo of a captured runtime state
    // One of them (by its number): replaced, added at `at` (-1: at the end), or removed (a: null); the others are left
    // as they are
    void setLayerAnim(quint64 layer, const QString &param, const Animation *a, int at = -1);
    void setLayerAnimOn(quint64 layer, const QString &param, bool on); // on (from the start) or off
    int layerAnimIndex(quint64 layer, const QString &param) const;      // its place in the list (-1: none)
    // How its card is shown (pinned at the top of the Anim tab, folded): saved, not an edit (setLayerAnims keeps them)
    void setLayerAnimView(quint64 layer, const QString &param, bool pinned, bool folded);
    LayerAnimView layerAnimView(quint64 layer, const QString &param) const;

    // Its transport (as controlAnimation; LoopMode takes `loop` and `repeat`)
    void controlLayerAnim(quint64 layer, const QString &param, pxtime::Action action, double time = 0,
                          pxtime::Loop loop = pxtime::Loop::Loop, int repeat = 0);
    // A new animation of a number, as the Animate menu makes it: a wave (`wave`: an AnimWave) around the number's
    // value, or (`wave` < 0) keys starting from it. Not added: see setLayerAnims.
    Animation makeLayerAnim(quint64 layer, const QString &param, int wave) const;
    // How a wave goes around a number by default (layer 0: the composition): its center and how far each way — around
    // its value, as far as its range allows, or the whole range from a bound; a turn for a rotation, a tenth of the
    // composition for a position
    void waveAround(quint64 layer, const QString &param, double *center, double *amplitude) const;

    // --- Sequences (the cue lists): Sequencer.h
    // The show's controls (ShowControl.h): sliders, switches, selectors, buttons and colors of the operator, each a parameter
    // of the show (control/<key>) that interactions, timelines, OSC and a remote reach. Saved with the project
    std::vector<ShowControl> controls() const;
    std::optional<ShowControl> control(quint64 id) const;
    QJsonArray controlsJson() const;
    bool setControlsJson(const QJsonArray &a, QString *error = nullptr, bool remapKeys = false); // replaces them all (undo, project, a remote)
    quint64 controlsRevision() const { return m_controlsRevision; } // changes with the list or a definition, not a value
    quint64 addControl(const ShowControl &control); // its id (0: too many); its key is made from its name
    // Where the controls are on the remote page (ShowControl::gx…): id -> {x, y, w, h}; unknown ids are ignored. True: something changed
    bool setControlLayouts(const QHash<quint64, std::array<int, 4>> &places);
    // A control that is a view of a parameter, on the page or in a Group (0: the page): a slider for a number, a switch, a selector, a
    // button, a color (for a color's channel). It has no value of its own: it reads and sets the parameter, so every change shows, from
    // wherever it comes. Its id (0: not a parameter a control can show)
    quint64 addControlForParameter(quint64 layer, const QString &path, quint64 group);
    // An interaction that makes a control's number (its `sub` path: "", "x", "p2/y", "3"…) drive a numeric parameter, the control's range
    // remapped onto the parameter's. Its id (0: not possible)
    quint64 driveParameterFromControl(quint64 layer, const QString &path, quint64 control, const QString &sub);
    bool updateControl(quint64 id, const ShowControl &change); // a new name also updates the OSC key
    bool removeControl(quint64 id);
    bool moveControl(quint64 id, int to);
    bool setControlValue(quint64 id, double value); // a number, a switch, an index; any thread
    // The pointer over the preview, 0..1 across and down (the interface feeds it): the show's "mouse/x" and "mouse/y",
    // read by an interaction like any show value (an Internal source; both together, an XY input, for a pad)
    void setMousePosition(double x, double y);
    bool setControlPoint(quint64 id, double x, double y); // a 2D slider's two numbers; any thread
    bool setControlPoints(quint64 id, const std::vector<double> &xy); // a Multi-point pad's points: x1, y1, x2, y2…
    bool setControlMulti(quint64 id, const std::vector<double> &values); // a Multi-slider's numbers (as many as it has, kept within its range)
    bool setControlAdsr(quint64 id, const std::array<double, 4> &adsr); // an ADSR control's four numbers (attack, decay, release within its range, sustain 0..1)
    bool setControlColor(quint64 id, double r, double g, double b);
    // The show's musical clock (tempo, bar, position in beats): steps counted in beats and quantized (Sequencer), OSC /clock
    BeatClock &beatClock() { return m_beatClock; }
    const BeatClock &beatClock() const { return m_beatClock; }
    // The sequences as of their last change, for the threads that are not the engine's (Sequencer.h)
    std::shared_ptr<const SequencesView> sequences() const;
    void onSequencer(std::function<void(pxs::core::sequence::Sequencer &)> command); // on the engine's thread (any thread)
    // Who recalls what a cue fires, when not the engine itself (the interface: undoable)
    void setCueRecallers(std::function<void(int snapshot, const StepFade &)> snapshot, std::function<void(int preset, const StepFade &)> preset)
    {
        m_cueSnapshotRecaller = std::move(snapshot);
        m_cuePresetRecaller = std::move(preset);
    }
    Sequencer &sequencer() { return *m_sequencer; }
    const Sequencer &sequencer() const { return *m_sequencer; }
    // A snapshot's action: its longest time (the fade, and the times of its own values)
    double snapshotDuration(quint64 id, double fadeOverride = -1) const;
    // The same, timed by a step (StepFade: its seconds, and how the snapshot's own times take them)
    double snapshotDuration(quint64 id, const StepFade &fade) const;
    // A snapshot or a preset as a step times it (StepFade): its fade, and its values' own times and delays, followed
    // (Follow), stretched together to end at the step's seconds (Scale) or all at them without delay (Uniform). A cut
    // stays a cut. Its fade and values as they were when the step has no seconds
    static void applyStepFade(Snapshot &snapshot, const StepFade &fade);
    static void applyStepFade(Preset &preset, const StepFade &fade);
    static double snapshotLength(const Snapshot &snapshot); // its longest time, at its own fade
    static double presetLength(const Preset &preset);

    // ---- What a step says of some values (StepFade::rules), and the lines that tell it (the timing inspector)
    // Where a time, a delay or a curve comes from, the nearest to the value winning: as stored in the content, the step's
    // mode / time / curve, the category of every layer, the category of one layer, the value's own rule
    enum class TimingSource { Stored, Step, AllLayers, LayerCategory, Value };
    struct StepTimingRow {
        QString key;          // its rule key: "layer:12/position" (a group of values that share a row), "composition/opacity"
        QString owner;        // "layer:12", "composition", "interaction:3", "fixture:5"
        QString ownerName;    // "Facade"
        QString category;     // a stable key ("color"), the one saved rules use
        QString categoryName; // "Color"
        QString label;        // "Position"
        QStringList paths;    // the values this row sets (a group's members)
        double time = 0, delay = 0;
        int curve = 3;        // an index of easingKeys()
        bool follow = false;  // no time of its own: it takes the fade
        TimingSource timeSource = TimingSource::Stored, delaySource = TimingSource::Stored, curveSource = TimingSource::Stored;
        bool hasRule = false; // the step has a rule of this value's own
        // A value that does not fade (a switch, a choice) has no time: a moment, at its delay. `anchor`: 0 the start of the step's
        // fade, 1 its middle, 2 its end, then `offset` seconds; `delay` is where that puts it
        bool moment = false;
        int anchor = 0;
        double offset = 0;
    };
    struct StepTimingReport {
        std::vector<StepTimingRow> rows;
        QStringList orphans;  // the rules that no longer match anything in the content
        double fade = 0;      // the fade the recall uses
        double length = 0;    // when its last value gets there
    };
    // The content as a step times it: what plays is what the rows say (they are read from the same copy)
    StepTimingReport stepTiming(const Snapshot &snapshot, const StepFade &fade) const;
    StepTimingReport stepTiming(const Preset &preset, const StepFade &fade) const;
    // The keys of the rules (StepFade::rules) the way they are written, and a category's name
    static QString layerOwnerKey(quint64 layer);
    static QString categoryKeyOf(const QString &layerPath);  // the category a layer's value is in, by its address: "color"
    static QString categoryNameOf(const QString &category);  // "Color"
    static void applyStepRules(Snapshot &snapshot, const StepFade &fade); // the step's curve, then its rules, on a copy
    static void applyStepRules(Preset &preset, const StepFade &fade);
    // A step's action: its snapshot's, or the time its timeline will play (Play on a timeline that ends; else 0;
    double animationRemaining(quint64 id) const; // real seconds a timeline playing has left (infinity: not moving)
    // Real seconds a timeline told to play now will play (0: endless or gone; infinity: frozen, speed 0)
    double animationPlayTime(quint64 id) const;
    void recallSnapshot(int i, double fadeOverride = -1); // with its fade
    void recallSnapshot(int i, const StepFade &fade);    // as a step times it
    // The same, found by its id: from another thread (the cue clock), where an index may change meanwhile (a snapshot
    // added or removed in the interface). false: gone
    bool recallSnapshotById(quint64 id, double fadeOverride = -1);
    bool recallSnapshotById(quint64 id, const StepFade &fade);
    bool isFading() const;
    // The snapshot recalled last, and where its fade is (its longest time: values with times of their own included)
    struct RecallProgress {
        quint64 snapshot = 0;          // 0: none recalled since the project was opened
        quint64 preset = 0;            // or the preset recalled last (a recall is of one or of the other)
        double elapsed = 0, total = 0;
        bool running() const { return (snapshot || preset) && total > 0 && elapsed < total; }
        double fraction() const { return total > 0 ? std::min(1.0, elapsed / total) : 1.0; }
    };
    struct FadeJob; // a layer on its way to a snapshot's state (Snapshots.cpp)
    RecallProgress recallProgress() const;
    void stepCompositionFade(double dt); // a snapshot's fade of the level and the volume (lock held)
    void stepTypewriters(double dt); // the texts snapshots gave are typed on (lock held)
    void advanceFades(double dt); // tests: moves the fades on by dt seconds, as a rendered frame does
    void finishRecalls(); // every recall on its way at its end now (fades, delayed values, typing), not the timelines
    void setFadesManual(bool on) { m_fadesManual = on; }
    void setFrameStepForTest(double seconds) { m_testDt = seconds; } // every frame lasts that long (0: real time)
    bool fadesManual() const { return m_fadesManual; } // tests: only advanceFades moves them, not the frames
    // A snapshot gives a value of a layer its time ("timing": key → seconds, 0 at once) and its easing ("easing": key →
    // easing key) under its address or the address of a group it is in ("position" for "position/x", "fx/blur" for
    // that effect's); the other keys: "file" (another source's transition), "viewports" (its routing), "mesh" (its
    // points). The key that gives `path` its time in `timing` (or its easing in `easing`), empty when none does: it
    // follows the snapshot's fade
    static QString timingKeyOf(const QJsonObject &timing, const QString &path);
    // The easings of the fades — and of a timeline's keys, the same (0..5) — by key ("ease_in_out") and by name
    static QStringList easingKeys();
    static QStringList easingNames();
    // The easing of a value a snapshot gives no easing (by its timing key): in-out, the typing of a text even
    static QString defaultEasing(const QString &timingKey);

    // --- External media (media bin)
    // The Media Bin is where the project's files are: each one an item, with an id and the place of its file. A
    // snapshot, a preset and a layer in the project file name the item, never the file: once the item is given another
    // file (Replace…), all of them have it.
    struct MediaItem {
        quint64 id = 0;
        QString path;          // its file (a stream's URL, a live input's address)
        bool imported = false; // put in the Media Bin by the user: listed even when nothing uses it
    };
    std::vector<MediaItem> mediaItems() const;
    void setMediaItems(const std::vector<MediaItem> &items); // as they were (an undo)
    quint64 mediaId(const QString &path) const;              // the item of this file, made when it has none (0: no path)
    QString mediaPath(quint64 id) const;                     // empty: no such item
    // A layer's state (layerJson, a snapshot's layer, a preset's part) with its files named by their items
    // ("media") instead of their paths, and back. Both leave alone what is already so.
    QJsonObject linkMedia(QJsonObject state) const;
    QJsonObject resolveMedia(QJsonObject state) const;
    struct MediaRef {
        QString path;
        bool video = false;      // video file
        bool audio = false;      // audio file (neither: image)
        bool model = false;      // 3D model (FBX, glTF, GLB, OBJ)
        bool missing = false;
        bool imported = false;   // added to the media bin by the user
        QStringList users;       // "Layer" or "Layer › FX"
    };
    std::vector<MediaRef> mediaUsage() const;
    QStringList binItems() const;
    static bool isIsfFile(const QString &path); // .fs / .frag
    void addBinItems(const QStringList &paths);
    void removeBinItem(const QString &path);
    QList<int> layersUsingMedia(const QString &path) const;
    // Replaces file `from` with `to` in a layer (source and ISF image inputs). Returns true if changed.
    bool relinkLayerMedia(int layer, const QString &from, const QString &to, QString *err = nullptr);
    void relinkBinItem(const QString &from, const QString &to);
    static bool isVideoFile(const QString &path);
    static bool isToxFile(const QString &path);
    bool setLayerTox(int index, const QString &path, const ToxSettings &settings = {}, QString *error = nullptr);
    bool setLayerPrimitive(int layer, const QString &path); // change shape, preserving placement and animation targets
    bool setLayerModel(int index, const QString &path, QString *error = nullptr, const QStringList &hidden = {});
    bool setModelHiddenObjects(int index, const QStringList &hidden); // a 3D model (FBX, glTF, GLB, OBJ)
    bool setLayerToxInput(int index, const QString &input, quint64 layerId, QString *error = nullptr);
    static bool isImageFile(const QString &path);
    static bool isAudioFile(const QString &path);
    static QStringList videoExtensions();
    static QStringList imageExtensions(); // svg / svgz when Qt SVG is there
    static QStringList audioExtensions();
    // Image sequences: a folder of numbered pictures (name0001.exr…) played as a clip
    static QStringList sequenceExtensions();
    struct SequenceInfo {
        QString pattern; // file name pattern in the folder, for FFmpeg ("name%04d.exr")
        int start = 0;   // first number
        int frames = 0;  // pictures from it without a gap (a gap ends the clip)
    };
    // The folder's numbered series of pictures, when most of its pictures are one series (at least two of them)
    static bool detectImageSequence(const QString &folder, SequenceInfo *out = nullptr);
    static bool isSequenceFolder(const QString &path) { return detectImageSequence(path); }
    // Live network streams: an URL whose scheme FFmpeg reads live (rtsp, rtmp, srt, udp, rtp, http(s)…)
    static bool isStreamUrl(const QString &s);
    static QString streamPath(const QString &url);       // as a (virtual) path, dragged like a file
    static QString streamUrlOfPath(const QString &path); // the URL of such a path, or the path when it is an URL
    static QString streamName(const QString &url);       // as shown: host and path, no credentials
    // A stream in the Media Bin, with the RTSP transport it is loaded with
    void addBinStream(const QString &url, bool rtspTcp);
    bool binStreamTcp(const QString &url) const;

    // --- Sound: one output device, mixing the audio of every layer
    bool startAudio(const QString &device, QString *err, bool nullDevice = false); // empty = system default
    void stopAudio();
    AudioOutput &audioOutput() { return *m_audio; }
    // A live input listened to by the Audio interactions that ask for it (empty device: the system's default)
    bool startAudioInput(const QString &device, QString *err) { return m_audioInput->start(device, err); }
    void stopAudioInput() { m_audioInput->stop(); }
    AudioInput &audioInput() { return *m_audioInput; }
    float audioVolume() const { return m_audio->volume(); }
    void setAudioVolume(float v); // stops a snapshot's fade of the volume

    // --- Output publishing (NDI, OMT, Syphon, Spout): each viewport publishes its own picture
    void setPublishSettings(quint64 viewport, const PublishSettings &s);
    PublishSettings publishSettings(quint64 viewport) const;
    PublishState publishState(quint64 viewport, PublishKind k) const;
    // Tests: receives the read-back frames (send thread)
    void setTestTap(std::function<void(const CpuFrame &)> fn);
    // Tests: Syphon / Spout publishers made by `f` on any platform (Publishing::setGpuPublisherFactoryForTests)
    void setGpuPublisherFactoryForTests(std::function<std::unique_ptr<GpuPublisher>(PublishKind)> f);

    // --- Pixel mapping (Fixtures.h): fixtures placed on the composition, their pixels sampled at every frame (after
    // the composition's opacity and blackout) and streamed as DMX by the outputs (Art-Net, sACN: pxs/DmxOut.h)
    FixturePatch fixturePatch() const;
    void setFixturePatch(FixturePatch p); // normalized; the fixtures are sampled from the next frame
    QByteArray dmxUniverse(quint64 output, int universe) const; // the latest values (512 bytes; empty: not sent)
    DmxOutputState dmxOutputState(quint64 output) const;
    std::vector<DmxOutput> dmxOutputs() const; // the DMX outputs, kept by the devices (UI thread)
    // What each pixel of each enabled fixture gives out (fixtureOutput), as last sent: what the views show
    std::map<quint64, std::vector<std::array<float, 3>>> fixtureLooks() const;

    // --- Composition opacity: 0..1 reached in `seconds` seconds (picture only)
    void fadeCompositionOpacity(double target, double seconds);
    // Speed of the whole composition (0..10): a coefficient on every pace — media, shaders' TIME, timelines, fades,
    // sequences. Pause holds it at 0 and gives the speed back when released.
    double compositionSpeed() const { return m_compositionSpeed.load(); }
    void setCompositionSpeed(double speed);
    bool paused() const { return m_paused.load() || m_emergencyHeld.load(); }
    void setPaused(bool on);
    double compositionOpacity() const { return m_compositionOpacity.load(); }
    double compositionOpacityTarget() const;
    // Blackout: fades the picture and the sound out (and back in) in `seconds` seconds
    void setBlackout(bool on, double seconds);
    void setBlackout(bool on) { setBlackout(on, blackoutFade()); }
    bool blackout() const;
    double blackoutLevel() const { return m_blackLevel.load(); }
    void setBlackoutFade(double seconds);  // default fade duration
    double blackoutFade() const;
    double outputLevel() const { return compositionOpacity() * blackoutLevel(); }

    // --- Source preview (roi editor): a downscaled copy of a layer's source picture (before roi),
    // read back by the render thread every few frames while requested.
    void requestSourcePreview(quint64 layerId, int maxSide = 360); // 0: stop
    QImage sourcePreview(quint64 *layerId = nullptr) const;

    // With the QRhi renderer (setRhiRendering) the output windows are shown by it, through a swapchain of the platform's
    // QRhi (RhiDevice.h): their surface type is that API's (Metal, Direct3D, Vulkan), the engine on its own thread
    QSurface::SurfaceType outputSurfaceType() const;
    // Tests: the pictures the QRhi renderer presented are kept (render thread; before the window's first frame), and read
    void setCapturePresentedForTests(bool on);
    QImage presentedForTests(quint64 viewport);
    QString gpuRenderer() const { return m_gpuRenderer; } // the graphics device's name
    QString gpuApi() const { return m_gpuApi; }
    QString gpuVendor() const { return m_gpuVendor; }
    quint64 windowFrames(quint64 viewport); // pictures the viewport's window was given (tests)
    void setViewportWindow(quint64 viewport, QWindow *w);
    // refreshHz: its screen's (0: not known). The render keeps that pace while the window is shown, and counts its
    // missed deadlines against it, not against the main screen's
    void setViewportExposed(quint64 viewport, bool exposed, QSize pixelSize, double refreshHz = 0);

    // --- Rendering
    void renderFrame();                  // manual mode only
    void setPreviewSource(int slot, quint64 id); // 0: composition; four bounded GPU-only preview slots
    // The slot's source, a 3D scene, drawn from this camera (its framing, its distance) at this size: a 3D view. Off:
    // the slot shows the source's picture again
    void setPreviewScene(int slot, bool on, const SceneSettings &camera = {}, QSize size = {}, Scene3D::ViewLook look = Scene3D::ViewLook::Simple);
 // mutex held
    // The interface's views through QRhi (RhiDraw): the pictures as pixels, RGBA8888, the picture's bottom row first (as an
    // OpenGL texture did: the pictures keep that origin), reduced to 1024 px at most (the composition: 1600). Null: nothing to show (no such
    // source). Any thread. The composition is made only while a view asks for it (wantCompositionImage, every paint)
    QImage previewImage(int slot) const;
    QImage compositionImage() const;
    void wantCompositionImage();
    double fps() const { return m_fps.load(); }
    // Frame timing (FrameTiming.h): intervals, missed deadlines, compute and present times, OSC / cue to frame
    FrameTiming::Stats frameTiming() const { return m_frameTiming.stats(); }
    QString renderLoopSummary() const
    {
        return QStringLiteral("tasks %1 (%2 ms), sleeps asked %3 ms took %4 ms, other %5 ms")
            .arg(m_loopTaskCount.load()).arg(m_loopTasksNs.load() / 1000000).arg(m_loopSleepAskedNs.load() / 1000000)
            .arg(m_loopSleepTookNs.load() / 1000000).arg(m_loopOtherNs.load() / 1000000);
    }
    FrameTiming::Window takeFrameTimingWindow() { return m_frameTiming.takeWindow(); }
    QJsonObject frameTimingJson() const; // the same, with the outputs' dropped frames (OSC /composition/timing)
    void resetFrameTiming();
    void noteInput(FrameTiming::Input kind) { m_frameTiming.noteInput(kind); } // any thread
    // Any thread: what the show did (snapshot recalled, timeline driven, layer sought), for the endurance journal
    void journal(const QString &kind, const QString &detail) { m_frameTiming.noteEvent(kind, detail); }
    // What the show holds against its budgets (any thread): decoded frames, decoders' threads,
    // graphics memory free (when the driver says: NVIDIA, AMD), and which budget is exceeded now ("warnings").
    // OSC /composition/budget. Sampled by the render thread once a second; a budget newly exceeded is logged.
    QJsonObject resourcesJson() const;
    quint64 mipmapsMade() const { return m_mipmapsMade.load(); } // layers' mipmaps generated since the start
    QImage grabOutput();                 // the whole composition (interface preview)
    QImage grabViewport(quint64 viewport, bool deep = false); // deep: RGBA64, the 10-bit pictures at their precision
    // The pictures of a layer at the last frame, by an opaque handle (equal handles: the same picture) and their size
    // (tests, tools). Final: after its effects; PreFx: before them; Source: its source before its ROI. nullptr: none
    enum class LayerPicture { Final, PreFx, Source };
    const void *layerPicture(quint64 id, LayerPicture which, QSize *size = nullptr);
    QSize videoPictureSize(int index); // its video's picture, as drawn
    QImage grabLayerSource(int index, bool deep = false); // a layer's source picture, full size, before its ROI (tests, tools)
    quint64 frameCount() const { return m_frameCount.load(); }
    // Video frames a layer has shown so far (uploaded to the GPU): its playback rate, measured
    quint64 videoFramesShown(int index) const;
    // Compressed texture formats the GPU samples (HAP): DXT, and BC7 / BC6 (not on macOS)
    bool gpuSamplesDxt() const { return m_gpuDxt; }
    bool gpuSamplesBptc() const { return m_gpuBptc; }

    // --- Project
    void newProject();   // empty, with one viewport
    // "Sequence 1", selected, when the project has no sequence: GO has somewhere to go from the start
    void ensureSequence();
    bool saveProject(const QString &path, const QJsonObject &uiState, QString *err);
    QJsonObject projectToJson(const QString &projectDir, const QJsonObject &uiState) const; // what saveProject writes

    // --- Collect Files (ProjectCollect.cpp): the project and every file it uses gathered in one folder,
    // <folder>/<name>.nyxmap and <folder>/MEDIA/{MOVIES, PICTS, AUDIO, ISF, OTHER}, the paths of the project (layers,
    // effects, ISF images, transitions, snapshots, media bin) pointing there. ISF shaders come with their vertex
    // shader and the images they import (a shader that imports some: in a folder of its own, ISF/<name>/)
    struct CollectFile {
        QString from, to; // absolute paths
        qint64 bytes = 0;
        bool keepOriginal = false; // in an ISF library folder: copied, never deleted by Move (others use it)
    };
    struct CollectPlan {
        QString folder, projectFile;
        std::vector<CollectFile> files;
        QStringList missing; // referenced, not found: their paths are kept as they are
        QStringList skipped; // found, not collected (an ISF image outside its shader's folder)
        QStringList kept;    // collected from an ISF library folder: Move leaves the original where it is
        qint64 bytes = 0;
        QJsonObject project; // the project as it will be written there
    };
    // What would be done (nothing is written): `parent` the folder that receives `name` (a new folder)
    CollectPlan planCollect(const QString &parent, const QString &name, const QJsonObject &uiState) const;
    // Copies the files and writes the project. Fails (and removes what it wrote) if the folder exists already or a
    // copy fails. The originals are left: removeCollectedOriginals deletes them (Move), once the collected project
    // is the one open
    bool collect(const CollectPlan &plan, QString *err);
    static int removeCollectedOriginals(const CollectPlan &plan, QStringList *failed = nullptr);
    bool loadProject(const QString &path, QJsonObject *uiState, QString *err);
    // A project used as a template (the startup project of Settings ▸ Interface): its content loaded, but untitled —
    // "Save" asks where, the file it came from is never written over
    bool loadProjectAsTemplate(const QString &path, QJsonObject *uiState, QString *err);
    QString projectPath() const;
    void setProjectPath(const QString &p);

    IsfLibrary &library() { return m_library; }

    // The interface's views as they are now (the interface gives them: a snapshot or a preset stores them); a recall
    // that holds some hands them back (viewsRecalled)
    void setViewProvider(std::function<QJsonObject()> f) { m_viewProvider = std::move(f); }
    QJsonObject currentViews() const { return m_viewProvider ? m_viewProvider() : QJsonObject(); }

signals:
    void viewsRecalled(const QJsonObject &views); // a snapshot or a preset recalled with views: the interface shows them
    void layersChanged();
    void fixturesChanged(); // the pixel mapping (setFixturePatch, a project loaded or cleared)
    void layerLinesChanged(quint64 layer); // a Line generator's lines (setLayerLines)
    void compositionSizeChanged(QSize size);
    void snapshotsChanged();
    void presetsChanged();
    void animationsChanged();       // the timelines' contents (not their transport)
    void controlsChanged();         // the list or the definition of a control (not its value)
    void layerAnimsChanged(quint64 layer); // the animations of a layer's numbers (their contents, not their transport)
    void snapshotRecalled(int index);
    void timecodeRoutingChanged(); // timecode / MIDI outputs, their patch, or which layer drives which output
    void deviceConfigurationChanged();
    void interactionsChanged();    // the list of interactions (not their values)
    void eventObserved(const QString &channel, const QString &message);
    // Their values changed by a preset, a snapshot, a timeline, OSC (sent once for many, from the main thread)
    void interactionValuesChanged();
    void frameRendered(); // emitted from the render thread, at most once per frame displayed by the UI

public:
    void acknowledgeFrame() { m_framePending = false; } // the UI has handled frameRendered

private:
    void takeOverFades(quint64 id, const QSet<QString> &paths, bool all = false);
    void applyParams(Layer &l, const QJsonObject &params, const QJsonObject &timing, const QJsonObject &easing, double fade,
                     FadeJob &job, bool showing, bool hiding, bool chain, const QJsonObject &delays = {});
    friend class EngineParameterSource; // the show's parameters, as the controls' views drive them (Controls.cpp)
    friend class RenderThread;
    friend class RhiRenderer;
    friend class Sequencer;
    friend class EngineSequencerHost;
    void makeSequencer();
    void refreshSequences(bool definitions);

    struct Garbage; // detached resources, released in the render thread
    void makeCurrent();
    void doneCurrent();
    void renderLoop();
    void runPendingTasks();
    void frame(double dt);
    bool presentViewports(bool syncToDisplay = true); // every viewport whose window is on screen (false: none)
    void releaseLayer(Layer &l);
    void releaseAll();
    std::shared_ptr<Garbage> detachSource(Layer &l);
    void releaseGarbage(const std::shared_ptr<Garbage> &g);
    void updateSource(Layer &l, double dt);
    bool chaseTime(Layer &l); // Source › Time: true while it scrubs
    bool timeHasDriver(const Layer &l) const;
    void markNeeded(); // which layers are drawn this frame (shown, or used by another one)
    void forEachRenderDependency(const Layer &layer, const std::function<void(size_t, int)> &use) const;
    size_t renderLayerIndex(quint64 id) const;
    bool layerPreviewed(const Layer &layer) const;
    void renderViewport(Layer &v, const std::vector<Layer *> &shown, const IsfRenderContext &rc, bool sameRouting);
    bool viewportIsPlain(const Layer &v, const std::vector<Layer *> &shown) const;
    void stepFade(double dt); // snapshot fades (render thread, lock held)
    // Nonblocking per-parameter delayed recall. The show/render clock executes
    // these actions even while the Qt user interface is blocked.
    struct DeferredRecall {
        quint64 layer = 0; // 0: composition or interaction address
        QString path;
        QJsonValue value;
        double duration = 0, dueAt = 0;
        QString easing;
        bool showing = false, hiding = false;
    };
    using DeferredRecalls = std::multimap<double, DeferredRecall>;
    DeferredRecalls m_deferredRecall;
    std::map<std::pair<quint64, QString>, DeferredRecalls::iterator> m_deferredRecallIndex;
    double m_recallClock = 0;
    void scheduleRecall(quint64 layer, const QString &path, const QJsonValue &value, double seconds,
                        const QString &easing, double delay, bool showing = false, bool hiding = false);
    void cancelScheduledRecall(quint64 layer, const QString &path);
    void stepShowRecalls(double dt);
    void stepScheduledRecall(double dt); // under engine mutex: execute due recalls only

    QJsonObject snapshotToJson(const Snapshot &m, const QString &projectDir) const;
    Snapshot snapshotFromJson(const QJsonObject &o, const QString &projectDir) const;
    void normalizeLocked(); // restores the structure invariants (lock held)
    quint64 newIdLocked();
    void clearProject();
    int viewportCountLocked() const;
    void forEachImageLayer(const Layer &l, const std::function<void(quint64)> &fn) const;
    void bindLayerImages(IsfInstance &inst); // its image inputs that show a layer: that layer's picture now
    void feedAudio(IsfInstance &inst);       // its audio and audioFFT inputs: the sound now (render thread)
    static int matteMode(const LayerMatte &m) { return 1 + int(m.channel) + (m.invert ? 2 : 0); }         // its mapped mesh (render thread, mesh vertex array bound)
 // any mesh vertex buffer
    QString resolvePath(const QJsonObject &o, const QString &projectDir) const;
    QJsonObject layerToJson(Layer &l, const QString &projectDir) const;
    void layerFromJson(int index, const QJsonObject &o, const QString &projectDir, QStringList *warnings);
    void loadLayerAnims(Layer &l, const QJsonArray &anims); // a state's animations, the ones on started (lock held)
    std::unique_ptr<Layer> makeLayerLocked(const QString &name); // a new layer, not in the list yet
    // A layer made from a state off the list, to take the place of layer `replaces` (its id, unless the state names
    // another free one): the render thread never sees it half made. Its animations are not started (loadLayerAnims,
    // once it is in place); its sound waits silent (transitionGain 0).
    std::unique_ptr<Layer> buildLayer(const QJsonObject &o, quint64 replaces);
    void discardLayer(std::unique_ptr<Layer> l); // not (or no longer) in the list: released as removeLayer does
    void replaceLayerById(quint64 id, const QJsonObject &o);
    void setEffectsJsonById(quint64 id, const QJsonArray &a);
    bool ownsIsfLocked(const IsfInstance *inst) const; // a layer's generator or effect, still there (lock held)
    double nextDt();

    mutable Mutex m_mutex;
    quint64 m_timelineRecall = 0; // the last recall of timelines: a delayed one from an earlier recall is dropped

    bool m_released = false; // releaseAll() has run
    bool m_rhiFailed = false; // QRhi could not start: nothing is drawn
    std::unique_ptr<RhiRenderer> m_rhi; // made by the render thread at its first frame
    QThread *m_thread = nullptr;
    QThread *m_ownerThread = nullptr;
    std::atomic<bool> m_threaded{false}, m_quit{false}, m_framePending{false};

    // Render thread task queue
    struct Task {
        std::function<void()> fn;
        bool done = false;
    };
    mutable std::mutex m_taskMutex;
    std::condition_variable m_taskCv;
    bool m_renderFailed = false; // m_taskMutex held
    bool m_tasksClosed = false;  // m_taskMutex held: the render thread has stopped taking tasks (it is quitting)
    static std::atomic<bool> s_failRenderStart;
    std::deque<std::shared_ptr<Task>> m_tasks;

    // Output window (read by the render thread)
    struct OutputSurface {
        QWindow *window = nullptr;
        bool exposed = false;
        QSize pixels;
        quint64 presented = 0;              // pictures it was given
        double hz = 0;                      // its screen's refresh rate (0: not known)
        quint64 noPicture = 0; // pictures not shown: the viewport had none yet
    };
    // What each output window did, as last sampled (render thread → any thread)
    struct OutputStats {
        quint64 viewport = 0;
        QString name;
        bool exposed = false;
        double hz = 0;
        quint64 presented = 0, noPicture = 0;
    };
    mutable std::mutex m_outputStatsMutex;
    std::vector<OutputStats> m_outputStats;
    bool m_capturePresented = false; // tests: the QRhi renderer keeps what it presents
    double m_presentHz = 0; // render thread: the refresh rate of the window that waits for its screen (0: none)
    qint64 m_paceNext = -1; // render thread: when the next frame is due (steady clock ns; -1: from now)
    // Where the render thread's loop spends its time besides the frames (ms, summed): the tasks it runs for other threads,
    // the sleeps it asked for and what they took, the rest (resources, signal)
    std::atomic<qint64> m_loopTasksNs{0}, m_loopSleepAskedNs{0}, m_loopSleepTookNs{0}, m_loopOtherNs{0}, m_loopTaskCount{0};
    void releaseOutputSurface(OutputSurface &o);
    void present(const Layer &viewport, OutputSurface &out);
    std::map<quint64, OutputSurface> m_outWindows; // by viewport id (render thread)

    MaterialTextureCache m_materialTextures;
    struct PreviewSlot {
        quint64 id = 0;
        bool asked = false; // the interface set a source: with the QRhi renderer, its picture is read back for it
        quint64 renderedId[2] = {0, 0};
        // A 3D scene seen from the view's own camera (its 3D view), not its picture
        bool sceneView = false;
        SceneSettings camera;
        QSize sceneSize;
        Scene3D::ViewLook sceneLook = Scene3D::ViewLook::Simple;
        std::shared_ptr<Scene3D> editor[2];
    };
    // A scene's objects as its renderer takes them (shown ones only; render thread, lock held)
    void collectScene(const std::vector<Layer *> &members, std::vector<Scene3D::Item> &items, std::vector<Scene3D::Lamp> &lamps,
                      const QMatrix4x4 &parent = QMatrix4x4());
    std::array<PreviewSlot, 4> m_previewSlots;
    void sceneViewOf(const PreviewSlot &slot, int index, std::vector<Scene3D::Item> &items, SceneSettings &view);

    QSize m_compSize{1920, 1080};
    Scene3DQuality m_quality3d;
    std::vector<std::unique_ptr<Layer>> m_layers;
    quint64 m_nextId = 1;
    std::map<quint64, std::shared_ptr<Material3D>> m_materials;
    std::vector<float> m_meshScratch;
    std::vector<uint8_t> m_renderMark; // render pass: layer already rendered this frame (reused, no allocation)
    std::vector<std::pair<quint64, size_t>> m_renderLayerIndices;
    mutable QHash<quint64, int> m_indexOfIdCache; // where a layer was last found: checked before it is believed (under the lock)
    bool m_renderLayerIndexActive = false; // only while frame() holds the lock after cue/interaction updates
    std::vector<std::vector<size_t>> m_renderChildren;

    std::atomic<double> m_compositionSpeed{1.0};
    std::atomic<bool> m_paused{false}, m_emergencyHeld{false};
    void resumeAfterStop(); // explicit recall/Play releases Escape, never an operator Pause
    void updateTimeScale();
    std::atomic<double> m_compositionOpacity{1.0};
    double m_compositionOpacityTarget = 1.0, m_compositionOpacitySpeed = 0.0; // units per second (0 = immediate)
    FaderClock m_compositionFaderClock, m_blackoutClock;
    struct CompositionFade {
        double opacityElapsed = 0, volumeElapsed = 0; // each on its own clock: two snapshots can drive them
        bool opacity = false, volume = false;
        double opacityFrom = 1, opacityTo = 1, opacityDur = 0, volumeDur = 0;
        float volumeFrom = 1, volumeTo = 1;
        int opacityCurve = 0, volumeCurve = 0;
    } m_compFade;
    std::atomic<double> m_blackLevel{1.0};
    double m_blackTarget = 1.0, m_blackSpeed = 0.0, m_blackFade = 1.0;

    // Source preview
    quint64 m_previewId = 0;
    int m_previewSide = 360;
    int64_t m_previewNextNs = 0;
    mutable std::mutex m_previewMutex;
    std::array<QImage, 4> m_previewImages;    // by preview slot (m_previewMutex)
    std::array<quint64, 4> m_previewImageIds{}; // the source each one shows
    QImage m_compositionImage;
    std::atomic<qint64> m_compositionWantedUntilNs{0};
    QImage m_previewImage;
    quint64 m_previewImageId = 0;

    QElapsedTimer m_clock;
    qint64 m_lastNs = 0;
    double m_testDt = 0;
    double m_realDt = 0; // unclamped frame interval: playheads follow real time, as the sound does
    int64_t m_clockFedNs = 0; // when the OSC feedback was last told the beat
    int64_t m_frameStampNs = 0; // steady_clock time the playheads of the current frame correspond to

    std::unique_ptr<AudioOutput> m_audio;
    std::unique_ptr<AudioInput> m_audioInput = std::make_unique<AudioInput>();
    PlayMode m_defaultPlayMode = PlayMode::Loop;
    std::vector<Snapshot> m_snapshots;
    std::vector<SnapshotNode> m_libraryTree; // snapshots, presets and their groups
    quint64 m_nextSnapshotGroupId = 1;
    void normalizeLibraryTree(); // lock held: every snapshot and every preset once, their order the tree's
    std::vector<Preset> m_presets;
    std::vector<SnapshotNode> m_timelineTree;
    quint64 m_nextPresetId = 1;
    std::vector<std::shared_ptr<FadeJob>> m_fades;
    QString m_gpuRenderer, m_gpuApi, m_gpuVendor; // the graphics device's name, the API, the vendor (the renderer's start)
    std::atomic<bool> m_gpuDxt{false}, m_gpuBptc{false}; // the compressed textures QRhi's device samples
    // A snapshot gives a layer another source: the outgoing one keeps playing, invisible, and the two pictures
    // are mixed by an ISF transition into the layer's picture (before its mapping) until it is over
    struct SourceTransition {
        std::unique_ptr<Layer> from; // the outgoing source, with its own ROI, color and effects
        QString shaderPath;
        std::unique_ptr<IsfInstance> shader; // loaded by the render thread (none: a crossfade)
        bool loaded = false;
        bool crossfadeOnly = false; // a sound on either side: no shader, the levels cross (tests: transitionUsesShader)
        int incomingW = 0, incomingH = 0;
        double elapsed = 0, duration = 1;
    };
    // An outgoing source whose decoders are closed on a worker (joining their threads), then released by the
    // render thread once they are (lock held)
    struct RetiringTransition {
        std::unique_ptr<SourceTransition> t;
        std::atomic<bool> closed{false};
    };
    std::map<quint64, std::unique_ptr<SourceTransition>> m_transitions; // by layer id
    std::vector<std::shared_ptr<RetiringTransition>> m_retiring;
    QString m_defaultTransition;
    void startSourceTransition(quint64 id, const QJsonObject &state, double duration);
    void stepTransitions(double dt);                                      // render thread, lock held
    // Over (at its time, or at once): the layer `l` (if still there) shows its incoming source alone (lock held)
    void endTransition(Layer *l, std::unique_ptr<SourceTransition> t);
    void retireTransition(std::unique_ptr<SourceTransition> t);           // sound now, decoders closed off the render thread
    void releaseRetired(bool wait);                                       // render thread, lock held: their GPU
    double m_fadeElapsed = 0; // seconds since the last recall
    quint64 m_recalledSnapshot = 0;
    double m_mouseX = 0, m_mouseY = 0; // (m_mutex) the pointer, see setMousePosition
    quint64 m_recalledPreset = 0;   // the last recall was this preset's (a snapshot's recall clears it)
    void noteRecallTotal();         // m_recallTotal from the fades this recall began (lock held)
    double m_recallTotal = 0;
    quint64 m_nextSnapshotId = 1;
    RenderSettings m_render, m_renderDefaults{0, 0, 0};
    double m_screenHz = 60;
    std::vector<Animation> m_animations;
    quint64 m_nextAnimationId = 1;
    std::function<QJsonObject()> m_viewProvider;
    // The playback of the timelines and of the layers' numbers: the same code as the timelines of OSCQlock (pxs-qt's AnimPlayer); the
    // engine is its sink (TimelineSink, Animations.cpp): where the values go, the locks, the fades
    class TimelineSink;
    pxanim::Player m_player;
    std::map<quint64, std::vector<double>> m_trackValues; // each timeline's tracks, after their filters, as last played (m_mutex)
public:
    // A filtered animated value's signal, as last computed: what came in, then the value after each filter (an animation
    // of a timeline: its id; a layer's own: 0). false: not computed yet
    bool animationFilterSignal(const pxanim::Player::Key &key, double *input, std::vector<double> *stages) const;
    // A layer's own animation has no timeline id: its filters are kept by the number it animates
    static pxanim::Player::Key layerFilterKey(quint64 layer, const QString &param, pxanim::Player::Key::Part part = pxanim::Player::Key::Part::Value)
    {
        return pxanim::Player::filterKey(layer, 0, std::size_t(qHash(param)), part);
    }
private:
    // owner: the layer of one of its own animations (its values are set on it even when it is locked)
    void controlLocked(Animation *a, pxtime::Action action, double time, pxtime::Loop loop, int repeat, Layer *owner = nullptr);
    void applyLayerAnim(Layer &l, Animation &a, double dt = 0); // sets its value where it is (lock held)
    // A number of a layer an animation sets: the snapshots' fades running leave it to it from now on (lock held)
    void releaseFromFades(quint64 layer, const QString &path);
    bool setAnimParam(quint64 layer, const QString &path, double v); // lock held
    bool setAnimColor(quint64 layer, const QString &path, const std::array<double, 3> &value); // lock held
    bool setAnimPoint(quint64 layer, const QString &path, double x, double y); // lock held; a NaN axis is left alone
    void remapAnimationTargets(quint64 layer, const std::vector<std::pair<QString, QString>> &prefixes); // empty replacement removes
    void removeSourceAnimations(Layer &layer); // lock held, before detaching the source
    const std::vector<Parameter *> &compositionParameters(); // its opacity, volume, speed (lock held)
    Parameter *findParameter(quint64 layer, const QString &path); // a layer's (0: the composition's); lock held
    std::vector<std::unique_ptr<Parameter>> m_compParams;
    std::vector<Parameter *> m_compParamList;
    QJsonArray animationsToJson() const;
    void animationsFromJson(const QJsonArray &a);
    void startLayerAnim(Animation &a); // from the start: the "current value" keys read now (lock held)
    void assignLayerAnims(Layer &l, const std::vector<Animation> &anims); // see setLayerAnims (lock held)
    void recallLayerAnims(Layer &l, const QJsonArray &stored);            // a snapshot's (lock held)
    void recallSnapshotCopy(const Snapshot &m, int index);                 // recallSnapshot, its copy taken
    void recallPresetCopy(Preset p);                                      // recallPreset, its copy taken
    BeatClock m_beatClock;
    std::vector<ShowControl> m_controls;
    std::uint64_t m_nextControlId = 1;
    std::atomic<quint64> m_controlsRevision{0}; // read by the remote's thread
    ShowControl *controlLocked(quint64 id);
    void remapControlKeys(const QHash<QString, QString> &keys); // lock held
    std::unique_ptr<EngineSequencerHost> m_sequencerHost; // what the sequencer asks of the engine (Engine.cpp)
    std::function<void(int, const StepFade &)> m_cueSnapshotRecaller, m_cuePresetRecaller;
    mutable std::mutex m_sequencesMutex;
    std::shared_ptr<const SequencesView> m_sequences;
    QTimer *m_sequencesTimer = nullptr;
    quint64 m_sequencesRevision = 0;
    Sequencer *m_sequencer = nullptr; // a child QObject
    std::atomic<bool> m_fadesManual{false};
    void attachAudio(Layer &l, std::shared_ptr<AudioStream> s);
    std::atomic<double> m_fps{0};
    FrameTiming m_frameTiming;
    RealtimeTiming m_renderLockWait, m_renderLockHold, m_renderGpuWait, m_renderGpuTime;
    std::atomic<quint64> m_directOutputFrames{0};
    qint64 m_inlinePresentNs = 0; // render thread, from a frame submitted directly via its output swapchain
    std::atomic<quint64> m_outputsDropped{0}; // frames an output window could not show (Metal: surfaces in use)
    std::atomic<quint64> m_mipmapsMade{0}; // glGenerateMipmap calls (tests: once per layer and frame at most)
    void sampleResources(); // render thread, context current: once a second
    qint64 m_resourcesSampledNs = 0;
    int m_vramQuery = -1; // -1 not looked at yet, 0 none, 1 NVX, 2 ATI
    std::atomic<qint64> m_vramFreeKb{-1}, m_vramTotalKb{-1};
    std::atomic<quint32> m_overBudget{0}; // bits: 1 decoded frames, 2 threads, 4 graphics memory
    std::atomic<quint64> m_frameCount{0};
    bool m_initialized = false;

    // The editable definitions back the show's animatable interaction parameters. The runner
    // receives their changes between frames, including edits made by a running action.
    InteractionGraph m_interactionGraph;
    std::vector<Interaction> m_interactions;
    quint64 m_nextInteractionId = 1;
    std::vector<InteractionGroup> m_interactionGroups;
    quint64 m_nextInteractionGroupId = 1;
    mutable EngineAnimationHost m_animationHost{*this};
    EngineInteractionHost m_interactionHost{*this};
    friend class EngineAnimationHost;
    friend class EngineInteractionHost;
    pxs::core::interaction::Runner m_interactionRunner{m_interactionHost};
    std::atomic<bool> m_interactionDefinitionsDirty{false};
    bool m_interactionGraphDirty = false;
    bool m_steppingInteractions = false;
    bool m_interactionResetPending = false;
    bool m_interactionOutputsDirty = false;
    std::array<std::optional<AudioAnalysis::Spectrum>, 2> m_interactionSpectrum;
    std::map<quint64, std::vector<ParamInfo>> m_deviceInputParams;
    void syncInteractionDefinitions();
    void resetInteractionRuntime();
    bool readNumber(quint64 holder, const QString &path, double *value) const; // what EngineInteractionHost forwards to
    bool writeValue(quint64 holder, const QString &path, const QVariant &value);
    bool holderWritable(quint64 holder) const;
    void written(quint64 holder, const QString &path);
    bool writeOutput(const QString &path, double value, bool action);
    bool rewritesEachFrame(const QString &path) const;
    void sendOsc(const InteractionConsequence &c, double sourceValue);
    double audioBand(bool input, double low, double high);
    double audioLevel(bool input);
    double audioOnset(bool input);
    OnsetFlux audioFlux(bool input);
    bool adsr(const QString &key, std::array<double, 4> *values) const;
    void fired(quint64 interaction, bool met);
    std::unique_ptr<pxs::midi::Inputs> m_midiInputs;
    std::atomic<bool> m_midiUpdatePending{false};
    void stepInteractions(double dt); // lock held
    // Their values as the composition's parameters ("interaction/<id>/master"…): presets, timelines, OSC, other
    // interactions reach them; made again when the list changes (lock held)
    std::vector<std::unique_ptr<Parameter>> m_interactionParams;
    bool m_interactionParamsDirty = true;
    std::atomic<bool> m_interactionValuesPending{false};
    void interactionValuesTouched(); // any thread: interactionValuesChanged soon, once
    Q_INVOKABLE void notifyInteractionValuesChanged(); // Engine's QObject thread; no captured event payload
    // The fixtures' values as parameters of the composition: "fixture/<id>/enable", "…/solo", "…/intensity" (OSC,
    // interactions, timelines, snapshots); made again when the patch changes (lock held)
    std::vector<std::unique_ptr<Parameter>> m_fixtureParams;
    bool m_fixtureParamsDirty = true;
    const std::vector<std::unique_ptr<Parameter>> &fixtureParams();
    std::atomic<bool> m_fixtureValuesPending{false};
    void fixtureValuesTouched(); // any thread: fixturesChanged soon, once
    Q_INVOKABLE void notifyFixtureValuesChanged();
    // Stored values of the composition's parameters under `prefix`, in the order of `order`: numbers faded in their
    // time (timing / easing / delay as a snapshot gives them), the rest set at once (lock held)
    void applyStoredValues(const QString &prefix, const QStringList &order, const QJsonObject &params,
                           const QJsonObject &timing, const QJsonObject &easing, double fade, const QJsonObject &delays);
    void makeInteractionParams();    // lock held
    const std::vector<std::unique_ptr<Parameter>> &interactionParams(); // made again when needed (lock held)
    // The show's actions and states as the composition's parameters (ShowParams.cpp): "show/stop_all", "show/blackout",
    // "snapshot/<id>/recall", "timeline/<id>/play"…; made again when what they act on changes (lock held)
    const std::vector<std::unique_ptr<Parameter>> &showParams();
    static bool isShowParam(const QString &path);
    std::vector<std::unique_ptr<Parameter>> m_showParams;
    QHash<QString, Parameter *> m_showParamIndex; // by path: an Internal interaction looks one up each frame
    // The sequences that follow a clock (Sequencer: a step's timecode): each frame, their clock read, the steps it
    // passed given their GO (render thread, lock held). Made again when the sequences change, each one keeping where
    // its clock was.
    struct SequenceClock {
        quint64 sequence = 0, layer = 0;
        QString param;
        std::vector<std::pair<double, quint64>> cues; // (timecode, step's runtime id), by timecode
        double last = std::numeric_limits<double>::quiet_NaN(); // the clock at the last frame (none yet)
        bool muted = false;
    };
    std::vector<SequenceClock> m_sequenceClocks;
    quint64 m_sequenceClocksRevision = ~0ULL;
    void followSequenceClocks();
    quint64 m_showParamsKey = 0;
    void later(std::function<void()> f); // runs f on the engine's thread once the caller is done (any thread)
    struct InteractionFade {
        QString path; // "interaction/<id>/master"
        double from = 0, to = 0, time = 0, elapsed = 0;
        int curve = 0;
    };
    std::vector<InteractionFade> m_interactionFades; // render thread (lock held)
    void stepInteractionFades(double dt);
    // A number an Action takes to its value over a time (render thread, lock held). Another writer that moves it
    // meanwhile (the interface, a snapshot, OSC, an animation, another action) takes it over: the fade lets go.
    struct ActionFade {
        quint64 layer = 0;
        QString path;
        ParamInfo::Ramp ramp = ParamInfo::Ramp::Linear;
        double from = 0, to = 0, time = 0, elapsed = 0;
        double last = 0; // what it set last: another value, someone else's
        int curve = 3;
    };
    std::vector<ActionFade> m_actionFades;
    bool holdsDmxOutput(const QString &path) const;
    void writeDeviceOutput(quint64 id, const QString &address, double value, bool action);
    void queueDeviceValue(quint64 id, const QString &address, double value, bool normalized);
    void loadDevices(const QJsonObject &json);
    void updateDeviceConfiguration();
    void updateDeviceReferences();
    // The network's loop (pxs-core's), run by Qt's: it outlives what listens on it
    std::unique_ptr<pxs::core::net::Loop> m_netLoop;
    std::unique_ptr<pxs::LoopPump> m_netPump;
    std::unique_ptr<pxs::devices::Devices> m_devices;
    QJsonObject m_deviceJson;
    std::map<quint64, pxs::devices::Device> m_dmxDevices;
    using DeviceLevels = std::map<std::pair<quint64, QString>, double>;
    DeviceLevels m_deviceDmx, m_deviceDmxActions, m_timelineDeviceDmx, m_deviceLastSent;
    std::atomic<quint64> m_deviceProjectGeneration{0};
    bool writeInteractionOutput(const QString &path, double value, bool action);
    void sendInteractionOsc(const InteractionConsequence &c, double value);
    bool runConsequence(const InteractionConsequence &c, double sourceValue);
    void feedControlAction(const QString &path, double value); // lock held
    void stepActionFades(double dt);
    void updateMidiInputs();          // main thread
    void requestMidiInputUpdate();    // any thread; coalesced named Qt invocation
    Q_INVOKABLE void applyMidiInputUpdate();
    // The viewport routes (ATC) of each timecode device: the devices keep the others (TimecodeRoutes.cpp)
    std::map<quint64, QStringList> m_tcViewports;
    TimecodeRouter::AtcPatch m_atc; // Read by viewport ID to stamp a published frame with its timecode.
    std::unique_ptr<TimecodeRouter> m_tcRouter;
    void updateTimecodeRouting();              // the router told what each clock sends where (main thread)
    enum class PatchKind { Timecode, Midi, Audio };
    QString uniquePatchName(const QString &base, PatchKind kind) const; // lock held
    bool routeTargetExists(const QString &route) const;                 // lock held
    bool hasTimecodeOutput(quint64 id) const;
    QStringList timecodeRoutesOf(quint64 timecode) const; // its OUT patches, then its viewports
    void claimTimecodeRoutes();                           // a destination takes one timecode output (the first keeps it)
    void timecodeDevicesChanged();                        // the devices changed: the router is told only if a route or a port did
    QString m_timecodeSignature;                          // what the router was last told (the devices' timecode state)

    QString m_projectPath;
    IsfLibrary m_library;
    mutable std::vector<MediaItem> m_media; // the Media Bin's items (mediaId() makes one for a file that has none)
    mutable quint64 m_nextMediaId = 1;
    Snapshot linkMedia(Snapshot m) const;    // a snapshot as it is kept, and as it is given
    Snapshot resolveMedia(Snapshot m) const;
    Preset linkMedia(Preset p) const;
    Preset resolveMedia(Preset p) const;
    QSet<QString> m_binStreamsUdp; // streams of the Media Bin loaded with RTSP over UDP

    // Publishing: the viewports' publishers (Publishing.h)
    Publishing m_publishing;
    // Pixel mapping (Fixtures.h, PixelMapping.cpp)
    void preparePixelMapping(); // render thread, lock held, before the composition is drawn
    void stepPixelMapping(); // render thread, lock held, after the composition is drawn
    FixturePatch m_fixtures;                 // (m_mutex)
    std::vector<DmxOutput> m_dmxOutputs;     // (m_mutex) the DMX outputs the devices keep, copied when they change
    quint64 m_fixturesVersion = 1;           // (m_mutex) changes with it
    void followLineFixtures(); // the strips on a Line generator's line: their paths where it is now (lock held)
    quint64 m_fixturesFollowed = 0;          // render thread: the version the points and the sender follow
    QSize m_fixturePointsComp;               // render thread: the composition size the points were placed in
    std::vector<QPointF> m_fixturePoints;    // render thread
    quint64 m_fixturePointsRevision = 0;
    quint64 m_mappingRevision = 0;
    std::vector<std::array<float, 3>> m_mappingColors;
    pxs::dmx::Sender m_dmx;
    mutable std::mutex m_dmxMutex;
    using DmxOverrides = std::map<DmxKey, std::map<int, quint8>>;
    DmxOverrides m_interactionDmx, m_actionDmx; // engine lock
    DmxFrame m_fixtureDmx;
    bool m_hadInteractionDmx = false;
    DmxFrame m_dmxLast;                      // (m_dmxMutex) the universes last handed to the sender
    DmxFrame m_dmxOwnedLast;                 // (m_dmxMutex) and the channels that were ours (sACN priorities)
    std::map<quint64, std::vector<std::array<float, 3>>> m_fixtureLooks; // (m_dmxMutex) and what the pixels gave out
                          // render thread: true if it has some
};
