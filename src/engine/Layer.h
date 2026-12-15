#pragma once
#include "PxsNames.h"
#include <set>
#include "Model3D.h"
#include "Path3D.h"
#include "Anim.h"
#include "AudioStream.h"
#include "ClockGenerator.h"
#include "TextWriting.h"
#include "ImageUtil.h"
#include "Isf.h"
#include <map>
// How a layer animation's card is shown in the Anim tab (saved with the project, not part of the animation)
struct LayerAnimView {
    bool pinned = false, folded = false;
};

#include "LineGenerator.h"
#include "LiveInput.h"
#include "Mapping.h"
#include "Masks.h"
#include "TimecodeClock.h"
#include <pxs/Parameter.h>
#include "Publish.h"
#include "VideoDecoder.h"
#include "VideoFrame.h"
#include "WebPage.h"
#include "Tox.h"

#include <QColor>
#include <QColorSpace>
#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QRectF>
#include <QSize>
#include <QString>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <vector>

// What feeds a layer's picture. `Layer`: the picture of another layer of the composition, tapped either
// before or after its effect chain (see LayerTap) — the same picture can be mapped and treated twice.
// `Text`: rendered text layer with system fonts, word wrapping, and animation. `Web`: a web page (WebPage.h).
enum class SourceType { None, Video, Image, Isf, Audio, Layer, Text, Input, Web, Tox, Model, Light, Path, Camera };

// The Text generator is built in: the Media Bin lists it under Generators with this (virtual) path, so that it is
// dragged onto a layer like any media.
inline const QString kTextGeneratorPath = QStringLiteral("/NyxMap/Generators/Text");
inline bool isTextGeneratorPath(const QString &p) { return QString(p).replace('\\', '/').endsWith(kTextGeneratorPath); }
// The Cursive generator: a text layer in a cursive font, ready to be written as by a pen (TextWriting.h)
inline const QString kCursiveGeneratorPath = QStringLiteral("/NyxMap/Generators/Cursive");
inline bool isCursiveGeneratorPath(const QString &p) { return QString(p).replace('\\', '/').endsWith(kCursiveGeneratorPath); }
// The Timecode generator: a text layer that shows a timecode (TimecodeClock.h), from the Media Bin like a file
inline const QString kTimecodeGeneratorPath = QStringLiteral("/NyxMap/Generators/Timecode");
inline bool isTimecodeGeneratorPath(const QString &p) { return QString(p).replace('\\', '/').endsWith(kTimecodeGeneratorPath); }
// The Countdown, Stopwatch and Clock generators: text layers that show a time (ClockGenerator.h), from the Media Bin too
inline const QString kCountdownGeneratorPath = QStringLiteral("/NyxMap/Generators/Countdown");
inline const QString kChronometerGeneratorPath = QStringLiteral("/NyxMap/Generators/Chronometer");
inline const QString kClockGeneratorPath = QStringLiteral("/NyxMap/Generators/Clock");
inline std::optional<ClockKind> clockGeneratorOfPath(const QString &p)
{
    const QString q = QString(p).replace('\\', '/');
    if (q.endsWith(kCountdownGeneratorPath)) return ClockKind::Countdown;
    if (q.endsWith(kChronometerGeneratorPath)) return ClockKind::Stopwatch;
    if (q.endsWith(kClockGeneratorPath)) return ClockKind::Clock;
    return std::nullopt;
}
inline QString clockGeneratorPath(ClockKind k)
{
    return k == ClockKind::Countdown ? kCountdownGeneratorPath : k == ClockKind::Stopwatch ? kChronometerGeneratorPath : kClockGeneratorPath;
}
// Built-in 3D objects of the Media Bin's 3D Primitives, dropped onto a 3D scene: a Path (Path3D.h) and an Empty
// (a Merge 3D: a point to place, hold or aim at)
inline const QString kPath3dPath = QStringLiteral("/NyxMap/3D Objects/Path");
inline const QString kEmpty3dPath = QStringLiteral("/NyxMap/3D Objects/Empty");
inline bool isPath3dPath(const QString &p) { return QString(p).replace('\\', '/').endsWith(kPath3dPath); }
inline bool isEmpty3dPath(const QString &p) { return QString(p).replace('\\', '/').endsWith(kEmpty3dPath); }
inline const QString kCamera3dPath = QStringLiteral("/NyxMap/3D Objects/Camera");
inline bool isCamera3dPath(const QString &p) { return QString(p).replace('\\', '/').endsWith(kCamera3dPath); }
// The Web Page generator (WebPage.h), the same way (offered only when the application has a browser)
inline const QString kWebGeneratorPath = QStringLiteral("/NyxMap/Generators/Web Page");
inline bool isWebGeneratorPath(const QString &p) { return QString(p).replace('\\', '/').endsWith(kWebGeneratorPath); }
// The Line generator (LineGenerator.h): an ISF generator of the application, kLineGeneratorPath its virtual path
// Where the picture of a layer used as a source is taken
enum class LayerTap {
    PreFx = 0,  // after its ROI and color, before its effect chain
    PostFx = 1, // after its effect chain (its own mapping and opacity are not part of it)
    Source = 2, // its source's own picture, as decoded or generated: before its ROI, its color and its effects
};
QString layerTapName(LayerTap t); // "Source", "Pre-FX", "Post-FX"
QString layerTapKey(LayerTap t);
LayerTap layerTapFromKey(const QString &k);
enum class BlendMode { Normal, Add, Screen, Multiply, Subtract, Difference };
inline constexpr BlendMode kBlendModes[] = {BlendMode::Normal,   BlendMode::Add,      BlendMode::Screen,
                                            BlendMode::Multiply, BlendMode::Subtract, BlendMode::Difference};
// What a video or a sound does at its end: freeze on the last frame, loop, play backwards and forwards,
// or stop and go black (and silent).
enum class PlayMode { OneShot, Loop, PingPong, Stop };

QString playModeName(PlayMode m);
QString playModeKey(PlayMode m);
PlayMode playModeFromKey(const QString &k, PlayMode fallback = PlayMode::Loop);

QString blendModeName(BlendMode m);
QString blendModeKey(BlendMode m);
BlendMode blendModeFromKey(const QString &k);

// Color tab. First the balance, as in DaVinci Resolve: temperature (blue -4000 .. yellow +4000) and
// tint (green -100 .. magenta +100), luminance kept; then a color removed (filter) and a color added (light), RGB 0..1:
// out = balance(in) * (1 - remove) + add
struct ColorAdjust {
    float temp = 0, tint = 0;
    float add[3] = {0, 0, 0};
    float remove[3] = {0, 0, 0};
    // Switches: the whole color section, then one per parameter. A parameter switched off keeps its value
    // (it comes back as it was) but is not applied.
    bool enabled = true, tempOn = true, tintOn = true, addOn = true, removeOn = true;
    // Where the section applies: another layer's picture stretched over this one, fully on white, not at all on
    // black or transparent (0: everywhere). As the mask of an effect, but once for the whole section.
    quint64 maskLayer = 0;
    bool maskInvert = false;
    static constexpr float kTempRange = 4000, kTintRange = 100;

    // What the rendering applies: a parameter that is off is neutral
    ColorAdjust effective() const
    {
        ColorAdjust e = *this;
        if (!enabled || !tempOn) e.temp = 0;
        if (!enabled || !tintOn) e.tint = 0;
        for (int c = 0; c < 3; ++c) {
            if (!enabled || !addOn) e.add[c] = 0;
            if (!enabled || !removeOn) e.remove[c] = 0;
        }
        return e;
    }
    // Gains of the balance (1, 1, 1 when neutral)
    void balanceGains(float g[3]) const
    {
        const float t = temp / kTempRange, m = tint / kTintRange;
        g[0] = (1 + 0.4f * t) * (1 + 0.25f * m);
        g[1] = 1 - 0.3f * m;
        g[2] = (1 - 0.4f * t) * (1 + 0.25f * m);
        const float luma = 0.2126f * g[0] + 0.7152f * g[1] + 0.0722f * g[2];
        for (int c = 0; c < 3; ++c) g[c] = luma > 1e-6f ? g[c] / luma : 1.0f;
    }
    bool isIdentity() const
    {
        if (temp != 0.0f || tint != 0.0f) return false;
        for (int c = 0; c < 3; ++c)
            if (add[c] != 0.0f || remove[c] != 0.0f) return false;
        return true;
    }
    bool operator==(const ColorAdjust &o) const
    {
        if (temp != o.temp || tint != o.tint) return false;
        if (enabled != o.enabled || tempOn != o.tempOn || tintOn != o.tintOn || addOn != o.addOn ||
            removeOn != o.removeOn || maskLayer != o.maskLayer || maskInvert != o.maskInvert)
            return false;
        for (int c = 0; c < 3; ++c)
            if (add[c] != o.add[c] || remove[c] != o.remove[c]) return false;
        return true;
    }
    bool operator!=(const ColorAdjust &o) const { return !(*this == o); }
};

// The Text generator's settings: what is typed and how it is set. Plain data, copied by the snapshots' fades.
// A layer's matte: another layer's picture that sets where it shows (a track matte), on top of its masks. Its
// luminance (times its alpha) or its alpha: shown fully on white, not at all on black or transparent, in proportion
// in between; inverted, the other way. Taken either as that layer appears in the composition (its place, its mapping,
// its own masks: what lines up on the screen), or stretched over this layer's own picture (as the mask of an effect).
struct LayerMatte {
    enum class Channel { Luma = 0, Alpha };
    enum class Space { Composition = 0, Picture };
    quint64 layer = 0; // 0: none
    Channel channel = Channel::Luma;
    bool invert = false;
    Space space = Space::Composition;
    bool operator==(const LayerMatte &o) const
    {
        return layer == o.layer && channel == o.channel && invert == o.invert && space == o.space;
    }
    QJsonObject toJson() const; // {} when none
    static LayerMatte fromJson(const QJsonObject &o);
};

struct TextSource {
    QString content;                           // the text
    QString font = QStringLiteral("Arial");    // system font family
    int size = 48;                             // pixels
    QColor color = QColor(255, 255, 255);
    Qt::Alignment align = Qt::AlignHCenter | Qt::AlignVCenter; // left / center / right / justify | top / middle / bottom
    float lineHeight = 1.2f;                   // multiple of the font's line spacing
    float letterSpacing = 0.0f;                // pixels added between the letters
    bool bold = false, italic = false, underline = false, strike = false;
    float outline = 0.0f;                      // outline width in pixels (0: none)
    QColor outlineColor = QColor(0, 0, 0);
    bool shadow = false;                       // drop shadow, offset in pixels
    QColor shadowColor = QColor(0, 0, 0, 160);
    float shadowX = 4.0f, shadowY = 4.0f;
    int width = 1920, height = 1080;           // size of its picture

    // Typewriter: a snapshot that gives another text types it over its time. The shown text goes from `typedFrom` to
    // `content` (erasing back to what they share, then typing) as `typeProgress` goes from 0 to 1; not typing when
    // `typeDur` is 0.
    QString typedFrom;
    double typeElapsed = 0, typeDur = 0, typeProgress = 1;
    int typeCurve = 0; // easing of the typing (EasingCurve, Snapshots.cpp)

    // Written as by a pen: `writeProgress` from 0 (nothing) to 1 (all of it, as any text), by its own transport over
    // `writeDuration` seconds, or driven like any value (a timeline, a snapshot's fade, OSC). Any text can; `cursive`
    // only says it was made by the Cursive generator
    bool cursive = false;
    float writeProgress = 1.0f;
    float writeDuration = 4.0f;
    bool writePlaying = false;

    QString shown() const
    {
        if (typeDur <= 0) return content;
        const QString &a = typedFrom, &b = content;
        int c = 0;
        while (c < a.size() && c < b.size() && a[c] == b[c]) ++c;
        const int del = int(a.size()) - c, total = del + int(b.size()) - c;
        const int steps = int(std::clamp(typeProgress, 0.0, 1.0) * total);
        return steps <= del ? a.left(int(a.size()) - steps) : b.left(c + steps - del);
    }
    void stopTyping() { typeDur = typeElapsed = 0; typeProgress = 1; typedFrom.clear(); }
    // Values kept in their useful range (a project or a snapshot read from a file may hold anything)
    void sanitize()
    {
        size = std::clamp(size, 1, 1000);
        lineHeight = std::clamp(lineHeight, 0.1f, 10.0f);
        letterSpacing = std::clamp(letterSpacing, -200.0f, 500.0f);
        outline = std::clamp(outline, 0.0f, 200.0f);
        shadowX = std::clamp(shadowX, -2000.0f, 2000.0f);
        shadowY = std::clamp(shadowY, -2000.0f, 2000.0f);
        width = std::clamp(width, 1, 16384);
        height = std::clamp(height, 1, 16384);
        if (font.isEmpty()) font = QStringLiteral("Arial");
        writeProgress = std::clamp(writeProgress, 0.0f, 1.0f);
        writeDuration = std::clamp(writeDuration, 0.05f, 3600.0f);
    }
};

// The pace of all time in the software: the composition's speed (0..10), 0 while paused. Media playheads,
// shaders' TIME, timelines, snapshot fades and sequences all move at this multiple of real time.
inline std::atomic<double> &timeScale()
{
    static std::atomic<double> k{1.0};
    return k;
}

// A still image's declared sample depth, from the format Qt decodes it to (before upload conversion): "16-bit",
// "10-bit", "float" (EXR, HDR…) or "8-bit or less"
inline QString imageSourceDepth(QImage::Format f)
{
    switch (f) {
    case QImage::Format_RGBA64: case QImage::Format_RGBX64: case QImage::Format_RGBA64_Premultiplied:
    case QImage::Format_Grayscale16:
        return QStringLiteral("16-bit");
    case QImage::Format_BGR30: case QImage::Format_A2BGR30_Premultiplied:
    case QImage::Format_RGB30: case QImage::Format_A2RGB30_Premultiplied:
        return QStringLiteral("10-bit");
    case QImage::Format_RGBX16FPx4: case QImage::Format_RGBA16FPx4: case QImage::Format_RGBA16FPx4_Premultiplied:
    case QImage::Format_RGBX32FPx4: case QImage::Format_RGBA32FPx4: case QImage::Format_RGBA32FPx4_Premultiplied:
        return QStringLiteral("float");
    default:
        return QStringLiteral("8-bit or less");
    }
}

class Engine;
class AudioEffectChain;

struct Layer {
    // Identity and structure. A group is a layer without source whose picture is the composite of its members;
    // members immediately follow their group in the layer list, and a group can hold other groups.
    // Layers and groups live in the composition: one pixel space, set in the Composition tab.
    // A viewport is a window onto that space with its own size in pixels, sent to a screen (and published).
    // It holds nothing: it shows the part of the composition its Spatial places it on, with its own ROI,
    // color, effects and opacity. Viewports come first in the list and are never inside a group.
    quint64 id = 0;     // unique in the composition, saved in the project
    quint64 parent = 0; // id of the group containing the layer (0: top level)
    bool isGroup = false;
    bool collapsed = false; // group folded in the layer list

    // Viewport
    bool isViewport = false;
    int vpWidth = 1920, vpHeight = 1080; // size of its picture, in pixels
    QString vpResolvedScreen;            // actual screen name, refreshed by the output window controller
    QString vpScreen;                    // screen it is shown on (empty: the main one)
    int vpMode = 0;                      // 0 hidden, 1 windowed, 2 fullscreen
    bool testCard = false;               // a viewport shows its test card instead (a setup aid: not saved)
    // Output-only calibration, after viewport effects/opacity and before the
    // composition fader/blackout. Its defaults leave the pixels as they are.
    QString outputInputSpace = QStringLiteral("srgb"), outputSpace = QStringLiteral("same");
    double outputExposure = 0; // stops, applied between decode and encode
    // A viewport's output seen from its projector: mirrored across, upside down, and the soft edge that blends it into
    // its neighbour (left, right, top, bottom). A width in output pixels (0: none); the curve is the exponent of the
    // blend in linear light (2: Bourke's, the pair of overlapping edges then adds up to one), the gamma that of the projectors
    bool flipX = false, flipY = false;
    double softWidth[4] = {0, 0, 0, 0};
    double softCurve[4] = {2, 2, 2, 2};
    double softGamma = 2.2;
    double softBlack = 0;                      // the black lifted outside the overlap, in % of white (a projector's black adds up in it)
    double guideColor[3] = {0.2, 0.8, 1.0};    // its color in the blend guide
    // The blend guide: what the output shows instead of its picture to line up the projectors (the interface's, never saved):
    // 0 off, 1 pattern, 2 white, 3 grey, 4 black; only the overlap; with the ramp applied
    int guideMode = 0;
    bool guideOnly = false, guideRamp = true;
    // Its warp: the picture on its output, as the projector throws it (a corner pin and a mesh over the output's whole
    // frame, as a layer's mapping has them; it stays upright, full frame, when there is none)
    Mapping warp;
    int warpEdit = 0; // what its view lets drag: 0 nothing, 1 its corners, 2 its mesh points (the interface's, never saved)
    // A cross over its output where the pointer is in a view of it, to see where a warp point would go (normalized, origin
    // top left; negative: none). Transient: never saved, never in a snapshot
    QPointF probe{-1, -1};
    bool softEdgeActive() const { return softWidth[0] > 0 || softWidth[1] > 0 || softWidth[2] > 0 || softWidth[3] > 0; }
    bool outputTreated() const { return softEdgeActive() || softBlack > 0 || guideMode > 0; }
    PublishSettings vpPublish;           // NDI, OMT, Syphon, Spout of this viewport
    // How much of this item each viewport shows (an item at the top of the list; inside a group, the group decides).
    // A viewport that is not in the map shows it fully, so a viewport created later shows everything.
    std::map<quint64, float> viewportOpacity;

    QString name;
    bool enabled = true; // off: the layer is not rendered, not heard, not shown
    bool locked = false;          // no edit allowed (the visibility and the transport stay available)
    // Solo: while any layer is soloed, only the soloed ones are drawn (with their groups and members). A setup aid:
    // not saved, not undone, not in snapshots.
    bool solo = false;
    bool soloMuted = false;  // and its sound: when what is soloed has a sound of its own (render thread)
    bool soloHidden = false; // left out by another layer's solo this frame (render thread)
    bool parentEnabled = true;    // the group containing the layer is visible (updated every frame)
    float opacity = 1.0f;
    BlendMode blend = BlendMode::Normal;

    int roiMode = 0; // 0 rectangle, 1 triangle, 2 quad
    std::array<QPointF, 4> roiPoints{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
    QRectF roi{0, 0, 1, 1};      // part of the source picture used (normalized, origin top left)
    ColorAdjust color;
    bool effectsEnabled = true;   // general switch of the effect chain
    // The other categories' switches (the inspector's on / off by each page): off, every value is kept but not applied.
    // Composite off: drawn Normal, without its matte · Spatial off: full frame, uncropped · Masks off: the whole picture
    // shows · Animations off: its own animations hold (a timeline still drives it)
    bool compositeEnabled = true, spatialEnabled = true, masksEnabled = true, animsEnabled = true;
    BlendMode shownBlend() const { return compositeEnabled ? blend : BlendMode::Normal; }
    bool matteShown() const { return compositeEnabled && matte.layer; }

    SourceType type = SourceType::None;
    QString sourcePath;
    QString error;
    // An image from a Photoshop file: the layer of the file it shows, -1 all of them; its name finds it again when
    // the file has changed since
    int psdLayer = -1;
    QString psdLayerName;
    // A video: an image sequence's pattern, first number and rate, or a live stream (its URL in sourcePath)
    VideoSource videoSource;
    // SourceType::Layer: the layer whose picture is used, and where it is tapped
    quint64 sourceLayer = 0;
    LayerTap sourceTap = LayerTap::PostFx;
    bool referenced = false; // used as a source by another layer: rendered even when hidden (every frame)
    bool needed = true;      // its picture is drawn this frame (shown, or referenced): uploaded and rendered
    bool renderPaused = false; // a picture loaded while paused: drawn once (the others hold their frame)
    bool pictureCulled = false; // needs one draw if it becomes visible while paused
    // File missing on load: path and type are kept (save, media bin, relink)
    SourceType missingType = SourceType::None;

    // Video and audio: transport shared by the picture and the sound
    std::unique_ptr<VideoDecoder> video;
    VideoFrame frame;                       // the last one fetched from the decoder
    bool frameUploaded = true;              // and already on the GPU
    double videoHiddenSeconds = 0;
    bool videoDecodeIdle = false;
    // Mipmaps of its picture made for this frame of the video (a plain video: made again only for a new frame)
    bool playing = true;
    int64_t timeFedNs = 0; // when the OSC feedback was last told its time (only while it plays: a playhead is read ten times a second)
    PlayMode mode = PlayMode::Loop;
    bool ended = false; // Stop mode: the end was reached, the layer shows nothing
    // Transport: the clock advances with |speed| from a reposition (load, seek, direction or mode change);
    // the Timeline turns it into a position (legs forwards / backwards). Negative speed plays backwards.
    double speed = 1.0;
    double clock = 0.0, origin = 0.0;
    int dir = 1;
    uint64_t timelineId = 1; // incremented at every reposition (the sound resynchronizes)
    double inPoint = 0, outPoint = -1; // played range (out < 0: end of the media)
    // Source › Time, a value that says where it plays (a timeline, an interaction, a Timecode it follows): written by whatever
    // drives it (an interaction writes only what changes: a target that stands still holds). Engine::chaseTime reads it: close to where the media is and moving as it does, it is left to run (and the sound with
    // it); otherwise the media goes to it (a scrub, silent). Not driven for a frame: it plays on from where it is, on its own clock
    struct TimeChase {
        double target = 0;
        bool armed = false;    // written once: until nothing drives it any more, it holds the last value written
        bool fresh = false;    // written since the last frame
        bool hasDriver = false; // something (an animation, a timeline, an interaction) is aimed at it: checked every few frames
        int recheck = 0;
        bool driven = false;   // was driven the frame before as well
        bool locked = true;    // the target moves as the media does: the media runs
        double winAge = 0, winTarget = 0; // the quarter second its speed is measured over
        int jumps = 0;         // how many times it was repositioned (what a test counts)
    } chase;

    // Sound: audio layer, or audio track of a video layer (null if the file has none)
    std::shared_ptr<AudioStream> audio;
    std::shared_ptr<AudioEffectChain> audioEffects;
    // A sound instrument that listens to the picture (Video Sonification): the viewport whose output it analyses, by id
    // (0: the first viewport). Its own setting, not the composition's: each viewport is a picture of its own
    quint64 sonificationViewport = 0;
    float volume = 1.0f; // linear gain, 0..2
    bool muted = false;

    // Video / image / live input: source texture (fed in the render thread)
    QString imageColorInfo; // tagged source profile and original depth, before upload conversion
    QColorSpace imageProfile;
    QString sourceColorSpace = QStringLiteral("auto");
    // Only uncommon SDR ICC profiles need a second upload; common spaces use
    // the source shader. Original pixels remain available for manual overrides.
    QImage pendingAutoImage;
    // An HDR image (.hdr, .exr): its pixels as read, linear floats not clipped, for what needs them (a 3D scene's
    // environment: its "HDR file" stage). The layer's own picture is the clipped one, as any image's
    std::vector<float> pendingHdr;
    QSize pendingHdrSize;
    QString sourceColorCachedKey;
    std::unique_ptr<LiveInput> input; // a live input (its URI in sourcePath): frames come in on its own thread
    QImage pendingImage; // image to upload to the GPU on the next frame
    int srcWidth = 0, srcHeight = 0;

    // Text generator (type Text): its settings, and the texture they are drawn into (render thread)
    TextSource text;
    std::shared_ptr<TextWriting> textWriting; // render thread: the text being written
    QString textWritingKey;
    QString textKey; // what textTex shows (text and style): redrawn only when it changes

    // 3D (Model3D.h). A 3D Scene is a group (isGroup) whose picture is its objects rendered by its camera; its members
    // are 3D objects only: models (type Model: its file, read; its meshes reach the GPU on the render thread) and lights
    // (type Light)
    bool scene3d = false;
    int sceneComputed = 0; // the triangles its last frame drew (the QRhi renderer sets it)
    // A Merge 3D (only in a 3D scene or another Merge 3D): a transform for what it holds, models, lights and other Merge
    // 3Ds. It is not rendered: its scene draws what it holds. Its transform is modelPlacement's
    bool merge3d = false;
    SceneSettings scene;
    std::shared_ptr<Model3D> model;
    ModelPlacement modelPlacement;

    quint64 sceneDefaultMaterial = 0;
    quint64 modelMaterial = 0;
    // Its 3D FX (a model, an Instance, a Merge 3D, a light or a camera: see Fx3d), as the inspector lists them: none by
    // default, each with its own settings and its own switch, applied in list order; several of a kind can follow each
    // other. A parameter reaches one by its id ("fx3d/<id>/amount")
    std::vector<Fx3dEntry> fx3d;
    quint64 fx3dNext = 1; // the id of the next one (an id is not used again in a layer)
    Fx3dEntry *fx3dById(quint64 id)
    {
        for (Fx3dEntry &e : fx3d)
            if (e.id == id) return &e;
        return nullptr;
    }
    const Fx3dEntry *fx3dById(quint64 id) const { return const_cast<Layer *>(this)->fx3dById(id); }
    Fx3dEntry &addFx3d(Fx3d kind)
    {
        Fx3dEntry e;
        e.id = fx3dNext++;
        e.kind = kind;
        e.s = Fx3dSettings::defaults(kind);
        fx3d.push_back(e);
        return fx3d.back();
    }
    // The first of that kind that is on (the one that counts where a kind acts once), or none
    const Fx3dEntry *fx3dFirst(Fx3d kind) const
    {
        for (const Fx3dEntry &e : fx3d)
            if (e.kind == kind && e.enabled) return &e;
        return nullptr;
    }
    bool fx3dOn(Fx3d kind) const { return fx3dFirst(kind) != nullptr; }
    // What this object can have: a model all of them (an Instance shows its original's shape, so only the placement ones);
    // a Merge 3D, a light and a camera Follow Path
    bool canHaveFx3d(Fx3d kind) const
    {
        if (type == SourceType::Model) return !isShapeFx3d(kind) || !instanceOf;
        return kind == Fx3d::FollowPath && (type == SourceType::Light || type == SourceType::Camera || merge3d);
    }
    std::shared_ptr<Material3D> material;
    // An Instance (a model layer with no model of its own): the model it shows, and that model's material, picture,
    // displacement, shading and detail; its own transform and 3D FX. Edit the original and every instance changes. With
    // its own material, its colour, metal and roughness are its own. Never holds the model (releasing it would take the
    // original's GPU meshes): Engine::modelOf
    quint64 instanceOf = 0;
    bool instanceOwnMaterial = false;
    quint64 modelPicture = 0; // a model: the layer whose picture (after its FX) covers it, over its UVs (0: its materials)
    quint64 lightLookAt = 0;   // a light: the 3D object of its scene it points at, when it looks at something (0: a point)
    // Where that layer's picture is taken (as an FX mask's): -1 its final picture, 0 its source (before its FX), k after
    // its FX k
    int modelPictureStage = -1;
    // A 3D scene: the layer whose picture (equirectangular: an HDRI, a video…) surrounds it and lights it, at a stage
    quint64 sceneEnvironment = 0;
    int sceneEnvironmentStage = -1;
    LightSettings light;
    // A Path (type Path): points laid out by a rule, placed by modelPlacement (Path3D.h)
    Path3D path3d;
    // A 3D scene: the Camera object it is seen through (0: its own orbit camera, SceneSettings)
    quint64 activeCamera = 0;
    // A camera (type Camera): where it points, its field of view; the 3D object of its scene it looks at (0: its point)
    CameraSettings camera;
    quint64 lookAtObject = 0;
    bool is3dObject() const
    {
        return type == SourceType::Model || type == SourceType::Light || type == SourceType::Path || type == SourceType::Camera ||
               merge3d;
    }

    // TouchDesigner component: native SDK access stays on the render thread.
    ToxSettings tox;
    std::unique_ptr<ToxPlayer> toxPlayer;
    void applyTox() { tox.sanitize(); if (toxPlayer) toxPlayer->configure(tox); }

    // Web Page generator: its settings and page; sourceTex holds its newest picture.
    WebSource web;
    std::unique_ptr<WebPage> webPage;
    void applyWeb()
    {
        web.sanitize();
        if (webPage) webPage->configure(web);
    }

    // ISF generator
    std::unique_ptr<IsfInstance> generator;
    int genWidth = 1920, genHeight = 1080;

    // ISF effect chain
    std::vector<std::unique_ptr<IsfInstance>> effects;

    // Render thread. vpPictureUsed: another layer, a shader, a model or the inspector's preview shows the viewport's picture
    // this frame
    bool vpPictureUsed = false;
    // Its masks (Masks.h): edited by the interface, drawn by the render thread when their revision changes
    std::vector<Mask> masks;
    LayerMatte matte; // another layer's picture as its matte (none: layer 0)
    // A Timecode generator (a text source showing its clock): its settings and its clock
    std::optional<TimecodeSettings> timecode;
    std::shared_ptr<TimecodeClock> tcClock;
    // A Countdown, Stopwatch or Clock generator (a text source showing its time): its settings and its transport
    std::shared_ptr<ClockGenerator> clockGen;
    unsigned masksRevision = 1;
    // A Line generator's lines (LineGenerator.h), in its own frame: edited by the interface (linesRevision changes),
    // handed to its shader by the render thread as a texture of segments
    std::vector<LinePath> lines;
    unsigned linesRevision = 1;
    unsigned shapeMaskSurfaceRev = 0, shapeMaskCompRev = 0;
    QSize shapeMaskSurfaceSize, shapeMaskCompSize;

    Mapping mapping;
    bool isMappingZone = false;
    // A zone is geometry only, until its fill is on: then it projects a flat color (and its name) through its mapping,
    // to line a screen up
    bool zoneFill = false;
    QColor zoneColor = QColor(255, 255, 255);
    bool zoneShowName = true;
    quint64 mappingZone = 0; // stable layer id of a geometry-only Zone in the same canvas
    // Animations of its own numbers (one track each, on this layer): the Anim tab (see Engine::setLayerAnims)
    std::vector<Animation> anims;
    std::map<QString, LayerAnimView> animViews; // by the number driven: how its card is shown in the Anim tab

    bool meshUsesGrid = false;
    Mapping meshShape;   // the mapping they were built from

    // Transition used when a snapshot gives this layer another source (ISF with startImage, endImage, progress;
    // empty: the default one, chosen in the settings)
    QString transition;
    float transitionGain = 1.0f; // sound during such a transition: the incoming source rises, the outgoing one falls

    // Its pictures along its effects that a mask takes (stage k: after its effect k), kept: the effects after them
    // write their targets again. stageTex[k]: this frame's (0: its source), valid for the stages wanted only
    std::set<int> stagesWanted;          // made each frame (Engine::markNeeded)

    // Frame render result: the size of its picture after its ROI (the QRhi renderer sets it)
    int finalW = 0, finalH = 0;

    // Its parameters (Parameter.h), the ones it has as it is now: its own, its generator's (speed, param/<input>) and
    // its effects' (fx/<fx>/…). Made again when what it is changes (its kind, its source, its effects, the
    // composition's size). The engine's lock is held.
    const std::vector<Parameter *> &parameters();
    Parameter *parameter(const QString &path); // null: it has none at that address
    Engine *engine = nullptr; // owner for validated Timecode configuration writes
    const QSize *compSize = nullptr;           // the composition's (set by the engine): its parameters in pixels
    std::vector<std::unique_ptr<Parameter>> paramStore;
    std::vector<Parameter *> paramList;
    QHash<QString, Parameter *> paramIndex; // by address
    quint64 paramKey = 0; // a hash of what they were made from (LayerParams.cpp)
    // Values read from a file for parameters it does not have now (a media file missing: its speed, its in and out
    // points…): written back as they were when it is saved
    QJsonObject extraParams;

    // Its transport, changed from where it is: the speed (below 0 it turns round there), the play mode, the
    // played range (kept within the media; out < 0: its end)
    void setSpeed(double speed);
    void setPlayMode(PlayMode mode);
    void setInOut(double in, double out);

    bool hasTransport() const { return video || audio; }
    double duration() const { return video ? video->duration() : audio ? audio->duration() : 0.0; }
    float audioGain() const { return enabled && parentEnabled && !muted && !ended && !soloMuted ? volume * transitionGain : 0.0f; }
    bool repeats() const { return mode == PlayMode::Loop || mode == PlayMode::PingPong; }
    Timeline timeline() const
    {
        Timeline t;
        t.duration = duration();
        t.mode = mode == PlayMode::Loop ? Timeline::Loop : mode == PlayMode::PingPong ? Timeline::PingPong : Timeline::Once;
        t.origin = origin;
        t.dir = dir;
        t.in = inPoint;
        t.out = outPoint;
        return t;
    }
    double position() const { return timeline().position(clock); }
    bool atEnd() const { return timeline().ended(clock); } // One-shot / Stop: played to the end
    int sourceWidth() const
    {
        return type == SourceType::Isf ? genWidth : type == SourceType::Text ? text.width : type == SourceType::Web ? web.width : srcWidth;
    }
    int sourceHeight() const
    {
        return type == SourceType::Isf ? genHeight : type == SourceType::Text ? text.height : type == SourceType::Web ? web.height : srcHeight;
    }
    bool hasPicture() const
    {
        return isGroup || isViewport ||
               (type != SourceType::Audio && !is3dObject() && !(type == SourceType::None && missingType == SourceType::Audio));
    }
    bool isText() const { return type == SourceType::Text; }
    QSize viewportSize() const { return QSize(std::max(1, vpWidth), std::max(1, vpHeight)); }
    float opacityIn(quint64 viewport) const
    {
        const auto it = viewportOpacity.find(viewport);
        return it == viewportOpacity.end() ? 1.0f : it->second;
    }
    bool shownIn(quint64 viewport) const { return opacityIn(viewport) > 0.0f; }
    static QRectF fullRoi() { return QRectF(0, 0, 1, 1); }
};
