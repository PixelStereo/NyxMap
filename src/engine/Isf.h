#pragma once
#include "PxsNames.h"
#include <array>
// Implementation of the ISF format (Interactive Shader Format, Vidvox v2 spec):
// JSON header parsing, translation to GLSL 330 core, multi-pass rendering,
// persistent and float buffers, imported images.

#include <QImage>
#include <pxs/Parameter.h>
#include <QJsonObject>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>
#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

// Value of a parameter (any numeric type), for undo.
struct IsfValue {
    double f = 0;
    bool b = false;
    int l = 0;
    QPointF p;
    float c[4] = {0, 0, 0, 0};
    bool operator==(const IsfValue &o) const
    {
        return f == o.f && b == o.b && l == o.l && p == o.p && c[0] == o.c[0] && c[1] == o.c[1] && c[2] == o.c[2]
               && c[3] == o.c[3];
    }
    bool operator!=(const IsfValue &o) const { return !(*this == o); }
};

class QRhi;
class QRhiCommandBuffer;
class QRhiTexture;
class RhiTarget;

struct IsfInput {
    enum Type { Event, Bool, Long, Float, Point2D, Color, Image, Audio, AudioFFT, Unknown };
    QString name, label;
    Type type = Unknown;
    bool isInputImage = false; // the input image of a filter

    double fMin = 0, fMax = 1, fDefault = 0, fValue = 0;
    bool bValue = false, bDefault = false;
    int lValue = 0, lDefault = 0;
    QVector<int> lValues;
    QStringList lLabels;
    QPointF pValue, pDefault, pMin, pMax;
    bool hasPointRange = false;
    float cValue[4] = {1, 1, 1, 1}, cDefault[4] = {1, 1, 1, 1};
    bool eventFired = false;

    QString imagePath; // image chosen by the user for a secondary image input
    // Or another layer's picture (after its effects), taken at every frame (0: none): its id, saved; the engine
    // binds the picture (extTex) before each render
    quint64 imageLayer = 0;
    // A NyxMap extension ("LAYER_ONLY": true): the input shows a layer, never an image file
    bool layerOnly = false;
    // A picture of the engine for this input instead (transitions: startImage, endImage), set by the QRhi renderer
    int extW = 0, extH = 0;
    QRhiTexture *rhiExt = nullptr; // (its size: extW × extH)

    // An "audio" or "audioFFT" input: the sound it shows (saved), and its MAX (the columns wanted; 0: the native
    // width). The engine binds the shared analysis texture before each render.
    enum AudioSource { LiveInput, Program };
    AudioSource audioSource = LiveInput;
    int audioMax = 0;

    static QString typeName(Type t);
    // A number (or numbers) a timeline, an animation or a snapshot's fade can move: a float, a choice among numbers,
    // a point (x, y), a color (r, g, b, a)
    bool isNumber() const { return type == Float || type == Long || type == Point2D || type == Color; }

    IsfValue value() const
    {
        IsfValue v;
        v.f = fValue;
        v.b = bValue;
        v.l = lValue;
        v.p = pValue;
        std::copy(cValue, cValue + 4, v.c);
        return v;
    }
    void setValue(const IsfValue &v)
    {
        fValue = v.f;
        bValue = v.b;
        lValue = v.l;
        pValue = v.p;
        std::copy(v.c, v.c + 4, cValue);
    }
};

struct IsfPass {
    QString target, widthExpr, heightExpr;
    bool persistent = false, isFloat = false;
    // A NyxMap extension for particles: the pass draws POINTS points (a number or an expression) instead of a quad,
    // each a square of two triangles placed by the vertex shader: isf_PointIndex() says which point (typically read
    // from a FLOAT target holding the particles' state), gl_Position = isf_PointSprite(its centre, its size in
    // pixels); the fragment shader has gl_PointCoord. BLEND: "ADD" (default) or "ALPHA", premultiplied.
    // CLEAR false: drawn over what the target already holds instead of transparent black.
    // Other ISF hosts ignore these keys.
    QString pointsExpr;
    bool alphaBlend = false, clear = true;
};

struct IsfTarget {
    QString name;
    bool persistent = false, isFloat = false;
};

struct IsfImported {
    QString name, path;
};

// Shared resources provided by the engine at render time.
struct IsfRenderContext {
    double dt = 0;
    double elapsed = -1; // TIME catch-up; negative uses dt (standalone callers)
    bool paused = false; // the show is paused: no layer is drawn but those that came in meanwhile
};

class IsfInstance
{
public:
    IsfInstance() = default;
    ~IsfInstance();
    IsfInstance(const IsfInstance &) = delete;
    IsfInstance &operator=(const IsfInstance &) = delete;

    // Reads the .fs file (and optional .vs): its inputs, passes, targets and imports. The shaders are built by the QRhi
    // renderer, from its own instance (loadRhi)
    bool load(const QString &path);
    // Read again into a temporary instance; this one stays as it is on failure. The IsfInstance pointer itself is never
    // replaced.
    bool reloadSafely();
    bool canSkipDraw() const { return m_canSkipDraw; }
    void advanceWithoutDrawing(const IsfRenderContext &rc);

    bool setImageInput(int index, const QString &path, QString *err);
    IsfInput *input(const QString &name);
    // A texture of the engine bound at the next renders to a sampler the shader declares itself (not one of its
    // inputs: the Line generator's segments)
    void setExtraRhiTexture(const QString &name, QRhiTexture *tex); // the same through QRhi (renderRhi)

    // In a file: the shader (path), its mask, its image inputs' files ("images": input → path) and, unless its
    // values are kept elsewhere (a layer keeps its shaders' values in its own parameters), its parameters' values
    // ("params": address → value, as parameters() names them)
    QJsonObject save(const QString &projectDir, bool withParams = true) const;
    void restore(const QJsonObject &o, const QString &projectDir);
    void resetParams();
    // Restart: TIME and FRAMEINDEX back to 0, its persistent buffers emptied, at its next render (a preset can hold it)
    void requestRestart() { m_restartPending = true; }
    // The QRhi renderer draws with an instance of its own (RhiRenderer follows this one): it takes the Restart asked of this
    // one, and gives its clock back to it
    bool takeRestart() { const bool asked = m_restartPending; m_restartPending = false; return asked; }
    void adoptClock(const IsfInstance &o) { m_time = o.m_time; m_frameIndex = o.m_frameIndex; }
    double time() const { return m_time; }

    QString path() const { return m_path; }
    QString name() const { return m_name; }
    QString description() const { return m_description; }
    QString credit() const { return m_credit; }
    QString error() const { return m_error; }
    bool isValid() const { return m_valid; }
    bool isFilter() const { return m_isFilter; }
    // Its picture moves with TIME or TIMEDELTA (the shader reads TIME or TIMEDELTA): `speed` matters
    bool usesTime() const { return m_usesTime; }
    bool enabled = true;
    // Pace of TIME and TIMEDELTA (1: real time, 0: stopped): it scales the step, so TIME goes on from where it is
    // and the picture does not jump when it changes
    double speed = 1.0;
    // Effect in a chain: where it applies, from the picture of another layer — fully on white, not at all on
    // black (or transparent), in proportion in between; the layer's picture is stretched over this one's.
    quint64 maskLayer = 0; // 0: everywhere
    bool maskInvert = false;
    // The mask layer's picture it takes: -1 its final picture, 0 its source (before its effects), k its picture after its
    // effect k (1 = the first). Its own layer can mask it, from a stage above it (its source, an effect before it)
    int maskStage = -1;
    double mix = 1; // an effect: how much of its result goes on (1: all of it, 0: the picture it was given)
    bool maskOnly = false; // computed (a mask can take its picture), but the layer's picture goes on without it
    std::array<bool, 4> channels{{true, true, true, true}}; // an effect: the channels it changes (R G B A); the others
                                                            // keep the picture it was given

    std::vector<IsfInput> &inputs() { return m_inputs; }
    const std::vector<IsfInput> &inputs() const { return m_inputs; }
    // Hash of INPUTS at load time, including ranges and choices, independent of live values.
    quint64 inputSchemaHash() const { return m_inputSchemaHash; }
    // Its parameters (Parameter.h), from its inputs as they are now: "speed", "enable" (an effect's switch),
    // "mask/invert", "param/<input>" (a point: /x /y; a color: /r /g /b /a; a boolean, an event). Bound to this
    // instance (an input is found again by its name: a reloaded shader keeps them); labels "<title> › <input>"
    std::vector<Parameter> parameters(const QString &title) const;

    // QRhi prototype (docs/developers/qrhi-prototype.md): the shader as Vulkan-flavoured GLSL 440, what
    // QShaderBaker bakes into SPIR-V, Metal and HLSL. Its values in one std140 block (binding 0), each image at its
    // own binding, the varyings at explicit locations (matched by name between the stages). error: why it
    // could not be read.
    struct RhiSources {
        QString vertex, fragment, error;
        QString vertexPoints; // the vertex shader of a POINTS pass: no vertex attribute (isf_position is 0)
        // The block's members as std140 lays them out (offset in bytes), with the input's default
        struct Uniform {
            enum Kind { Int, Float, Bool, Vec2, Vec4 } kind = Float;
            QString name;
            int offset = 0;
            float value[4] = {0, 0, 0, 0};
        };
        std::vector<Uniform> uniforms;
        int blockSize = 0; // bytes, a multiple of 16
        // The images in binding order (1, 2…): inputs, then targets, then imported images
        QStringList samplers;
        QString inputImage; // the filter's input image (empty: a generator)
    };
    static RhiSources rhiSources(const QString &path);
    // Whether the shaders of those sources compile (baked for every backend, kept by their text); err: why not
    static bool checkShaders(const RhiSources &src, QString *err);

    // The QRhi renderer (IsfRhi.cpp), on the state of the instance (inputs, time, passes). loadRhi: read and baked for `rhi`, no device needed (false: error()). renderRhi: as render()
    // does, into `out` (made outSize; RGBA16F when it already is, else RGBA8), recorded in `cb` outside any pass;
    // `input` the filter's picture (nullptr: none). Render thread of `rhi`.
    bool loadRhi(const QString &path, QRhi *rhi);
    void renderRhi(QRhiCommandBuffer *cb, const IsfRenderContext &rc, QRhiTexture *input, RhiTarget &out, QSize outSize,
                   bool repeatFrame = false);
    void releaseRhi();
    bool isValidRhi() const;

    // Lightweight header parsing (for the library).
    struct Header {
        QString name, description;
        QStringList categories;
        bool isFilter = false, isTransition = false, ok = false;
    };
    static Header readHeader(const QString &path);
    // The files a shader needs besides itself: its vertex shader (same name, .vs / .vert) and its IMPORTED images,
    // each as (absolute path, path relative to the shader's folder). Those that do not exist are left out
    static std::vector<std::pair<QString, QString>> dependencies(const QString &path);

private:
    bool readSources(const QString &path, QString *fragment, QString *vertex);
    RhiSources rhiSourcesOf(const QString &fsBody, const QString &vsBody) const; // from what parse() read
    struct RhiState;
    struct RhiStateDeleter {
        void operator()(RhiState *s) const;
    };
    std::unique_ptr<RhiState, RhiStateDeleter> m_rhi;
    bool parse(const QString &src, QString *body);
    double evalSize(const QString &expr, int w, int h, int fallback) const;

    QString m_path, m_name, m_description, m_credit, m_error;
    bool m_isFilter = false;
    bool m_canSkipDraw = false;
    std::vector<IsfInput> m_inputs;
    quint64 m_inputSchemaHash = 0;
    std::vector<IsfPass> m_passes;
    std::vector<IsfTarget> m_targets;
    std::vector<IsfImported> m_imported;
    bool m_valid = false, m_usesTime = false;
    double m_time = 0;
    int m_frameIndex = 0;
    bool m_restartPending = false; // Restart asked: done by the next render (its buffers are the render thread's)
};
