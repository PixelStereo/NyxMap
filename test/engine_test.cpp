// Headless engine tests: load/save, video, ISF (multi-pass, .vs, errors).
#include "OscQt.h"
#include <pxs/core/interaction/graph.h>
#include <pxs/core/interaction/runner.h>
#include "Commands.h"
#include "EventLog.h"
#include "FrameTiming.h"
#include "LogModel.h"
#include "DeckLink.h"
#include "Engine.h"
#include "EngineInternal.h"
#include "ImageFile.h"
#include "RhiDevice.h"
#include "TestCard.h"
#include "AudioOutput.h"
#include "AudioStream.h"
#include "LayerTree.h"
#include "Osc.h"
#include "SequenceFeedback.h"
#include <pxs/Parameter.h>
#include <QJsonArray>
#include <QSet>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QtEndian>
#include <QColor>
#include <QElapsedTimer>
#include <QLineF>
#include <map>
#include <mutex>
#include <QRegularExpression>
#include <QUndoStack>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QFile>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>
#include <QJsonDocument>
#include <QLineF>
#include <QThread>
#include <QTime>
#include <cmath>
#include <atomic>
#include <thread>
#include <functional>
#include <cstdio>
#include <cstring>

static int failures = 0;
int runVideoTests(Engine &e, const QString &root, const QString &tmp); // video_test.cpp
int runCueCaptureTests(Engine &e); // cue_capture.cpp
int runCueLifecycleTests(Engine &e);
int runDefaultDevicesTests(Engine &e); // default_devices.cpp
int runShowHoldTests(Engine &engine);
int runScene3dTests(Engine &engine); // scene3d.cpp
int runPath3dTests(Engine &engine); // path3d.cpp
int runInstance3dTests(Engine &engine); // instance3d.cpp
int runOutputColorTests(Engine &engine);
int runRecallIntegrityTests(Engine &engine);
int runGoldenRenderTests(Engine &e, const QString &root, const QString &tmp); // golden_render.cpp
int runOperatorStateTests(Engine &e);
int runRecallDelayTests(Engine &e); // recall_delay.cpp
int runStepFadeTests(Engine &e);    // step_fade.cpp
int runEmergencyStopTests(Engine &e); // emergency_stop.cpp
int runPreviewSourceTests(Engine &e, const QString &tmp);
int runColorAnimationTests(Engine &engine, const QString &root);
int runXyControlTests(Engine &engine, const QString &root);
int runShowControlTests(Engine &engine);
int runTimelineRepeatTests(Engine &e, const QString &tmp); // timeline_repeat.cpp
int runTextWritingTests(Engine &e);                         // text_writing.cpp
int runTimelineEventTests(Engine &e, const QString &root, const QString &tmp); // timeline_events.cpp
int runMediaPlayheadTests(Engine &e, const QString &root); // media_playhead.cpp
int runShowActionTests(Engine &e, const QString &root, const QString &tmp); // show_actions.cpp
int runInteractionActionTests(Engine &e, const QString &tmp); // interaction_actions.cpp
int runInteractionFilterTests(Engine &e); // interaction_filters.cpp
int runPsdLayerTests(Engine &e, const QString &tmp); // psd_layers.cpp
int runLiveInputTests(Engine &e); // live_inputs.cpp
int runClockGeneratorTests(Engine &e); // clock_generators.cpp
int runToxTests(Engine &e, const QString &tmp);
int runFileSourceTests(Engine &e, const QString &tmp); // file_sources.cpp
// Seconds since the program started, on every line: where a slow machine (a CI runner) spends its time
static double testClock()
{
    static QElapsedTimer clock = [] { QElapsedTimer t; t.start(); return t; }();
    return clock.elapsed() / 1000.0;
}
// A message's arguments given as QVariants, each with its type tag (the message's, else from the value)
static void setArgs(osc::Message &m, const QVariantList &args)
{
    std::string types = m.types;
    for (qsizetype i = qsizetype(types.size()); i < args.size(); ++i) {
        const int type = args[i].typeId();
        types += type == QMetaType::Int ? 'i' : type == QMetaType::LongLong ? 'h' : 'f';
    }
    m = oscMessage(qs(m.address), qs(types), args);
}
static bool oscMatch(const QString &pattern, const QString &address) { return osc::match(ss(pattern), ss(address)); }
// The sequences as the sequencer's document writes them
static QJsonArray sequencesJson(Engine &e)
{
    return pxs::convert::jsonObjectFromText(e.sequencer().toJson()).value("sequences").toArray();
}

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) { std::printf("FAIL [%7.2f] %s:%d  %s\n", testClock(), __FILE__, __LINE__, #cond); ++failures; } \
        else std::printf("ok   [%7.2f] %s\n", testClock(), #cond);                  \
    } while (0)

// A parameter's value in a layer's state (its "params", by address)
static void setParam(QJsonObject &layer, const QString &path, const QJsonValue &v)
{
    QJsonObject p = layer.value("params").toObject();
    p[path] = v;
    layer["params"] = p;
}
static QJsonValue paramOf(const QJsonObject &layer, const QString &path) { return layer.value("params").toObject().value(path); }

static QJsonObject readJson(const QString &p)
{
    QFile f(p);
    f.open(QIODevice::ReadOnly);
    return QJsonDocument::fromJson(f.readAll()).object();
}

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // every line out before a crash (CI)
    testClock(); // its clock starts here
    QGuiApplication app(argc, argv);
    const QString root = QString(TEST_DIR);
    const QString isf = root + "/../isf";


    Engine e;
    QString err;
    if (!e.initialize(&err)) { // nothing else can run
        std::printf("FAIL renderer: %s\n", qPrintable(err));
        return 1;
    }
    // Areas: each one starts from a new project and can run alone (nyxmap_tests --area <name>: CTest runs them so,
    // one process each); without --area, all of them in turn
    QStringList only;
    for (int k = 1; k + 1 < argc; ++k)
        if (QString(argv[k]) == "--area") only << QString(argv[k + 1]);
    // Its own folder: areas run side by side (ctest -j)
    const QString tmp = QDir::tempPath() + "/nyxmap_test" + (only.isEmpty() ? QString() : "_" + only.join('_'));
    QDir().mkpath(tmp);
    { // Pictures several areas use: left half red, right half blue; top half red, bottom half blue
        QImage rb(64, 32, QImage::Format_RGB32);
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 64; ++x) rb.setPixel(x, y, x < 32 ? qRgb(255, 0, 0) : qRgb(0, 0, 255));
        rb.save(tmp + "/redblue.png");
        QImage tr(64, 32, QImage::Format_RGBA8888);
        tr.fill(QColor(255, 0, 0));
        for (int y = 16; y < 32; ++y)
            for (int x = 0; x < 64; ++x) tr.setPixelColor(x, y, QColor(0, 0, 255));
        tr.save(tmp + "/topred.png");
    }
    auto area = [&](const char *name) {
        if (!only.isEmpty() && !only.contains(QLatin1String(name))) return false;
        std::printf("\n== %s\n", name);
        e.newProject();
        return true;
    };

    // A composition is always shown through a viewport, and viewports come first in the list:
    // the layers of these tests start at row V.
    const int V = 1;

    // Compatibility mode: nyxmap_tests --check-isf <folder>  -> compiles and renders every shader in the folder
    if (argc >= 3 && QString(argv[1]) == "--check-isf") {
        QDirIterator it(argv[2], {"*.fs"}, QDir::Files, QDirIterator::Subdirectories);
        int total = 0, ok = 0, skipped = 0;
        int v = e.addLayer("src");
        e.setLayerVideo(v, root + "/media/h264.mp4", &err);
        int g = e.addLayer("gen");
        while (it.hasNext()) {
            const QString path = it.next();
            IsfInstance::Header h = IsfInstance::readHeader(path);
            if (!h.ok) { std::printf("HEADER   %s\n", qPrintable(path)); ++total; continue; }
            if (h.isTransition) { ++skipped; continue; }
            ++total;
            QString msg;
            bool valid;
            if (h.isFilter) {
                int fx = e.addEffect(v, path, &msg);
                valid = fx >= 0 && e.layer(v)->effects[size_t(fx)]->isValid();
                if (valid) {
                    for (int i = 0; i < 2; ++i) e.renderFrame();
                    e.removeEffect(v, fx);
                }
            } else {
                valid = e.setLayerIsf(g, path, &msg);
                for (int i = 0; i < 2; ++i) e.renderFrame();
            }
            if (valid) ++ok;
            else std::printf("FAIL     %s\n%s\n", qPrintable(QFileInfo(path).fileName()), qPrintable(msg.left(600)));
        }
        std::printf("\nISF: %d/%d compiled (%d transitions skipped)\n", ok, total, skipped);
        e.shutdown();
        return ok == total ? 0 : 1;
    }

    if (area("emergency_stop")) {
        failures += runEmergencyStopTests(e);
    } // emergency_stop
    if (area("cue_capture")) {
        failures += runCueCaptureTests(e);
    } // cue_capture
    if (area("cue_lifecycle")) failures += runCueLifecycleTests(e);
    if (area("default_devices")) failures += runDefaultDevicesTests(e);
    if (area("recall_integrity")) failures += runRecallIntegrityTests(e);
    if (area("color_animation")) failures += runColorAnimationTests(e, root);
    if (area("xy_controls")) failures += runXyControlTests(e, root);
    if (area("show_control")) failures += runShowControlTests(e);
    if (area("output_color")) failures += runOutputColorTests(e);
    if (area("show_hold")) failures += runShowHoldTests(e);
    if (area("scene3d")) failures += runScene3dTests(e);
    if (area("path3d")) failures += runPath3dTests(e);
    if (area("instance3d")) failures += runInstance3dTests(e);
    if (area("operator_state")) failures += runOperatorStateTests(e);
    if (area("recall_delay")) {
        failures += runRecallDelayTests(e);
    } // recall_delay
    if (area("step_fade")) {
        failures += runStepFadeTests(e);
    } // step_fade
    if (area("golden")) {
        failures += runGoldenRenderTests(e, root, tmp);
    } // golden
    if (area("preview_sources")) failures += runPreviewSourceTests(e, tmp);
    if (area("psd")) failures += runPsdLayerTests(e, tmp);
    if (area("live_inputs")) failures += runLiveInputTests(e);
    if (area("clocks")) failures += runClockGeneratorTests(e);
    if (area("text_writing")) failures += runTextWritingTests(e);
    if (area("tox")) failures += runToxTests(e, tmp);
    if (area("file_sources")) failures += runFileSourceTests(e, tmp);
    if (area("timeline_repeat")) {
        failures += runTimelineRepeatTests(e, tmp);
    } // timeline_repeat
    if (area("timeline_events")) failures += runTimelineEventTests(e, root, tmp);
    if (area("show_actions")) failures += runShowActionTests(e, root, tmp);
    if (area("interaction_actions")) failures += runInteractionActionTests(e, tmp);
    if (area("interaction_filters")) failures += runInteractionFilterTests(e);
    if (area("media_playhead")) {
        failures += runMediaPlayheadTests(e, root);
    } // media_playhead
    if (area("isf_safe")) {
        {
            QFile shader(tmp + "/Defaults.fs");
            const QByteArray source = R"(/*{"INPUTS":[
                {"NAME":"gain","TYPE":"float","MIN":2,"MAX":8},
                {"NAME":"mode","TYPE":"long","VALUES":[7,0,9]},
                {"NAME":"shape","TYPE":"long","VALUES":[7,0,9],"DEFAULT":12},
                {"NAME":"style","TYPE":"long","VALUES":[7,0,9],"DEFAULT":0}
            ]}*/ void main(){ gl_FragColor = vec4(gain); })";
            CHECK(shader.open(QIODevice::WriteOnly) && shader.write(source) == source.size());
            shader.close();
            IsfInstance instance;
            CHECK(instance.load(shader.fileName()));
            CHECK(instance.input("gain") && instance.input("gain")->fValue == 2.);
            CHECK(instance.input("mode") && instance.input("mode")->lValue == 7);
            CHECK(instance.input("shape") && instance.input("shape")->lValue == 7);
            CHECK(instance.input("style") && instance.input("style")->lValue == 0);
        }
        // Live reloading or inserting an invalid shader must never take the
        // existing source, its program, its parameters or its image away.
        e.setCompositionSize(QSize(128, 64));
        e.setViewportSize(e.indexOfId(e.mainViewportId()), QSize(128, 64));
        e.fadeCompositionOpacity(1.0, 0.0);
        const QString live = tmp + "/HotReload.fs";
        QFile original(isf + "/generators/SolidColor.fs");
        CHECK(original.open(QIODevice::ReadOnly));
        const QByteArray valid = original.readAll();
        const QByteArray broken = R"(/*{"INPUTS":[{"NAME":"color","TYPE":"color","DEFAULT":[1,1,1,1]}]}*/
void main(){ gl_FragColor = definitely_not_defined; }
)";
        auto writeShader = [&](const QByteArray &body) {
            QFile f(live);
            return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(body) == body.size();
        };
        CHECK(writeShader(valid));
        int g = e.addLayer(QStringLiteral("Live shader"));
        CHECK(e.setLayerIsf(g, live, &err));
        IsfInstance *inst = e.layer(g)->generator.get();
        CHECK(inst && inst->isValid());
        IsfInput *color = inst->input(QStringLiteral("color"));
        CHECK(color != nullptr);
        if (color) {
            color->cValue[0] = 0.0f;
            color->cValue[1] = 1.0f;
            color->cValue[2] = 0.0f;
            color->cValue[3] = 1.0f;
        }
        e.renderFrame();
        const QImage before = e.grabViewport(e.mainViewportId());
        CHECK(!before.isNull() && before.pixelColor(64, 32).green() > 240);
        CHECK(writeShader(broken));
        CHECK(!e.reloadIsf(inst));
        CHECK(inst->isValid() && e.layer(g)->generator.get() == inst);
        CHECK(inst->error().contains("definitely_not_defined"));
        e.renderFrame();
        const QImage afterBadReload = e.grabViewport(e.mainViewportId());
        CHECK(!afterBadReload.isNull() && afterBadReload.pixelColor(64, 32).green() > 240);
        CHECK(!e.setLayerIsf(g, live, &err) && err.contains("definitely_not_defined"));
        CHECK(e.layer(g)->generator.get() == inst && inst->isValid());
        const int nFx = int(e.layer(g)->effects.size());
        CHECK(e.addEffect(g, live, &err) == -1);
        CHECK(int(e.layer(g)->effects.size()) == nFx);
        CHECK(writeShader(valid));
        CHECK(e.reloadIsf(inst) && inst->isValid());
        CHECK(e.layer(g)->generator.get() == inst);
        color = inst->input(QStringLiteral("color"));
        CHECK(color && color->cValue[0] == 0.0f && color->cValue[1] == 1.0f);
        e.renderFrame();
        const QImage afterRepair = e.grabViewport(e.mainViewportId());
        CHECK(!afterRepair.isNull() && afterRepair.pixelColor(64, 32).green() > 240);
        // A project whose shaders are broken or missing when it is opened (another machine, a shader being
        // edited): the generator and the effect stay, with their paths, values and errors. Saved again, nothing of
        // them is lost; once the shaders are back, they work again with their values.
        {
            e.newProject();
            const QString gen = tmp + "/KeepGen.fs", fx = tmp + "/KeepFx.fs";
            QFile::remove(gen);
            QFile::remove(fx);
            CHECK(QFile::copy(isf + "/generators/SolidColor.fs", gen) && QFile::copy(isf + "/effects/FlipFlop.fs", fx));
            QFile::setPermissions(gen, QFile::ReadOwner | QFile::WriteOwner);
            QFile::setPermissions(fx, QFile::ReadOwner | QFile::WriteOwner);
            const int gl = e.addLayer(QStringLiteral("Kept generator"));
            CHECK(e.setLayerIsf(gl, gen, &err));
            if (IsfInput *c = e.layer(gl)->generator->input(QStringLiteral("color"))) {
                c->cValue[0] = 0.25f;
                c->cValue[1] = 0.5f;
                c->cValue[2] = 0.75f;
            }
            CHECK(e.addEffect(gl, fx, &err) == 0);
            const QString first = tmp + "/keep_first.nyxmap", second = tmp + "/keep_second.nyxmap";
            CHECK(e.saveProject(first, {}, &err));
            // The generator does not compile any more; the effect's file is gone
            {
                QFile f(gen);
                CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(broken) == broken.size());
            }
            CHECK(QFile::remove(fx));
            err.clear();
            CHECK(e.loadProject(first, nullptr, &err));
            std::printf("       opened with broken shaders: %s\n", qPrintable(err.section('\n', 0, 1)));
            int kept = -1;
            for (int k = 0; k < e.layerCount(); ++k)
                if (e.layer(k)->name == QStringLiteral("Kept generator")) kept = k;
            CHECK(kept >= 0);
            if (kept >= 0) {
                const Layer *l = e.layer(kept);
                CHECK(l->type == SourceType::Isf && l->generator && !l->generator->isValid() && !l->error.isEmpty());
                CHECK(QFileInfo(l->sourcePath).fileName() == QStringLiteral("KeepGen.fs"));
                CHECK(l->effects.size() == 1 && !l->effects[0]->isValid() &&
                      QFileInfo(l->effects[0]->path()).fileName() == QStringLiteral("KeepFx.fs"));
                e.renderFrame(); // a broken generator and a missing effect render (black / passed through), no crash
                // An undo of the chain keeps the broken effect too
                const QJsonArray chain = e.effectsJson(kept);
                e.setEffectsJson(kept, chain);
                CHECK(e.layer(kept)->effects.size() == 1);
            }
            CHECK(e.saveProject(second, {}, &err));
            {
                QFile f(second);
                CHECK(f.open(QIODevice::ReadOnly));
                const QByteArray saved = f.readAll();
                CHECK(saved.contains("KeepGen.fs") && saved.contains("KeepFx.fs")); // nothing lost on save
            }
            // The shaders back: the second save opens as the first one was, values included
            QFile::remove(gen);
            CHECK(QFile::copy(isf + "/generators/SolidColor.fs", gen) && QFile::copy(isf + "/effects/FlipFlop.fs", fx));
            CHECK(e.loadProject(second, nullptr, &err));
            kept = -1;
            for (int k = 0; k < e.layerCount(); ++k)
                if (e.layer(k)->name == QStringLiteral("Kept generator")) kept = k;
            CHECK(kept >= 0);
            if (kept >= 0) {
                const Layer *l = e.layer(kept);
                CHECK(l->generator && l->generator->isValid() && l->effects.size() == 1 && l->effects[0]->isValid());
                const IsfInput *c = l->generator->input(QStringLiteral("color"));
                CHECK(c && std::abs(c->cValue[0] - 0.25f) < 1e-6 && std::abs(c->cValue[2] - 0.75f) < 1e-6);
            }
            e.newProject();
        }
        // A generator size outside what setGeneratorSize() takes (hand-edited project): bounded on load, not left black
        {
            e.newProject();
            const int g = e.addLayer(QStringLiteral("Sized generator"));
            CHECK(e.setLayerIsf(g, isf + "/generators/SolidColor.fs", &err));
            const QString sized = tmp + "/generator_size.nyxmap";
            CHECK(e.saveProject(sized, {}, &err));
            QFile f(sized);
            CHECK(f.open(QIODevice::ReadOnly));
            QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
            f.close();
            QJsonArray layers = root.value("layers").toArray();
            for (int k = 0; k < layers.size(); ++k) {
                QJsonObject o = layers[k].toObject();
                if (o.value("name").toString() != QLatin1String("Sized generator")) continue;
                QJsonObject src = o.value("source").toObject();
                src["width"] = 0;
                src["height"] = 100000;
                o["source"] = src;
                layers[k] = o;
            }
            root["layers"] = layers;
            CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QJsonDocument(root).toJson());
            f.close();
            CHECK(e.loadProject(sized, nullptr, &err));
            int found = -1;
            for (int k = 0; k < e.layerCount(); ++k)
                if (e.layer(k)->name == QStringLiteral("Sized generator")) found = k;
            CHECK(found >= 0 && e.layer(found)->genWidth == 1 && e.layer(found)->genHeight == 16384);
            e.newProject();
        }
        {
            // A particle pass (POINTS): its count from an input, each a square placed by the vertex shader, added
            // into a float target; CLEAR false draws over what the target holds (they build up frame after frame)
            e.setCompositionSize(QSize(128, 64));
            e.setViewportSize(e.indexOfId(e.mainViewportId()), QSize(128, 64));
            e.fadeCompositionOpacity(1.0, 0.0);
            auto write = [](const QString &path, const QByteArray &body) {
                QFile f(path);
                return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(body) == body.size();
            };
            const QByteArray vs = R"(void main(){
 if(PASSINDEX!=0){isf_vertShaderInit();return;}
 gl_Position=isf_PointSprite(vec4(isf_PointIndex()==0?0.:.5,0.,0.,1.),6.);
}
)";
            const QByteArray fs = R"(/*{"INPUTS":[{"NAME":"count","TYPE":"float","DEFAULT":1,"MIN":0,"MAX":2}],
"PASSES":[{"TARGET":"dots","PERSISTENT":true,"FLOAT":true,"POINTS":"$count"%1},{}]}*/
void main(){
 if(PASSINDEX==0) gl_FragColor=vec4(.3,0.,0.,.3);
 else gl_FragColor=vec4(texelFetch(dots,ivec2(gl_FragCoord.xy),0).rgb,1.);
}
)";
            const QString cleared = tmp + "/Points.fs", kept = tmp + "/PointsKept.fs";
            CHECK(write(cleared, QString::fromLatin1(fs).arg(QString()).toLatin1()) &&
                  write(tmp + "/Points.vs", vs));
            CHECK(write(kept, QString::fromLatin1(fs).arg(QStringLiteral(",\"CLEAR\":false")).toLatin1()) &&
                  write(tmp + "/PointsKept.vs", vs));
            const int g = e.addLayer(QStringLiteral("Points"));
            CHECK(e.setLayerIsf(g, cleared, &err));
            auto red = [&](int x) {
                e.renderFrame();
                const QImage img = e.grabViewport(e.mainViewportId());
                return img.isNull() ? -1 : img.pixelColor(x, 32).red();
            };
            int first = red(64), second = red(64);
            CHECK(first > 60 && first < 100 && second == first); // one point, drawn again over a cleared target
            CHECK(red(96) < 5);                                // the second vertex is not drawn
            IsfInstance *inst = e.layer(g)->generator.get();
            IsfInput *count = inst ? inst->input(QStringLiteral("count")) : nullptr;
            CHECK(count != nullptr);
            if (count) count->fValue = 2;
            CHECK(red(96) > 60 && red(4) < 5); // both, and nothing elsewhere
            if (count) count->fValue = 0;
            CHECK(red(64) < 5);
            CHECK(e.setLayerIsf(g, kept, &err));
            first = red(64);
            second = red(64);
            CHECK(first > 60 && second > first + 40); // added to the previous frame's
            // What a particle generator asks of the driver, one thing more at each step: points placed from a float
            // state read in the vertex shader, then a colour passed on and gl_PointCoord, then 262 144 of them,
            // then whole-number arithmetic in the state's pass. Every point lands in the middle of the picture.
            struct Step {
                const char *name;
                int side;
                bool varyings, hash;
            };
            for (const Step &s : {Step{"state", 4, false, false}, Step{"varyings", 4, true, false},
                                  Step{"many", 512, true, false}, Step{"hash", 512, true, true}}) {
                const QString n = QString::number(s.side);
                const QString stepFs =
                    QStringLiteral(R"(/*{"INPUTS":[],"PASSES":[{"TARGET":"state","PERSISTENT":true,"FLOAT":true,"WIDTH":%1,"HEIGHT":%1},
{"TARGET":"dots","FLOAT":true,"POINTS":%2},{}]}*/
varying vec4 vColor;
void main(){
 if(PASSINDEX==0){
  %3
  gl_FragColor=vec4(0.,0.,0.,1.);
 }else if(PASSINDEX==1) gl_FragColor=%4;
 else gl_FragColor=vec4(texelFetch(dots,ivec2(gl_FragCoord.xy),0).rgb,1.);
}
)")
                        .arg(n, QString::number(s.side * s.side),
                             s.hash ? QStringLiteral("uint h=uint(gl_FragCoord.x)*2654435761U^uint(gl_FragCoord.y);"
                                                     "if(h==7U)discard;")
                                    : QString(),
                             s.varyings ? QStringLiteral("vec4(vColor.rgb*(1.-length(gl_PointCoord-.5)),1.)")
                                        : QStringLiteral("vec4(.3,0.,0.,.3)"));
                const QString stepVs = QStringLiteral(R"(varying vec4 vColor;
void main(){
 if(PASSINDEX!=1){isf_vertShaderInit();return;}
 vec4 s=texelFetch(state,ivec2(isf_PointIndex()%%1,isf_PointIndex()/%1),0);
 gl_Position=isf_PointSprite(vec4(s.xy,0.,1.),6.);
 vColor=vec4(1.,0.,0.,1.);
}
)").arg(n);
                const QString base = tmp + "/PointsStep_" + QLatin1String(s.name);
                CHECK(write(base + ".fs", stepFs.toLatin1()) && write(base + ".vs", stepVs.toLatin1()));
                CHECK(e.setLayerIsf(g, base + ".fs", &err));
                std::printf("       points step: %s\n", s.name);
                std::fflush(stdout);
                CHECK(red(64) > 60 && red(4) < 5);
            }
            // The particles move by the time between frames (TIMEDELTA, real time): frames paced as a display shows them
            // (~60 a second), so that a fast GPU simulates as long as a slow software renderer does
            auto paced = [&](int frames) {
                for (int k = 0; k < frames; ++k) {
                    e.renderFrame();
                    QThread::msleep(16);
                }
            };
            // The shipped particle generator: a cloud appears, from every camera path
            // A tenth of the grains (26 000): enough to light the picture, and a software renderer (a CI runner) simulates
            // only those
            const auto fewGrains = [&] {
                inst = e.layer(g)->generator.get();
                if (IsfInput *count = inst ? inst->input(QStringLiteral("count")) : nullptr) count->fValue = .1;
            };
            CHECK(e.setLayerIsf(g, isf + "/generators/Particles.fs", &err));
            fewGrains();
            IsfInput *path = inst ? inst->input(QStringLiteral("camPath")) : nullptr;
            CHECK(path != nullptr && path->lValues.size() == 6);
            for (int p = 0; path && p < 6; ++p) {
                path->lValue = p;
                paced(8);
                const QImage img = e.grabViewport(e.mainViewportId());
                int lit = 0;
                for (int y = 0; y < img.height(); ++y)
                    for (int x = 0; x < img.width(); ++x) lit += qGray(img.pixel(x, y)) > 8;
                CHECK(lit > img.width() * img.height() / 20);
            }
            // A Form Layer (a switched-off layer showing a white bar in its left half): the cloud takes its shape, its
            // light there and not on the right; then a Grain Layer draws each grain. Both take a layer, never a file
            if (path) path->lValue = 0; // fixed, facing the form
            if (IsfInput *pitch = inst->input(QStringLiteral("camPitch"))) pitch->fValue = 0;
            auto setF = [&](const char *n, double v) {
                IsfInput *i = inst->input(QLatin1String(n));
                CHECK(i != nullptr);
                if (i) i->fValue = v;
            };
            auto setP = [&](const char *n, double x, double y) {
                IsfInput *i = inst->input(QLatin1String(n));
                CHECK(i != nullptr);
                if (i) i->pValue = QPointF(x, y);
            };
            auto litIn = [](const QImage &img, int x0, int x1) {
                int n = 0;
                for (int y = 0; y < img.height(); ++y)
                    for (int x = x0; x < x1; ++x) n += qGray(img.pixel(x, y)) > 24;
                return n;
            };
            // An attractor on the left gathers the cloud there; a negative strength (a disperser) at the centre of a
            // sphere of grains empties it
            if (IsfInput *shape = inst->input(QStringLiteral("emitShape"))) shape->lValue = 0; // Sphere
            setF("vortex", 0);
            setF("attr2Strength", 0);
            setP("attr1Pos", -.7, 0);
            setF("attr1Strength", .8);
            setF("attr1Swirl", 0);
            paced(60);
            QImage pulled = e.grabViewport(e.mainViewportId());
            const int pl = litIn(pulled, 0, pulled.width() / 2), pr = litIn(pulled, pulled.width() / 2, pulled.width());
            std::printf("       attractor on the left: %d lit on the left, %d on the right\n", pl, pr);
            CHECK(pl > 50 && pl > 2 * pr);
            // A disperser (a negative strength) on the left of the point the grains are born at: they go right. The
            // generator loaded again first: none of the grains the attractor gathered (alive up to 9 s) left
            CHECK(e.setLayerIsf(g, isf + "/generators/Particles.fs", &err));
            fewGrains();
            if (IsfInput *p = inst->input(QStringLiteral("camPath"))) p->lValue = 0;
            setF("camPitch", 0);
            setF("vortex", 0);
            setF("attr1Strength", 0);
            if (IsfInput *shape = inst->input(QStringLiteral("emitShape"))) shape->lValue = 3; // Point
            setF("speed", 0);
            setF("life", 1.5);
            setP("attr2Pos", -.25, 0);
            setF("attr2Radius", .5);
            setF("attr2Strength", -1);
            {
                // Rendered for 3 s of real time (the simulation's clock) and 30 frames at least (a slow software
                // renderer draws few in 3 s): every grain born at the point, with the disperser there
                QElapsedTimer t;
                t.start();
                for (int k = 0; k < 400 && (t.elapsed() < 3000 || k < 30); ++k) {
                    e.renderFrame();
                    QThread::msleep(10);
                }
            }
            const QImage pushed = e.grabViewport(e.mainViewportId());
            const int dl = litIn(pushed, 0, pushed.width() / 2), dr = litIn(pushed, pushed.width() / 2, pushed.width());
            std::printf("       disperser on the left: %d lit on the left, %d on the right\n", dl, dr);
            {
                // The simulation's pace follows the renderer's: not judged on a device that rasterises on the processor
                const QString gpu = e.gpuRenderer().toLower();
                const bool soft = gpu.contains("paravirtual") || gpu.contains("warp") || gpu.contains("llvmpipe") || gpu.contains("software") ||
                                  gpu.contains("lavapipe") || gpu.contains("swiftshader");
                if (!soft) CHECK(dr > 50 && dr > 2 * dl);
            }
            setF("attr2Strength", 0);
            setF("speed", .15);
            setF("life", 6);
            setF("attr2Strength", 0);
            QImage bar(256, 128, QImage::Format_RGBA8888);
            bar.fill(Qt::black);
            for (int y = 48; y < 80; ++y)
                for (int x = 16; x < 112; ++x) bar.setPixelColor(x, y, Qt::white);
            CHECK(bar.save(tmp + "/form.png"));
            int formIndex = -1, spriteIndex = -1;
            for (int k = 0; k < int(inst->inputs().size()); ++k) {
                if (inst->inputs()[size_t(k)].name == QLatin1String("form")) formIndex = k;
                if (inst->inputs()[size_t(k)].name == QLatin1String("sprite")) spriteIndex = k;
            }
            CHECK(formIndex >= 0 && spriteIndex >= 0);
            CHECK(!e.setIsfImageInput(inst, formIndex, tmp + "/form.png", &err) && err.contains("layer"));
            auto hiddenImageLayer = [&](const char *name, const QString &file) {
                const int i = e.addLayer(QLatin1String(name));
                CHECK(e.setLayerImage(i, file, &err));
                const quint64 id = e.layerId(i);
                Engine::Lock lk(&e.mutex());
                e.layer(i)->enabled = false; // not in the picture: drawn for the particles only
                return id;
            };
            const quint64 formId = hiddenImageLayer("Form", tmp + "/form.png");
            CHECK(e.setIsfImageLayer(inst, formIndex, formId, &err));
            if (IsfInput *shape = inst->input(QStringLiteral("emitShape"))) shape->lValue = 5; // Layer: the Form Layer
            paced(40); // its grains born on the bar, and settled there
            QImage formed = e.grabViewport(e.mainViewportId());
            const int left = litIn(formed, 0, formed.width() / 2), right = litIn(formed, formed.width() / 2, formed.width());
            CHECK(left > 50 && left > 3 * right);
            QImage star(32, 32, QImage::Format_RGBA8888);
            star.fill(Qt::white);
            CHECK(star.save(tmp + "/grain.png"));
            CHECK(e.setIsfImageLayer(inst, spriteIndex, hiddenImageLayer("Grain", tmp + "/grain.png"), &err));
            paced(4);
            formed = e.grabViewport(e.mainViewportId());
            CHECK(litIn(formed, 0, formed.width() / 2) > 50);
            e.newProject();
        }
        {
            // A layer's matte (a track matte): red over blue, red shown where a switched-off matte layer is white
            // (its left half), in the composition or over its picture; luminance or alpha, inverted; refused for a
            // feedback, itself or a viewport; saved with the project
            e.newProject();
            e.setCompositionSize(QSize(128, 64));
            e.setViewportSize(e.indexOfId(e.mainViewportId()), QSize(128, 64));
            e.fadeCompositionOpacity(1.0, 0.0);
            const QString half = tmp + "/HalfWhite.fs";
            {
                QFile f(half);
                CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
                f.write(R"(/*{"INPUTS":[]}*/
void main(){ gl_FragColor = vec4(vec3(step(isf_FragNormCoord.x, .5)), 1.); }
)");
            }
            auto solid = [&](const char *name, float r, float g, float b) {
                const int i = e.addLayer(QString::fromLatin1(name));
                CHECK(e.setLayerIsf(i, isf + "/generators/SolidColor.fs", &err));
                if (IsfInput *c = e.layer(i)->generator->input(QStringLiteral("color"))) {
                    c->cValue[0] = r;
                    c->cValue[1] = g;
                    c->cValue[2] = b;
                    c->cValue[3] = 1;
                }
                return e.layerId(i);
            };
            const quint64 blue = solid("Blue", 0, 0, 1); // at the bottom
            const quint64 red = e.layerId(e.addLayer(QStringLiteral("Red"), V + 0));
            CHECK(e.setLayerIsf(e.indexOfId(red), isf + "/generators/SolidColor.fs", &err));
            if (IsfInput *c = e.layer(e.indexOfId(red))->generator->input(QStringLiteral("color"))) {
                c->cValue[0] = 1;
                c->cValue[1] = c->cValue[2] = 0;
                c->cValue[3] = 1;
            }
            const quint64 matteId = e.layerId(e.addLayer(QStringLiteral("Matte")));
            CHECK(e.setLayerIsf(e.indexOfId(matteId), half, &err));
            {
                Engine::Lock lk(&e.mutex());
                e.layer(e.indexOfId(matteId))->enabled = false; // a matte is usually hidden
            }
            auto sides = [&] { // red on the left? red on the right?
                e.renderFrame();
                const QImage img = e.grabViewport(e.mainViewportId());
                return std::make_pair(img.pixelColor(32, 32).red() > 200, img.pixelColor(96, 32).red() > 200);
            };
            CHECK(sides() == std::make_pair(true, true)); // no matte: red everywhere
            LayerMatte m;
            m.layer = matteId;
            CHECK(e.setLayerMatte(e.indexOfId(red), m, &err));
            CHECK(sides() == std::make_pair(true, false)); // red where the matte is white, blue elsewhere
            {
                e.renderFrame();
                const QColor right = e.grabViewport(e.mainViewportId()).pixelColor(96, 32);
                CHECK(right.blue() > 200 && right.red() < 30);
            }
            m.invert = true;
            CHECK(e.setLayerMatte(e.indexOfId(red), m, &err));
            CHECK(sides() == std::make_pair(false, true));
            m.invert = false;
            m.channel = LayerMatte::Channel::Alpha; // the matte is opaque everywhere
            CHECK(e.setLayerMatte(e.indexOfId(red), m, &err));
            CHECK(sides() == std::make_pair(true, true));
            m.channel = LayerMatte::Channel::Luma;
            m.space = LayerMatte::Space::Picture; // stretched over its picture: the same here (both fill the frame)
            CHECK(e.setLayerMatte(e.indexOfId(red), m, &err));
            CHECK(sides() == std::make_pair(true, false));
            m.space = LayerMatte::Space::Composition;
            CHECK(e.setLayerMatte(e.indexOfId(red), m, &err));
            CHECK(e.setParameter(matteId, "opacity", 0.0)); // in the composition, its opacity too: nothing shows
            CHECK(sides() == std::make_pair(false, false));
            CHECK(e.setParameter(matteId, "opacity", 1.0));
            // Refused: itself, a viewport, a feedback (the matte layer using the red one)
            LayerMatte self = m;
            self.layer = red;
            CHECK(!e.setLayerMatte(e.indexOfId(red), self, &err) && err.contains("own"));
            LayerMatte vp = m;
            vp.layer = e.mainViewportId();
            CHECK(!e.setLayerMatte(e.indexOfId(red), vp, &err));
            LayerMatte back = m;
            back.layer = red;
            CHECK(!e.setLayerMatte(e.indexOfId(matteId), back, &err) && err.contains("feed back"));
            const QString file = tmp + "/matte.nyxmap";
            CHECK(e.saveProject(file, {}, &err) && e.loadProject(file, nullptr, &err));
            CHECK(e.layer(e.indexOfId(red))->matte == m);
            CHECK(sides() == std::make_pair(true, false));
            CHECK(e.setLayerMatte(e.indexOfId(red), LayerMatte{}, &err)); // none: red everywhere again
            CHECK(sides() == std::make_pair(true, true));
            // A composition mask on the layer composited last (red, on top) keeps it to the left half: the blue under
            // it shows on the right, and the viewport's output is not cut by that mask as well
            {
                Mask k = Mask::rectangle(QRectF(0, 0, 0.5, 1));
                k.attach = Mask::Attach::Composition;
                e.setLayerMasks(red, {k});
            }
            CHECK(sides() == std::make_pair(true, false));
            {
                e.renderFrame();
                const QColor right = e.grabViewport(e.mainViewportId()).pixelColor(96, 32);
                CHECK(right.blue() > 200);
            }
            (void)blue;
            e.newProject();
        }
    // A shader's image input showing another layer, live: it follows that layer's picture (even switched off, as a
    // source), refuses itself and a feedback, and survives a save
    {
        e.newProject();
        e.setCompositionSize(QSize(128, 64));
        e.setViewportSize(e.indexOfId(e.mainViewportId()), QSize(128, 64));
        e.fadeCompositionOpacity(1.0, 0.0);
        const QString shader = tmp + "/ShowImage.fs";
        {
            QFile f(shader);
            CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"(/*{"INPUTS":[{"NAME":"img","TYPE":"image"}]}*/
void main(){ gl_FragColor = vec4(IMG_NORM_PIXEL(img, isf_FragNormCoord).rgb, 1.); }
)");
        }
        const quint64 idSrc = e.layerId(e.addLayer("Image source"));
        CHECK(e.setLayerIsf(e.indexOfId(idSrc), isf + "/generators/SolidColor.fs", &err));
        auto setSourceColor = [&](float r, float g) {
            IsfInput *c = e.layer(e.indexOfId(idSrc))->generator->input(QStringLiteral("color"));
            if (c) {
                c->cValue[0] = r;
                c->cValue[1] = g;
                c->cValue[2] = 0;
                c->cValue[3] = 1;
            }
        };
        setSourceColor(1, 0);
        const quint64 idShow = e.layerId(e.addLayer("Shows it", V + 0)); // above it: drawn over it
        CHECK(e.setLayerIsf(e.indexOfId(idShow), shader, &err));
        IsfInstance *show = e.layer(e.indexOfId(idShow))->generator.get();
        CHECK(show && show->inputs().size() == 1);
        auto centre = [&] { // the picture of "Shows it" (its source, before its own colour and effects)
            e.renderFrame();
            const QImage img = e.grabLayerSource(e.indexOfId(idShow));
            return img.isNull() ? QColor(Qt::black) : img.pixelColor(img.width() / 2, img.height() / 2);
        };
        CHECK(centre().red() < 5); // no image yet: black
        CHECK(e.setIsfImageLayer(show, 0, idSrc, &err));
        QColor c = centre();
        CHECK(c.red() > 240 && c.green() < 15);
        setSourceColor(0, 1); // live: the next frame follows
        c = centre();
        CHECK(c.green() > 240 && c.red() < 15);
        { // switched off, still drawn for the one that shows it
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(idSrc))->enabled = false;
        }
        c = centre();
        CHECK(c.green() > 240);
        CHECK(!e.setIsfImageLayer(show, 0, idShow, &err) && err.contains("own")); // itself
        CHECK(e.setLayerIsf(e.indexOfId(idSrc), shader, &err)); // the source shows "Shows it": a feedback
        CHECK(!e.setIsfImageLayer(e.layer(e.indexOfId(idSrc))->generator.get(), 0, idShow, &err) &&
              err.contains("feed back"));
        CHECK(e.setLayerIsf(e.indexOfId(idSrc), isf + "/generators/SolidColor.fs", &err));
        const QString file = tmp + "/image_layer.nyxmap";
        CHECK(e.saveProject(file, {}, &err));
        CHECK(e.loadProject(file, nullptr, &err));
        show = e.layer(e.indexOfId(idShow))->generator.get();
        CHECK(show && show->inputs()[0].imageLayer == idSrc);
        CHECK(e.setIsfImageLayer(show, 0, 0, &err)); // back to its file (none): black
        CHECK(centre().red() < 5 && centre().green() < 5);
        e.newProject();
    }
    // ISF audio inputs: the live audio input's waveform and spectrum (MAX: their width), or the program's; saved
    {
        e.newProject();
        e.setCompositionSize(QSize(64, 32));
        e.setViewportSize(e.indexOfId(e.mainViewportId()), QSize(64, 32));
        const QString shader = tmp + "/AudioIn.fs";
        const double at = (int(512 * std::log(1000. / 20.) / std::log(1000.)) + .5) / 512; // 1 kHz on the log axis
        {
            QFile f(shader);
            CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QStringLiteral(R"(/*{"INPUTS":[{"NAME":"wave","TYPE":"audio","MAX":256},{"NAME":"fft","TYPE":"audioFFT"}]}*/
void main(){ gl_FragColor = vec4(IMG_NORM_PIXEL(fft, vec2(%1, .5)).r, IMG_SIZE(wave).x / 2048., IMG_SIZE(fft).x / 1024., 1.); }
)").arg(at, 0, 'f', 6).toUtf8());
        }
        const quint64 id = e.layerId(e.addLayer("Audio"));
        CHECK(e.setLayerIsf(e.indexOfId(id), shader, &err));
        IsfInstance *inst = e.layer(e.indexOfId(id))->generator.get();
        CHECK(inst && inst->inputs().size() == 2 && inst->inputs()[0].audioMax == 256 &&
              inst->inputs()[0].audioSource == IsfInput::LiveInput);
        auto centre = [&] {
            e.renderFrame();
            const QImage img = e.grabLayerSource(e.indexOfId(id));
            return img.isNull() ? QColor(Qt::black) : img.pixelColor(img.width() / 2, img.height() / 2);
        };
        QColor c = centre();
        std::printf("       ISF audio, silence: %d %d %d\n", c.red(), c.green(), c.blue());
        CHECK(c.red() < 5 && std::abs(c.green() - 32) <= 2 && std::abs(c.blue() - 128) <= 2); // 256 and 512 wide
        std::vector<float> tone(480);
        double phase = 0;
        for (int block = 0; block < 30; ++block) {
            for (float &x : tone) {
                x = .5f * float(std::sin(phase));
                phase += 6.283185307179586 * 1000 / 48000;
            }
            e.audioInput().feed(tone.data(), int(tone.size()));
        }
        c = centre();
        std::printf("       ISF audio, 1 kHz in: %d\n", c.red());
        CHECK(c.red() > 180); // the tone, in the shader's spectrum
        e.setIsfAudioSource(inst, 1, IsfInput::Program); // the program plays nothing
        CHECK(centre().red() < 5);
        const QString file = tmp + "/isf_audio.nyxmap";
        CHECK(e.saveProject(file, {}, &err));
        CHECK(e.loadProject(file, nullptr, &err));
        inst = e.layer(e.indexOfId(id))->generator.get();
        CHECK(inst && inst->inputs()[1].audioSource == IsfInput::Program && inst->inputs()[0].audioSource == IsfInput::LiveInput);
        e.audioInput().stop(); // the analysis cleared for the next tests
        e.newProject();
    }
    } // isf_safe

    if (area("video")) {
    // 0. Video pipeline: pixel formats, HAP, upload buffers (video_test.cpp). Leaves a new project.
    failures += runVideoTests(e, root, tmp);
    } // video

    if (area("project")) {
    // 1. JSON round trip (project built here: generator + warped mesh, video + effects)
    int gen = e.addLayer("Test Pattern");
    CHECK(e.setLayerIsf(gen, isf + "/generators/TestPattern.fs", &err));
    e.layer(gen)->mapping.meshMode = true;
    e.layer(gen)->mapping.setControlPoint(1, 1, QPointF(0.4, 0.3));
    e.layer(gen)->mapping.setCorner(1, QPointF(0.9, 0.1));
    int vid = e.addLayer("Video", V + 1);
    CHECK(e.setLayerVideo(vid, root + "/media/h264.mp4", &err));
    e.addEffect(vid, isf + "/effects/ColorCorrection.fs", &err);
    e.addEffect(vid, isf + "/effects/Trails.fs", &err);
    e.layer(vid)->effects[0]->inputs()[1].fValue = 0.5;
    e.layer(vid)->blend = BlendMode::Screen;
    CHECK(e.layerCount() == V + 2);
    for (int i = 0; i < 10; ++i) e.renderFrame();
    const QPointF cp = e.layer(gen)->mapping.controlPoint(1, 1);
    CHECK(e.saveProject(tmp + "/a.nyxmap", {}, &err));
    bool sawPartialLayers = false, sawCompleteLayers = false;
    const auto observer = QObject::connect(&e, &Engine::layersChanged, &e, [&] {
        const int count = e.layerCount();
        sawPartialLayers |= count > V && count < V + 2;
        sawCompleteLayers |= count == V + 2;
    });
    CHECK(e.loadProject(tmp + "/a.nyxmap", nullptr, &err));
    QObject::disconnect(observer);
    CHECK(!sawPartialLayers && sawCompleteLayers);
    CHECK(err.isEmpty());
    CHECK(e.saveProject(tmp + "/b.nyxmap", {}, &err));
    QJsonObject a = readJson(tmp + "/a.nyxmap"), b = readJson(tmp + "/b.nyxmap");
    CHECK(a.value("layers") == b.value("layers"));
    CHECK(e.layer(V + 0)->mapping.meshMode);
    CHECK(QLineF(e.layer(V + 0)->mapping.controlPoint(1, 1), cp).length() < 1e-9);
    CHECK(e.layer(V + 1)->blend == BlendMode::Screen);
    CHECK(e.layer(V + 1)->effects.size() == 2 && std::abs(e.layer(V + 1)->effects[0]->inputs()[1].fValue - 0.5) < 1e-9);

    { // Position / scale of the mapped shape: an exact affine transform of every point (corners and mesh warp)
        Mapping m;
        m.setCorner(0, QPointF(0.1, 0.2));
        m.setCorner(1, QPointF(0.7, 0.15));
        m.setCorner(2, QPointF(0.8, 0.9));
        m.setCorner(3, QPointF(0.05, 0.8));
        m.setControlPoint(1, 1, m.controlPoint(1, 1) + QPointF(0.04, -0.03));
        const QRectF from = m.bounds();
        const QPointF p = m.map(0.37, 0.61);
        const QRectF to(0.3, 0.25, from.width() * 0.5, from.height() * 1.5);
        m.setBounds(to);
        const QPointF expected(to.left() + (p.x() - from.left()) * 0.5, to.top() + (p.y() - from.top()) * 1.5);
        CHECK(QLineF(m.map(0.37, 0.61), expected).length() < 1e-9);
        CHECK(std::abs(m.bounds().width() - to.width()) < 1e-9 && std::abs(m.bounds().center().x() - to.center().x()) < 1e-9);
    }

    { // Only a NyxMap project is opened, and the one open stays when another file is refused
        const int before = e.layerCount();
        auto write = [&](const QString &name, const QByteArray &json) {
            QFile f(tmp + "/" + name);
            f.open(QIODevice::WriteOnly);
            f.write(json);
            return tmp + "/" + name;
        };
        QString why;
        CHECK(!e.loadProject(write("empty.nyxmap", "{}"), nullptr, &why) && why.startsWith("Not a NyxMap project"));
        CHECK(!e.loadProject(write("other.json", R"({"app":"Other","layers":[]})"), nullptr, &why));
        CHECK(!e.loadProject(write("future.nyxmap", R"({"app":"NyxMap","format_version":99,"layers":[]})"), nullptr, &why) &&
              why.contains("format 99"));
        CHECK(e.layerCount() == before);

        // Invalid *structure* must be refused before clearProject(): the live
        // scene, viewport and current project path all remain untouched.
        const QJsonObject working = e.layerJson(V);
        const quint64 workingId = e.layerId(V);
        const QString workingPath = e.projectPath();
        const auto malformed = [&](const QString &name, const QByteArray &body) {
            QString reason;
            const bool loaded = e.loadProject(write(name, body), nullptr, &reason);
            CHECK(!loaded && reason.startsWith("Invalid NyxMap project at "));
            CHECK(e.layerCount() == before && e.layerId(V) == workingId && e.layerJson(V) == working);
            CHECK(e.projectPath() == workingPath);
        };
        malformed("bad-layer.nyxmap", R"({"app":"NyxMap","format_version":1,"layers":[null]})");
        malformed("bad-fx.nyxmap", R"({"app":"NyxMap","format_version":1,"layers":[{"source":{"type":"none"},"fx":[null]}]})");
        malformed("bad-source.nyxmap", R"({"app":"NyxMap","format_version":1,"layers":[{"source":{"type":"unrecognized"}}]})");
        malformed("bad-size.nyxmap", R"({"app":"NyxMap","format_version":1,"composition":{"width":-5},"layers":[]})");
        malformed("bad-sequence.nyxmap", R"({"app":"NyxMap","format_version":1,"layers":[],"sequences":[false]})");
        malformed("bad-document.nyxmap", R"({"app":"NyxMap","format_version":1,"layers":[],"sequences":{"sequences":[false]}})");
        malformed("bad-profiles.nyxmap", R"({"app":"NyxMap","format_version":1,"layers":[],"sequences":{"sequences":[],"profiles":[0]}})");
        malformed("bad-params.nyxmap", R"({"app":"NyxMap","format_version":1,"layers":[{"params":[1,2]}]})");
        malformed("bad-anims.nyxmap", R"({"app":"NyxMap","format_version":1,"layers":[{"anims":[null]}]})");
        malformed("bad-snapshot-tree.nyxmap", R"({"app":"NyxMap","format_version":1,"layers":[],"snapshot_tree":[false]})");
        malformed("bad-snapshot-id.nyxmap", R"({"app":"NyxMap","format_version":1,"layers":[],"snapshot_tree":["oops"]})");
        malformed("bad-snapshot-children.nyxmap", R"({"app":"NyxMap","format_version":1,"layers":[],"snapshot_tree":[{"group":"Act","id":"3","children":[null]}]})");

        const auto legacy = write("legacy-list.nyxmap",
            R"({"app":"NyxMap","format_version":1,"layers":[],"sequences":[{"name":"Legacy","steps":[]}]})");
        CHECK(e.loadProject(legacy, nullptr, &why));
        CHECK(e.sequencer().count() == 1 && e.sequencer().sequence(0).name == "Legacy");

        // saveProject() serializes snapshot leaves as strings, while groups
        // are objects; both (also when nested) must load successfully.
        const QString treeProject = write("mixed-snapshot-tree.nyxmap",
            R"({"app":"NyxMap","format_version":1,"layers":[{"name":"Live","source":{"type":"none"}}],"snapshots":[{"id":"12","name":"Look 1","fade":0,"layers":[]},{"id":"13","name":"Look 2","fade":0,"layers":[]}],"snapshot_tree":["12",{"group":"Act","id":"44","open":true,"children":["13"]}]})");
        QString treeLoadError;
        CHECK(e.loadProject(treeProject, nullptr, &treeLoadError));
        CHECK(e.snapshotCount() == 2 && e.libraryTree().size() == 2);
        CHECK(e.libraryTree().size() == 2 && e.libraryTree()[1].group == 44 &&
              e.libraryTree()[1].children.size() == 1 && e.libraryTree()[1].children[0].snapshot == 13);
    }
    // Collect Files: the project and every file it uses in one folder, copied, then moved
    {
        e.newProject();
        const QString src = tmp + "/collect_src", other = tmp + "/collect_other";
        QDir(src).removeRecursively();
        QDir(other).removeRecursively();
        QDir(tmp + "/collect_out").removeRecursively();
        QDir().mkpath(src + "/shaders");
        QDir().mkpath(other);
        auto put = [](const QString &from, const QString &to) {
            QFile::remove(to);
            const bool ok = QFile::copy(from, to);
            QFile::setPermissions(to, QFile::ReadOwner | QFile::WriteOwner);
            return ok;
        };
        CHECK(put(root + "/media/bars.png", src + "/bars.png") && put(root + "/media/h264.mp4", src + "/clip.mp4") &&
              put(root + "/media/tone.wav", src + "/tone.wav") && put(root + "/media/av.mp4", src + "/later.mp4") &&
              put(isf + "/effects/FlipFlop.fs", src + "/Flip.fs") &&
              put(isf + "/transitions/Dissolve.fs", src + "/Dissolve.fs") &&
              put(root + "/media/bars.png", src + "/shaders/tex.png") &&
              put(root + "/media/bars.png", other + "/bars.png")); // another file of the same name
        {
            QFile f(src + "/shaders/Pic.fs");
            CHECK(f.open(QIODevice::WriteOnly));
            f.write("/*{\"ISFVSN\":\"2\",\"INPUTS\":[],\"IMPORTED\":{\"tex\":{\"PATH\":\"tex.png\"}}}*/\n"
                    "void main(){ gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }\n");
        }
        CHECK(put(src + "/shaders/Pic.fs", src + "/shaders/Pic2.fs")); // both import the same tex.png
        const int img = e.addLayer(QStringLiteral("Image"));
        CHECK(e.setLayerImage(img, src + "/bars.png", &err));
        CHECK(e.addEffect(img, src + "/Flip.fs", &err) >= 0);
        const int img2 = e.addLayer(QStringLiteral("Image 2"));
        CHECK(e.setLayerImage(img2, other + "/bars.png", &err));
        const int vid = e.addLayer(QStringLiteral("Clip"));
        CHECK(e.setLayerVideo(vid, src + "/clip.mp4", &err));
        {
            Engine::Lock lk(&e.mutex());
            e.layer(vid)->transition = src + "/Dissolve.fs";
        }
        const quint64 vidId = e.layerId(vid);
        const int snd = e.addLayer(QStringLiteral("Sound"));
        CHECK(e.setLayerAudio(snd, src + "/tone.wav", &err));
        const int gen = e.addLayer(QStringLiteral("Generator"));
        CHECK(e.setLayerIsf(gen, src + "/shaders/Pic.fs", &err));
        const int gen2 = e.addLayer(QStringLiteral("Generator 2"));
        CHECK(e.setLayerIsf(gen2, src + "/shaders/Pic2.fs", &err));
        e.addBinItems({src + "/missing.mov"});
        // A snapshot that gives the clip another file: that file is collected too
        Engine::Snapshot later;
        later.name = QStringLiteral("Later");
        for (const QJsonValue &v : e.captureLayers()) {
            QJsonObject o = v.toObject();
            if (o.value("id").toString().toULongLong() == vidId) {
                QJsonObject so = o.value("source").toObject();
                so["path"] = src + "/later.mp4";
                o["source"] = so;
            }
            later.layers.append(o);
        }
        e.addSnapshot(later);

        const Engine::CollectPlan plan = e.planCollect(tmp + "/collect_out", QStringLiteral("Show"), {});
        QStringList rel;
        for (const auto &f : plan.files) rel << QDir(plan.folder).relativeFilePath(f.to);
        rel.sort();
        std::printf("       collect: %s; missing: %s\n", qPrintable(rel.join(", ")), qPrintable(plan.missing.join(", ")));
        for (const char *want : {"MEDIA/PICTS/bars.png", "MEDIA/PICTS/bars 2.png", "MEDIA/MOVIES/clip.mp4",
                                 "MEDIA/MOVIES/later.mp4", "MEDIA/AUDIO/tone.wav", "MEDIA/ISF/Flip.fs",
                                 "MEDIA/ISF/Dissolve.fs", "MEDIA/ISF/Pic/Pic.fs", "MEDIA/ISF/Pic/tex.png",
                                 "MEDIA/ISF/Pic2/Pic2.fs", "MEDIA/ISF/Pic2/tex.png"})
            CHECK(rel.contains(QString::fromLatin1(want)));
        CHECK(plan.files.size() == 11 && plan.missing.size() == 1 && plan.missing.front().endsWith("missing.mov"));
        CHECK(plan.projectFile == tmp + "/collect_out/Show/Show.nyxmap" && !QFileInfo::exists(plan.folder)); // nothing yet
        CHECK(e.collect(plan, &err));
        CHECK(!e.collect(plan, &err) && !err.isEmpty()); // the folder exists now: refused
        {
            QFile f(plan.projectFile);
            CHECK(f.open(QIODevice::ReadOnly));
            const QByteArray json = f.readAll();
            CHECK(!json.contains(QFile::encodeName(src + "/bars.png")) && !json.contains(QFile::encodeName(src + "/later.mp4")) &&
                  json.contains("missing.mov")); // every collected path relocated; a missing one kept
        }
        // Opened from there: every source, effect, transition and imported image found inside the folder
        auto inside = [&](const QString &p) { return QDir::cleanPath(p).startsWith(plan.folder + "/MEDIA/"); };
        auto checkOpened = [&] {
            CHECK(e.loadProject(plan.projectFile, nullptr, &err));
            for (int k = 0; k < e.layerCount(); ++k) {
                Engine::Lock lk(&e.mutex());
                const Layer *l = e.layer(k);
                if (l->isViewport) continue;
                CHECK(inside(l->sourcePath) && l->error.isEmpty());
                for (const auto &fx : l->effects) CHECK(inside(fx->path()) && fx->isValid());
                if (l->name == QStringLiteral("Clip")) CHECK(inside(l->transition));
                if (l->generator) CHECK(l->generator->isValid());
            }
            bool snapshotInside = false;
            for (const QJsonValue &v : e.snapshot(0).layers)
                if (v.toObject().value("source").toObject().value("path").toString().endsWith("later.mp4"))
                    snapshotInside = inside(v.toObject().value("source").toObject().value("path").toString());
            CHECK(snapshotInside);
        };
        checkOpened();
        CHECK(QFileInfo::exists(src + "/clip.mp4")); // Copy: the originals stay

        // Move: the originals go once the collected project is the one open
        e.loadProject(plan.projectFile, nullptr, &err);
        const Engine::CollectPlan moved = e.planCollect(tmp + "/collect_out", QStringLiteral("Moved"), {});
        CHECK(e.collect(moved, &err) && e.loadProject(moved.projectFile, nullptr, &err));
        QStringList failed;
        QSet<QString> originals;
        for (const auto &f : moved.files) originals.insert(QFileInfo(f.from).canonicalFilePath());
        CHECK(Engine::removeCollectedOriginals(moved, &failed) == originals.size() && failed.isEmpty());
        CHECK(!QFileInfo::exists(plan.folder + "/MEDIA/MOVIES/clip.mp4") && QFileInfo::exists(moved.folder + "/MEDIA/MOVIES/clip.mp4"));
        for (int k = 0; k < e.layerCount(); ++k) {
            Engine::Lock lk(&e.mutex());
            const Layer *l = e.layer(k);
            if (!l->isViewport) CHECK(QDir::cleanPath(l->sourcePath).startsWith(moved.folder + "/MEDIA/"));
        }
        // Relocate the whole package; the old absolute paths must no longer work.
        e.newProject();
        const QString relocated = tmp + "/collect_out/Relocated";
        CHECK(QDir().rename(moved.folder, relocated));
        CHECK(e.loadProject(relocated + "/Moved.nyxmap", nullptr, &err));
        const QString transition = relocated + "/MEDIA/ISF/Dissolve.fs";
        for (int k = 0; k < e.layerCount(); ++k) {
            Engine::Lock lk(&e.mutex());
            const Layer *l = e.layer(k);
            if (l->name == QStringLiteral("Clip")) CHECK(l->transition == transition && QFileInfo::exists(l->transition));
        }
        bool snapshotTransition = false;
        const Engine::Snapshot relocatedSnapshot = e.snapshot(0);
        for (const QJsonValue &v : relocatedSnapshot.layers) {
            const QJsonObject source = v.toObject().value("source").toObject();
            if (source.contains("transition")) snapshotTransition = source.value("transition").toString() == transition;
        }
        CHECK(snapshotTransition);
        CHECK(QFileInfo::exists(relocated + "/MEDIA/ISF/Pic/tex.png") &&
              QFileInfo::exists(relocated + "/MEDIA/ISF/Pic2/tex.png"));
        e.newProject();
    }
    { // Startup project: loaded as a template — same content, untitled, its file never written over
        const int gen2 = e.addLayer("Startup layer");
        CHECK(e.setLayerIsf(gen2, isf + "/generators/TestPattern.fs", &err));
        const int count = e.layerCount();
        const QString startup = tmp + "/startup.nyxmap";
        CHECK(e.saveProject(startup, {}, &err));
        QFile sf(startup);
        CHECK(sf.open(QIODevice::ReadOnly));
        const QByteArray before = sf.readAll();
        sf.close();
        e.newProject();
        CHECK(e.layerCount() != count);
        CHECK(e.loadProjectAsTemplate(startup, nullptr, &err));
        CHECK(e.layerCount() == count);
        CHECK(e.projectPath().isEmpty());
        CHECK(e.saveProject(tmp + "/from_startup.nyxmap", {}, &err));
        CHECK(sf.open(QIODevice::ReadOnly) && sf.readAll() == before);
        sf.close();
        QString missingErr;
        CHECK(!e.loadProjectAsTemplate(tmp + "/no_such_startup.nyxmap", nullptr, &missingErr) && !missingErr.isEmpty());
        e.newProject();
    }
    } // project

    if (area("playback")) {
    // 2. Video: seeking and end of playback without loop
    e.newProject();
    int v = e.addLayer("v");
    CHECK(e.setLayerVideo(v, root + "/media/h264.mp4", &err));
    CHECK(std::abs(e.layer(v)->duration() - 4.0) < 0.1);
    CHECK(e.layer(v)->video->width() == 1280);
    e.setLayerPlayMode(v, PlayMode::OneShot);
    e.seekLayer(v, 3.9);
    { // until the end of the media is reached and a frame uploaded (slow machines: up to 5 s)
        QElapsedTimer t;
        t.start();
        do {
            e.renderFrame();
            QThread::msleep(10);
        } while ((e.layer(v)->playing || e.videoPictureSize(v).width() != 1280) && t.elapsed() < 5000);
    }
    CHECK(!e.layer(v)->playing);           // stops at end of media
    CHECK(e.videoPictureSize(v).width() == 1280); // a frame was indeed uploaded to the GPU
    e.setLayerPlaying(v, true);             // restarts from the beginning
    CHECK(e.layer(v)->position() < 0.01);

    // 3. ISF: custom vertex shader, broken shader, passes with computed size
    int fx = e.addEffect(v, root + "/isf/Offset.fs", &err);
    CHECK(e.layer(v)->effects[size_t(fx)]->isValid());
    QFile bad(tmp + "/Broken.fs");
    bad.open(QIODevice::WriteOnly);
    bad.write("/*{ \"INPUTS\": [ {\"NAME\":\"inputImage\",\"TYPE\":\"image\"}, ] }*/\nvoid main(){ gl_FragColor = undefinedThing; }\n");
    bad.close();
    const int beforeFx = int(e.layer(v)->effects.size());
    int fx2 = e.addEffect(v, tmp + "/Broken.fs", &err);
    CHECK(fx2 == -1 && int(e.layer(v)->effects.size()) == beforeFx);
    CHECK(err.contains("undefinedThing"));
    int fx3 = e.addEffect(v, root + "/../isf/effects/Separable Gaussian Blur.fs", &err);
    CHECK(fx3 >= 0 && e.layer(v)->effects[size_t(fx3)]->isValid());
    for (int i = 0; i < 5; ++i) e.renderFrame(); // still shows the working video and effects
    QImage out = e.grabOutput();
    CHECK(!out.isNull());
    } // playback

    if (area("undo")) {
    // 4. Undo / redo (manual mode)
    {
        QUndoStack undo;
        e.newProject();
        int g = e.addLayer("Test Pattern");
        e.setLayerIsf(g, root + "/../isf/generators/TestPattern.fs", &err);
        undo.push(new cmd::AddLayer(&e, g, "add"));
        // Parameter, by its address: two close moves merge into a single step
        IsfValue v0 = cmd::resolveIsf(&e, g, -1)->inputs()[0].value();
        auto divisions = [&](double f) {
            IsfValue x = v0;
            x.f = f;
            return cmd::isfValueJson(QString(), cmd::resolveIsf(&e, g, -1)->inputs()[0], x);
        };
        CHECK(divisions(1).keys() == QStringList{"param/divisions"});
        CHECK(cmd::setValues(&undo, &e, e.layerId(g), divisions(20), "divisions"));
        CHECK(cmd::setValues(&undo, &e, e.layerId(g), divisions(30), "divisions"));
        CHECK(!cmd::setValues(&undo, &e, e.layerId(g), divisions(30), "divisions")); // unchanged: no step
        CHECK(undo.count() == 2);
        CHECK(cmd::resolveIsf(&e, g, -1)->inputs()[0].fValue == 30);
        undo.undo();
        CHECK(cmd::resolveIsf(&e, g, -1)->inputs()[0].fValue == v0.f);
        undo.redo();
        // ISF speed: undoable, merged, saved and restored, exposed to timelines
        {
            CHECK(cmd::resolveIsf(&e, g, -1)->speed == 1.0);
            const int n0 = undo.count();
            cmd::setValue(&undo, &e, e.layerId(g), "speed", 2.0, "speed");
            cmd::setValue(&undo, &e, e.layerId(g), "speed", 3.0, "speed");
            CHECK(undo.count() == n0 + 1 && cmd::resolveIsf(&e, g, -1)->speed == 3.0);
            undo.undo();
            CHECK(cmd::resolveIsf(&e, g, -1)->speed == 1.0);
            undo.redo();
            bool found = false;
            for (const auto &p : e.animatableParams(e.layerId(g))) found |= (p.path == "speed");
            CHECK(found);
            // The timeline menu and the snapshot timing offer the speed of an effect too
            const int fxi = e.addEffect(g, QStringLiteral(TEST_DIR) + "/isf/Offset.fs", &err);
            CHECK(fxi >= 0);
            bool fxFound = false;
            QString fxPath;
            for (const auto &p : e.animatableParams(e.layerId(g)))
                if (qs(p.path).startsWith("fx/") && qs(p.path).endsWith("/speed")) fxFound = true, fxPath = qs(p.path);
            CHECK(fxFound);
            // Their values in the layer's state, at their addresses (the keys of their times in a snapshot)
            const QJsonObject saved = e.layerJson(g).value("params").toObject();
            CHECK(saved.contains(fxPath) && saved.contains("speed"));
            CHECK(Engine::timingKeyOf(QJsonObject{{"fx", 2.0}}, fxPath) == "fx" &&
                  Engine::timingKeyOf(QJsonObject{{fxPath, 1.0}, {"fx", 2.0}}, fxPath) == fxPath &&
                  Engine::timingKeyOf(QJsonObject{{"speed", 1.0}}, fxPath).isEmpty());
            e.removeEffect(g, fxi);
            CHECK(e.saveProject(tmp + "/speed.nyxmap", {}, &err));
            e.newProject();
            CHECK(e.loadProject(tmp + "/speed.nyxmap", nullptr, &err));
            CHECK(e.layerCount() == V + 1 && cmd::resolveIsf(&e, V + 0, -1)->speed == 3.0);
            e.newProject();
            g = e.addLayer("Test Pattern");
            e.setLayerIsf(g, root + "/../isf/generators/TestPattern.fs", &err);
            undo.clear();
            undo.push(new cmd::AddLayer(&e, g, "add"));
            v0 = cmd::resolveIsf(&e, g, -1)->inputs()[0].value();
            CHECK(cmd::setValues(&undo, &e, e.layerId(g), divisions(30), "divisions"));
        }
        // Mapping
        Mapping before = cmd::SetMapping::read(&e, g), after = before;
        after.setCorner(0, QPointF(0.2, 0.2));
        undo.push(new cmd::SetMapping(&e, g, before, after, "corner"));
        CHECK(QLineF(e.layer(g)->mapping.corner(0), QPointF(0.2, 0.2)).length() < 1e-9);
        undo.undo();
        CHECK(QLineF(e.layer(g)->mapping.corner(0), before.corner(0)).length() < 1e-9);
        undo.redo();
        // Delete, then restore identically
        const QJsonObject snap = e.layerJson(g);
        undo.push(new cmd::RemoveLayer(&e, g));
        CHECK(e.layerCount() == V + 0);
        undo.undo();
        CHECK(e.layerCount() == V + 1);
        CHECK(e.layerJson(V + 0) == snap);
        // Effects
        const QJsonArray fxBefore = e.effectsJson(V + 0);
        e.addEffect(V + 0, root + "/../isf/effects/Hue.fs", &err);
        undo.push(new cmd::SetEffects(&e, V + 0, fxBefore, "fx"));
        CHECK(e.layer(V + 0)->effects.size() == 1);
        undo.undo();
        CHECK(e.layer(V + 0)->effects.empty());
        undo.redo();
        CHECK(e.layer(V + 0)->effects.size() == 1);
        // Back to the very start of the stack
        while (undo.canUndo()) undo.undo();
        CHECK(e.layerCount() == V + 0);
    }
    } // undo

    if (area("structure")) {
    // 4b. Structure helpers (viewports, groups inside groups)
    {
        auto item = [](quint64 id, quint64 parent) { return TreeNode{id, parent, TreeNode::Item}; };
        auto group = [](quint64 id, quint64 parent) { return TreeNode{id, parent, TreeNode::Group}; };
        auto viewport = [](quint64 id) { return TreeNode{id, 0, TreeNode::Viewport}; };
        LayerTree t = {item(1, 0), group(2, 0), item(3, 2), viewport(9), item(4, 0), item(5, 2)};
        LayerTree n = tree::normalized(t);
        // Viewports first, then the contents of a group right after it
        CHECK(n.size() == 6 && n[0].id == 9 && n[1].id == 1 && n[2].id == 2 && n[3].id == 3 && n[4].id == 5 &&
              n[5].id == 4);
        LayerTree in = tree::intoGroup(n, {1, 4}, 2);
        CHECK(in[1].id == 2 && in.back().id == 4 && in.back().parent == 2 && in[4].id == 1 && in[4].parent == 2);
        LayerTree out = tree::moved(in, {3}, 0, 0); // to the end, top level
        CHECK(out.back().id == 3 && out.back().parent == 0);
        LayerTree un = tree::ungrouped(in, 2);
        CHECK(un.back().id == 2 && un[1].id == 3 && un[1].parent == 0);
        LayerTree g = tree::moved(n, {2}, 1, 0); // a group moves with its contents
        CHECK(g[1].id == 2 && g[2].id == 3 && g[3].id == 5 && g[4].id == 1);
        // A group inside a group, and its contents follow it at every depth
        LayerTree nest = tree::intoGroup(n, {2}, 0); // 0 is not a group: nothing moves
        CHECK(nest == n);
        LayerTree two = tree::normalized({viewport(9), group(10, 0), item(11, 10), group(2, 10), item(3, 2), item(4, 0)});
        CHECK(two[1].id == 10 && two[2].id == 11 && two[3].id == 2 && two[4].id == 3 && two[5].id == 4);
        CHECK(tree::depthOf(two, 3) == 2 && tree::depthOf(two, 2) == 1 && tree::depthOf(two, 4) == 0);
        CHECK(tree::descendants(two, 10) == std::vector<quint64>({11, 2, 3}));
        // Never inside itself (directly or through a group it holds), never inside a viewport
        CHECK(tree::intoGroup(two, {10}, 2) == two);
        LayerTree loop = {viewport(9), group(10, 2), group(2, 10)};
        const LayerTree cut = tree::normalized(loop);
        CHECK(cut[size_t(tree::indexOf(cut, 10))].parent == 0 || cut[size_t(tree::indexOf(cut, 2))].parent == 0);
        LayerTree inVp = tree::normalized({viewport(9), item(1, 9)});
        CHECK(inVp[1].parent == 0);
        // Ungrouping a group inside a group: its contents go up one level only
        LayerTree up = tree::ungrouped(two, 2);
        CHECK(up[size_t(tree::indexOf(up, 3))].parent == 10);
    }
    } // structure

    if (area("compositing")) {
    // 4c. Groups, roi, color, effects switch, lock, blackout (manual rendering)
    {
        e.newProject();
        e.setCompositionSize(QSize(64, 32));
        QImage rb(64, 32, QImage::Format_RGB32); // left half red, right half blue
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 64; ++x) rb.setPixel(x, y, x < 32 ? qRgb(255, 0, 0) : qRgb(0, 0, 255));
        rb.save(tmp + "/redblue.png");
        auto render = [&] {
            for (int k = 0; k < 2; ++k) e.renderFrame();
            return e.grabOutput();
        };
        auto px = [](const QImage &img, int x, int y) { return QColor(img.pixel(x, y)); };
        int l = e.addLayer("img");
        CHECK(e.setLayerImage(l, tmp + "/redblue.png", &err));
        QImage img = render();
        CHECK(px(img, 8, 16).red() > 250 && px(img, 56, 16).blue() > 250);
        // Roi: the right half only fills the layer
        e.layer(l)->roi = QRectF(0.5, 0, 0.5, 1);
        img = render();
        CHECK(px(img, 8, 16).blue() > 250 && px(img, 8, 16).red() < 5);
        e.layer(l)->roi = Layer::fullRoi();
        // Color: remove red, add green
        e.layer(l)->color.remove[0] = 1.0f;
        e.layer(l)->color.add[1] = 0.5f;
        img = render();
        CHECK(px(img, 8, 16).red() < 5 && std::abs(px(img, 8, 16).green() - 128) < 4);
        e.layer(l)->color = ColorAdjust();
        // Balance: warmer = more red, less blue; magenta tint = less green; luminance kept
        {
            QImage gray(64, 32, QImage::Format_RGB32);
            gray.fill(qRgb(128, 128, 128));
            gray.save(tmp + "/gray.png");
            const int gl = e.addLayer("gray", V + 0);
            e.setLayerImage(gl, tmp + "/gray.png", &err);
            e.layer(gl)->color.temp = 4000;
            QColor c = px(render(), 32, 16);
            CHECK(c.red() > 140 && c.blue() < 110 && std::abs(qGray(c.rgb()) - 128) < 12);
            e.layer(gl)->color.temp = 0;
            e.layer(gl)->color.tint = 100;
            c = px(render(), 32, 16);
            CHECK(c.green() < 120 && c.red() > 135 && c.blue() > 135);
            e.removeLayer(gl);
        }
        // Effects switch: FlipFlop flips the picture, the general switch bypasses the chain
        const int fx = e.addEffect(l, isf + "/effects/FlipFlop.fs", &err);
        CHECK(fx == 0);
        if (fx < 0) { qWarning("Unable to load the compositing FX fixture: %s", qPrintable(err)); return 1; }
        for (IsfInput &in : e.layer(l)->effects[0]->inputs())
            if (in.name == "flip") in.bValue = true;
        img = render();
        CHECK(px(img, 8, 16).blue() > 250);
        e.layer(l)->effectsEnabled = false;
        img = render();
        CHECK(px(img, 8, 16).red() > 250);
        e.layer(l)->effectsEnabled = true;
        e.removeEffect(l, 0);

        // Group: the layer moves in, the group's opacity, visibility, roi and color apply to it
        int g = e.addGroup("G", V + 0);
        CHECK(e.layer(g)->isGroup && e.layerCount() == V + 2);
        const quint64 gid = e.layerId(g), lid = e.layerId(V + 1);
        e.setStructure(tree::intoGroup(e.structure(), {lid}, gid));
        CHECK(e.groupIndexOf(V + 1) == V + 0 && e.groupMembers(V + 0) == QList<int>{V + 1});
        img = render();
        CHECK(px(img, 8, 16).red() > 250 && px(img, 56, 16).blue() > 250); // a group with defaults changes nothing
        e.layer(V + 0)->opacity = 0.5f;
        img = render();
        CHECK(std::abs(px(img, 8, 16).red() - 128) < 6);
        e.layer(V + 0)->opacity = 1.0f;
        e.layer(V + 0)->roi = QRectF(0, 0, 0.5, 1); // left half of the composition: red everywhere
        img = render();
        CHECK(px(img, 56, 16).red() > 250 && px(img, 56, 16).blue() < 5);
        e.layer(V + 0)->roi = Layer::fullRoi();
        e.layer(V + 0)->color.remove[2] = 1.0f;
        img = render();
        CHECK(px(img, 56, 16).blue() < 5 && px(img, 8, 16).red() > 250);
        e.layer(V + 0)->color = ColorAdjust();
        e.layer(V + 0)->enabled = false;
        img = render();
        CHECK(qGray(img.pixel(8, 16)) < 3 && !e.layer(V + 1)->parentEnabled);
        // Switched off, it is not computed for a preview either: selected (inspector) or shown in a preview view
        e.requestSourcePreview(e.layerId(V + 1));
        e.setPreviewSource(0, e.layerId(V + 1));
        render();
        CHECK(!e.layer(V + 1)->needed && !e.layerPicture(e.layerId(V + 1), Engine::LayerPicture::Final));
        e.layer(V + 0)->enabled = true;
        render();
        CHECK(e.layer(V + 1)->needed); // switched back on: previewed again
        e.requestSourcePreview(0);
        e.setPreviewSource(0, 0);
        // Solo: a soloed member keeps its group; a layer soloed elsewhere leaves the group out, and it is not drawn
        {
            const int o = e.addLayer("Other", e.layerCount());
            e.layer(V + 1)->solo = true;
            std::vector<bool> out = e.soloLeftOut();
            CHECK(!out[size_t(V + 0)] && !out[size_t(V + 1)] && out[size_t(o)]);
            img = render();
            CHECK(px(img, 8, 16).red() > 250);
            e.layer(V + 1)->solo = false;
            e.layer(o)->solo = true;
            out = e.soloLeftOut();
            CHECK(out[size_t(V + 0)] && out[size_t(V + 1)] && !out[size_t(o)]);
            img = render();
            CHECK(qGray(img.pixel(8, 16)) < 3);
            e.layer(o)->solo = false;
            out = e.soloLeftOut();
            CHECK(std::none_of(out.begin(), out.end(), [](bool b) { return b; }));
            img = render();
            CHECK(px(img, 8, 16).red() > 250);
            e.removeLayer(o);
        }
        // Source preview: the group's composite, at the requested size
        e.requestSourcePreview(gid, 32);
        for (int k = 0; k < 8; ++k) e.renderFrame();
        quint64 pid = 0;
        const QImage prev = e.sourcePreview(&pid);
        CHECK(pid == gid && prev.width() == 32 && prev.height() == 16 && QColor(prev.pixel(4, 8)).red() > 250);
        e.requestSourcePreview(0);
        // Lock: of the layer itself or of its group
        CHECK(!e.isLocked(V + 1));
        e.layer(V + 0)->locked = true;
        CHECK(e.isLocked(V + 1) && e.isLocked(V + 0));
        e.layer(V + 0)->locked = false;

        // Save / load keeps the structure and the new properties
        e.layer(V + 1)->roi = QRectF(0.1, 0.2, 0.5, 0.6);
        e.layer(V + 1)->color.add[2] = 0.25f;
        e.layer(V + 1)->effectsEnabled = false;
        e.layer(V + 0)->locked = true;
        const LayerTree before = e.structure();
        CHECK(e.saveProject(tmp + "/groups.nyxmap", {}, &err));
        CHECK(e.loadProject(tmp + "/groups.nyxmap", nullptr, &err));
        CHECK(e.structure() == before);
        CHECK(e.layer(V + 0)->locked && e.layer(V + 0)->isGroup);
        CHECK(QLineF(e.layer(V + 1)->roi.topLeft(), QPointF(0.1, 0.2)).length() < 1e-9 && std::abs(e.layer(V + 1)->roi.width() - 0.5) < 1e-9);
        CHECK(std::abs(e.layer(V + 1)->color.add[2] - 0.25f) < 1e-6 && !e.layer(V + 1)->effectsEnabled);
        e.layer(V + 0)->locked = false;
        // Duplicate a group: its members are copied into the copy
        const int dup = e.duplicateLayer(V + 0);
        CHECK(dup == V + 0 && e.layerCount() == V + 4 && e.layer(V + 0)->isGroup && e.layer(V + 1)->parent == e.layerId(V + 0));
        CHECK(e.layer(V + 2)->isGroup && e.layer(V + 3)->parent == e.layerId(V + 2) && e.layerId(V + 0) != e.layerId(V + 2));
        // Undo / redo of a structure change, and of a removed member
        {
            QUndoStack undo;
            const LayerTree t0 = e.structure();
            undo.push(new cmd::SetStructure(&e, t0, tree::ungrouped(t0, e.layerId(V + 0)), QStringLiteral("Ungroup")));
            CHECK(e.layer(V + 0)->parent == 0 && e.layer(V + 1)->isGroup);
            undo.undo();
            CHECK(e.structure() == t0);
            undo.push(new cmd::RemoveLayer(&e, V + 3));
            CHECK(e.layerCount() == V + 3 && e.groupMembers(V + 2).isEmpty());
            undo.undo();
            CHECK(e.structure() == t0);
            // A ROI moved past its old sides: one step, every side reached (each holds the others in)
            e.layer(V + 1)->roi = QRectF(QPointF(0, 0), QPointF(0.4, 0.4));
            CHECK(cmd::setValues(&undo, &e, e.layerId(V + 1),
                                 {{"roi/left", 0.6}, {"roi/top", 0.6}, {"roi/right", 0.9}, {"roi/bottom", 0.9}}, "roi"));
            CHECK(QLineF(e.layer(V + 1)->roi.topLeft(), QPointF(0.6, 0.6)).length() < 1e-9 &&
                  QLineF(e.layer(V + 1)->roi.bottomRight(), QPointF(0.9, 0.9)).length() < 1e-9);
            undo.undo();
            CHECK(QLineF(e.layer(V + 1)->roi.bottomRight(), QPointF(0.4, 0.4)).length() < 1e-9);
            e.layer(V + 1)->roi = Layer::fullRoi();
            CHECK(cmd::setValues(&undo, &e, e.layerId(V + 1), {{"remove/r", 1.0}, {"remove/g", 0.0}, {"remove/b", 0.0}}, "c"));
            CHECK(e.layer(V + 1)->color.remove[0] == 1.0f && e.layer(V + 1)->color.remove[1] == 0.0f);
            // By id: the layer moved in the list, the step still finds it
            const quint64 cid = e.layerId(V + 1);
            const int extra = e.addLayer("Test Pattern");
            e.moveLayer(extra, V + 0);
            CHECK(e.indexOfId(cid) == V + 2);
            undo.undo();
            CHECK(e.layer(e.indexOfId(cid))->color.remove[0] == 0.0f);
            e.removeLayer(V + 0);
        }
        // Removing a group keeps its members, at the top level
        e.removeLayer(V + 0);
        CHECK(e.layerCount() == V + 3 && e.layer(V + 0)->parent == 0 && !e.layer(V + 0)->isGroup);

        // Blackout: picture and sound
        e.newProject();
        e.setCompositionSize(QSize(64, 32));
        l = e.addLayer("img");
        e.setLayerImage(l, tmp + "/redblue.png", &err);
        e.setBlackout(true, 0);
        CHECK(e.blackout() && qGray(render().pixel(8, 16)) < 2 && e.audioOutput().fadeLevel() == 0.0f);
        e.fadeCompositionOpacity(1.0, 0); // the master fader does not end the blackout
        CHECK(qGray(render().pixel(8, 16)) < 2);
        e.setBlackout(false, 0);
        CHECK(!e.blackout() && render().pixel(8, 16) != qRgb(0, 0, 0) && e.audioOutput().fadeLevel() == 1.0f);
        // Composition speed: a coefficient on all time, clamped to 0..10; pause holds it at 0 and gives it back
        e.setCompositionSpeed(25);
        CHECK(e.compositionSpeed() == 10.0 && timeScale() == 10.0);
        e.setCompositionSpeed(0.5);
        e.setPaused(true);
        CHECK(timeScale() == 0.0 && e.compositionSpeed() == 0.5);
        e.setPaused(false);
        CHECK(timeScale() == 0.5);
        e.saveProject(tmp + "/cspeed.nyxmap", {}, &err);
        e.newProject();
        CHECK(e.compositionSpeed() == 1.0 && timeScale() == 1.0);
        CHECK(e.loadProject(tmp + "/cspeed.nyxmap", nullptr, &err) && e.compositionSpeed() == 0.5);
        e.newProject();
    }

    // Media Bin: an ISF generator can be imported (kept in the project, not listed as a media)
    {
        e.newProject();
        const QString gen = root + "/../isf/generators/TestPattern.fs";
        e.addBinItems({gen});
        bool inMedia = false;
        for (const auto &r : e.mediaUsage()) inMedia |= r.path.endsWith("TestPattern.fs");
        CHECK(Engine::isIsfFile(gen) && !Engine::isIsfFile("a.mp4") && !inMedia);
        CHECK(e.saveProject(tmp + "/binisf.nyxmap", {}, &err));
        e.newProject();
        CHECK(e.binItems().isEmpty());
        CHECK(e.loadProject(tmp + "/binisf.nyxmap", nullptr, &err) && e.binItems().size() == 1);
        e.newProject();
    }

    // Pivot: the center of the rotation, fixed to the picture
    {
        Mapping m;
        const QSize comp(100, 50);
        m.aspect = 2;
        m.position = {0.4, 0.4};
        m.size = {0.4, 0.4};
        CHECK((m.corner(0) - QPointF(0.2, 0.2)).manhattanLength() < 1e-9);
        CHECK((m.pivotPoint() - QPointF(0.4, 0.4)).manhattanLength() < 1e-9); // the middle by default
        m.setPivotPoint(QPointF(0.2, 0.2)); // the top left corner
        CHECK((m.pivot - QPointF(0, 0)).manhattanLength() < 1e-9);
        m.rotate(90, comp);
        CHECK((m.pivotPoint() - QPointF(0.2, 0.2)).manhattanLength() < 1e-9 && std::abs(m.angle(comp) - 90) < 1e-6);
        CHECK((m.corner(0) - QPointF(0.2, 0.2)).manhattanLength() < 1e-9); // it did not move: it turned about that corner
        m.resetCorners();
        CHECK((m.pivot - QPointF(0.5, 0.5)).manhattanLength() < 1e-9);
    }

    // Reusing a full-size viewport's raw RGB preserves the opaque composition and its fader.
    {
        e.newProject();
        const QSize size(64, 32);
        e.setCompositionSize(size);
        e.fadeCompositionOpacity(0.7, 0);
        e.setBlackout(false, 0);
        const int viewport = e.viewports().first();
        const quint64 viewportId = e.layerId(viewport);
        e.setViewportSize(viewport, size);
        e.layer(viewport)->mapping.setRect({QPointF(32, 16), 64, 32, 0}, size);
        QImage source(64, 32, QImage::Format_ARGB32);
        source.fill(qRgba(210, 150, 85, 128));
        CHECK(source.save(tmp + "/partial_alpha.png"));
        const int layer = e.addLayer("Partial alpha");
        CHECK(e.setLayerImage(layer, tmp + "/partial_alpha.png", &err));
        e.layer(layer)->opacity = 0.6f;
        e.renderFrame();
        const QImage reused = e.grabOutput();
        // Change only the viewport routing to force independent compositing.
        e.layer(layer)->viewportOpacity[viewportId] = 0.2f;
        e.renderFrame();
        const QImage separate = e.grabOutput();
        CHECK(!reused.isNull() && reused == separate);
        CHECK(separate.pixelColor(32, 16).red() > 30 && separate.pixelColor(32, 16).alpha() == 255);
        CHECK(e.grabViewport(viewportId).pixelColor(32, 16).red() < separate.pixelColor(32, 16).red());
        e.fadeCompositionOpacity(1, 0);
    }

    // A viewport can be turned: its region is a rectangle of the composition rotated about its center
    {
        e.newProject();
        e.fadeCompositionOpacity(1.0, 0);
        e.setBlackout(false, 0);
        e.setCompositionSize(QSize(64, 32));
        QImage rb(64, 32, QImage::Format_RGB32); // left half red, right half blue
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 64; ++x) rb.setPixel(x, y, x < 32 ? qRgb(255, 0, 0) : qRgb(0, 0, 255));
        rb.save(tmp + "/redblue_vp.png");
        const int v1 = e.viewports().first();
        e.setViewportSize(v1, QSize(32, 32));
        const int li = e.addLayer("img");
        CHECK(e.setLayerImage(li, tmp + "/redblue_vp.png", &err));
        e.layer(li)->mapping.resetCorners();
        const quint64 vid = e.layerId(v1);
        auto shot = [&](double angle) {
            {
                Engine::Lock lk(&e.mutex());
                Mapping &m = e.layer(e.indexOfId(vid))->mapping;
                m.setRect({QPointF(32, 16), 32, 32, angle}, QSize(64, 32));
            }
            for (int k = 0; k < 3; ++k) e.renderFrame();
            return e.grabViewport(vid);
        };
        QImage g = shot(0); // the middle square: red on its left, blue on its right
        CHECK(g.size() == QSize(32, 32) && g.pixelColor(2, 2).red() > 250 && g.pixelColor(29, 2).blue() > 250);
        g = shot(90); // turned a quarter: the halves are now top and bottom, the blue one on top
        CHECK(g.pixelColor(2, 2).blue() > 250 && g.pixelColor(2, 29).red() > 250 && g.pixelColor(29, 2).blue() > 250);
        {
            Engine::Lock lk(&e.mutex());
            const Mapping::Rect r = e.layer(e.indexOfId(vid))->mapping.rect(QSize(64, 32));
            CHECK(std::abs(r.angle - 90) < 1e-6 && std::abs(r.w - 32) < 1e-6 && std::abs(r.center.x() - 32) < 1e-6);
        }
        e.newProject();
    }
    } // compositing

    if (area("osc")) {
    // 4b. The sequence's state sent by OSC to the addresses of a remote interface (Companion, TouchOSC…)
    {
        QString host;
        quint16 port = 0;
        CHECK(SequenceFeedback::parseTarget(" localhost:11111 ", &host, &port) && host == "localhost" && port == 11111);
        CHECK(SequenceFeedback::parseTarget("[::1]:9000", &host, &port) && host == "::1" && port == 9000);
        CHECK(!SequenceFeedback::parseTarget("localhost", nullptr, nullptr) && !SequenceFeedback::parseTarget("a:0", nullptr, nullptr) &&
              !SequenceFeedback::parseTarget("a:70000", nullptr, nullptr) && !SequenceFeedback::parseTarget(":9000", nullptr, nullptr));
        CHECK(SequenceFeedback::defaultTargets() == QStringList{"127.0.0.1:11111"});

        // UDP delivery pumps the event loop; an automatic cue clock would keep
        // advancing while this test asserts exact synthetic cue positions.
        const bool wasManual = e.fadesManual();
        e.setFadesManual(true);
        const double scale = e.sequencer().timeScale();
        e.sequencer().setTimeScale(0);
        QUdpSocket rx;
        CHECK(rx.bind(QHostAddress::LocalHost, 0));
        const int seq = e.sequencer().add([] {
            Sequencer::Sequence s;
            s.name = "Feedback show";
            Sequencer::Step a, b;
            a.description = "Lights first";
            a.preWait = 2;
            b.description = "Second";
            s.steps = {a, b};
            return s;
        }());
        e.sequencer().setCurrent(seq);
        SequenceFeedback fb(&e);
        fb.setTargets({QStringLiteral("localhost:%1").arg(rx.localPort()), "not a target"});
        // What arrives, by address (the last value of each)
        std::map<QString, QVariant> got;
        auto receive = [&] {
            got.clear();
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 500) {
                QCoreApplication::processEvents();
                if (!rx.hasPendingDatagrams() && !rx.waitForReadyRead(30) && !got.empty()) break;
                while (rx.hasPendingDatagrams()) {
                    QByteArray d(int(rx.pendingDatagramSize()), 0);
                    rx.readDatagram(d.data(), d.size());
                    std::vector<osc::Message> ms;
                    if (oscDecode(d, ms))
                        for (const osc::Message &m : ms) got[qs(m.address)] = oscArguments(m).value(0);
                }
            }
        };
        fb.sendNow(true);
        receive();
        CHECK(got.empty()); // off until enabled
        fb.setEnabled(true);
        e.sequencer().go();
        fb.sendNow(true);
        receive();
        CHECK(got["/sequence/name"].toString() == "Feedback show" && got["/sequence/steps"].toInt() == 2 &&
              got["/sequence/index"].toInt() == seq + 1);
        CHECK(got["/sequence/cue/current/number"].toInt() == 1 && got["/sequence/cue/current/description"].toString() == "Lights first" &&
              got["/sequence/cue/current/description"].toString() == "Lights first" &&
              got["/sequence/cue/current/label"].toString().startsWith("1 · "));
        CHECK(got["/sequence/cue/current/phase"].toString() == "pre-wait" && got["/sequence/cue/current/phase_percent"].toInt() == 0 &&
              std::abs(got["/sequence/cue/current/prewait"].toDouble() - 2) < 1e-6 &&
              got["/sequence/cue/current/continue"].toString() == "wait");
        CHECK(got["/sequence/cue/next/number"].toInt() == 2 && got["/sequence/cue/next/description"].toString() == "Second" &&
              got["/sequence/cue/next/phase"].toString().isEmpty());
        CHECK(got["/sequence/cue/previous/number"].toInt() == 0 && got["/sequence/running"].toInt() == 1);
        // Halfway through its pre-wait: only what changed is sent again
        e.sequencer().advance(1);
        // Feedback uses the engine's periodically published view.
        QElapsedTimer publication;
        publication.start();
        while (e.sequences()->elapsed < 1 && publication.elapsed() < 1000) {
            QCoreApplication::processEvents();
            QThread::msleep(1);
        }
        CHECK(e.sequences()->elapsed == 1);
        fb.sendNow(false);
        receive();
        // Only the explicit one-second step advances this cue.
        const int half = got["/sequence/cue/current/phase_percent"].toInt();
        CHECK(half == 50 && got["/sequence/cue/current/percent"].toInt() == half &&
              std::abs(got["/sequence/cue/current/remaining"].toDouble() - 1.0) < 1e-6);
        CHECK(!got.count("/sequence/name") && !got.count("/sequence/cue/next/description"));
        e.sequencer().stopAll();
        fb.setEnabled(false);
        e.sequencer().remove(seq);
        e.sequencer().setTimeScale(scale);
        e.setFadesManual(wasManual);
    }
    // 4c. The Logs panel's events (audit P1): bounded in lines and in cost, whatever the traffic
    {
        const qint64 t0 = 1000000;
        // A fader sending its value: a line for each message, with its value, in order
        EventLog fader(200, 500);
        for (int k = 0; k < 100; ++k) fader.append(EventLog::OscIn, QStringLiteral("/fader/1  %1").arg(k), t0 + k);
        std::vector<EventLog::Entry> l = fader.entries();
        CHECK(l.size() == 100 && fader.counters().received == 100 && fader.counters().discarded == 0);
        bool each = true;
        for (size_t k = 0; k < l.size(); ++k)
            each = each && l[k].message == QStringLiteral("/fader/1  %1").arg(k) && l[k].time == t0 + qint64(k) &&
                   l[k].seq == l[0].seq + k;
        CHECK(each);
        // The very same message at the same time: a line each too, on every channel
        fader.clear();
        for (int c = 0; c < EventLog::ChannelCount; ++c)
            for (int k = 0; k < 2; ++k) fader.append(c, "/same = 1", t0);
        l = fader.entries();
        CHECK(l.size() == 2 * EventLog::ChannelCount);
        for (size_t k = 0; k < l.size(); ++k) CHECK(l[k].channel == int(k / 2) && l[k].message == "/same = 1");
        // Few lines, few a second: the bounds below
        EventLog log(8, 5); // 8 lines, 5 new lines a second
        log.append(EventLog::OscIn, "/fader/1  99", t0 + 99);
        log.append(EventLog::OscIn, "/fader/2  1", t0 + 200);
        log.append(EventLog::MidiIn, "/fader/2  1", t0 + 201);
        log.append(EventLog::OscIn, "/fader/1  5", t0 + 1300);
        CHECK(log.entries().size() == 4);
        // The rate: beyond 5 new lines in a second, counted, not kept
        for (int k = 0; k < 20; ++k) log.append(EventLog::OscOut, QStringLiteral("/out/%1").arg(k), t0 + 1400);
        CHECK(log.counters().discarded == 16 && log.entries().size() == 8); // 4 + the 4 left of this second's 5
        // The ring: the oldest lines leave it, in order
        for (int k = 0; k < 5; ++k) log.append(EventLog::OscOut, QStringLiteral("/later/%1").arg(k), t0 + 2500);
        l = log.entries();
        CHECK(l.size() == 8 && log.counters().overwritten == 5 && l.back().message == "/later/4");
        for (size_t k = 1; k < l.size(); ++k) CHECK(l[k].seq == l[k - 1].seq + 1);
        // A hidden channel: not recorded
        log.setWanted(EventLog::Keyboard, false);
        const quint64 g = log.generation();
        log.append(EventLog::Keyboard, "Key Space = 1", t0 + 3000);
        CHECK(!log.wants(EventLog::Keyboard) && log.generation() == g);
        // The panel's rows follow the ring by sequence number: added, removed, cleared
        LogModel model;
        CHECK(model.update(log.entries()) && model.rowCount() == 8);
        int inserted = 0, removed = 0, changed = 0, resets = 0;
        QObject::connect(&model, &QAbstractItemModel::rowsInserted, [&](const QModelIndex &, int a, int b) { inserted += b - a + 1; });
        QObject::connect(&model, &QAbstractItemModel::rowsRemoved, [&](const QModelIndex &, int a, int b) { removed += b - a + 1; });
        QObject::connect(&model, &QAbstractItemModel::dataChanged, [&] { ++changed; });
        QObject::connect(&model, &QAbstractItemModel::modelReset, [&] { ++resets; });
        log.append(EventLog::OscOut, "/later/4", t0 + 3600); // the last line's message again: a row of its own
        CHECK(model.update(log.entries()) && inserted == 1 && removed == 1 && model.rowCount() == 8);
        for (int row : {6, 7}) CHECK(model.data(model.index(row, 2), Qt::DisplayRole).toString() == "/later/4");
        log.append(EventLog::OscIn, "/new/1", t0 + 4000);
        log.append(EventLog::OscIn, "/new/2", t0 + 4000);
        CHECK(model.update(log.entries()) && inserted == 3 && removed == 3 && changed == 0 && resets == 0 && model.rowCount() == 8);
        CHECK(model.data(model.index(7, 2), Qt::DisplayRole).toString() == "/new/2");
        log.clear();
        model.update(log.entries());
        CHECK(model.rowCount() == 0 && resets == 0); // all removed from the start
        // Any thread at once: nothing lost from the counts, the ring never beyond its size
        EventLog shared(64, 1000000);
        std::vector<std::thread> writers;
        for (int w = 0; w < 4; ++w)
            writers.emplace_back([&shared, w] {
                for (int k = 0; k < 5000; ++k) shared.append(EventLog::OscIn, QStringLiteral("/w%1/%2").arg(w).arg(k % 7));
            });
        for (std::thread &t : writers) t.join();
        const EventLog::Counters c = shared.counters();
        CHECK(c.received == 20000 && shared.entries().size() <= 64 && c.received == c.discarded + c.overwritten + shared.entries().size());
        // OSC in: recorded where it is received, and not at all when its channel is hidden
        EventLog &app = EventLog::instance();
        app.clear();
        OscServer srv(&e);
        for (int k = 0; k < 2; ++k) srv.handleMessage(oscMessage("/nowhere", "f", {0.5}));
        CHECK(app.entries().size() == 2);
        for (const EventLog::Entry &line : app.entries()) CHECK(line.message == "/nowhere  0.5" && line.channel == EventLog::OscIn);
        app.setWanted(EventLog::OscIn, false);
        srv.handleMessage(oscMessage("/nowhere/else", "f", {0.5}));
        CHECK(app.entries().size() == 2);
        app.setWanted(EventLog::OscIn, true);
        app.clear();
    }
    // 4c'. Frame timing (audit P2): frame intervals, missed deadlines, input to frame — from fixed times, then live
    {
        FrameTiming t;
        const qint64 ms = 1000000, period = 16 * ms;
        t.noteInput(FrameTiming::Osc, 5 * ms);   // before the first frame: shown by it
        t.noteInput(FrameTiming::Osc, 7 * ms);   // a later one in the same frame: the earliest is counted
        t.noteFrame(10 * ms, 14 * ms, 15 * ms, period, true);
        t.noteInput(FrameTiming::Cue, 27 * ms);  // during the next frame (started at 26): the one after shows it
        t.noteFrame(26 * ms, 29 * ms, 30 * ms, period, true);
        t.noteFrame(80 * ms, 82 * ms, 90 * ms, period, false); // 54 ms after the one before: deadlines missed
        FrameTiming::Stats st = t.stats();
        // Interval telemetry must have a *window-local* maximum: an early spike
        // must not mask later seconds. Late events are bounded, timestamped data.
        const FrameTiming::Window firstWindow = t.takeWindow();
        CHECK(firstWindow.stats.frames == 3 && firstWindow.stats.interval.count == 2);
        CHECK(std::abs(firstWindow.stats.interval.max - 54.0) < 1e-9);
        CHECK(firstWindow.eventCount == 1 && firstWindow.events[0].atNs == 90 * ms);
        CHECK(std::abs(firstWindow.events[0].intervalMs - 54.0) < 1e-9);
        CHECK(t.takeWindow().stats.frames == 0);
        t.noteFrame(100 * ms, 102 * ms, 104 * ms, period, true);
        const FrameTiming::Window secondWindow = t.takeWindow();
        CHECK(secondWindow.stats.frames == 1 && secondWindow.stats.interval.count == 1);
        CHECK(std::abs(secondWindow.stats.interval.max - 20.0) < 1e-9 && secondWindow.eventCount == 0);
        // The journal (what the show did) and the inputs are per window too, bounded, and handed over once
        t.noteInput(FrameTiming::Osc);
        t.noteInput(FrameTiming::Osc);
        t.noteInput(FrameTiming::Cue);
        t.noteEvent(QStringLiteral("snapshot_recall"), QStringLiteral("Scene 2"));
        for (size_t k = 0; k < FrameTiming::kJournalPerWindow + 3; ++k) t.noteEvent(QStringLiteral("seek"), QString());
        const FrameTiming::Window journalWindow = t.takeWindow();
        CHECK(journalWindow.inputs[FrameTiming::Osc] == 2 && journalWindow.inputs[FrameTiming::Cue] == 1);
        CHECK(journalWindow.journal.size() == FrameTiming::kJournalPerWindow && journalWindow.journalLost == 4);
        CHECK(journalWindow.journal.front().kind == "snapshot_recall" && journalWindow.journal.front().detail == "Scene 2");
        const FrameTiming::Window emptyWindow = t.takeWindow();
        CHECK(emptyWindow.journal.empty() && emptyWindow.inputs[FrameTiming::Osc] == 0);
        CHECK(st.frames == 3 && st.presented == 2 && st.missed == 1);
        CHECK(st.interval.count == 2 && std::abs(st.interval.max - 54.0) < 1e-9);
        CHECK(st.inputToFrame[FrameTiming::Osc].count == 1 && std::abs(st.inputToFrame[FrameTiming::Osc].max - 10.0) < 1e-9);
        CHECK(st.inputToFrame[FrameTiming::Cue].count == 1 && std::abs(st.inputToFrame[FrameTiming::Cue].max - 63.0) < 1e-9);
        CHECK(std::abs(st.present.max - 8.0) < 1e-9 && std::abs(st.compute.max - 4.0) < 1e-9);
        // Percentiles: the upper edge of the bucket, never beyond the largest value
        FrameTiming::Histogram h;
        for (int k = 0; k < 99; ++k) h.add(3.0);
        h.add(40.0);
        CHECK(h.percentile(0.5) == 4.0 && h.percentile(0.99) == 4.0 && h.percentile(1.0) == 40.0 && h.max == 40.0);
        const QJsonObject j = st.json();
        CHECK(j.value("missed_deadlines").toDouble() == 1 && j.value("osc_to_frame").toObject().value("max_ms").toDouble() == 10.0);
        t.reset();
        CHECK(t.stats().frames == 0);
        // The pace without a vertical sync: absolute deadlines, a late frame caught up, far behind: from now
        {
            qint64 next = -1;
            const qint64 P = 20 * ms;
            CHECK(FramePacer::next(next, 0, 2 * ms, P) == 18 * ms); // the first: one period after its start
            CHECK(FramePacer::next(next, 20 * ms, 23 * ms, P) == 17 * ms); // on time
            CHECK(FramePacer::next(next, 45 * ms, 47 * ms, P) == 13 * ms); // woke up 5 ms late: the next one is not
            CHECK(FramePacer::next(next, 60 * ms, 85 * ms, P) == 0 && next == 80 * ms); // late: no sleep, schedule kept
            CHECK(FramePacer::next(next, 85 * ms, 140 * ms, P) == 0 && next == 140 * ms); // far behind: from now on
            CHECK(FramePacer::next(next, 140 * ms, 141 * ms, P) == 19 * ms);
            CHECK(FramePacer::resync(next, 300 * ms, P) == 0 && next == 300 * ms); // a vertical sync paced it
            CHECK(FramePacer::next(next, 301 * ms, 302 * ms, P) == 18 * ms);
            CHECK(FramePacer::next(next, 0, 0, 0) == 0); // no period: no wait
        }
        // The histogram reads where frames land: 50 Hz frames are not "25 ms"
        {
            FrameTiming::Histogram f;
            for (int k = 0; k < 100; ++k) f.add(20.0 + (k % 3) * 0.1);
            CHECK(f.percentile(0.5) <= 20.5 && f.percentile(0.99) <= 20.5);
        }
        // The engine: each frame counted; an OSC message that changed a value, until the frame that has it
        e.resetFrameTiming();
        OscServer srv(&e);
        const quint64 lid = e.layerId(e.addLayer("Timed"));
        (void)lid;
        e.renderFrame();
        CHECK(srv.handleMessage(oscMessage("/layer/Timed/opacity", "f", {0.5})));
        e.renderFrame();
        e.renderFrame();
        const FrameTiming::Stats live = e.frameTiming();
        CHECK(live.frames == 3 && live.inputToFrame[FrameTiming::Osc].count == 1 && live.interval.count == 2);
        // Read over OSCQuery as one JSON string, reset over OSC
        int status = 0;
        const QJsonObject v = QJsonDocument::fromJson(srv.httpGet("/composition/timing?VALUE", &status)).object();
        const QJsonObject timing = QJsonDocument::fromJson(v.value("VALUE").toArray().at(0).toString().toUtf8()).object();
        CHECK(status == 200 && timing.value("frames").toDouble() == 3 && timing.contains("osc_to_frame") &&
              timing.contains("cue_to_frame") && timing.contains("outputs_dropped"));
        CHECK(timing.value("outputs").isArray() && timing.value("pace_hz").toDouble() > 0 &&
              timing.value("cue_late").toObject().contains("p99_ms"));
        CHECK(timing.value("cue_late").toObject().contains("max_ms") &&
              timing.value("cue_recall").toObject().contains("p95_ms") &&
              timing.value("cue_recall").toObject().contains("max_ms"));
        CHECK(srv.handleMessage(oscMessage("/composition/timing/reset", "N", {QVariant()})) && e.frameTiming().frames == 0);
        CHECK(e.sequencer().timing().late.count == 0 && e.sequencer().timing().recall.count == 0);
    }
    // 4d. OSC and OSCQuery
    {
        osc::Message m = oscMessage("/a/b", "ifsTFNd", {7, 0.5, QStringLiteral("hey"), true, false, QVariant(), 2.25});
        std::vector<osc::Message> back;
        CHECK(oscDecode(oscPacket(m), back) && back.size() == 1);
        CHECK(back[0].address == "/a/b" && back[0].types == "ifsTFNd" && pxs::convert::toVariant(pxs::core::tree::fromOsc(back[0].args[0])).toInt() == 7 &&
              pxs::convert::toVariant(pxs::core::tree::fromOsc(back[0].args[1])).toDouble() == 0.5 && pxs::convert::toVariant(pxs::core::tree::fromOsc(back[0].args[2])).toString() == "hey" && pxs::convert::toVariant(pxs::core::tree::fromOsc(back[0].args[3])).toBool() &&
              !pxs::convert::toVariant(pxs::core::tree::fromOsc(back[0].args[4])).toBool() && pxs::convert::toVariant(pxs::core::tree::fromOsc(back[0].args[6])).toDouble() == 2.25);
        QByteArray bundle("#bundle\0\0\0\0\0\0\0\0\1", 16);
        for (const QByteArray &part : {oscPacket(oscMessage("/x", "i", {1})), oscPacket(oscMessage("/y", "s", {QStringLiteral("z")}))}) {
            char n[4];
            qToBigEndian(qint32(part.size()), n);
            bundle += QByteArray(n, 4) + part;
        }
        back.clear();
        CHECK(oscDecode(bundle, back) && back.size() == 2 && back[1].address == "/y");
        CHECK(oscMatch("/layer/*/opacity", "/layer/A_b/opacity") && !oscMatch("/layer/*/opacity", "/layer/a/b/opacity"));
        CHECK(oscMatch("/l/{foo,bar}/[a-c]?", "/l/bar/bx") && !oscMatch("/l/{foo,bar}/[!a-c]", "/l/foo/a"));
        CHECK(oscMatch("/l/*o*o*", "/l/foo") && oscMatch("/l/f**", "/l/f") && !oscMatch("/l/*x*", "/l/foo"));
        CHECK(oscMatch("/l/{a,ab}c", "/l/abc") && oscMatch("/l/x{}y", "/l/xy") && !oscMatch("/l/[ab", "/l/a"));
        { // Runs of '*' (found by the fuzzer): exponential for a backtracking matcher, linear here
            QElapsedTimer t;
            t.start();
            const QString stars = QString(40, '*');
            CHECK(!oscMatch("/****/" + stars + "/" + stars + "777777777", "/layer/a/opacity"));
            CHECK(!oscMatch("/l/" + stars + "a" + stars + "a" + stars + "b", "/l/" + QString(200, 'a')));
            CHECK(oscMatch("/l/" + stars + "a" + stars + "a" + stars + "b", "/l/" + QString(200, 'a') + "b"));
            CHECK(t.elapsed() < 500);
        }
        // Bounds apply to attacker-controlled wildcard input, including
        // literal paths (which otherwise bypass the tokenized matching path).
        CHECK(!oscMatch(QStringLiteral("/") + QString(8192, 'a'), "/a"));
        CHECK(!oscMatch("/a", QStringLiteral("/") + QString(8192, 'a')));
        CHECK(!oscMatch(QStringLiteral("/") + QString(4097, '*'), "/a"));
        CHECK(oscMatch("/l/*/opacity", "/l/Video/opacity"));
        CHECK(osc::safeName(" My layer/1 ") == "My_layer_1");
        // A repeated name gets _2, _3…; a suffix another name already gave itself is never shared
        CHECK(oscUniqueSegments(QStringList{"Blur", "Blur", "Blur"}) == QStringList({"Blur", "Blur_2", "Blur_3"}));
        CHECK(oscUniqueSegments(QStringList{"Video", "Video", "Video 2"}) == QStringList({"Video", "Video_2", "Video_2_2"}));
        CHECK(oscUniqueSegments(QStringList{"Video", "Video 2", "Video"}) == QStringList({"Video", "Video_2", "Video_3"}));
        {
            osc::SegmentNamer namer; // scopes are separate containers
            CHECK(namer.take("/layer", "A") == "A" && namer.take("/viewport", "A") == "A" && namer.take("/layer", "A") == "A_2");
        }
        // Hostile packets (lengths read from the network): refused, never read out of bounds
        {
            auto be32 = [](qint32 v) {
                char n[4];
                qToBigEndian(v, n);
                return QByteArray(n, 4);
            };
            std::vector<osc::Message> none;
            // A blob announcing nearly 2 GiB, then an int: the length must not wrap the read position
            CHECK(!oscDecode(QByteArray("/a\0\0,bi\0", 8) + be32(0x7ffffffc) + be32(1), none));
            CHECK(!oscDecode(QByteArray("/a\0\0,b\0\0", 8) + be32(-4), none)); // negative
            CHECK(!oscDecode(QByteArray("/a\0\0,b\0\0", 8) + be32(64) + QByteArray(8, 'x'), none)); // truncated
            // A bundle element as large as possible, then another one
            CHECK(!oscDecode(QByteArray("#bundle\0", 8) + QByteArray(8, '\0') + be32(0x7ffffff0) + be32(8), none));
            CHECK(!oscDecode(QByteArray("#bundle\0", 8) + QByteArray(8, '\0') + be32(0), none)); // empty element
            // Nested deeper than 8 bundles
            QByteArray deep = oscPacket(oscMessage("/x", "i", {1}));
            for (int k = 0; k < 10; ++k) deep = QByteArray("#bundle\0", 8) + QByteArray(8, '\0') + be32(qint32(deep.size())) + deep;
            CHECK(!oscDecode(deep, none));
            // A small, structurally valid bundle must not schedule thousands
            // of OSC messages (including when messages are nested).
            QByteArray flood("#bundle\0", 8);
            flood += QByteArray(8, '\0');
            const QByteArray item = oscPacket(oscMessage("/x", "", {}));
            for (int k = 0; k < 1100; ++k) flood += be32(qint32(item.size())) + item;
            std::vector<osc::Message> flooded;
            CHECK(!oscDecode(flood, flooded) && flooded.size() <= 1024);
            // Strings without their end, an address alone, a packet too large
            CHECK(!oscDecode(QByteArray("/abc"), none));
            CHECK(!oscDecode(QByteArray("/a\0\0,s\0\0abc", 11), none));
            CHECK(oscDecode(QByteArray("/a\0\0", 4), none) && none.back().args.empty());
            CHECK(!oscDecode(QByteArray("/a\0\0", 4) + QByteArray(2 << 20, '\0'), none));
            // The other argument types travel both ways (character, color, MIDI, time tag)
            osc::Message more = oscMessage("/m", "crmt", {QStringLiteral("Z"), 0x11223344LL, 0x00904064LL, 42LL});
            std::vector<osc::Message> back2;
            const std::vector<osc::Value> expected{std::uint32_t('Z'), std::uint32_t(0x11223344),
                                                   std::uint32_t(0x00904064), std::int64_t(42)};
            CHECK(oscDecode(oscPacket(more), back2) && back2.size() == 1 &&
                  back2.front().types == "crmt" && back2.front().args == expected);
        }

        e.newProject();
        e.setCompositionSize(QSize(64, 32));
        const int li = e.addLayer("My layer");
        const bool loadedImage = e.setLayerImage(li, tmp + "/redblue.png", &err);
        CHECK(loadedImage);
        if (!loadedImage) { qWarning("Unable to load the OSC image fixture: %s", qPrintable(err)); return 1; }
        const int oscFx = e.addEffect(li, isf + "/effects/FlipFlop.fs", &err);
        CHECK(oscFx == 0);
        if (oscFx < 0) { qWarning("Unable to load the OSC FX fixture: %s", qPrintable(err)); return 1; }
        const int gi = e.addGroup("G", V + 0);
        e.setStructure(tree::intoGroup(e.structure(), {e.layerId(V + 1)}, e.layerId(gi)));
        {
            // Listening on this computer only: reached on 127.0.0.1; an address that is not one is refused
            OscServer local(&e);
            CHECK(local.start(0, 0, "test", false, "127.0.0.1") && local.oscPort() > 0);
            QUdpSocket sender;
            const float before = e.layer(V + 1)->opacity;
            sender.writeDatagram(oscPacket(oscMessage("/layer/G/layer/My_layer/opacity", "f", {0.125})), QHostAddress::LocalHost,
                                 local.oscPort());
            QElapsedTimer t;
            t.start();
            while (std::abs(e.layer(V + 1)->opacity - 0.125f) > 1e-6 && t.elapsed() < 3000)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            CHECK(std::abs(e.layer(V + 1)->opacity - 0.125f) < 1e-6);
            e.layer(V + 1)->opacity = before;
            OscServer wrong(&e);
            CHECK(!wrong.start(0, 0, "test", false, "not-an-address") && wrong.status().contains("not an address"));
        }
        OscServer server(&e);
        CHECK(server.start(0, 0, "test", false));
        CHECK(server.oscPort() > 0 && server.queryPort() > 0);
        const QString L = "/layer/G/layer/My_layer";
        CHECK(server.handleMessage(oscMessage(L + "/opacity", "f", {0.25})) && std::abs(e.layer(V + 1)->opacity - 0.25f) < 1e-6);
        CHECK(server.handleMessage(oscMessage("/layer/G/layer/*/opacity", "f", {0.5})) && std::abs(e.layer(V + 1)->opacity - 0.5f) < 1e-6);
        CHECK(server.handleMessage(oscMessage(L + "/color/add", "fff", {0.1, 0.2, 0.3})) && std::abs(e.layer(V + 1)->color.add[2] - 0.3f) < 1e-6);
        { // a colour says it is one, together and channel by channel: a client then shows a picker
            OscNamespace ns(&e);
            ns.refresh();
            const QJsonObject add = ns.toJson(L + "/color/add");
            CHECK(add.value("EXTENDED_TYPE").toArray() == QJsonArray({"color.rgb.r", "color.rgb.g", "color.rgb.b"}));
            CHECK(add.value("CONTENTS").toObject().value("g").toObject().value("EXTENDED_TYPE").toArray() == QJsonArray({"color.rgb.g"}));
        }
        CHECK(server.handleMessage(oscMessage(L + "/color/temp", "f", {-2000.0})) && e.layer(V + 1)->color.temp == -2000.0f);
        CHECK(server.handleMessage(oscMessage(L + "/color/tint", "f", {500.0})) && e.layer(V + 1)->color.tint == 100.0f); // clipped
        CHECK(server.handleMessage(oscMessage(L + "/roi/left", "f", {0.25})) && std::abs(e.layer(V + 1)->roi.left() - 0.25) < 1e-9);
        CHECK(server.handleMessage(oscMessage(L + "/fx/FlipFlop/param/flip", "T", {true})));
        const IsfInput *flipped = e.layer(V + 1)->effects[size_t(oscFx)]->input(QStringLiteral("flip"));
        CHECK(flipped && flipped->bValue);
        CHECK(server.handleMessage(oscMessage(L + "/fx/enable", "F", {false})) && !e.layer(V + 1)->effectsEnabled);
        CHECK(server.handleMessage(oscMessage("/layer/G/opacity", "i", {0})) && e.layer(V + 0)->opacity == 0.0f);
        CHECK(server.handleMessage(oscMessage("/composition/blackout", "T", {true})) && e.blackout());
        server.handleMessage(oscMessage("/composition/blackout", "i", {0}));
        CHECK(!e.blackout());
        // Locked group: its member refuses edits, visibility still works
        CHECK(server.handleMessage(oscMessage("/layer/G/locked", "T", {true})) && e.isLocked(V + 1));
        CHECK(!server.handleMessage(oscMessage(L + "/opacity", "f", {0.9})) && std::abs(e.layer(V + 1)->opacity - 0.5f) < 1e-6);
        CHECK(server.handleMessage(oscMessage(L + "/enable", "F", {false})) && !e.layer(V + 1)->enabled);
        server.handleMessage(oscMessage("/layer/G/locked", "F", {false}));
        // A viewport: position and size in composition pixels (no scale)
        {
            const int vi = e.indexOfId(e.mainViewportId());
            const QString VP = "/viewport/" + oscSafeName(e.layer(vi)->name);
            CHECK(server.handleMessage(oscMessage(VP + "/spatial/width", "f", {32})) && server.handleMessage(oscMessage(VP + "/spatial/height", "f", {16})));
            CHECK(server.handleMessage(oscMessage(VP + "/spatial/position/x", "f", {-22})) && server.handleMessage(oscMessage(VP + "/spatial/position/y", "f", {-8})));
            const QRectF bb = e.layer(vi)->mapping.bounds();
            CHECK(std::abs(bb.width() * 64 - 32) < 1e-6 && std::abs(bb.height() * 32 - 16) < 1e-6);
            CHECK(std::abs(bb.center().x() * 64 - 10) < 1e-6 && std::abs(bb.center().y() * 32 - 8) < 1e-6);
            CHECK(!server.handleMessage(oscMessage(VP + "/spatial/size", "ff", {50, 50})));
            // The pivot in % of the layer: its top left corner, (-6, 0) px; turning about it leaves it there
            CHECK(server.handleMessage(oscMessage(VP + "/spatial/pivot", "ff", {0, 0})));
            CHECK(server.handleMessage(oscMessage(VP + "/spatial/rotation", "f", {90})));
            {
                const Mapping &pm = e.layer(vi)->mapping;
                CHECK(pm.pivot.isNull() && (pm.pivotPoint() - QPointF(-6.0 / 64, 0)).manhattanLength() < 1e-6 &&
                      std::abs(pm.angle(e.compositionSize()) - 90) < 1e-6);
            }
            QStringList paths;
            for (const auto &p : e.animatableParams(e.layerId(vi))) paths << qs(p.path);
            CHECK(paths.contains("width") && paths.contains("height") && paths.contains("position/x") &&
                  !paths.contains("size/x") && paths.contains("rotation") &&
                  paths.contains("pivot/x") && paths.contains("pivot/y"));
            e.layer(vi)->mapping.resetCorners();
        }
        // Renaming changes the address
        CHECK(server.handleMessage(oscMessage(L + "/name", "s", {QStringLiteral("Front wall")})) && e.layer(V + 1)->name == "Front wall");
        int status = 0;
        QJsonObject v = QJsonDocument::fromJson(server.httpGet("/layer/G/layer/Front_wall/opacity?VALUE", &status)).object();
        CHECK(status == 200 && v.value("VALUE").toArray().at(0).toDouble() == 0.5);
        server.httpGet(L + "/opacity", &status);
        CHECK(status == 404);
        // One vocabulary: every value the layer's state keeps is at that same address in OSC
        {
            const QJsonObject params = e.layerJson(V + 1).value("params").toObject();
            int missing = 0;
            for (auto it = params.begin(); it != params.end(); ++it) {
                server.httpGet("/layer/G/layer/Front_wall/" + OscNamespace::paramPath(it.key()), &status);
                if (status != 200) ++missing, qWarning("no OSC node for %s", qPrintable(it.key()));
            }
            CHECK(params.size() > 20 && params.contains("position/x") && params.contains("corner/top_left/x") && missing == 0);
        }
        QJsonObject root = QJsonDocument::fromJson(server.httpGet("/", &status)).object();
        const QJsonObject op = root["CONTENTS"].toObject()["layer"].toObject()["CONTENTS"].toObject()["G"].toObject()["CONTENTS"]
                                   .toObject()["layer"].toObject()["CONTENTS"].toObject()["Front_wall"].toObject()["CONTENTS"]
                                   .toObject()["opacity"].toObject();
        CHECK(op.value("TYPE").toString() == "f" && op.value("ACCESS").toInt() == 3 &&
              op.value("RANGE").toArray().at(0).toObject().value("MAX").toDouble() == 1.0);
        const QJsonObject compo = root["CONTENTS"].toObject()["composition"].toObject()["CONTENTS"].toObject();
        CHECK(!root["CONTENTS"].toObject().contains("master"));
        for (const char *k : {"opacity", "volume", "blackout", "width", "height", "fps"}) CHECK(compo.contains(k));
        CHECK(!compo.contains("mute") && compo["blackout"].toObject()["CONTENTS"].toObject().contains("fade"));
        CHECK(server.handleMessage(oscMessage("/composition/opacity", "f", {0.4})) && std::abs(e.compositionOpacityTarget() - 0.4) < 1e-3);
        e.fadeCompositionOpacity(1.0, 0);
        CHECK(server.handleMessage(oscMessage("/composition/fps", "f", {30.0})) && e.effectiveRender().frameRate == 30.0);
        CHECK(server.handleMessage(oscMessage("/composition/fps", "f", {-2.0})) &&
              e.effectiveRender().frameRate == Engine::RenderSettings::UncappedFrameRate);
        CHECK(e.frameTimingJson().value("pace_hz").toDouble(-1) == 0);
        e.setRenderSettings(Engine::RenderSettings());
        // Hierarchy, lowercase, and an "enable" child for every switch, over the whole tree (the words are the
        // interface's, singular or plural: "masks" as the inspector's page)
        {
            int bad = 0, nodes = 0;
            std::function<void(const QJsonObject &, const QString &)> walk = [&](const QJsonObject &n, const QString &parent) {
                const QJsonObject c = n.value("CONTENTS").toObject();
                for (auto it = c.begin(); it != c.end(); ++it) {
                    ++nodes;
                    const QString seg = it.key();
                    const bool userName = parent == "layer" || parent == "viewport" || parent == "fx" || parent == "param"; // names: layers, viewports, effects, shader parameters
                    if (!userName && seg != seg.toLower()) { ++bad; qWarning("not lowercase: %s", qPrintable(it.value().toObject().value("FULL_PATH").toString())); }
                    if (!userName && (seg.endsWith("enabled") || seg.endsWith("Enabled") || seg.endsWith("On") || seg == "master")) {
                        ++bad;
                        qWarning("switch not named enable: %s", qPrintable(it.value().toObject().value("FULL_PATH").toString()));
                    }
                    walk(it.value().toObject(), userName ? QStringLiteral("*") : seg);
                }
            };
            walk(root, QString());
            CHECK(nodes > 50 && bad == 0);
            const QString LF = "/layer/G/layer/Front_wall";
            CHECK(server.handleMessage(oscMessage(LF + "/color/tint/enable", "T", {true})) && e.layer(V + 1)->color.tintOn);
            CHECK(server.handleMessage(oscMessage(LF + "/color/mask/invert", "T", {true})) && e.layer(V + 1)->color.maskInvert);
            CHECK(server.handleMessage(oscMessage(LF + "/blend_mode", "s", {QStringLiteral("add")})) && e.layer(V + 1)->blend == BlendMode::Add);
            CHECK(server.handleMessage(oscMessage(LF + "/spatial/rotation", "f", {30.0})) &&
                  std::abs(e.layer(V + 1)->mapping.angle(e.compositionSize()) - 30.0) < 0.01);
            e.layer(V + 1)->blend = BlendMode::Normal;
        }
        const QJsonObject host = QJsonDocument::fromJson(server.httpGet("/?HOST_INFO", &status)).object();
        CHECK(host.value("OSC_PORT").toInt() == server.oscPort() && host.value("EXTENSIONS").toObject().value("LISTEN").toBool());

        auto pump = [&](const std::function<bool()> &done) {
            QElapsedTimer t;
            t.start();
            while (!done() && t.elapsed() < 3000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(2);
            }
            return done();
        };
        // Real UDP message
        const QString F = "/layer/G/layer/Front_wall";
        QUdpSocket udp;
        udp.writeDatagram(oscPacket(oscMessage(F + "/opacity", "f", {0.75})), QHostAddress::LocalHost, server.oscPort());
        CHECK(pump([&] { return std::abs(e.layer(V + 1)->opacity - 0.75f) < 1e-6; }));
        // Real HTTP request
        QTcpSocket http;
        http.connectToHost(QHostAddress::LocalHost, server.queryPort());
        CHECK(pump([&] { return http.state() == QAbstractSocket::ConnectedState; }));
        http.write(QByteArray("GET ") + (F + "/opacity?VALUE").toUtf8() + " HTTP/1.1\r\nHost: x\r\n\r\n");
        QByteArray reply;
        pump([&] {
            reply += http.readAll();
            return reply.contains("VALUE");
        });
        CHECK(reply.startsWith("HTTP/1.1 200") && reply.contains("[0.75]"));
        // The shared OSCQuery answer is also available to HTTP clients using HEAD and preflight.
        for (const QByteArray &method : {QByteArray("HEAD"), QByteArray("OPTIONS")}) {
            QTcpSocket probe;
            probe.connectToHost(QHostAddress::LocalHost, server.queryPort());
            CHECK(pump([&] { return probe.state() == QAbstractSocket::ConnectedState; }));
            probe.write(method + ' ' + (F + "/opacity?VALUE").toUtf8() + " HTTP/1.1\r\nHost: x\r\n\r\n");
            QByteArray response;
            CHECK(pump([&] {
                response += probe.readAll();
                return probe.state() == QAbstractSocket::UnconnectedState;
            }));
            CHECK(response.startsWith(method == "HEAD" ? "HTTP/1.1 200" : "HTTP/1.1 204"));
            CHECK(response.endsWith("\r\n\r\n"));
            if (method == "HEAD") CHECK(!response.contains("Content-Length: 0\r\n"));
        }
        // WebSocket: LISTEN, then a change is pushed as a binary OSC message
        QTcpSocket ws;
        ws.connectToHost(QHostAddress::LocalHost, server.queryPort());
        CHECK(pump([&] { return ws.state() == QAbstractSocket::ConnectedState; }));
        ws.write("GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
        QByteArray wsIn;
        CHECK(pump([&] {
            wsIn += ws.readAll();
            return wsIn.contains("\r\n\r\n");
        }));
        CHECK(wsIn.contains("101") && wsIn.contains("s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
        wsIn.clear();
        auto wsSend = [&](int opcode, const QByteArray &payload) { // masked client frame
            QByteArray f;
            f.append(char(0x80 | opcode));
            f.append(char(0x80 | payload.size()));
            const char mask[4] = {1, 2, 3, 4};
            f.append(mask, 4);
            for (int k = 0; k < payload.size(); ++k) f.append(char(payload[k] ^ mask[k & 3]));
            ws.write(f);
        };
        wsSend(1, QByteArray("{\"COMMAND\":\"LISTEN\",\"DATA\":\"") + (F + "/opacity").toUtf8() + "\"}");
        QCoreApplication::processEvents();
        wsSend(2, oscPacket(oscMessage(F + "/opacity", "f", {0.125}))); // an OSC message through the WebSocket
        osc::Message got;
        CHECK(pump([&] {
            wsIn += ws.readAll();
            while (wsIn.size() >= 2) {
                const int len = wsIn[1] & 0x7F;
                if (wsIn.size() < 2 + len) break;
                std::vector<osc::Message> ms;
                if (oscDecode(wsIn.mid(2, len), ms) && !ms.empty()) got = ms.back();
                wsIn.remove(0, 2 + len);
            }
            return oscArguments(got).value(0).toDouble() == 0.125;
        }));
        CHECK(got.address == F + "/opacity" && got.types == "f");
        // A WebSocket controls the show: a page from elsewhere (or a sandboxed "null" one) is refused, a local one is not
        auto upgrade = [&](const QByteArray &origin) {
            QTcpSocket c;
            c.connectToHost(QHostAddress::LocalHost, server.queryPort());
            if (!pump([&] { return c.state() == QAbstractSocket::ConnectedState; })) return QByteArray();
            c.write("GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nOrigin: " + origin +
                    "\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
            QByteArray in;
            pump([&] {
                in += c.readAll();
                return in.contains("\r\n\r\n");
            });
            return in;
        };
        CHECK(upgrade("http://evil.example").startsWith("HTTP/1.1 403"));
        CHECK(upgrade("null").startsWith("HTTP/1.1 403"));
        CHECK(upgrade("http://localhost:8080").startsWith("HTTP/1.1 101"));
        CHECK(upgrade("http://127.0.0.1").startsWith("HTTP/1.1 101"));
        // A new layer: the clients are told to fetch the tree again
        e.addLayer("Late");
        bool changed = false;
        CHECK(pump([&] {
            wsIn += ws.readAll();
            changed |= wsIn.contains("PATH_CHANGED");
            return changed;
        }));
        {
            int st = 0;
            const QJsonObject layers = QJsonDocument::fromJson(server.httpGet("/layer", &st)).object();
            CHECK(layers["CONTENTS"].toObject().contains("Late") && layers["CONTENTS"].toObject()["Late"].toObject()["DESCRIPTION"].toString() == "Late");
        }
        ws.close();
        http.close();
        server.stop();

        e.newProject();
    }
    } // osc

    if (area("snapshots")) {
    // 4e. Snapshots: capture, recall (instant and with a fade), recreation, lock, save / load
    {
        e.newProject();
        e.setCompositionSize(QSize(64, 32));
        const int a = e.addLayer("A");
        e.setLayerImage(a, tmp + "/redblue.png", &err);
        const int b = e.addLayer("B", V + 1);
        e.setLayerIsf(b, isf + "/generators/SolidColor.fs", &err);
        e.layer(V + 0)->opacity = 0.8f;
        e.layer(V + 1)->enabled = false;
        Engine::Snapshot m;
        m.name = "Look 1";
        m.fade = 0;
        m.layers = e.captureLayers();
        m.thumbnail = QImage(16, 9, QImage::Format_RGB32);
        m.thumbnail.fill(Qt::red);
        CHECK(e.addSnapshot(m) == 0 && e.snapshotCount() == 1);
        // Change things, then recall
        e.layer(V + 0)->opacity = 0.2f;
        e.layer(V + 0)->color.temp = 1000;
        e.layer(V + 0)->mapping.setCorner(0, QPointF(0.3, 0.3));
        e.layer(V + 1)->enabled = true;
        e.addEffect(V + 0, isf + "/effects/FlipFlop.fs", &err);
        e.recallSnapshot(0);
        CHECK(std::abs(e.layer(V + 0)->opacity - 0.8f) < 1e-6 && e.layer(V + 0)->color.temp == 0.0f);
        CHECK(QLineF(e.layer(V + 0)->mapping.corner(0), QPointF(0.3, 0.3)).length() > 1e-6); // the corner came back
        CHECK(e.layer(V + 0)->effects.empty() && !e.layer(V + 1)->enabled);
        // A snapshot without layers switches every layer off
        {
            Engine::Snapshot none;
            none.name = "Empty";
            none.fade = 0;
            const int ni = e.addSnapshot(none);
            e.layer(V + 0)->enabled = true;
            e.layer(V + 1)->enabled = true;
            e.recallSnapshot(ni);
            CHECK(!e.layer(V + 0)->enabled && !e.layer(V + 1)->enabled);
            e.removeSnapshot(ni);
            e.layer(V + 0)->enabled = true;
            e.layer(V + 1)->enabled = false;
        }
        // With a fade: halfway between, then the target; a layer becoming visible fades in from 0
        Engine::Snapshot m2 = m;
        m2.name = "Look 2";
        m2.fade = 0.4;
        e.layer(V + 0)->opacity = 0.0f;
        e.layer(V + 1)->enabled = true;
        m2.layers = e.captureLayers();
        e.addSnapshot(m2);
        e.recallSnapshot(0); // back to look 1, at once
        e.recallSnapshot(1);
        CHECK(e.isFading() && e.layer(V + 1)->enabled && e.layer(V + 1)->opacity < 0.05f);
        QElapsedTimer ft;
        ft.start();
        bool sawMiddle = false;
        qint64 widestGap = 0, lastFrame = 0; // a stalled machine (CI) can jump over the middle of a 0.4 s fade in one frame
        while (e.isFading() && ft.elapsed() < 3000) {
            e.renderFrame();
            widestGap = std::max(widestGap, ft.elapsed() - lastFrame);
            lastFrame = ft.elapsed();
            sawMiddle |= e.layer(V + 0)->opacity > 0.1f && e.layer(V + 0)->opacity < 0.7f;
            QThread::msleep(10);
        }
        CHECK(!e.isFading() && (sawMiddle || widestGap > 150) && e.layer(V + 0)->opacity == 0.0f && std::abs(e.layer(V + 1)->opacity - 1.0f) < 1e-6);
        // A layer removed since is recreated; a locked layer is left alone
        e.removeLayer(V + 1);
        e.layer(V + 0)->locked = true;
        e.layer(V + 0)->opacity = 0.5f;
        e.recallSnapshot(0);
        CHECK(e.layerCount() == V + 2 && e.layer(V + 1)->name == "B" && std::abs(e.layer(V + 0)->opacity - 0.5f) < 1e-6);
        e.layer(V + 0)->locked = false;
        // Undo of a recall
        {
            QUndoStack undo;
            e.layer(V + 0)->opacity = 0.33f;
            undo.push(new cmd::RecallSnapshot(&e, 0));
            CHECK(std::abs(e.layer(V + 0)->opacity - 0.8f) < 1e-6);
            undo.undo();
            CHECK(std::abs(e.layer(V + 0)->opacity - 0.33f) < 1e-6);
        }
        // Each value on its own time: opacity cut, temperature 2 s, the others on the snapshot's fade (1 s)
        {
            const int ti = e.addLayer("Timed", e.layerCount());
            const quint64 tid = e.layerId(ti);
            auto L = [&] { return e.layer(e.indexOfId(tid)); };
            L()->opacity = 1.0f;
            L()->color.temp = 1000;
            L()->roi = QRectF(0, 0, 0.5, 1);
            QJsonObject state = e.layerJson(e.indexOfId(tid));
            state["timing"] = QJsonObject{{"opacity", 0}, {"temp", 2.0}};
            L()->opacity = 0.0f;
            L()->color.temp = 0;
            L()->roi = QRectF(0, 0, 1, 1);
            e.applyLayers(QJsonArray{state}, 1.0);
            CHECK(L()->opacity == 1.0f && L()->color.temp < 1 && std::abs(L()->roi.width() - 1.0) < 1e-9); // the cut, at once
            e.advanceFades(0.5);
            CHECK(L()->roi.width() < 0.99 && L()->roi.width() > 0.51 && L()->color.temp > 1 && L()->color.temp < 400);
            e.advanceFades(0.6); // 1.1 s: the fade is over, the temperature is not
            CHECK(std::abs(L()->roi.width() - 0.5) < 1e-9 && L()->color.temp > 400 && L()->color.temp < 999 && e.isFading());
            e.advanceFades(1.0);
            CHECK(std::abs(L()->color.temp - 1000) < 1e-3 && !e.isFading());
            // Hidden by a cut while the rest fades: at once
            state["enable"] = false;
            e.applyLayers(QJsonArray{state}, 1.0);
            CHECK(!L()->enabled && L()->opacity == 1.0f);
            // A time of its own with no snapshot fade at all
            L()->enabled = true;
            L()->color.temp = 0;
            e.applyLayers(QJsonArray{state.value("enable").toBool() ? state : [&] { QJsonObject x = state; x["enable"] = true; return x; }()}, 0.0);
            CHECK(L()->color.temp < 1 && e.isFading());
            e.advanceFades(2.0);
            CHECK(std::abs(L()->color.temp - 1000) < 1e-3 && !e.isFading());
            // A group's time: for all of its values that have none of their own
            CHECK(Engine::timingKeyOf(QJsonObject{{"roi", 1.0}}, "roi/right") == "roi" &&
                  Engine::timingKeyOf(QJsonObject{{"roi", 1.0}, {"roi/right", 0.0}}, "roi/right") == "roi/right" &&
                  Engine::timingKeyOf(QJsonObject{{"fx/blur", 1.0}}, "fx/blur/param/radius") == "fx/blur" &&
                  Engine::timingKeyOf(QJsonObject{{"position", 1.0}}, "position_x").isEmpty());
            // The pivot: on the snapshot's fade like the others, or on a time of its own (its group's here)
            {
                QJsonObject ps = e.layerJson(e.indexOfId(tid));
                QJsonObject pp = ps.value("params").toObject();
                pp["pivot/x"] = 0.0;
                pp["pivot/y"] = 0.0;
                ps["params"] = pp;
                ps.remove("timing");
                L()->mapping.pivot = QPointF(0.5, 0.5);
                e.applyLayers(QJsonArray{ps}, 1.0);
                CHECK((L()->mapping.pivot - QPointF(0.5, 0.5)).manhattanLength() < 1e-9 && e.isFading());
                e.advanceFades(0.5);
                CHECK(L()->mapping.pivot.x() > 0.05 && L()->mapping.pivot.x() < 0.45);
                e.advanceFades(1.0);
                CHECK((L()->mapping.pivot - QPointF(0, 0)).manhattanLength() < 1e-9);
                ps["timing"] = QJsonObject{{"pivot", 2.0}};
                pp["pivot/x"] = 100.0;
                pp["pivot/y"] = 100.0;
                ps["params"] = pp;
                e.applyLayers(QJsonArray{ps}, 0.0);
                CHECK((L()->mapping.pivot - QPointF(0, 0)).manhattanLength() < 1e-9 && e.isFading());
                e.advanceFades(1.0);
                CHECK(L()->mapping.pivot.x() > 0.05 && L()->mapping.pivot.x() < 0.95);
                e.advanceFades(1.5);
                CHECK((L()->mapping.pivot - QPointF(1, 1)).manhattanLength() < 1e-9 && !e.isFading());
            }
            // Text generator: the snapshot's text is typed over its time (erased back to what both share, then
            // typed); its style moves on its own times
            {
                const int xi = e.addLayer("Words", e.layerCount());
                const quint64 xid = e.layerId(xi);
                auto X = [&] { return e.layer(e.indexOfId(xid)); };
                CHECK(e.setLayerText(xi) && X()->type == SourceType::Text);
                e.setLayerTextContent(xi, "Hello");
                e.editLayerText(xi, [](Layer &l) {
                    l.text.size = 40;
                    l.text.color = Qt::white;
                });
                QJsonObject st = e.layerJson(e.indexOfId(xid));
                QJsonObject src = st.value("params").toObject();
                CHECK(st.value("source").toObject().value("type") == "text" && src.value("text/color/r").isDouble() &&
                      src.value("text/align") == "center");
                src["text/content"] = "Help me";
                src["text/size"] = 80;
                src["text/bold"] = true;
                src["text/color/g"] = 0.0;
                src["text/color/b"] = 0.0;
                st["params"] = src;
                st["timing"] = QJsonObject{{"text/size", 2.0}, {"text/color", 0}};
                e.applyLayers(QJsonArray{st}, 1.0);
                CHECK(X()->text.content == "Help me" && X()->text.shown() == "Hello" && X()->text.bold);
                CHECK(X()->text.color == QColor(255, 0, 0)); // a cut (its group's)
                e.advanceFades(0.5); // 6 steps (erase "lo", type "p me") at an even pace: 3 done
                CHECK(X()->text.shown() == "Help" && X()->text.size > 40 && X()->text.size < 80);
                e.advanceFades(0.6);
                CHECK(X()->text.shown() == "Help me" && X()->text.size < 80 && e.isFading());
                e.advanceFades(1.0);
                CHECK(X()->text.size == 80 && !e.isFading());
                // Typed by hand: no typewriter
                e.setLayerTextContent(xi, "Hi");
                CHECK(X()->text.shown() == "Hi");
                // A cut types nothing
                src["text/content"] = "Cut";
                st["params"] = src;
                st["timing"] = QJsonObject{{"text/content", 0}};
                e.applyLayers(QJsonArray{st}, 1.0);
                CHECK(X()->text.shown() == "Cut");
                e.advanceFades(3.0);
                // Kept in range when read from a file
                src["text/size"] = 100000;
                src["text/line_height"] = -3;
                st["params"] = src;
                st.remove("timing");
                e.applyLayers(QJsonArray{st}, 0.0);
                CHECK(X()->text.size == 1000 && X()->text.lineHeight > 0);
                e.removeLayer(e.indexOfId(xid));
            }
            // The composition in a snapshot: its opacity and the sound's volume fade on their times
            {
                e.fadeCompositionOpacity(1.0, 0);
                e.setAudioVolume(1.0f);
                QJsonObject c = e.captureComposition();
                CHECK(c.value("included").toBool() && c.value("opacity").toDouble() == 1.0 && c.contains("volume") && !c.contains("muted"));
                c["opacity"] = 0.0;
                c["volume"] = 0.5;
                c["timing"] = QJsonObject{{"volume", 0}};
                e.applyComposition(c, 1.0);
                CHECK(std::abs(e.audioVolume() - 0.5f) < 1e-6 && e.compositionOpacityTarget() > 0.99);
                e.advanceFades(0.5);
                CHECK(e.compositionOpacityTarget() > 0.05 && e.compositionOpacityTarget() < 0.95);
                e.advanceFades(0.6);
                CHECK(e.compositionOpacityTarget() == 0.0);
                // Left out: nothing moves
                c["included"] = false;
                c["opacity"] = 1.0;
                e.applyComposition(c, 0.0);
                CHECK(e.compositionOpacityTarget() == 0.0);
                // Saved with the project
                Engine::Snapshot mc;
                mc.name = "Comp";
                mc.composition = c;
                const int mi = e.addSnapshot(mc);
                CHECK(e.saveProject(tmp + "/comp.nyxmap", {}, &err));
                CHECK(readJson(tmp + "/comp.nyxmap").value("snapshots").toArray().at(mi).toObject().value("composition") == c);
                // NyxMap-owned schema keys use lowercase snake_case.
                {
                    int bad = 0;
                    std::function<void(const QJsonValue &)> walk = [&](const QJsonValue &v) {
                        if (v.isArray()) {
                            for (const QJsonValue &x : v.toArray()) walk(x);
                        } else if (v.isObject()) {
                            const QJsonObject o = v.toObject();
                            for (auto it = o.begin(); it != o.end(); ++it) {
                                static const QRegularExpression ok("^[a-z0-9_]+$");
                                if (!ok.match(it.key()).hasMatch()) { ++bad; qWarning("project key: %s", qPrintable(it.key())); }
                                if (it.key() != "params" && it.key() != "timing" && it.key() != "easing") walk(it.value());
                            }
                        }
                    };
                    auto project = readJson(tmp + "/comp.nyxmap");
                    // PXS owns the device identity map and the DMX output schema.
                    auto devices = project.value("devices").toObject();
                    devices.remove("ids");
                    devices.remove("dmx_outputs");
                    project["devices"] = devices;
                    auto pixelMapping = project.value("pixel_mapping").toObject();
                    pixelMapping.remove("dmx_outputs");
                    project["pixel_mapping"] = pixelMapping;
                    walk(project);
                    CHECK(bad == 0);
                }
                e.removeSnapshot(mi);
                e.fadeCompositionOpacity(1.0, 0);
                e.setAudioVolume(1.0f);
            }
            // Rotation and per-viewport opacity: stored, recalled, and faded
            {
                const quint64 vp = 4242;
                L()->enabled = true;
                L()->mapping.rotation = 40;
                L()->viewportOpacity[vp] = 0.2f;
                QJsonObject s2 = e.layerJson(e.indexOfId(tid));
                s2.remove("timing");
                L()->mapping.rotation = 0;
                L()->viewportOpacity.clear();
                e.applyLayers(QJsonArray{s2}, 0.0); // a cut
                CHECK(std::abs(L()->mapping.rotation - 40) < 1e-6);
                CHECK(L()->viewportOpacity.count(vp) && std::abs(L()->viewportOpacity.at(vp) - 0.2f) < 1e-6);
                L()->mapping.rotation = 0;
                L()->viewportOpacity.clear();
                e.applyLayers(QJsonArray{s2}, 1.0); // a fade
                e.advanceFades(0.5);
                CHECK(L()->mapping.rotation > 1 && L()->mapping.rotation < 39);
                CHECK(L()->viewportOpacity.count(vp) && L()->viewportOpacity.at(vp) > 0.21f && L()->viewportOpacity.at(vp) < 0.99f);
                e.advanceFades(0.6);
                CHECK(std::abs(L()->mapping.rotation - 40) < 1e-6 && std::abs(L()->viewportOpacity.at(vp) - 0.2f) < 1e-6);
                L()->mapping.rotation = 0;
            }
            e.removeLayer(e.indexOfId(tid));
        }
        // ISF speed (generator and effect) fades between snapshots instead of jumping
        {
            const int gi = e.addLayer("Pace", e.layerCount());
            const quint64 gid = e.layerId(gi);
            auto G = [&] { return e.layer(e.indexOfId(gid)); };
            CHECK(e.setLayerIsf(gi, QStringLiteral(TEST_DIR) + "/../isf/generators/TestPattern.fs", &err));
            G()->enabled = true;
            G()->generator->speed = 3.0;
            QJsonObject st = e.layerJson(e.indexOfId(gid));
            st.remove("timing");
            G()->generator->speed = 1.0;
            e.applyLayers(QJsonArray{st}, 1.0);
            CHECK(std::abs(G()->generator->speed - 1.0) < 1e-9); // starts from where it is
            e.advanceFades(0.5);
            CHECK(G()->generator->speed > 1.05 && G()->generator->speed < 2.95);
            e.advanceFades(0.6);
            CHECK(std::abs(G()->generator->speed - 3.0) < 1e-9);
            e.removeLayer(e.indexOfId(gid));
        }
        // Another source by a snapshot: the outgoing one stays, invisible, and a transition mixes the two
        {
            for (const auto &[name, rgb] : {std::pair<QString, QRgb>{"red", qRgb(255, 0, 0)}, {"blue", qRgb(0, 0, 255)}}) {
                QImage im(32, 16, QImage::Format_RGB32);
                im.fill(rgb);
                im.save(tmp + "/" + name + ".png");
            }
            const int ti = e.addLayer("Trans", V);
            const quint64 tid = e.layerId(ti);
            CHECK(e.setLayerImage(ti, tmp + "/red.png", &err));
            e.layer(ti)->mapping.resetCorners();
            e.layer(ti)->roi = QRectF(0, 0, 0.5, 1); // the snapshot's ROI: the incoming source gets there over the time
            QJsonObject red = e.layerJson(ti);
            e.layer(ti)->roi = QRectF(0, 0, 1, 1);
            red["included"] = true;
            CHECK(e.setLayerImage(ti, tmp + "/blue.png", &err));
            const quint64 vp = e.mainViewportId();
            auto center = [&] {
                e.renderFrame();
                const QImage g = e.grabViewport(vp);
                return g.pixelColor(g.width() / 2, g.height() / 2);
            };
            CHECK(center().blue() > 250);
            e.setFadesManual(true); // the frames below do not move the transition: only advanceFades
            e.applyLayers(QJsonArray{red}, 1.0);
            CHECK(e.isTransitioning(tid) && e.layerJson(e.indexOfId(tid)).value("source").toObject().value("path").toString().endsWith("red.png"));
            e.advanceFades(0.5);
            CHECK(std::abs(e.layer(e.indexOfId(tid))->transitionGain - 0.5f) < 0.01f); // the sound crosses too
            CHECK(e.layer(e.indexOfId(tid))->roi.width() > 0.6 && e.layer(e.indexOfId(tid))->roi.width() < 0.9); // no cut
            for (int k = 0; k < 3; ++k) e.renderFrame(); // the incoming picture uploaded (the fade does not move)
            QColor c = center();
            std::printf("      halfway: r %d b %d\n", c.red(), c.blue());
            CHECK(c.red() > 90 && c.red() < 170 && c.blue() > 90 && c.blue() < 170); // halfway: both
            e.advanceFades(0.6);
            c = center();
            CHECK(!e.isTransitioning(tid) && c.red() > 250 && c.blue() < 5 && e.layer(e.indexOfId(tid))->transitionGain == 1.0f);
            CHECK(std::abs(e.layer(e.indexOfId(tid))->roi.width() - 0.5) < 1e-6);
            // An ISF transition chosen for the layer: fade out, fade in — halfway, only what is beneath shows
            e.layer(e.indexOfId(tid))->enabled = false;
            const QColor under = center();
            e.layer(e.indexOfId(tid))->enabled = true;
            QJsonObject blue = e.layerJson(e.indexOfId(tid));
            blue["source"] = [&] {
                QJsonObject src = blue.value("source").toObject();
                src["path"] = tmp + "/blue.png";
                src["transition"] = root + "/../isf/transitions/FadeOutIn.fs";
                return src;
            }();
            e.applyLayers(QJsonArray{blue}, 1.0);
            e.advanceFades(0.5);
            c = center();
            CHECK(e.isTransitioning(tid) && std::abs(c.red() - under.red()) < 30 && std::abs(c.blue() - under.blue()) < 30);
            e.advanceFades(0.6);
            CHECK(center().blue() > 250);
            // The source's own time: a cut, no transition
            red["timing"] = QJsonObject{{"file", 0}};
            e.applyLayers(QJsonArray{red}, 1.0);
            CHECK(!e.isTransitioning(tid) && center().red() > 250);
            // A transition running when the layer goes: it goes with it
            blue["timing"] = QJsonObject{{"file", 2.0}};
            e.applyLayers(QJsonArray{blue}, 0.0); // its own time even with no snapshot fade
            CHECK(e.isTransitioning(tid));
            e.removeLayer(e.indexOfId(tid));
            CHECK(!e.isTransitioning(tid));
            e.setFadesManual(false);
        }
        // Saved with the project
        CHECK(e.saveProject(tmp + "/snapshots.nyxmap", {}, &err));
        CHECK(e.loadProject(tmp + "/snapshots.nyxmap", nullptr, &err));
        CHECK(e.snapshotCount() == 2 && e.snapshot(1).name == "Look 2" && std::abs(e.snapshot(1).fade - 0.4) < 1e-9);
        CHECK(e.snapshot(0).thumbnail.width() == 16 && e.snapshot(0).layers.size() == 2);
        e.recallSnapshot(0);
        CHECK(std::abs(e.layer(V + 0)->opacity - 0.8f) < 1e-6);
        // Snapshots have ids of their own, kept by edits and by the project
        CHECK(e.snapshot(0).id && e.snapshot(1).id && e.snapshot(0).id != e.snapshot(1).id);
        {
            const quint64 id0 = e.snapshot(0).id;
            Engine::Snapshot m = e.snapshot(0);
            m.id = 999;
            e.setSnapshot(0, m);
            CHECK(e.snapshot(0).id == id0 && e.indexOfSnapshot(id0) == 0 && e.indexOfSnapshot(12345) == -1);
            e.addSnapshot(e.snapshot(1)); // a copy: another id
            CHECK(e.snapshot(2).id != e.snapshot(1).id);
            e.removeSnapshot(2);
        }
        // Sequences: steps recalling snapshots, GO / GO BACK, loop, saved with the project
        {
            while (e.sequencer().count() > 0) // a new project holds "Sequence 1": start from none
                e.sequencer().remove(0);
            Sequencer::Sequence seq;
            seq.name = "Show";
            seq.steps = {{e.snapshot(1).id, "Act 1", {}}, {e.snapshot(0).id, "Act 2", {}}, {987654, "gone", {}}};
            CHECK(e.sequencer().add(seq) == 0 && e.sequencer().current() == 0 && e.sequencer().position() == -1);
            CHECK(e.sequencer().next() == 0 && e.sequencer().previous() == -1);
            e.layer(V + 0)->opacity = 0.1f;
            CHECK(e.sequencer().go() && e.sequencer().position() == 0); // snapshot 1 ("Look 2"): layer 0 at 0, with its fade
            CHECK(e.sequencer().go() && e.sequencer().position() == 1 && std::abs(e.layer(V + 0)->opacity - 0.8f) < 1e-6); // snapshot 0, at once
            CHECK(e.sequencer().go() && e.sequencer().position() == 2); // its snapshot is gone: the position moves, nothing else
            CHECK(e.sequencer().next() == -1 && !e.sequencer().go()); // the end, no loop
            seq = e.sequencer().sequence(0); // edit the live definition, retaining runtime cue identities
            seq.loop = true;
            e.sequencer().setSequence(0, seq);
            CHECK(e.sequencer().next() == 0);
            CHECK(e.sequencer().back() && e.sequencer().position() == 1);
            e.sequencer().setPosition(0);
            CHECK(e.sequencer().previous() == 2); // loop: before the first, the last
            Sequencer::Sequence copy = e.sequencer().sequence(0);
            copy.name = "Copy";
            CHECK(e.sequencer().add(copy) == 1 && e.sequencer().current() == 0);
            e.sequencer().setCurrent(1);
            CHECK(e.sequencer().position() == -1);
            CHECK(e.sequencer().startupSequence() == -1); // opt-in per project
            e.sequencer().setStartupSequence(1);
            CHECK(e.saveProject(tmp + "/sequences.nyxmap", {}, &err));
            CHECK(readJson(tmp + "/sequences.nyxmap").value("startup_sequence").toInt(-1) == 1);
            CHECK(e.loadProject(tmp + "/sequences.nyxmap", nullptr, &err));
            CHECK(e.sequencer().count() == 2 && e.sequencer().current() == 1 && e.sequencer().sequence(0).loop &&
                  e.sequencer().sequence(0).steps.size() == 3 && e.sequencer().sequence(0).steps[0].description == "Act 1" &&
                  e.sequencer().sequence(0).steps[0].snapshot == e.snapshot(1).id);
            CHECK(e.sequencer().startupSequence() == 1);
            CHECK(e.sequencer().startupStep() == 0 && e.sequencer().startupGo()); // older projects: GO on the first step
            // Its step and whether it plays: saved, then only standing by (the next GO plays it)
            e.sequencer().setStartupStep(2);
            e.sequencer().setStartupGo(false);
            CHECK(e.saveProject(tmp + "/sequences.nyxmap", {}, &err));
            CHECK(e.loadProject(tmp + "/sequences.nyxmap", nullptr, &err));
            CHECK(e.sequencer().startupStep() == 2 && !e.sequencer().startupGo());
            e.sequencer().setCurrent(0);
            e.sequencer().playStartup();
            CHECK(e.sequencer().current() == 1 && e.sequencer().position() == 1 && e.sequencer().next() == 2);
            e.sequencer().setStartupStep(9); // beyond its steps: its last
            e.sequencer().setStartupGo(true);
            e.sequencer().playStartup();
            CHECK(e.sequencer().position() == 2);
            {   // a step inserted before it: the startup step follows its step; that step deleted: the first
                e.sequencer().setStartupStep(1);
                Sequencer::Sequence edited = e.sequencer().sequence(1);
                edited.steps.insert(edited.steps.begin(), Sequencer::Step{});
                e.sequencer().setSequence(1, edited);
                CHECK(e.sequencer().startupStep() == 2);
                edited = e.sequencer().sequence(1);
                edited.steps.erase(edited.steps.begin() + 2);
                e.sequencer().setSequence(1, edited);
                CHECK(e.sequencer().startupStep() == 0);
            }
            e.sequencer().setStartupStep(0);
            CHECK(e.sequencer().add(copy, 0) == 0 && e.sequencer().startupSequence() == 2);
            e.sequencer().remove(0);
            CHECK(e.sequencer().startupSequence() == 1);
            e.sequencer().remove(1);
            CHECK(e.sequencer().startupSequence() == -1); // deleting selected sequence disables autoplay
            e.sequencer().remove(0);
            CHECK(e.sequencer().count() == 0 && e.sequencer().current() == -1 && !e.sequencer().go());
        }
        // A sequence that follows a clock (a soundtrack's playhead; here any number): each step its clock passes gets
        // its GO, in order; a clock standing still does nothing; a jump back chases (only the last step at or before
        // it); the clock and the timecodes saved with the project
        {
            const int ci = e.addLayer("clock");
            e.layer(ci)->type = SourceType::Text;
            const quint64 clockId = e.layerId(ci);
            e.setParameter(clockId, "opacity", 0.0);
            Sequencer::Sequence tape;
            tape.name = "Tape";
            tape.clockLayer = clockId;
            tape.clockParam = "opacity";
            for (double at : {0.2, 0.3, 0.6, -1.0, 0.9}) {
                Sequencer::Step st;
                st.snapshot = 987654; // gone: the position moves, nothing else
                st.at = at;
                tape.steps.push_back(st);
            }
            const int ti = e.sequencer().add(tape);
            auto clockAt = [&](double t) {
                e.setParameter(clockId, "opacity", t);
                e.renderFrame();
            };
            e.renderFrame(); // its first reading: nothing
            CHECK(e.sequencer().positionOf(ti) == -1);
            clockAt(0.35);
            CHECK(e.sequencer().positionOf(ti) == 1); // 0.2, then 0.3
            e.renderFrame();
            CHECK(e.sequencer().positionOf(ti) == 1); // standing still
            clockAt(0.1); // back before the first: nothing to chase
            CHECK(e.sequencer().positionOf(ti) == 1);
            clockAt(0.7);
            CHECK(e.sequencer().positionOf(ti) == 2);
            clockAt(0.25); // a jump back: the last step at or before it
            CHECK(e.sequencer().positionOf(ti) == 0);
            clockAt(0.95);
            CHECK(e.sequencer().positionOf(ti) == 4); // 0.3, 0.6, 0.9: the step without a timecode is not played
            CHECK(e.saveProject(tmp + "/tape.nyxmap", {}, &err));
            const QJsonObject document = readJson(tmp + "/tape.nyxmap").value("sequences").toObject();
            CHECK(document.value("profiles").isArray());
            const QJsonObject saved = document.value("sequences").toArray().at(ti).toObject();
            CHECK(saved.value("clock").toObject().value("param").toString() == "opacity" &&
                  saved.value("steps").toArray().at(2).toObject().value("at").toDouble() == 0.6 &&
                  !saved.value("steps").toArray().at(3).toObject().contains("at"));
            CHECK(e.loadProject(tmp + "/tape.nyxmap", nullptr, &err));
            const Sequencer::Sequence back = e.sequencer().sequence(ti);
            CHECK(back.clockLayer == clockId && back.clockParam == "opacity" && back.steps[4].at == 0.9 && back.steps[3].at < 0);
            e.sequencer().remove(ti);
            e.removeLayer(e.indexOfId(clockId));
        }
        // Tracking: a jump plays first, at once, what the steps before it leave (from the last snapshot before it, each
        // preset at its end), then the step itself with its fade; off, the step alone
        {
            e.setFadesManual(true);
            const int ti = e.addLayer("tracked");
            e.layer(ti)->type = SourceType::Text;
            const quint64 t = e.layerId(ti);
            auto value = [&](const char *path) { return e.parameterValue(t, path).toDouble(); };
            auto close = [](double a, double b) { return std::abs(a - b) < 1e-4; };
            e.setParameter(t, "opacity", 0.2);
            e.setParameter(t, "rotation", 0.0);
            e.setParameter(t, "position/x", 100.0);
            Engine::Snapshot base;
            base.name = "Base";
            base.fade = 2; // played at once all the same
            base.layers = e.captureLayers();
            const quint64 baseId = e.snapshot(e.addSnapshot(base)).id;
            auto preset = [&](const char *path, double v, double fade) {
                Engine::Preset p;
                p.name = path;
                p.fade = fade;
                auto pv = e.presetValue(t, path);
                pv.value = v;
                p.values = {pv};
                return e.preset(e.addPreset(p)).id;
            };
            Sequencer::Sequence show;
            show.name = "Tracked";
            show.steps.resize(4);
            show.steps[0].snapshot = baseId;
            show.steps[1].preset = preset("rotation", 45, 3);
            show.steps[2].preset = preset("opacity", 0.9, 1);
            show.steps[3].preset = preset("position/x", 300, 4);
            CHECK(show.tracking); // on by default
            const int si = e.sequencer().add(show);
            e.setParameter(t, "opacity", 0.5); // moved by hand since
            e.setParameter(t, "rotation", -10.0);
            e.sequencer().goToStepOf(si, 3);
            CHECK(close(value("rotation"), 45) && close(value("opacity"), 0.9) && close(value("position/x"), 100));
            e.advanceFades(4);
            CHECK(close(value("position/x"), 300) && e.sequencer().positionOf(si) == 3);
            Sequencer::Sequence off = e.sequencer().sequence(si);
            off.tracking = false;
            e.sequencer().setSequence(si, off);
            e.setParameter(t, "rotation", -10.0);
            e.setParameter(t, "opacity", 0.5);
            e.sequencer().goToStepOf(si, 2); // the step alone
            e.advanceFades(5);
            CHECK(close(value("rotation"), -10) && close(value("opacity"), 0.9));
            CHECK(!sequencesJson(e).at(si).toObject().value("tracking").toBool(true));
            // Load as Next: only the step GO plays next changes (the step played and the show stay); its GO is a jump,
            // with tracking the steps before it played at once first
            off.tracking = true;
            e.sequencer().setSequence(si, off);
            e.setParameter(t, "rotation", -10.0);
            e.setParameter(t, "position/x", 100.0);
            e.sequencer().setCurrent(si);
            e.sequencer().goToStepOf(si, 0); // the snapshot: the step played is the first
            e.advanceFades(5);
            e.setParameter(t, "rotation", -10.0);
            CHECK(e.sequencer().loadAsNext(si, 3));
            CHECK(e.sequencer().next() == 3 && e.sequencer().positionOf(si) == 0 && close(value("rotation"), -10));
            CHECK(e.sequencer().go() && e.sequencer().positionOf(si) == 3 && close(value("rotation"), 45));
            CHECK(e.sequencer().next() != 3 || e.sequencer().sequence(si).loop);
            e.advanceFades(5);
            CHECK(close(value("position/x"), 300));
            // A preset can hold the views: saved with it, handed back when it is recalled
            {
                Engine::Preset withViews = e.preset(e.indexOfPreset(show.steps[1].preset));
                withViews.views = QJsonObject{{"count", 2}};
                std::vector<Engine::Preset> all = e.presets();
                for (auto &x : all)
                    if (x.id == withViews.id) x = withViews;
                e.setPresets(all);
                QJsonObject shown;
                auto c = QObject::connect(&e, &Engine::viewsRecalled, [&](const QJsonObject &v) { shown = v; });
                e.recallPreset(e.indexOfPreset(withViews.id));
                QObject::disconnect(c);
                CHECK(shown.value("count").toInt() == 2);
                CHECK(presetFromJson(presetToJson(withViews)).views == withViews.views);
            }
            e.sequencer().remove(si);
            e.removeLayer(e.indexOfId(t));
            e.setFadesManual(false);
        }
        // Independent sequences: editing/selecting B must not cancel A's pending
        // pre-wait or auto-follow. Each retains a separate playhead and Stop
        // only affects the currently selected sequence.
        {
            e.setFadesManual(true);
            std::vector<int> fired;
            e.setCueRecallers([&](int mi, const StepFade &) { fired.push_back(mi); }, nullptr);
            Sequencer::Sequence a, b, inserted;
            a.name = "Background A";
            Sequencer::Step a0, a1;
            a0.snapshot = e.snapshot(0).id;
            a0.preWait = 1.0;
            a0.postWait = 0.5;
            a0.next = Sequencer::Continue::AutoFollow;
            a1.snapshot = e.snapshot(1).id;
            a.steps = {a0, a1};
            b.name = "Editing B";
            Sequencer::Step b0;
            b0.snapshot = e.snapshot(1).id;
            b0.preWait = 0.25;
            b.steps = {b0};
            const int ia = e.sequencer().add(a);
            e.sequencer().setCurrent(ia);
            CHECK(e.sequencer().go() && e.sequencer().running());
            // The "new sequence" UI does add + setCurrent; no callback is cancelled.
            const int ib = e.sequencer().add(b);
            e.sequencer().setCurrent(ib);
            CHECK(e.sequencer().position() == -1 && !e.sequencer().running() &&
                  e.sequencer().runs().empty() && fired.empty());
            CHECK(e.sequencer().active(ia) && !e.sequencer().active(ib));
            CHECK(e.sequencer().go() && e.sequencer().position() == 0);
            e.sequencer().advance(0.25);
            CHECK(fired == (std::vector<int>{1})); // B fired, A still pending
            e.sequencer().advance(0.75);
            CHECK(fired == (std::vector<int>{1, 0})); // A recalled while B selected
            e.sequencer().advance(0.5);
            CHECK(fired == (std::vector<int>{1, 0, 1})); // A followed autonomously
            CHECK(e.sequencer().position() == 0); // B's playhead has not moved
            e.sequencer().setCurrent(ia);
            CHECK(e.sequencer().position() == 1 && e.sequencer().next() == -1);
            // Insertion before the running owner must not redirect its pending GO.
            CHECK(e.sequencer().goTo(0));
            inserted.name = "New first";
            e.sequencer().add(inserted, 0);
            e.sequencer().setCurrent(0);
            e.sequencer().advance(1.0);
            CHECK(fired == (std::vector<int>{1, 0, 1, 0}));
            // Stop B only: A's next pre-wait is untouched.
            e.sequencer().setCurrent(1); // A shifted to index 1
            e.sequencer().stop(); // clear the prior test's unfinished follow first
            CHECK(e.sequencer().goTo(0));
            e.sequencer().setCurrent(2); // B shifted to index 2
            CHECK(e.sequencer().goTo(0));
            e.sequencer().stop();
            e.sequencer().advance(1.0);
            CHECK(fired.back() == 0); // A still fired; B's cancelled wait did not
            // Removing the selected unrelated sequence leaves the remaining
            // sequence's pending pre-wait alive, even if the indices shift.
            e.sequencer().setCurrent(1);
            e.sequencer().stop();
            CHECK(e.sequencer().goTo(0));
            const size_t beforeRemove = fired.size();
            e.sequencer().remove(0);
            e.sequencer().advance(1.0);
            CHECK(fired.size() == beforeRemove + 1 && fired.back() == 0);
            // AutoFollow also belongs to its originating sequence, not the UI
            // selection. Changing the selection during its action must preserve
            // the delayed second GO and update that sequence's own playhead.
            e.sequencer().setCurrent(0);
            e.sequencer().stop();
            Sequencer::Sequence autoSequence;
            autoSequence.name = "Auto background";
            Sequencer::Step autoFirst, autoSecond;
            autoFirst.snapshot = e.snapshot(0).id;
            autoFirst.preWait = 0.1;
            autoFirst.postWait = 0.1;
            autoFirst.next = Sequencer::Continue::AutoFollow;
            autoSecond.snapshot = e.snapshot(1).id;
            autoSequence.steps = {autoFirst, autoSecond};
            const int autoIndex = e.sequencer().add(autoSequence);
            e.sequencer().setCurrent(autoIndex);
            const size_t beforeAuto = fired.size();
            CHECK(e.sequencer().go());
            e.sequencer().setCurrent(1); // edit another sequence meanwhile
            e.sequencer().advance(0.1 + e.sequencer().stepDuration(autoFirst) + 0.1 + 0.05);
            CHECK(fired.size() == beforeAuto + 2 && fired[beforeAuto] == 0 && fired[beforeAuto + 1] == 1);
            e.sequencer().setCurrent(autoIndex);
            CHECK(e.sequencer().position() == 1);
            e.sequencer().stop();
            // A given sequence, whatever is selected (OSC /sequence/<n>/go, step, stop), and Stop all: the operator's
            // panic button must reach the sequences playing in the background too
            {
                Sequencer::Sequence p, q;
                Sequencer::Step w;
                w.snapshot = e.snapshot(0).id;
                w.preWait = 0.5;
                p.name = "Panel P";
                p.steps = {w, w};
                q.name = "Panel Q";
                q.steps = {w};
                const int ip = e.sequencer().add(p), iq = e.sequencer().add(q);
                e.sequencer().setCurrent(iq);
                CHECK(e.sequencer().goSequence(ip) && e.sequencer().positionOf(ip) == 0);
                CHECK(e.sequencer().positionOf(iq) == -1 && e.sequencer().position() == -1); // the selected one untouched
                CHECK(e.sequencer().active(ip) && !e.sequencer().running() && e.sequencer().anyActive());
                CHECK(e.sequencer().goToStepOf(ip, 1) && e.sequencer().positionOf(ip) == 1);
                CHECK(e.sequencer().go()); // the selected one: Q
                const size_t before = fired.size();
                e.sequencer().stopSequence(ip); // only P
                CHECK(!e.sequencer().active(ip) && e.sequencer().active(iq));
                CHECK(e.sequencer().goSequence(ip) || e.sequencer().positionOf(ip) == 1); // P at its end: nothing next
                CHECK(e.sequencer().goToStepOf(ip, 0));
                e.sequencer().stopAll();
                CHECK(!e.sequencer().anyActive() && !e.sequencer().active(ip) && !e.sequencer().active(iq));
                e.sequencer().advance(1.0);
                CHECK(fired.size() == before); // nothing fired after Stop all, in either sequence
                CHECK(!e.sequencer().goSequence(-1) && !e.sequencer().goSequence(e.sequencer().count()));
            }
            e.setCueRecallers(nullptr, nullptr);
            e.sequencer().clear();
            e.setFadesManual(false);
        }
        // Snapshots run side by side: a recall takes over only the values it holds, from where they are
        {
            e.setFadesManual(true);
            const int ai = e.addLayer("Side A", V);
            const quint64 ia = e.layerId(ai);
            const int bi = e.addLayer("Side B", V);
            const quint64 ib = e.layerId(bi);
            auto op = [&](quint64 id) { return e.layer(e.indexOfId(id))->opacity; };
            auto near = [](double a, double b) { return std::abs(a - b) < 1e-3; };
            {
                Engine::Lock lk(&e.mutex());
                for (quint64 id : {ia, ib}) {
                    e.layer(e.indexOfId(id))->opacity = 0;
                    e.layer(e.indexOfId(id))->enabled = true;
                }
            }
            // A snapshot holding one layer (the others are known, left alone)
            auto memWith = [&](quint64 id, double opacity, double fade) {
                Engine::Snapshot m;
                m.name = "Side";
                m.fade = fade;
                for (const QJsonValue &v : e.captureLayers()) {
                    QJsonObject o = v.toObject();
                    const bool me = o.value("id").toString().toULongLong() == id;
                    o["included"] = me;
                    if (me) setParam(o, "opacity", opacity);
                    m.layers.append(o);
                }
                return e.addSnapshot(m);
            };
            const int mA1 = memWith(ia, 1.0, 2.0), mB1 = memWith(ib, 1.0, 2.0), mA0 = memWith(ia, 0.0, 2.0);
            e.recallSnapshot(mA1);
            e.advanceFades(1.0);
            CHECK(near(op(ia), 0.5)); // eased: half way at half the time
            e.recallSnapshot(mB1);       // another layer: A goes on
            e.advanceFades(1.0);
            CHECK(near(op(ia), 1.0) && near(op(ib), 0.5));
            e.recallSnapshot(mA0); // A again: this one takes it over
            e.advanceFades(1.0);
            CHECK(near(op(ia), 0.5) && near(op(ib), 1.0));
            e.recallSnapshot(mA1); // in the middle of a fade: from where it is
            e.advanceFades(1.0);
            CHECK(near(op(ia), 0.75));
            e.advanceFades(5.0);
            CHECK(near(op(ia), 1.0) && !e.isFading());

            // The composition: the level and the volume each on their own clock
            {
                e.fadeCompositionOpacity(1.0, 0);
                e.setAudioVolume(1.0f);
                Engine::Snapshot lv, vol;
                lv.fade = vol.fade = 2.0;
                lv.composition = QJsonObject{{"included", true}, {"opacity", 0.0}};
                vol.composition = QJsonObject{{"included", true}, {"volume", 0.0}};
                const int ml = e.addSnapshot(lv), mv = e.addSnapshot(vol);
                e.recallSnapshot(ml);
                e.advanceFades(1.0);
                CHECK(near(e.compositionOpacityTarget(), 0.5));
                e.recallSnapshot(mv); // the volume only: the level goes on
                e.advanceFades(1.0);
                CHECK(near(e.compositionOpacityTarget(), 0.0) && near(e.audioVolume(), 0.5));
                e.advanceFades(2.0);
                e.removeSnapshot(mv);
                e.removeSnapshot(ml);
                e.fadeCompositionOpacity(1.0, 0);
                e.setAudioVolume(1.0f);
            }

            // A step's action is its snapshot's longest time
            CHECK(near(e.snapshotDuration(e.snapshot(mA1).id), 2.0) && e.snapshotDuration(987654) == 0);
            {
                Engine::Snapshot m = e.snapshot(mB1);
                QJsonArray ls = m.layers;
                for (int k = 0; k < ls.size(); ++k) {
                    QJsonObject o = ls[k].toObject();
                    if (o.value("included").toBool()) {
                        o["timing"] = QJsonObject{{"opacity", 5.0}};
                        o["easing"] = QJsonObject{{"opacity", "linear"}};
                    }
                    ls[k] = o;
                }
                m.layers = ls;
                e.setSnapshot(mB1, m);
                CHECK(near(e.snapshotDuration(m.id), 5.0));
                m.layers = e.snapshot(mA1).layers; // back to the snapshot's fade (2 s)
                for (int k = 0; k < m.layers.size(); ++k) {
                    QJsonObject o = m.layers[k].toObject();
                    const bool me = o.value("id").toString().toULongLong() == ib;
                    o["included"] = me;
                    setParam(o, "opacity", 1.0);
                    m.layers[k] = o;
                }
                e.setSnapshot(mB1, m);
            }

            // Pre-wait, post-wait, auto-follow / wait
            std::vector<int> fired;
            e.setCueRecallers([&](int mi, const StepFade &fade) {
                fired.push_back(mi);
                e.recallSnapshot(mi, fade);
            }, nullptr);
            Sequencer::Sequence seq;
            seq.name = "Waits";
            Sequencer::Step s0, s1, s2;
            s0.snapshot = e.snapshot(mA1).id;
            s0.preWait = 1.0;
            s0.postWait = 0.5;
            s0.next = Sequencer::Continue::AutoFollow; // the next GO 0.5 s after its action
            s1.snapshot = e.snapshot(mB1).id;
            s1.postWait = 0.5;
            s1.next = Sequencer::Continue::AutoFollow; // the next GO 0.5 s after its 2 s action
            s2.snapshot = e.snapshot(mA0).id;               // Wait
            seq.steps = {s0, s1, s2};
            e.sequencer().setCurrent(e.sequencer().add(seq));
            CHECK(e.sequencer().go() && e.sequencer().position() == 0 && fired.empty()); // in its pre-wait
            CHECK(e.sequencer().running() && e.sequencer().runs().size() == 1 && !e.sequencer().runs()[0].fired);
            e.sequencer().advance(0.5);
            CHECK(fired.empty());
            e.sequencer().advance(0.5);
            CHECK(fired == std::vector<int>{mA1} && e.sequencer().position() == 0);
            const double firstAction = e.sequencer().stepDuration(s0);
            e.sequencer().advance(firstAction + 0.4);
            CHECK(e.sequencer().position() == 0);
            e.sequencer().advance(0.1); // its action and its post-wait over
            CHECK(fired == (std::vector<int>{mA1, mB1}) && e.sequencer().position() == 1);
            e.sequencer().advance(2.4);
            CHECK(e.sequencer().position() == 1);
            e.sequencer().advance(0.2); // its action (2 s) and its post-wait (0.5 s) over
            CHECK(fired == (std::vector<int>{mA1, mB1, mA0}) && e.sequencer().position() == 2);
            e.sequencer().advance(10.0);
            CHECK(fired.size() == 3 && !e.sequencer().running() && e.sequencer().runs().empty()); // Wait: GO is awaited
            // All at once: the time beyond each GO is carried over to the next
            fired.clear();
            e.sequencer().setPosition(-1);
            e.sequencer().go();
            e.sequencer().advance(10.0);
            CHECK(fired == (std::vector<int>{mA1, mB1, mA0}) && e.sequencer().position() == 2);
            // Stopped: what was still to come does not come
            fired.clear();
            e.sequencer().setPosition(-1);
            e.sequencer().go();
            e.sequencer().stop();
            e.sequencer().advance(10.0);
            CHECK(fired.empty() && e.sequencer().position() == 0);
            // GO during a pre-wait: the playhead has moved on, the next GO is the next step
            fired.clear();
            e.sequencer().setPosition(-1);
            e.sequencer().go();
            CHECK(e.sequencer().next() == 1);
            // GO BACK: at once, and the waits running are stopped
            e.sequencer().setPosition(2);
            CHECK(e.sequencer().back() && e.sequencer().position() == 1 && fired == std::vector<int>{mB1});
            e.sequencer().advance(10.0);
            CHECK(fired == std::vector<int>{mB1}); // neither step 0's pre-wait nor step 1's auto-follow
            // Saved with the project
            CHECK(e.saveProject(tmp + "/waits.nyxmap", {}, &err));
            CHECK(e.loadProject(tmp + "/waits.nyxmap", nullptr, &err));
            {
                const Sequencer::Sequence w = e.sequencer().sequence(e.sequencer().current());
                CHECK(w.steps.size() == 3 && near(w.steps[0].preWait, 1.0) && near(w.steps[0].postWait, 0.5) &&
                      w.steps[0].next == Sequencer::Continue::AutoFollow &&
                      w.steps[1].next == Sequencer::Continue::AutoFollow && w.steps[2].next == Sequencer::Continue::Wait);
            }
            e.setCueRecallers(nullptr, nullptr);
            e.sequencer().remove(e.sequencer().current());
            for (int mi : {mA0, mB1, mA1}) e.removeSnapshot(mi); // the last first
            e.removeLayer(e.indexOfId(ia));
            e.removeLayer(e.indexOfId(ib));
            e.setFadesManual(false);
        }
        // The cue clock: a pre-wait ends on time while the engine's thread is free, the recall is made there and timed
        {
            e.setFadesManual(false);
            const quint64 cid = e.layerId(e.addLayer("Cue", V));
            {
                Engine::Lock lk(&e.mutex());
                e.layer(e.indexOfId(cid))->opacity = 0;
            }
            Engine::Snapshot m;
            m.name = "Cue";
            m.fade = 0;
            for (const QJsonValue &v : e.captureLayers()) {
                QJsonObject o = v.toObject();
                const bool me = o.value("id").toString().toULongLong() == cid;
                o["included"] = me;
                if (me) setParam(o, "opacity", 1.0);
                m.layers.append(o);
            }
            const int mi = e.addSnapshot(m);
            std::vector<int> fired;
            qint64 firedAt = -1;
            QElapsedTimer since;
            e.setCueRecallers([&](int i, const StepFade &fade) {
                fired.push_back(i);
                firedAt = since.elapsed();
                e.recallSnapshot(i, fade);
            }, nullptr);
            Sequencer::Sequence seq;
            seq.name = "Clock";
            Sequencer::Step st;
            st.snapshot = e.snapshot(mi).id;
            st.preWait = 0.1;
            seq.steps = {st};
            e.sequencer().setCurrent(e.sequencer().add(seq));
            // The previous manual advances can leave the Qt timer awaiting
            // its last tick. Start this real-time measurement on a fresh tick.
            QElapsedTimer idle;
            idle.start();
            while (e.sequencer().clockRunning() && idle.elapsed() < 1000) {
                QCoreApplication::processEvents();
                QThread::msleep(1);
            }
            CHECK(!e.sequencer().clockRunning());
            e.sequencer().resetTiming();
            since.start();
            CHECK(e.sequencer().go() && fired.empty()); // in its pre-wait
            while (fired.empty() && since.elapsed() < 2000) {
                QCoreApplication::processEvents();
                QThread::msleep(1);
            }
            std::printf("cue clock: recalled %lld ms after GO (pre-wait 100 ms)\n", (long long)firedAt);
            CHECK(fired == std::vector<int>{mi} && firedAt >= 95 && firedAt <= 300);
            CHECK(e.sequencer().timing().late.count == 1 && e.sequencer().timing().late.max < 200);
            CHECK(e.sequencer().timing().recall.count == 1);
            // The callback updates the core histogram immediately. The engine
            // publishes it to OSC clients on the next view refresh.
            QElapsedTimer published;
            published.start();
            while (e.sequences()->recall.count != 1 && published.elapsed() < 1000) {
                QCoreApplication::processEvents();
                QThread::msleep(1);
            }
            const QJsonObject measured = e.frameTimingJson();
            CHECK(measured.value("cue_late").toObject().value("count").toInt() == 1 &&
                  measured.value("cue_recall").toObject().value("count").toInt() == 1);
            e.resetFrameTiming(); // /composition/timing/reset clears the cue timings too
            CHECK(e.sequencer().timing().late.count == 0 && e.sequencer().timing().recall.count == 0);
            // The recall as the interface makes it, undoable: its state back on undo
            {
                Engine::Lock lk(&e.mutex());
                e.layer(e.indexOfId(cid))->opacity = 0.25f;
            }
            {
                QUndoStack undo;
                undo.push(new cmd::RecallSnapshot(&e, mi));
                e.renderFrame();
                CHECK(std::abs(e.layer(e.indexOfId(cid))->opacity - 1.0f) < 1e-6);
                undo.undo();
                e.renderFrame();
                CHECK(std::abs(e.layer(e.indexOfId(cid))->opacity - 0.25f) < 1e-6);
            }
            for (int k = 0; k < 200 && e.sequencer().clockRunning(); ++k) {
                QCoreApplication::processEvents();
                QThread::msleep(5);
            }
            CHECK(!e.sequencer().clockRunning()); // nothing on its way: the clock stops ticking
            e.setCueRecallers(nullptr, nullptr);
            e.sequencer().remove(e.sequencer().current());
            e.removeSnapshot(mi);
            e.removeLayer(e.indexOfId(cid));
        }
        // Timelines: curves and oscillators on their own clock; the sequences drive their transport
        {
            using A = pxtime::Action;
            using L = pxtime::Loop;
            e.setFadesManual(true);
            auto near = [](double a, double b) { return std::abs(a - b) < 1e-3; };
            const quint64 tid = e.layerId(e.addLayer("Anim", V));
            auto val = [&](const QString &p) {
                double v = std::nan("");
                e.animParamValue(tid, p, &v);
                return v;
            };
            // A curve: eased from key to key (linear here), held, then its last value
            pxanim::Track c;
            c.holder = tid;
            c.path = "opacity";
            c.keys = {{0, 0, 0}, {2, 1, 0}, {3, 0.2, pxs::core::timeline::kHold}, {4, 0.8, 0}};
            CHECK(near(c.valueAt(1, 0), 0.5) && near(c.valueAt(3.5, 0), 0.2) && near(c.valueAt(5, 0), 0.8) &&
                  near(c.valueAt(-1, 0), 0));
            CHECK(std::isnan(pxanim::Track().valueAt(0, 0))); // no key: no value
            // An oscillator: on the time played, center ± amplitude
            pxanim::Track o;
            o.oscillating = true;
            o.oscillator.period = 2;
            o.oscillator.center = 10;
            o.oscillator.amplitude = 5;
            CHECK(near(o.valueAt(0, 0.5), 15) && near(o.valueAt(0, 1.0), 10) && near(o.valueAt(0, 1.5), 5));
            o.oscillator.wave = pxtime::Wave::Triangle;
            CHECK(near(o.valueAt(0, 0.25), 12.5) && near(o.valueAt(0, 1.5), 5));
            o.oscillator.wave = pxtime::Wave::Saw;
            CHECK(near(o.valueAt(0, 0), 5) && near(o.valueAt(0, 1), 10));
            o.oscillator.wave = pxtime::Wave::Square;
            CHECK(near(o.valueAt(0, 0.2), 15) && near(o.valueAt(0, 1.2), 5));
            // Passes: loop, ping-pong, a number of them
            Engine::Animation a;
            a.name = "Pulse";
            a.duration = 4;
            a.loop = L::PingPong;
            CHECK(near(a.position(5), 3) && !std::isfinite(a.length()));
            a.loop = L::Loop;
            a.repeat = 2;
            CHECK(near(a.position(5), 1) && near(a.length(), 8) && near(a.position(9), 4));
            a.loop = L::Once;
            CHECK(near(a.position(9), 4) && near(a.length(), 4));
            // Playing: the curve repeats its pattern, the oscillator turns the mapping without a jump
            a.loop = L::Loop;
            a.repeat = 0;
            pxanim::Track rot;
            rot.holder = tid;
            rot.path = "rotation";
            rot.oscillating = true;
            rot.oscillator.wave = pxtime::Wave::Saw;
            rot.oscillator.period = 4;
            rot.oscillator.center = 0;
            rot.oscillator.amplitude = 180;
            a.tracks = {c, rot};
            const int ai = e.addAnimation(a);
            const quint64 aid = e.animation(ai).id;
            CHECK(aid != 0 && e.indexOfAnimation(aid) == ai && e.animationCount() >= 1);
            const QRectF before = e.layer(e.indexOfId(tid))->mapping.bounds();
            e.controlAnimation(aid, A::Play);
            CHECK(near(val("opacity"), 0) && e.animation(ai).state == pxtime::State::Playing);
            e.advanceFades(1.0);
            CHECK(near(val("opacity"), 0.5) && near(val("rotation"), -90));
            e.advanceFades(1.0);
            CHECK(near(val("opacity"), 1.0) && near(val("rotation"), 0));
            CHECK(near(e.layer(e.indexOfId(tid))->mapping.bounds().width(), before.width())); // turned, not shrunk
            e.advanceFades(2.5); // 4.5 s: the second pass of the pattern
            CHECK(near(val("opacity"), 0.25) && near(val("rotation"), -135));
            // Paused: its values are left alone
            e.controlAnimation(aid, A::Pause);
            e.layer(e.indexOfId(tid))->opacity = 0.9f;
            e.advanceFades(1.0);
            CHECK(near(val("opacity"), 0.9) && e.animation(ai).state == pxtime::State::Paused);
            // Seek: the values at once (the hold), then Play goes on from there
            e.controlAnimation(aid, A::Seek, 3.5);
            CHECK(near(val("opacity"), 0.2) && near(e.animation(ai).clock, 3.5));
            e.controlAnimation(aid, A::Play);
            e.advanceFades(0.25);
            CHECK(near(val("opacity"), 0.2) && near(e.animation(ai).clock, 3.75));
            // Stop: back to the start, the values stay
            e.controlAnimation(aid, A::Stop);
            e.advanceFades(1.0);
            CHECK(e.animation(ai).state == pxtime::State::Stopped && e.animation(ai).clock == 0 && near(val("opacity"), 0.2));
            // Twice, then over with its last values
            e.controlAnimation(aid, A::LoopMode, 0, L::Loop, 2);
            e.controlAnimation(aid, A::Play);
            e.advanceFades(9.0);
            CHECK(e.animation(ai).state == pxtime::State::Stopped && near(val("opacity"), 0.8));
            // The composition's level
            {
                Engine::Animation lv;
                pxanim::Track t;
                t.path = "opacity";
                t.keys = {{0, 0.3, 0}};
                lv.tracks = {t};
                const quint64 lid = e.animation(e.addAnimation(lv)).id;
                e.controlAnimation(lid, A::Seek, 0);
                CHECK(near(e.compositionOpacityTarget(), 0.3));
                e.removeAnimation(e.indexOfAnimation(lid));
                e.fadeCompositionOpacity(1.0, 0);
            }
            CHECK(!e.animatableParams(tid).empty() && e.animatableParams(0).size() == 3);
            // Steps driving it: Play (its time, when it ends), Seek, Stop
            e.controlAnimation(aid, A::LoopMode, 0, L::Once);
            Sequencer::Sequence sq;
            sq.name = "Timeline";
            Sequencer::Step p0, p1, p2;
            p0.timeline = aid;
            p0.next = Sequencer::Continue::AutoFollow;
            p1.timeline = aid;
            p1.action = A::Seek;
            p1.seekTime = 1.0;
            p2.timeline = aid;
            p2.action = A::Stop;
            Sequencer::Step p3;
            p3.timeline = aid;
            p3.action = A::Speed;
            p3.speed = 0.75;
            sq.steps = {p0, p1, p2, p3};
            e.sequencer().setCurrent(e.sequencer().add(sq));
            CHECK(near(e.sequencer().stepDuration(p0), 4) && e.sequencer().stepDuration(p1) == 0);
            CHECK(e.sequencer().go() && e.animation(ai).state == pxtime::State::Playing);
            e.advanceFades(3.9);
            e.sequencer().advance(3.9);
            CHECK(e.sequencer().position() == 0);
            e.advanceFades(0.2); // (the timeline and the sequence run together)
            e.sequencer().advance(0.2); // its 4 s over: the seek
            CHECK(e.sequencer().position() == 1 && near(e.animation(ai).clock, 1.0) &&
                  e.animation(ai).state == pxtime::State::Paused); // over, then sought: stays where it was sought
            CHECK(e.sequencer().go() && e.animation(ai).state == pxtime::State::Stopped);
            e.controlAnimation(aid, A::LoopMode, 0, L::Loop, 0);
            CHECK(e.sequencer().stepDuration(p0) == 0); // endless: nothing to wait for
            using S = pxtime::State;
            // Loop → Once while it plays past its first pass: it ends the pass it is in, no jump to the end
            e.controlAnimation(aid, A::Play);
            e.advanceFades(9.0); // the third pass, 1 s in
            CHECK(near(e.animation(ai).position(), 1.0));
            e.controlAnimation(aid, A::LoopMode, 0, L::Once);
            CHECK(e.animation(ai).state == S::Playing && near(e.animation(ai).position(), 1.0));
            e.advanceFades(2.0);
            CHECK(e.animation(ai).state == S::Playing && near(e.animation(ai).position(), 3.0));
            e.advanceFades(1.5);
            CHECK(e.animation(ai).state == S::Stopped);
            // Ping-pong on its way back, then Once: back to the start, then over
            e.controlAnimation(aid, A::LoopMode, 0, L::PingPong, 0);
            e.controlAnimation(aid, A::Play);
            e.advanceFades(5.0);
            CHECK(near(e.animation(ai).position(), 3.0));
            e.controlAnimation(aid, A::LoopMode, 0, L::Once);
            e.advanceFades(1.0);
            CHECK(e.animation(ai).state == S::Playing && near(e.animation(ai).position(), 2.0));
            e.advanceFades(2.5);
            CHECK(e.animation(ai).state == S::Stopped);
            // The same from the timeline window (an edit of the whole timeline)
            e.controlAnimation(aid, A::LoopMode, 0, L::Loop, 0);
            e.controlAnimation(aid, A::Play);
            e.advanceFades(6.0);
            {
                Engine::Animation x = e.animation(ai);
                x.loop = L::Once;
                e.setAnimation(ai, x);
            }
            CHECK(e.animation(ai).state == S::Playing && near(e.animation(ai).position(), 2.0));
            e.controlAnimation(aid, A::Stop);
            // Speed: twice as fast; a step waits for the real time left
            {
                Engine::Animation x = e.animation(ai);
                x.speed = 2;
                e.setAnimation(ai, x);
            }
            e.controlAnimation(aid, A::Play);
            e.advanceFades(1.0);
            CHECK(near(e.animation(ai).clock, 2.0) && near(e.sequencer().stepDuration(p0), 1.0));
            e.controlAnimation(aid, A::Stop);
            // Speed from a step (or OSC): it plays on from where it is
            e.controlAnimation(aid, A::Play);
            e.advanceFades(1.0);
            e.controlAnimation(aid, A::Speed, 0.5);
            e.advanceFades(1.0);
            CHECK(near(e.animation(ai).speed, 0.5) && near(e.animation(ai).clock, 2.5));
            e.controlAnimation(aid, A::Speed, 0); // frozen where it is, still playing
            e.advanceFades(1.0);
            CHECK(near(e.animation(ai).clock, 2.5) && e.animation(ai).state == pxtime::State::Playing &&
                  !std::isfinite(e.sequencer().stepDuration(p0)));
            e.controlAnimation(aid, A::Stop);
            // An auto-follow Play on a frozen timeline waits; its speed raised meanwhile (OSC), it goes on, and the
            // next step comes once the timeline is really over
            {
                const int keepSeq = e.sequencer().current();
                Engine::Animation x = e.animation(ai);
                x.loop = L::Once;
                x.speed = 0;
                e.setAnimation(ai, x);
                Sequencer::Sequence fq;
                fq.name = "Frozen";
                Sequencer::Step f0, f1;
                f0.timeline = aid;
                f0.next = Sequencer::Continue::AutoFollow;
                f1.timeline = aid;
                f1.action = A::Pause;
                fq.steps = {f0, f1};
                const int fi = e.sequencer().add(fq);
                e.sequencer().setCurrent(fi);
                CHECK(!std::isfinite(e.sequencer().stepDuration(f0)));
                CHECK(e.sequencer().go() && e.animation(ai).state == pxtime::State::Playing);
                for (int k = 0; k < 3; ++k) {
                    e.advanceFades(10.0);
                    e.sequencer().advance(10.0);
                }
                CHECK(e.sequencer().position() == 0 && near(e.animation(ai).clock, 0)); // still waiting
                e.controlAnimation(aid, A::Speed, 2);
                e.sequencer().advance(0.01); // it sees the speed
                e.advanceFades(1.0);
                e.sequencer().advance(1.0);
                CHECK(e.sequencer().position() == 0 && near(e.animation(ai).clock, 2.0));
                e.controlAnimation(aid, A::Speed, 0); // frozen again: it waits again
                e.advanceFades(5.0);
                e.sequencer().advance(5.0);
                CHECK(e.sequencer().position() == 0 && near(e.animation(ai).clock, 2.0));
                e.controlAnimation(aid, A::Speed, 2);
                e.sequencer().advance(0.01);
                e.advanceFades(1.5);
                e.sequencer().advance(1.5); // its 4 s played: over, and the next step comes
                CHECK(e.sequencer().position() == 1);
                e.sequencer().stop();
                e.sequencer().setCurrent(keepSeq);
                e.sequencer().remove(fi);
                e.controlAnimation(aid, A::Stop);
                x.speed = 2;
                e.setAnimation(ai, x);
            }
            // Undo: the arrows of a number merge into one step
            {
                QUndoStack st;
                const Engine::Animation b = e.animation(ai);
                Engine::Animation a1 = b, a2 = b;
                a1.speed = 1.5;
                a2.speed = 1;
                st.push(new cmd::SetAnimation(&e, aid, b, a1, "Speed", "speed"));
                st.push(new cmd::SetAnimation(&e, aid, a1, a2, "Speed", "speed"));
                CHECK(st.count() == 1 && near(e.animation(ai).speed, 1));
                st.undo();
                CHECK(near(e.animation(ai).speed, 2));
                st.redo();
                auto *add = new cmd::AddAnimation(&e, Engine::Animation(), e.animationCount(), "New");
                st.push(add);
                const quint64 nid = add->animationId();
                CHECK(nid != 0 && e.indexOfAnimation(nid) >= 0);
                st.push(new cmd::RemoveAnimation(&e, e.indexOfAnimation(nid)));
                CHECK(e.indexOfAnimation(nid) < 0);
                st.undo();
                CHECK(e.indexOfAnimation(nid) >= 0);
                st.undo();
                CHECK(e.indexOfAnimation(nid) < 0);
            }
            e.controlAnimation(aid, A::LoopMode, 0, L::Loop, 0);
            // A first key "current value": the number starts from where it is, no jump
            quint64 cid = 0;
            {
                e.layer(e.indexOfId(tid))->opacity = 0.6f;
                Engine::Animation cv;
                cv.name = "From here";
                cv.duration = 2;
                cv.loop = L::Once;
                pxanim::Track t;
                t.holder = tid;
                t.path = "opacity";
                t.keys = {{0, 0, 0}, {2, 1, 0}};
                t.keys[0].isCurrentValue = true;
                cv.tracks = {t};
                cid = e.animation(e.addAnimation(cv)).id;
                e.controlAnimation(cid, A::Play);
                CHECK(near(val("opacity"), 0.6));
                e.advanceFades(1.0);
                CHECK(near(val("opacity"), 0.8));
                e.advanceFades(1.5);
                CHECK(near(val("opacity"), 1.0));
                e.layer(e.indexOfId(tid))->opacity = 0.2f;
                e.controlAnimation(cid, A::Play); // from 0.2 now
                e.advanceFades(1.0);
                CHECK(near(val("opacity"), 0.6));
                e.controlAnimation(cid, A::Stop);
            }
            // Saved with the project
            CHECK(e.saveProject(tmp + "/timelines.nyxmap", {}, &err));
            CHECK(e.loadProject(tmp + "/timelines.nyxmap", nullptr, &err));
            {
                const int k = e.indexOfAnimation(aid);
                CHECK(k >= 0);
                const Engine::Animation x = e.animation(k);
                CHECK(x.name == "Pulse" && near(x.duration, 4) && x.loop == L::Loop && x.tracks.size() == 2 &&
                      x.tracks[0].keys.size() == 4 && x.tracks[0].keys[2].curve == pxs::core::timeline::kHold &&
                      x.tracks[0].keys[1].curve == 0 && x.tracks[1].oscillating &&
                      x.tracks[1].oscillator.wave == pxtime::Wave::Saw && near(x.tracks[1].oscillator.amplitude, 180) &&
                      x.tracks[0].holder == tid && x.state == pxtime::State::Stopped);
                const int ck = e.indexOfAnimation(cid);
                CHECK(ck >= 0 && e.animation(ck).tracks[0].keys[0].isCurrentValue && !e.animation(ck).tracks[0].keys[1].isCurrentValue &&
                      e.animation(ck).tracks[0].keys[0].curve == 0);
                if (ck >= 0) e.removeAnimation(ck);
                const Sequencer::Sequence w = e.sequencer().sequence(e.sequencer().current());
                CHECK(w.steps.size() == 4 && w.steps[3].action == A::Speed && near(w.steps[3].speed, 0.75) &&
                      w.steps[0].timeline == aid && w.steps[0].snapshot == 0 &&
                      w.steps[0].action == A::Play && w.steps[1].action == A::Seek && near(w.steps[1].seekTime, 1.0) &&
                      w.steps[2].action == A::Stop);
            }
            e.sequencer().remove(e.sequencer().current());
            e.removeAnimation(e.indexOfAnimation(aid));
            e.removeLayer(e.indexOfId(tid));
            e.setFadesManual(false);
        }
        // Waves that are random, and keys joined by Bézier curves
        {
            auto near = [](double a, double b) { return std::abs(a - b) < 1e-3; };
            pxanim::Track r;
            r.oscillating = true;
            r.oscillator.wave = pxtime::Wave::Random;
            r.oscillator.period = 1;
            r.oscillator.center = 0;
            r.oscillator.amplitude = 1;
            r.oscillator.seed = 7;
            const double r0 = r.valueAt(0, 0.1), r1 = r.valueAt(0, 1.1);
            CHECK(near(r.valueAt(0, 0.9), r0) && std::abs(r0) <= 1 && std::abs(r1) <= 1 && !near(r0, r1)); // held, then another
            CHECK(near(r.valueAt(0, 1.1), r1)); // the same at the same time: drawn and sought alike
            pxanim::Track r2 = r;
            r2.oscillator.seed = 8;
            CHECK(!near(r2.valueAt(0, 0.1), r0));
            r.oscillator.wave = pxtime::Wave::SmoothRandom; // from one value to the next, without a jump
            CHECK(near(r.valueAt(0, 0.0), r0) && near(r.valueAt(0, 0.9999), r1) && near(r.valueAt(0, 1.0), r1));
            pxanim::Track b;
            b.keys = {{0, 0, pxs::core::timeline::kBezier}, {2, 1, 0}};
            // Automatic handles: flat, a third of the way — an S, symmetric
            CHECK(near(b.valueAt(1, 0), 0.5) && b.valueAt(0.5, 0) < 0.2 && b.valueAt(1.5, 0) > 0.8);
            b.keys[0].outDt = 0.5;
            b.keys[0].outDv = 2; // a handle pulled up: it rises fast, beyond the linear way
            CHECK(b.valueAt(0.5, 0) > 0.4);
            double t1, v1, t2, v2;
            b.keys[0].outDt = 5; // never beyond the next key: the curve stays a function of time
            pxs::core::timeline::bezierHandles(b.keys, 0, b.captured, &t1, &v1, &t2, &v2);
            CHECK(near(t1, 2) && near(t2, 2 - 2.0 / 3) && near(v2, 1));
        }
        // The animations of a layer's numbers: each one on its own clock, on as soon as it is made, saved with the layer
        {
            using A = pxtime::Action;
            e.setFadesManual(true);
            auto near = [](double a, double b) { return std::abs(a - b) < 1e-3; };
            const quint64 wid = e.layerId(e.addLayer("Wave", V));
            auto L = [&] { return e.layer(e.indexOfId(wid)); };
            L()->opacity = 1.0f;
            // Declared once: what can be animated is an attribute of each number
            {
                Engine::Lock lk(&e.mutex());
                QStringList paths;
                for (const Parameter *p : L()->parameters()) paths << qs(p->path());
                CHECK(paths.contains("opacity") && paths.contains("rotation") && !paths.contains("soft_edge/left/width") && paths.contains("roi/left") &&
                      !paths.contains("volume") && !paths.contains("width")); // no sound, not a viewport
                Parameter *op = L()->parameter("opacity");
                CHECK(op && op->setNumber(2) && op->number() == 1.0); // kept within its limits
                CHECK(!L()->parameter("width") && L()->parameter("blend_mode")->setValue("add") && L()->blend == BlendMode::Add &&
                      !L()->parameter("blend_mode")->setValue("nothing")); // a choice: one of its keys only
                CHECK(L()->parameter("blend_mode")->reset() && L()->blend == BlendMode::Normal &&
                      L()->parameter("rotation")->info().ramp == ParamInfo::Ramp::Angle &&
                      !L()->parameter("color/enable")->info().animatable);
            }
            // A sine around the value, from Animate ▸ Sine
            Engine::Animation s = e.makeLayerAnim(wid, "opacity", int(pxtime::Wave::Sine));
            CHECK(s.tracks.size() == 1 && s.tracks[0].oscillating && s.tracks[0].holder == wid &&
                  s.tracks[0].oscillator.center - s.tracks[0].oscillator.amplitude >= -1e-9 && s.tracks[0].oscillator.center + s.tracks[0].oscillator.amplitude <= 1 + 1e-9 &&
                  s.tracks[0].oscillator.amplitude > 0.1); // at a bound: the whole range
            s.tracks[0].oscillator.center = 0.5;
            s.tracks[0].oscillator.amplitude = 0.5;
            s.tracks[0].oscillator.period = 2;
            e.setLayerAnims(wid, {s});
            Engine::Animation now;
            CHECK(e.layerAnim(wid, "opacity", &now) && now.state == pxtime::State::Playing);
            e.advanceFades(0.5);
            CHECK(near(L()->opacity, 1.0));
            e.advanceFades(1.0);
            CHECK(near(L()->opacity, 0.0));
            // An edit goes on from where it is (no restart)
            s.tracks[0].oscillator.amplitude = 0.25;
            e.setLayerAnims(wid, {s});
            CHECK(e.layerAnim(wid, "opacity", &now) && near(now.clock, 1.5) && now.state == pxtime::State::Playing);
            // Off: the number stays where it is; on again: from the start
            s.tracks[0].enabled = false;
            e.setLayerAnims(wid, {s});
            L()->opacity = 0.3f;
            e.advanceFades(0.5);
            CHECK(near(L()->opacity, 0.3));
            s.tracks[0].enabled = true;
            e.setLayerAnims(wid, {s});
            CHECK(e.layerAnim(wid, "opacity", &now) && near(now.clock, 0) && near(L()->opacity, 0.5));
            // One animation per number; keys from where the number is, out and back
            Engine::Animation k = e.makeLayerAnim(wid, "rotation", -1);
            CHECK(!k.tracks[0].oscillating && k.tracks[0].keys.size() == 3 && near(k.tracks[0].keys[0].v, 0));
            e.setLayerAnims(wid, {s, k, s});
            CHECK(e.layerAnims(wid).size() == 2);
            // Its transport, and the view of its card (not an edit: kept by the next edit)
            e.controlLayerAnim(wid, "opacity", A::Pause);
            CHECK(e.layerAnim(wid, "opacity", &now) && now.state == pxtime::State::Paused);
            e.setLayerAnimView(wid, "opacity", true, true);
            e.setLayerAnims(wid, {s, k});
            CHECK(e.layerAnim(wid, "opacity", &now) && e.layerAnimView(wid, "opacity").pinned && e.layerAnimView(wid, "opacity").folded);
            e.controlLayerAnim(wid, "opacity", A::Play);
            // A locked layer: its animations play on (they are its content)
            L()->locked = true;
            e.advanceFades(0.5);
            CHECK(near(L()->opacity, 0.75));
            L()->locked = false;
            // Undo: one step per edit, the arrows of a number merge; the other numbers' animations are left alone
            {
                QUndoStack st;
                Engine::Animation b0;
                e.layerAnim(wid, "opacity", &b0);
                Engine::Animation b1 = b0, b2 = b0;
                b1.speed = 2;
                b2.speed = 3;
                st.push(new cmd::SetLayerAnim(&e, wid, "opacity", b0, b1, "Speed", "speed"));
                st.push(new cmd::SetLayerAnim(&e, wid, "opacity", b1, b2, "Speed", "speed"));
                CHECK(st.count() == 1 && e.layerAnim(wid, "opacity", &now) && near(now.speed, 3));
                e.setLayerAnimOn(wid, "rotation", false); // meanwhile, by OSC
                st.undo();
                CHECK(e.layerAnim(wid, "opacity", &now) && near(now.speed, 1) && e.layerAnim(wid, "rotation", &now) &&
                      !now.tracks[0].enabled);
                e.setLayerAnimOn(wid, "rotation", true);
                // Removed, then back at its place
                Engine::Animation r;
                e.layerAnim(wid, "opacity", &r);
                st.push(new cmd::SetLayerAnim(&e, wid, "opacity", r, std::nullopt, "Remove"));
                CHECK(!e.layerAnim(wid, "opacity", nullptr) && e.layerAnims(wid).size() == 1);
                st.undo();
                CHECK(e.layerAnimIndex(wid, "opacity") == 0 && e.layerAnims(wid).size() == 2);
            }
            // OSC: /layer/<name>/anim/<the number>/enable, speed, rewind
            {
                OscServer server(&e);
                CHECK(server.handleMessage(oscMessage("/layer/Wave/opacity/anim/speed", "f", {0.5})) && e.layerAnim(wid, "opacity", &now) &&
                      near(now.speed, 0.5));
                CHECK(server.handleMessage(oscMessage("/layer/Wave/spatial/rotation/anim/enable", "F", {false})) &&
                      e.layerAnim(wid, "rotation", &now) && !now.tracks[0].enabled);
                CHECK(server.handleMessage(oscMessage("/layer/Wave/opacity/anim/rewind", "N", {})) && e.layerAnim(wid, "opacity", &now) &&
                      near(now.clock, 0));
                CHECK(!server.handleMessage(oscMessage("/layer/Wave/roi/left/anim/enable", "T", {true})));
                // The animation's settings, under its parameter
                CHECK(server.handleMessage(oscMessage("/layer/Wave/spatial/rotation/anim/duration", "f", {6})) &&
                      server.handleMessage(oscMessage("/layer/Wave/spatial/rotation/anim/loop_mode", "s", {QStringLiteral("ping-pong")})) &&
                      e.layerAnim(wid, "rotation", &now) && near(now.duration, 6) && now.loop == pxtime::Loop::PingPong);
                CHECK(server.handleMessage(oscMessage("/layer/Wave/spatial/rotation/anim/wave", "s", {QStringLiteral("saw")})) &&
                      server.handleMessage(oscMessage("/layer/Wave/spatial/rotation/anim/period", "f", {3})) && e.layerAnim(wid, "rotation", &now) &&
                      now.tracks[0].oscillating && now.tracks[0].oscillator.wave == pxtime::Wave::Saw && near(now.tracks[0].oscillator.period, 3));
                CHECK(server.handleMessage(oscMessage("/layer/Wave/spatial/rotation/anim/wave", "s", {QStringLiteral("keys")})) &&
                      server.handleMessage(oscMessage("/layer/Wave/spatial/rotation/anim/pause", "N", {})) && e.layerAnim(wid, "rotation", &now) &&
                      !now.tracks[0].oscillating && now.tracks[0].keys.size() == 3);
                CHECK(!server.handleMessage(oscMessage("/layer/Wave/spatial/rotation/anim/loop_mode", "s", {QStringLiteral("sideways")})));
                {
                    Engine::Animation r;
                    e.layerAnim(wid, "rotation", &r);
                    r.duration = 4;
                    r.loop = pxtime::Loop::Loop;
                    e.setLayerAnim(wid, "rotation", &r);
                }
                // Every number at its own address (the one of the timelines and the animations), and the ones that go
                // together at their common address too; their limits are the declared ones
                CHECK(server.handleMessage(oscMessage("/layer/Wave/spatial/position/x", "f", {16})) &&
                      server.handleMessage(oscMessage("/layer/Wave/spatial/position", "ff", {20, 10})));
                {
                    double x = 0, y = 0;
                    e.animParamValue(wid, "position/x", &x);
                    e.animParamValue(wid, "position/y", &y);
                    CHECK(near(x, 20) && near(y, 10));
                }
                CHECK(server.handleMessage(oscMessage("/layer/Wave/color/add", "fff", {0.1, 0.2, 0.3})) &&
                      server.handleMessage(oscMessage("/layer/Wave/color/add/g", "f", {0.5})) && near(L()->color.add[0], 0.1) &&
                      near(L()->color.add[1], 0.5));
                CHECK(server.handleMessage(oscMessage("/layer/Wave/blend_mode", "s", {QStringLiteral("difference")})) &&
                      L()->blend == BlendMode::Difference);
                int status = 0;
                const QJsonObject op = QJsonDocument::fromJson(server.httpGet("/layer/Wave/opacity", &status)).object();
                CHECK(status == 200 && op.value("RANGE").toArray().at(0).toObject().value("MAX").toDouble() == 1 &&
                      op.value("TYPE").toString() == "f");
                L()->blend = BlendMode::Normal;
                L()->color.add[0] = L()->color.add[1] = L()->color.add[2] = 0;
            }
            // Saved with the layer: duplicated with it (on the copy), and back when the project is opened
            const QJsonObject lj = e.layerJson(e.indexOfId(wid));
            CHECK(lj.value("anims").toArray().size() == 2 &&
                  lj.value("anims").toArray().at(0).toObject().value("param").toString() == "opacity" &&
                  lj.value("anims").toArray().at(0).toObject().value("pinned").toBool());
            const int copy = e.duplicateLayer(e.indexOfId(wid));
            CHECK(copy >= 0 && e.layerAnims(e.layerId(copy)).size() == 2 &&
                  e.layerAnims(e.layerId(copy))[0].tracks[0].holder == e.layerId(copy));
            e.removeLayer(copy);
            // In a snapshot: their settings and their transport. One that plays in both goes on (no restart), with the
            // snapshot's settings; one the snapshot does not have stops and stays; even with another source
            {
                const QJsonArray cap = e.captureLayers();
                QJsonObject st;
                for (const QJsonValue &x : cap)
                    if (x.toObject().value("id").toString().toULongLong() == wid) st = x.toObject();
                CHECK(st.value("anims").toArray().size() == 2);
                // The values they drive are not held (the animations give them); the others are, and every one in
                // the undo of a recall
                const QJsonObject held = st.value("params").toObject();
                CHECK(!held.contains("opacity") && !held.contains("rotation") && held.contains("position/x"));
                for (const QJsonValue &x : e.captureLayers(true))
                    if (x.toObject().value("id").toString().toULongLong() == wid)
                        CHECK(x.toObject().value("params").toObject().contains("opacity"));
                e.advanceFades(0.3);
                const double clock0 = (e.layerAnim(wid, "opacity", &now), now.clock);
                QJsonArray an = st.value("anims").toArray();
                QJsonObject op = an.at(0).toObject();
                CHECK(op.value("param") == "opacity" && op.value("state") == "playing");
                op["speed"] = 2.0; // its settings change, it goes on
                an[0] = op;
                an.removeAt(1); // no rotation: it stops, it stays
                st["anims"] = an;
                e.controlLayerAnim(wid, "rotation", A::Play);
                e.applyLayers(QJsonArray{st}, 0.0);
                CHECK(e.layerAnim(wid, "opacity", &now) && now.state == pxtime::State::Playing && near(now.speed, 2) &&
                      now.clock >= clock0 - 1e-9);
                CHECK(e.layerAnims(wid).size() == 2 && e.layerAnim(wid, "rotation", &now) && now.state == pxtime::State::Stopped);
                // Paused where the snapshot has it, through a cut to another source
                op["state"] = "paused";
                op["clock"] = 0.25;
                an[0] = op;
                st["anims"] = an;
                st["source"] = QJsonObject{{"type", "image"}, {"path", tmp + "/redblue.png"}};
                e.applyLayers(QJsonArray{st}, 0.0); // the layer is made again
                CHECK(e.layer(e.indexOfId(wid))->type == SourceType::Image && e.layerAnims(wid).size() == 2 &&
                      e.layerAnim(wid, "opacity", &now) && now.state == pxtime::State::Paused && near(now.clock, 0.25));
                e.controlLayerAnim(wid, "opacity", A::Play);
                e.setLayerAnimOn(wid, "rotation", false);
            }
            CHECK(e.saveProject(tmp + "/anims.nyxmap", {}, &err));
            CHECK(e.loadProject(tmp + "/anims.nyxmap", nullptr, &err));
            CHECK(e.layerAnims(wid).size() == 2 && e.layerAnim(wid, "opacity", &now) && now.state == pxtime::State::Playing &&
                  near(now.speed, 2) && now.tracks[0].holder == wid && e.layerAnim(wid, "rotation", &now) &&
                  !now.tracks[0].enabled && now.state == pxtime::State::Stopped && now.tracks[0].keys.size() == 3);
            e.removeLayer(e.indexOfId(wid));
            e.setFadesManual(false);
        }
        // A snapshot, then a timeline on one of its numbers: the timeline ends where it ends, the rest fades on
        {
            using A = pxtime::Action;
            e.setFadesManual(true);
            auto near = [](double a, double b) { return std::abs(a - b) < 1e-3; };
            const quint64 lid = e.layerId(e.addLayer("Chained", V));
            auto L = [&] { return e.layer(e.indexOfId(lid)); };
            L()->opacity = 1.0f;
            L()->color.temp = 0;
            QJsonObject state = e.layerJson(e.indexOfId(lid));
            setParam(state, "opacity", 0.0);
            setParam(state, "temp", 1000.0);
            e.applyLayers(QJsonArray{state}, 4.0); // a slow fade: opacity to 0, temperature to 1000
            e.advanceFades(0.5);
            Engine::Animation t;
            t.name = "Up";
            t.duration = 1;
            t.loop = pxtime::Loop::Once;
            pxanim::Track tr;
            tr.holder = lid;
            tr.path = "opacity";
            tr.keys = {{0, 0.2, 0}, {1, 0.6, 0}};
            t.tracks = {tr};
            const quint64 tid = e.animation(e.addAnimation(t)).id;
            e.controlAnimation(tid, A::Play);
            e.advanceFades(0.5);
            CHECK(near(L()->opacity, 0.4));
            e.advanceFades(1.0); // over
            CHECK(near(L()->opacity, 0.6) && e.animation(e.indexOfAnimation(tid)).state == pxtime::State::Stopped);
            e.advanceFades(1.0); // the snapshot's fade goes on, but not on the opacity any more
            CHECK(near(L()->opacity, 0.6) && L()->color.temp > 600 && L()->color.temp < 999);
            e.advanceFades(2.0);
            CHECK(near(L()->opacity, 0.6) && near(L()->color.temp, 1000));
            // A snapshot recalled afterwards drives it again
            setParam(state, "opacity", 1.0);
            e.applyLayers(QJsonArray{state}, 1.0);
            e.advanceFades(1.0);
            CHECK(near(L()->opacity, 1.0));
            e.removeAnimation(e.indexOfAnimation(tid));
            e.removeLayer(e.indexOfId(lid));
            e.setFadesManual(false);
        }
        // A recall shows what was stored: a layer the snapshot does not know fades out and is hidden
        {
            const int xi = e.addLayer("Extra", V);
            const quint64 xid = e.layerId(xi);
            e.layer(xi)->opacity = 0.7f;
            Engine::Snapshot m = e.snapshot(0);
            const double keptFade = m.fade;
            m.fade = 0.5;
            e.setSnapshot(0, m);
            e.setFadesManual(true);
            e.recallSnapshot(0);
            CHECK(e.layer(e.indexOfId(xid))->enabled);
            e.advanceFades(0.25);
            CHECK(e.layer(e.indexOfId(xid))->opacity < 0.7f && e.layer(e.indexOfId(xid))->opacity > 0.0f);
            e.advanceFades(0.3);
            CHECK(!e.layer(e.indexOfId(xid))->enabled && std::abs(e.layer(e.indexOfId(xid))->opacity - 0.7f) < 1e-6);
            // Applying states (undo of a recall) leaves the others alone
            e.layer(e.indexOfId(xid))->enabled = true;
            e.applyLayers(e.snapshot(0).layers, 0);
            CHECK(e.layer(e.indexOfId(xid))->enabled);
            e.setFadesManual(false);
            e.removeLayer(e.indexOfId(xid));
            m.fade = keptFade;
            e.setSnapshot(0, m);
        }

        // The inspector edits what a snapshot holds (its layers' JSON): the recall then applies the new values,
        // and the composition does not move until it is recalled.
        {
            Engine::Snapshot edited = e.snapshot(0);
            QJsonObject l0 = edited.layers[0].toObject();
            setParam(l0, "opacity", 0.25);
            setParam(l0, "blend_mode", "screen");
            QJsonObject l1 = edited.layers[1].toObject();
            for (int c = 0; c < 4; ++c) setParam(l1, QStringLiteral("param/color/") + QChar("rgba"[c]), 0.25 * (c + 1)); // SolidColor
            l1["enable"] = true;
            edited.layers[0] = l0;
            edited.layers[1] = l1;
            e.layer(V + 0)->opacity = 0.8f;
            e.setSnapshot(0, edited);
            CHECK(std::abs(e.layer(V + 0)->opacity - 0.8f) < 1e-6); // editing a snapshot does not touch the layers
            CHECK(std::abs(paramOf(e.snapshot(0).layers[0].toObject(), "opacity").toDouble() - 0.25) < 1e-9);
            e.recallSnapshot(0);
            CHECK(std::abs(e.layer(V + 0)->opacity - 0.25f) < 1e-6 && e.layer(V + 0)->blend == BlendMode::Screen);
            CHECK(e.layer(V + 1)->enabled);
            const IsfInstance *gen = e.layer(V + 1)->generator.get();
            double r = -1;
            for (const IsfInput &in : gen->inputs())
                if (in.name == "color") r = in.cValue[0];
            CHECK(std::abs(r - 0.25) < 1e-6);
            // Still edited after a save / load round trip
            CHECK(e.saveProject(tmp + "/snapshots.nyxmap", {}, &err));
            CHECK(e.loadProject(tmp + "/snapshots.nyxmap", nullptr, &err));
            CHECK(std::abs(paramOf(e.snapshot(0).layers[0].toObject(), "opacity").toDouble() - 0.25) < 1e-9);
        }
        e.newProject();
        CHECK(e.snapshotCount() == 0);
    }
    // Snapshots arranged in groups (nested): their order is the tree's; saved and loaded
    {
        e.newProject();
        e.setFadesManual(true);
        Engine::Snapshot m;
        m.fade = 0;
        quint64 ids[3];
        for (int k = 0; k < 3; ++k) {
            m.name = QStringLiteral("S%1").arg(k);
            ids[k] = e.snapshot(e.addSnapshot(m)).id;
        }
        CHECK(e.libraryTree().size() == 3 && e.libraryTree()[2].snapshot == ids[2]);
        using N = Engine::SnapshotNode;
        auto leaf = [](quint64 id) {
            N n;
            n.snapshot = id;
            return n;
        };
        auto near = [](double a, double b) { return std::abs(a - b) < 1e-3; };
        N inner; // a group in a group
        inner.name = "Inner";
        inner.children = {leaf(ids[0])};
        N outer;
        outer.name = "Outer";
        outer.children = {leaf(ids[2]), inner};
        e.setLibraryTree({outer, leaf(ids[1]), leaf(999)}); // 999: unknown, dropped
        const auto t = e.libraryTree();
        CHECK(t.size() == 2 && t[0].group && t[0].children.size() == 2 && t[0].children[1].group &&
              t[0].children[1].group != t[0].group);
        CHECK(e.snapshot(0).id == ids[2] && e.snapshot(1).id == ids[0] && e.snapshot(2).id == ids[1]); // depth first
        // A snapshot stored after one in a group goes in that group, right after it
        m.name = "S3";
        const int at = e.addSnapshot(m, 2); // after S0 (index 1, in Inner)
        CHECK(at == 2 && e.libraryTree()[0].children[1].children.size() == 2);
        e.removeSnapshot(e.indexOfSnapshot(ids[0]));
        CHECK(e.libraryTree()[0].children[1].children.size() == 1 && e.snapshotCount() == 3);
        CHECK(e.saveProject(tmp + "/tree.nyxmap", {}, &err));
        const auto saved = e.libraryTree();
        e.newProject();
        CHECK(e.libraryTree().empty());
        CHECK(e.loadProject(tmp + "/tree.nyxmap", nullptr, &err));
        CHECK(e.libraryTree() == saved);

        // Presets: a few values, recalled with their fade (each its own time), the others left alone
        const int l = e.addLayer("P");
        e.setLayerImage(l, tmp + "/redblue.png", &err);
        const quint64 lid = e.layerId(l);
        Engine::Preset p;
        p.name = "Half";
        p.fade = 1.0;
        e.layer(l)->opacity = 0.5f;
        e.layer(l)->mapping.rotation = 90;
        p.values.push_back(e.presetValue(lid, "opacity"));
        Engine::PresetValue rot = e.presetValue(lid, "rotation");
        rot.time = 0; // a cut
        p.values.push_back(rot);
        p.values.push_back(e.presetValue(lid, "blend_mode"));
        CHECK(p.values[0].value.toDouble() == 0.5 && p.indexOf(lid, "rotation") == 1 && p.indexOf(lid, "size/x") < 0);
        const int pi = e.addPreset(p);
        CHECK(pi == 0 && e.presetCount() == 1 && e.preset(0).id);
        e.layer(l)->opacity = 1.0f;
        e.layer(l)->mapping.rotation = 0;
        e.layer(l)->mapping.position = QPointF(0.2, 0.2);
        e.recallPreset(0);
        CHECK(near(e.layer(l)->mapping.rotation, 90) && near(e.layer(l)->opacity, 1.0));
        e.advanceFades(0.5);
        CHECK(e.layer(l)->opacity < 0.95f && e.layer(l)->opacity > 0.55f);
        e.advanceFades(0.6);
        CHECK(near(e.layer(l)->opacity, 0.5) && near(e.layer(l)->mapping.position.x(), 0.2)); // not in it: left alone
        // The composition's values too
        Engine::Preset c;
        c.fade = 0;
        Engine::PresetValue level = e.presetValue(0, "opacity");
        level.value = 0.3;
        c.values.push_back(level);
        e.addPreset(c);
        e.recallPreset(1);
        e.renderFrame(); // the level is set at the frame
        CHECK(near(e.compositionOpacity(), 0.3));
        e.fadeCompositionOpacity(1.0, 0);
        // Saved and loaded
        CHECK(e.saveProject(tmp + "/presets.nyxmap", {}, &err));
        e.newProject();
        CHECK(e.presetCount() == 0);
        CHECK(e.loadProject(tmp + "/presets.nyxmap", nullptr, &err));
        CHECK(e.presetCount() == 2 && e.preset(0).name == "Half" && e.preset(0).values.size() == 3 &&
              e.preset(0).values[1].time == 0 && e.preset(0).values[0].layer == lid);
        e.setFadesManual(false);
        e.newProject();
    }
    // The transport in snapshots and presets: played or paused, "rewind on recall", the in / out points; a sound
    // crosses its levels when a snapshot changes its file, whatever the layer's transition
    {
        e.newProject();
        e.setFadesManual(true);
        auto params = [&](quint64 id) {
            QSet<QString> out;
            for (const ParamInfo &i : e.parameters(id)) out.insert(qs(i.path));
            return out;
        };
        const int vi = e.addLayer(QStringLiteral("Clip"));
        CHECK(e.setLayerVideo(vi, root + "/media/h264.mp4", &err));
        const quint64 vid = e.layerId(vi);
        {
            const QSet<QString> p = params(vid);
            CHECK(p.contains("play") && p.contains("rewind") && p.contains("in") && p.contains("out"));
        }
        auto playing = [&] {
            Engine::Lock lk(&e.mutex());
            return e.layer(e.indexOfId(vid))->playing;
        };
        auto position = [&] {
            Engine::Lock lk(&e.mutex());
            return e.layer(e.indexOfId(vid))->position();
        };
        auto snapshotOf = [&](const QString &name, std::function<void(QJsonObject &)> edit = {}) {
            Engine::Snapshot m;
            m.name = name;
            m.fade = 0;
            for (const QJsonValue &v : e.captureLayers()) {
                QJsonObject o = v.toObject();
                const bool me = o.value("id").toString().toULongLong() == vid;
                o["included"] = me;
                if (me) {
                    // A video snapshot holds Rewind by default: these ones are about play and pause alone
                    QJsonObject p = o.value("params").toObject();
                    p["rewind"] = false;
                    o["params"] = p;
                    if (edit) edit(o);
                }
                m.layers.append(o);
            }
            return e.addSnapshot(m);
        };
        e.setLayerPlaying(vi, true);
        const int sPlay = snapshotOf(QStringLiteral("Playing"));
        e.setLayerPlaying(vi, false);
        const int sPause = snapshotOf(QStringLiteral("Paused"));
        for (const QJsonValue &v : e.snapshot(sPause).layers) // the paused state is held
            if (v.toObject().value("id").toString().toULongLong() == vid)
                CHECK(v.toObject().value("params").toObject().value("play") == QJsonValue(false));
        e.recallSnapshot(sPlay);
        CHECK(playing());
        e.recallSnapshot(sPause);
        CHECK(!playing());
        // Restart on recall: from the in point, playing, wherever it was and paused or not
        const int sRestart = snapshotOf(QStringLiteral("Restart"), [](QJsonObject &o) {
            QJsonObject p = o.value("params").toObject();
            p["rewind"] = true;
            p["play"] = true; // rewound and played
            o["params"] = p;
        });
        e.seekLayer(e.indexOfId(vid), 2.5);
        e.setLayerPlaying(e.indexOfId(vid), false);
        CHECK(position() > 2.0);
        e.recallSnapshot(sRestart);
        std::printf("       rewind on recall: position %.3f s, playing %d\n", position(), int(playing()));
        CHECK(playing() && position() < 0.1);
        CHECK(e.parameterValue(vid, "rewind").toBool() == false); // an action, not a state
        {
            // What a snapshot holds of Rewind: on for a new snapshot, never for the undo of a recall
            const auto restartIn = [&](const QJsonArray &layers) {
                for (const QJsonValue &v : layers)
                    if (v.toObject().value("id").toString() == QString::number(vid))
                        return v.toObject().value("params").toObject().value("rewind").toBool();
                return false;
            };
            CHECK(restartIn(e.captureLayers()));
            CHECK(!restartIn(e.captureLayers(true)));
            CHECK(Engine::isRecallAction(QStringLiteral("rewind")) && Engine::isRecallAction(QStringLiteral("clock/rewind")) &&
                  !Engine::isRecallAction(QStringLiteral("play")));
        }
        // In / out points and the play state in a preset (recalled at once)
        Engine::Preset pr;
        pr.name = QStringLiteral("Range");
        pr.fade = 1.0;
        pr.values.push_back({vid, QStringLiteral("in"), QJsonValue(1.0), -1.0, QString()});
        pr.values.push_back({vid, QStringLiteral("out"), QJsonValue(2.0), -1.0, QString()});
        pr.values.push_back({vid, QStringLiteral("play"), QJsonValue(false), -1.0, QString()});
        const int pi = e.addPreset(pr);
        e.recallPreset(pi);
        {
            Engine::Lock lk(&e.mutex());
            const Layer *l = e.layer(e.indexOfId(vid));
            CHECK(std::abs(l->inPoint - 1.0) < 1e-6 && std::abs(l->outPoint - 2.0) < 1e-6 && !l->playing);
            CHECK(l->position() >= 1.0 - 1e-6 && l->position() <= 2.0 + 1e-6);
        }
        // a rewind in a preset: from the new in point
        pr.values.push_back({vid, QStringLiteral("rewind"), QJsonValue(true), -1.0, QString()});
        e.setPreset(pi, pr);
        e.seekLayer(e.indexOfId(vid), 1.8);
        e.recallPreset(pi);
        CHECK(!playing() && std::abs(position() - 1.0) < 0.05);
        // Saved and opened: the play state comes back
        e.setLayerPlaying(e.indexOfId(vid), false);
        CHECK(e.saveProject(tmp + "/transport.nyxmap", {}, &err) && e.loadProject(tmp + "/transport.nyxmap", nullptr, &err));
        CHECK(!playing());

        // A sound whose file a snapshot changes: the levels cross, the layer's ISF transition is not used
        e.newProject();
        e.setDefaultTransition(root + "/../isf/transitions/Dissolve.fs");
        const QString tone2 = tmp + "/tone_b.wav";
        QFile::remove(tone2);
        CHECK(QFile::copy(root + "/media/tone.wav", tone2));
        const int ai = e.addLayer(QStringLiteral("Sound"));
        CHECK(e.setLayerAudio(ai, root + "/media/tone.wav", &err));
        const quint64 aid = e.layerId(ai);
        const int ii = e.addLayer(QStringLiteral("Picture"));
        CHECK(e.setLayerVideo(ii, root + "/media/h264.mp4", &err));
        const quint64 iid = e.layerId(ii);
        Engine::Snapshot sw;
        sw.name = QStringLiteral("Other files");
        sw.fade = 1.0;
        for (const QJsonValue &v : e.captureLayers()) {
            QJsonObject o = v.toObject();
            QJsonObject src = o.value("source").toObject();
            const quint64 id = o.value("id").toString().toULongLong();
            if (id == aid) src["path"] = tone2;
            if (id == iid) src["path"] = root + "/media/av.mp4";
            src.remove("relative_path");
            o["source"] = src;
            sw.layers.append(o);
        }
        e.recallSnapshot(e.addSnapshot(sw));
        CHECK(e.isTransitioning(aid) && e.isTransitioning(iid));
        std::printf("       sound transition: \"%s\", picture: \"%s\"\n", qPrintable(e.transitionShader(aid)),
                    qPrintable(QFileInfo(e.transitionShader(iid)).fileName()));
        CHECK(e.transitionShader(aid).isEmpty()); // a crossfade of the levels
        CHECK(QFileInfo(e.transitionShader(iid)).fileName() == QStringLiteral("Dissolve.fs")); // the default, for a picture
        e.setDefaultTransition(QString());
        e.setFadesManual(false);
        e.newProject();
    }
    // The mesh's points move to a snapshot's or a preset's over its time, as the corners do
    {
        e.newProject();
        e.setFadesManual(true);
        const int li = e.addLayer(QStringLiteral("Warped"));
        CHECK(e.setLayerIsf(li, isf + "/generators/SolidColor.fs", &err));
        const quint64 lid = e.layerId(li);
        auto pointX = [&] {
            Engine::Lock lk(&e.mutex());
            return e.layer(e.indexOfId(lid))->mapping.offsets[5].x();
        };
        auto setPoint = [&](double x) {
            Engine::Lock lk(&e.mutex());
            Mapping &m = e.layer(e.indexOfId(lid))->mapping;
            m.meshMode = true;
            m.offsets[5] = QPointF(x, 0);
            ++m.revision;
        };
        setPoint(0.0);
        Engine::Snapshot flat;
        flat.name = QStringLiteral("Flat");
        flat.fade = 0;
        flat.layers = e.captureLayers();
        const int flatIndex = e.addSnapshot(flat);
        setPoint(0.2);
        Engine::Snapshot bent = flat;
        bent.name = QStringLiteral("Bent");
        bent.fade = 1.0;
        bent.layers = e.captureLayers();
        const int bentIndex = e.addSnapshot(bent);
        e.recallSnapshot(flatIndex);
        CHECK(std::abs(pointX()) < 1e-9);
        e.recallSnapshot(bentIndex);
        e.advanceFades(0.5);
        std::printf("       snapshot: mesh point halfway at %.3f (0 -> 0.2)\n", pointX());
        CHECK(pointX() > 0.02 && pointX() < 0.18);
        e.advanceFades(1.0);
        CHECK(std::abs(pointX() - 0.2) < 1e-9);
        // A preset holding the mesh (Spatial)
        e.recallSnapshot(flatIndex);
        Engine::Preset bentPreset;
        bentPreset.name = QStringLiteral("Bent preset");
        bentPreset.fade = 1.0;
        setPoint(0.2);
        {
            Engine::Lock lk(&e.mutex());
            bentPreset.geometry[QString::number(lid)] = e.layer(e.indexOfId(lid))->mapping.meshJson();
        }
        setPoint(0.0);
        e.recallPreset(e.addPreset(bentPreset));
        e.advanceFades(0.5);
        std::printf("       preset: mesh point halfway at %.3f (0 -> 0.2)\n", pointX());
        CHECK(pointX() > 0.02 && pointX() < 0.18);
        e.advanceFades(1.0);
        CHECK(std::abs(pointX() - 0.2) < 1e-9);
        // The same mesh held as a Spatial category of the layer
        Engine::Preset spatial;
        spatial.name = QStringLiteral("Spatial category");
        spatial.fade = 1.0;
        spatial.categories[QStringLiteral("%1:%2").arg(lid).arg(int(Engine::PartSpatial))] =
            QJsonObject{{"mesh", bentPreset.geometry.value(QString::number(lid))}};
        setPoint(0.0);
        e.recallPreset(e.addPreset(spatial));
        e.advanceFades(0.5);
        CHECK(pointX() > 0.02 && pointX() < 0.18);
        e.advanceFades(1.0);
        CHECK(std::abs(pointX() - 0.2) < 1e-9);
        e.setFadesManual(false);
        e.newProject();
    }
    } // snapshots

    if (area("masks")) {
    // 4e. Shape masks (Masks.h): their alpha, JSON, SVG, and the picture through them
    {
        // Raster: a rectangle keeps its inside; inverted, it cuts it out; feathering softens the edge where asked
        Mask r = Mask::rectangle(QRectF(0.25, 0.25, 0.5, 0.5));
        r.name = "R";
        // Selected mask points align on each axis; Bézier handles follow their node.
        {
            Mask smooth = Mask::ellipse(QRectF(0.15, 0.20, 0.6, 0.5));
            const Mask beforeAlign = smooth;
            CHECK(masks::alignNodes(smooth, {0, 1}, masks::AlignEdge::Left));
            CHECK(std::abs(smooth.nodes[0].p.x() - smooth.nodes[1].p.x()) < 1e-12);
            CHECK(smooth.nodes[1].in - smooth.nodes[1].p == beforeAlign.nodes[1].in - beforeAlign.nodes[1].p);
            CHECK(smooth.nodes[1].out - smooth.nodes[1].p == beforeAlign.nodes[1].out - beforeAlign.nodes[1].p);
            CHECK(smooth.nodes[2] == beforeAlign.nodes[2] && smooth.nodes[3] == beforeAlign.nodes[3]);
            CHECK(smooth.shape == Mask::Shape::Path);
            CHECK(masks::alignNodes(smooth, {1, 2}, masks::AlignEdge::Bottom));
            CHECK(std::abs(smooth.nodes[1].p.y() - smooth.nodes[2].p.y()) < 1e-12);
            CHECK(!masks::alignNodes(smooth, {0}, masks::AlignEdge::Right));
            CHECK(!masks::alignNodes(smooth, {-1, 1}, masks::AlignEdge::Top));
        }
        auto gray = [](const QImage &img, int x, int y) { return qGray(img.pixel(x, y)); };
        QImage a = masks::raster({r}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(!a.isNull() && gray(a, 50, 50) == 255 && gray(a, 5, 5) == 0);
        CHECK(masks::raster({r}, Mask::Attach::Composition, QSize(100, 100)).isNull()); // none there
        Mask inv = r;
        inv.invert = true;
        a = masks::raster({inv}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 50, 50) == 0 && gray(a, 5, 5) == 255);
        a = masks::raster({r, Mask::rectangle(QRectF(0.4, 0.4, 0.2, 0.2))}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 50, 50) == 255); // added
        std::vector<Mask> hole = {r, Mask::rectangle(QRectF(0.4, 0.4, 0.2, 0.2))};
        hole[1].mode = Mask::Mode::Subtract;
        a = masks::raster(hole, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 50, 50) == 0 && gray(a, 30, 30) == 255 && gray(a, 5, 5) == 0); // a hole in it
        // Combine modes, in the list's order: a first Subtract starts from the whole picture
        Mask cut = Mask::rectangle(QRectF(0.4, 0.4, 0.2, 0.2));
        cut.mode = Mask::Mode::Subtract;
        a = masks::raster({cut}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 50, 50) == 0 && gray(a, 5, 5) == 255);
        Mask left = Mask::rectangle(QRectF(0.2, 0.2, 0.4, 0.6)), right = Mask::rectangle(QRectF(0.4, 0.2, 0.4, 0.6));
        right.mode = Mask::Mode::Intersect;
        a = masks::raster({left, right}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 30, 50) == 0 && gray(a, 50, 50) == 255 && gray(a, 70, 50) == 0); // only where both are
        right.mode = Mask::Mode::Multiply;
        a = masks::raster({left, right}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 30, 50) == 0 && gray(a, 50, 50) == 255);
        right.mode = Mask::Mode::Difference;
        a = masks::raster({left, right}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 30, 50) == 255 && gray(a, 50, 50) == 0 && gray(a, 70, 50) == 255); // one or the other
        right.mode = Mask::Mode::Add;
        right.invert = true; // inside out, then added: all but what is right of the left one's
        a = masks::raster({left, right}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 5, 5) == 255 && gray(a, 70, 50) == 0);
        right.invert = false;
        right.mode = Mask::Mode::Subtract;
        left.enabled = false; // off: the list starts with the cut
        a = masks::raster({left, right}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 30, 50) == 255 && gray(a, 50, 50) == 0);
        left.enabled = true;
        CHECK(masks::modeName(Mask::Mode::Intersect) == "Intersect" && masks::modeSymbol(Mask::Mode::Subtract) == QString(QChar(0x2212)));
        Mask soft = r;
        soft.feather = 0.2; // 20 px over 100
        a = masks::raster({soft}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(std::abs(gray(a, 25, 50) - 128) < 40 && gray(a, 50, 50) == 255 && gray(a, 10, 50) < 30);
        soft.featherMode = Mask::Feather::Inner;
        a = masks::raster({soft}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 25, 50) < 40 && gray(a, 50, 50) > 230);
        soft.featherMode = Mask::Feather::Outer;
        a = masks::raster({soft}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 26, 50) > 215 && gray(a, 8, 50) < 60);
        Mask e2 = Mask::ellipse(QRectF(0, 0, 1, 1));
        a = masks::raster({e2}, Mask::Attach::Surface, QSize(100, 100));
        CHECK(gray(a, 50, 50) == 255 && gray(a, 2, 2) == 0 && gray(a, 50, 3) > 200); // round, touching the edges

        // JSON and names
        soft.name = "Soft";
        soft.mode = Mask::Mode::Difference;
        const std::vector<Mask> back = masks::fromJson(masks::toJson({r, soft, e2}, {1920, 1080}), {1920, 1080});
        CHECK(back.size() == 3 && back[0] == r && back[1] == soft && back[2] == e2);
        CHECK(masks::uniqueName({r}) == "Mask-1");
        Mask named = r;
        named.name = "Mask-1";
        CHECK(masks::uniqueName({named}) == "Mask-2");

        // SVG: there and back, and a file from elsewhere (rect, circle, path with curves and relative moves, polygon)
        QString note;
        const std::vector<Mask> svgBack = masks::fromSvg(masks::toSvg({r, soft, e2}, QSize(640, 360)).toUtf8(), &note);
        CHECK(svgBack.size() == 3 && note.isEmpty());
        if (svgBack.size() == 3) {
            CHECK(svgBack[1].name == "Soft" && std::abs(svgBack[1].feather - 0.2) < 1e-6 && svgBack[1].featherMode == Mask::Feather::Outer &&
                  svgBack[1].mode == Mask::Mode::Difference);
            bool same = svgBack[2].nodes.size() == e2.nodes.size();
            for (size_t i = 0; same && i < e2.nodes.size(); ++i)
                same = (svgBack[2].nodes[i].p - e2.nodes[i].p).manhattanLength() < 1e-3
                       && (svgBack[2].nodes[i].out - e2.nodes[i].out).manhattanLength() < 1e-3;
            CHECK(same);
        }
        const QByteArray other = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 200 100'>"
                                 "<rect x='0' y='0' width='100' height='50'/>"
                                 "<circle cx='150' cy='50' r='25' fill='black'/>"
                                 "<path d='M10 60 l 40 0 C 60 70, 60 90, 50 100 L10,100z'/>"
                                 "<polygon points='120,90 140,60 160,90'/></svg>";
        const std::vector<Mask> got = masks::fromSvg(other, &note);
        CHECK(got.size() == 4);
        if (got.size() == 4) {
            CHECK(got[0].shape == Mask::Shape::Rectangle && (got[0].nodes[2].p - QPointF(0.5, 0.5)).manhattanLength() < 1e-9);
            CHECK(got[1].invert && got[1].shape == Mask::Shape::Ellipse);
            CHECK(got[2].nodes.size() == 4 && (got[2].nodes[1].p - QPointF(0.25, 0.6)).manhattanLength() < 1e-9 &&
                  (got[2].nodes[1].out - QPointF(0.3, 0.7)).manhattanLength() < 1e-9);
            CHECK(got[3].nodes.size() == 3);
        }
        CHECK(masks::fromSvg("<svg/>", &note).empty() && !note.isEmpty());

        // The picture through them: a red layer over the composition, its left half kept, then a hole in the
        // composition's middle; a viewport's own mask
        e.newProject();
        e.fadeCompositionOpacity(1.0, 0);
        e.setBlackout(false, 0);
        e.setCompositionSize(QSize(64, 32));
        QImage red(32, 16, QImage::Format_RGB32);
        red.fill(qRgb(255, 0, 0));
        red.save(tmp + "/sred.png");
        const int li = e.addLayer("Shaped");
        CHECK(e.setLayerImage(li, tmp + "/sred.png", &err));
        e.layer(li)->mapping.resetCorners();
        const quint64 lid = e.layerId(li);
        auto px = [&](double fx, double fy) {
            e.renderFrame();
            const QImage g = e.grabOutput();
            return g.pixelColor(std::min(g.width() - 1, int(g.width() * fx)), std::min(g.height() - 1, int(g.height() * fy)));
        };
        CHECK(px(0.75, 0.5).red() > 250);
        e.setLayerMasks(lid, {Mask::rectangle(QRectF(0, 0, 0.5, 1))});
        CHECK(px(0.25, 0.5).red() > 250 && px(0.75, 0.5).red() < 5);
        Mask middle = Mask::rectangle(QRectF(0.25, 0, 0.5, 1));
        middle.attach = Mask::Attach::Composition;
        middle.invert = true;
        e.setLayerMasks(lid, {middle});
        CHECK(px(0.1, 0.5).red() > 250 && px(0.5, 0.5).red() < 5 && px(0.9, 0.5).red() > 250);
        // A composition mask stays when the layer moves; a surface mask goes with it
        e.layer(li)->mapping.translate(QPointF(0.25, 0)); // its left edge at the middle
        CHECK(px(0.5, 0.5).red() < 5 && px(0.85, 0.5).red() > 250);
        e.layer(li)->mapping.translate(QPointF(-0.25, 0));
        // Saved with the layer
        const QJsonObject lj = e.layerJson(e.indexOfId(lid));
        CHECK(lj.value("masks").toArray().size() == 1);
        // In snapshots: the same shapes move there over the fade (points, handles, soft edge), others are set at once
        {
            e.setLayerMasks(lid, {Mask::rectangle(QRectF(0, 0, 0.5, 1))});
            const QJsonObject before = e.layerJson(e.indexOfId(lid)); // the half on the left, sharp
            auto M = [&] { return e.layer(e.indexOfId(lid))->masks; };
            Mask moved = Mask::rectangle(QRectF(0.5, 0, 0.5, 1));
            moved.attach = Mask::Attach::Composition;
            moved.invert = true;
            moved.feather = 0.2;
            e.setLayerMasks(lid, {moved});
            e.applyLayers(QJsonArray{before}, 1.0);
            CHECK(e.isFading() && std::abs(M()[0].nodes[0].p.x() - 0.5) < 1e-9 && std::abs(M()[0].feather - 0.2) < 1e-9);
            CHECK(!M()[0].invert && M()[0].attach == Mask::Attach::Surface); // what does not move: at once
            e.advanceFades(0.5);
            CHECK(M()[0].nodes[0].p.x() > 0.05 && M()[0].nodes[0].p.x() < 0.45 && M()[0].feather > 0.01 && M()[0].feather < 0.19);
            e.advanceFades(0.6);
            CHECK(M()[0] == masks::fromJson(before.value("masks").toArray(), e.compositionSize())[0] && !e.isFading());
            CHECK(px(0.25, 0.5).red() > 250 && px(0.75, 0.5).red() < 5);
            // Its own time (a cut here)
            QJsonObject cut = before;
            cut["timing"] = QJsonObject{{"masks", 0}};
            e.setLayerMasks(lid, {moved});
            e.applyLayers(QJsonArray{cut}, 1.0); // (the rest of the recall still fades: its routing)
            CHECK(std::abs(M()[0].nodes[0].p.x()) < 1e-9);
            e.advanceFades(0.3);
            CHECK(std::abs(M()[0].nodes[0].p.x()) < 1e-9);
            e.advanceFades(1.0);
            // Another shape (as many masks, not as many points): at once
            e.setLayerMasks(lid, {Mask::triangle(QRectF(0.5, 0, 0.5, 1))});
            e.applyLayers(QJsonArray{before}, 1.0);
            CHECK(M().size() == 1 && M()[0].nodes.size() == 4 && std::abs(M()[0].nodes[0].p.x()) < 1e-9);
            e.advanceFades(0.3);
            CHECK(M().size() == 1 && std::abs(M()[0].nodes[0].p.x()) < 1e-9);
            e.advanceFades(1.0);
            // A snapshot without masks switches them off, they are not deleted; set by hand during a fade, they stay as set
            QJsonObject none = before;
            none.remove("masks");
            e.applyLayers(QJsonArray{none}, 1.0, true); // a whole snapshot (the others are hidden)
            CHECK(M().size() == 1 && !M()[0].enabled);
            // A recall that leaves the other layers alone (hideOthers off: an undo) leaves them as they are
            e.setLayerMasks(lid, {moved});
            e.applyLayers(QJsonArray{none}, 0.0, false);
            CHECK(M().size() == 1 && M()[0].enabled);
            e.setLayerMasks(lid, {moved});
            e.applyLayers(QJsonArray{before}, 1.0);
            e.advanceFades(0.3);
            e.setLayerMasks(lid, {moved});
            e.advanceFades(1.0);
            CHECK(std::abs(M()[0].nodes[0].p.x() - 0.5) < 1e-9);
            e.setLayerMasks(lid, masks::fromJson(before.value("masks").toArray(), e.compositionSize()));
        }
        e.setLayerMasks(lid, {});
        CHECK(px(0.5, 0.5).red() > 250 && !e.layerJson(e.indexOfId(lid)).contains("masks"));
        // A viewport's mask: its picture, color included (its screen shows it opaque)
        const quint64 vp = e.mainViewportId();
        Mask vm = Mask::rectangle(QRectF(0, 0, 0.5, 1));
        e.setLayerMasks(vp, {vm});
        e.renderFrame();
        const QImage vg = e.grabViewport(vp);
        CHECK(!vg.isNull() && vg.pixelColor(vg.width() / 4, vg.height() / 2).red() > 250 &&
              vg.pixelColor(vg.width() * 3 / 4, vg.height() / 2).red() < 5);
        e.setLayerMasks(vp, {});
        CHECK(e.maskFrame(vp) == e.layer(e.indexOfId(vp))->viewportSize());
    }
    // 4f. Effect masks: an effect applies where another layer's picture is white
    {
        QFile inv(tmp + "/Invert.fs");
        inv.open(QIODevice::WriteOnly);
        inv.write("/*{ \"ISFVSN\": \"2\", \"INPUTS\": [ { \"NAME\": \"inputImage\", \"TYPE\": \"image\" } ] }*/\n"
                  "void main() { vec4 c = IMG_THIS_PIXEL(inputImage); gl_FragColor = vec4(1.0 - c.rgb, c.a); }\n");
        inv.close();
        QImage red(32, 16, QImage::Format_RGB32), half(32, 16, QImage::Format_RGB32), grey(32, 16, QImage::Format_RGB32);
        red.fill(qRgb(255, 0, 0));
        grey.fill(qRgb(128, 128, 128));
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 32; ++x) half.setPixel(x, y, x < 16 ? qRgb(255, 255, 255) : qRgb(0, 0, 0));
        red.save(tmp + "/mred.png");
        half.save(tmp + "/mhalf.png");
        grey.save(tmp + "/mgrey.png");
        const int mi = e.addLayer("MaskSrc", V);
        CHECK(e.setLayerImage(mi, tmp + "/mhalf.png", &err));
        e.layer(mi)->enabled = false; // a hidden layer still masks
        const quint64 maskId = e.layerId(mi);
        const int li = e.addLayer("Masked", V);
        CHECK(e.setLayerImage(li, tmp + "/mred.png", &err));
        e.layer(li)->mapping.resetCorners();
        const quint64 lid = e.layerId(li);
        CHECK(e.addEffect(li, tmp + "/Invert.fs") == 0);
        auto at = [&](double fx) {
            e.renderFrame();
            const QImage g = e.grabViewport(e.mainViewportId());
            return g.pixelColor(int(g.width() * fx), g.height() / 2);
        };
        CHECK(at(0.25).red() < 5 && at(0.75).red() < 5); // no mask: everywhere
        CHECK(e.setEffectMask(e.indexOfId(lid), 0, maskId, false, &err));
        QColor l = at(0.25), r = at(0.75);
        CHECK(l.red() < 5 && l.green() > 250 && r.red() > 250 && r.green() < 5); // white: the effect, black: the input
        CHECK(e.setEffectMask(e.indexOfId(lid), 0, maskId, true, &err));
        l = at(0.25), r = at(0.75);
        CHECK(l.red() > 250 && r.red() < 5); // inverted
        CHECK(e.layerJson(e.indexOfId(lid)).value("fx").toArray().at(0).toObject().value("mask").toString() ==
              QString::number(maskId));
        // Mask picture before or after the mask layer's effects (no effect on the mask here: same picture)
        CHECK(e.setEffectMaskStage(e.indexOfId(lid), 0, 0));
        CHECK(e.layerJson(e.indexOfId(lid)).value("fx").toArray().at(0).toObject().value("mask_stage").toInt(-1) == 0);
        l = at(0.25);
        CHECK(l.red() > 250 && at(0.75).red() < 5);
        CHECK(e.setEffectMaskStage(e.indexOfId(lid), 0, -1));
        // Grey: in proportion
        CHECK(e.setLayerImage(e.indexOfId(maskId), tmp + "/mgrey.png", &err));
        CHECK(e.setEffectMask(e.indexOfId(lid), 0, maskId, false, &err));
        l = at(0.5);
        CHECK(l.red() > 100 && l.red() < 160 && l.green() > 100 && l.green() < 160);
        // Refused: a viewport, a layer that already depends on this one (itself: from a stage above the effect)
        CHECK(e.setEffectMask(e.indexOfId(lid), 0, lid, false) && e.layer(e.indexOfId(lid))->effects[0]->maskStage == 0); // itself: from its source
        CHECK(e.setEffectMask(e.indexOfId(lid), 0, maskId, false, &err));
        CHECK(!e.setEffectMask(e.indexOfId(lid), 0, e.mainViewportId(), false));
        CHECK(e.layerDependsOn(lid, maskId)); // a mask is a dependency: the mask layer cannot take this one as source
        CHECK(!e.setLayerSourceLayer(e.indexOfId(maskId), lid, LayerTap::PostFx, &err));
        CHECK(e.setEffectMask(e.indexOfId(lid), 0, 0, false, &err));
        CHECK(e.setLayerSourceLayer(e.indexOfId(maskId), lid, LayerTap::PostFx, &err));
        err.clear();
        CHECK(!e.setEffectMask(e.indexOfId(lid), 0, maskId, false, &err) && err.contains("feed back"));
        // The mask layer gone: the effect applies everywhere again
        e.removeLayer(e.indexOfId(maskId));
        CHECK(at(0.25).red() < 5 && at(0.75).red() < 5);
        // A mask from this very layer, at a stage above the effect; an effect for the masks only (left white, right
        // black): Invert, mask only (the picture goes on as it was), then Invert through this layer after the first
        // (white on the right): only the right half is inverted, all white
        {
            const int hi = e.addLayer("Stages", V);
            CHECK(e.setLayerImage(hi, tmp + "/mhalf.png", &err));
            e.layer(hi)->mapping.resetCorners();
            const quint64 hid = e.layerId(hi);
            CHECK(e.addEffect(e.indexOfId(hid), tmp + "/Invert.fs") == 0 && e.addEffect(e.indexOfId(hid), tmp + "/Invert.fs") == 1);
            CHECK(e.setParameter(hid, e.shaderPrefix(hid, 0) + "mask_only", true));
            CHECK(e.setEffectMask(e.indexOfId(hid), 1, hid, false, &err)); // its own layer: allowed, above the effect
            CHECK(e.layer(e.indexOfId(hid))->effects[1]->maskStage == 1);
            CHECK(!e.setEffectMaskStage(e.indexOfId(hid), 1, 2) && !e.setEffectMaskStage(e.indexOfId(hid), 1, -1)); // not below
            QColor left = at(0.25), right = at(0.75);
            CHECK(left.red() > 250 && right.red() > 250);
            CHECK(e.setParameter(hid, e.shaderPrefix(hid, 0) + "mask_only", false)); // in the picture: all black
            left = at(0.25), right = at(0.75);
            CHECK(left.red() < 5 && right.red() < 5);
            CHECK(e.setEffectMaskStage(e.indexOfId(hid), 1, 0)); // its source (white on the left): the left inverted again
            left = at(0.25), right = at(0.75);
            CHECK(left.red() > 250 && right.red() > 250);
            CHECK(e.layerJson(e.indexOfId(hid)).value("fx").toArray().at(1).toObject().value("mask_stage").toInt(-1) == 0);
            e.removeLayer(e.indexOfId(hid));
        }
        // Its channels: the ones it changes; a channel off keeps the input (red inverted is cyan)
        const QString channels = e.shaderPrefix(lid, 0) + "channel/";
        CHECK(e.setParameter(lid, channels + "r", false));
        QColor c = at(0.5);
        CHECK(c.red() > 250 && c.green() > 250 && c.blue() > 250); // red kept, green and blue inverted
        CHECK(e.setParameter(lid, channels + "b", false));
        c = at(0.5);
        CHECK(c.red() > 250 && c.green() > 250 && c.blue() < 5); // only green inverted
        CHECK(!e.layerJson(e.indexOfId(lid)).value("params").toObject().value(channels + "b").toBool(true)); // saved
        CHECK(e.setParameter(lid, channels + "r", true) && e.setParameter(lid, channels + "b", true));
        c = at(0.5);
        CHECK(c.red() < 5 && c.green() > 250 && c.blue() > 250); // all of them again
        e.removeLayer(e.indexOfId(lid));
    }
    // 4f bis. The color section through a mask: red with all its red removed, only where the mask is white
    {
        const int mi = e.addLayer("ColorMaskSrc", V);
        CHECK(e.setLayerImage(mi, tmp + "/mhalf.png", &err));
        e.layer(mi)->enabled = false;
        const quint64 maskId = e.layerId(mi);
        const int li = e.addLayer("Colored", V);
        CHECK(e.setLayerImage(li, tmp + "/mred.png", &err));
        e.layer(li)->mapping.resetCorners();
        const quint64 lid = e.layerId(li);
        e.layer(li)->color.remove[0] = 1.0f; // red filtered out: black
        e.layer(li)->color.add[2] = 1.0f;    // blue light added
        auto at = [&](double fx) {
            e.renderFrame();
            const QImage g = e.grabViewport(e.mainViewportId());
            return g.pixelColor(int(g.width() * fx), g.height() / 2);
        };
        QColor l = at(0.25), r = at(0.75);
        CHECK(l.red() < 5 && l.blue() > 250 && r.red() < 5 && r.blue() > 250); // no mask: everywhere
        CHECK(e.setColorMask(e.indexOfId(lid), maskId, false, &err));
        l = at(0.25), r = at(0.75);
        CHECK(l.red() < 5 && l.blue() > 250 && r.red() > 250 && r.blue() < 5); // white: colored, black: as it was
        CHECK(e.setColorMask(e.indexOfId(lid), maskId, true, &err));
        l = at(0.25), r = at(0.75);
        CHECK(l.red() > 250 && l.blue() < 5 && r.red() < 5 && r.blue() > 250); // inverted
        // The section switched off: no color, mask or not
        e.layer(e.indexOfId(lid))->color.enabled = false;
        l = at(0.25), r = at(0.75);
        CHECK(l.red() > 250 && r.red() > 250);
        e.layer(e.indexOfId(lid))->color.enabled = true;
        // Saved, read back, recalled by a snapshot
        const QJsonObject json = e.layerJson(e.indexOfId(lid));
        CHECK(json.value("mask").toString() == QString::number(maskId) && paramOf(json, "mask/invert").toBool());
        CHECK(e.setColorMask(e.indexOfId(lid), 0, false, &err));
        e.replaceLayerJson(e.indexOfId(lid), json);
        {
            Engine::Lock lk(&e.mutex());
            const Layer *x = e.layer(e.indexOfId(lid));
            CHECK(x && x->color.maskLayer == maskId && x->color.maskInvert);
        }
        // Refused: itself, a viewport, a feedback; a mask counts as a dependency
        CHECK(!e.setColorMask(e.indexOfId(lid), lid, false));
        CHECK(!e.setColorMask(e.indexOfId(lid), e.mainViewportId(), false));
        CHECK(e.layerDependsOn(lid, maskId));
        CHECK(!e.setLayerSourceLayer(e.indexOfId(maskId), lid, LayerTap::PostFx, &err));
        // The mask layer gone: the color applies everywhere again, the reference dropped on reading
        e.removeLayer(e.indexOfId(maskId));
        l = at(0.25), r = at(0.75);
        CHECK(l.blue() > 250 && r.blue() > 250);
        e.fixLayerReferences();
        CHECK(e.layer(e.indexOfId(lid))->color.maskLayer == 0);
        e.removeLayer(e.indexOfId(lid));
    }
    } // masks

    if (area("rendering")) {
    // The ROI samples source coordinates before the destination mapping.
    {
        e.newProject();
        e.setCompositionSize({64, 64});
        QImage source(64, 64, QImage::Format_RGB32);
        for (int y = 0; y < source.height(); ++y)
            for (int x = 0; x < source.width(); ++x)
                source.setPixelColor(x, y, y < 32 ? Qt::red : Qt::blue);
        const QString path = tmp + "/roi-shapes.png";
        CHECK(source.save(path));
        const int row = e.addLayer("ROI shapes");
        const quint64 id = e.layerId(row);
        CHECK(e.setLayerImage(row, path, &err));
        CHECK(e.setParameter(id, "roi/mode", "triangle"));
        e.renderFrame();
        QImage output = e.grabOutput();
        CHECK(output.pixelColor(48, 12).red() > 240 && output.pixelColor(12, 48).blue() < 10);
        CHECK(e.setParameter(id, "roi/mode", "quad"));
        CHECK(e.setParameter(id, "roi/point/3/y", .45));
        CHECK(e.setParameter(id, "roi/point/4/y", .25));
        CHECK(e.setParameter(id, "roi/point/4/x", .20));
        e.renderFrame();
        output = e.grabOutput();
        CHECK(output.pixelColor(12, 48).red() > 240 && output.pixelColor(48, 48).red() > 240);
        CHECK(e.saveProject(tmp + "/roi-shapes.nyxmap", {}, &err));
        CHECK(e.loadProject(tmp + "/roi-shapes.nyxmap", nullptr, &err));
        CHECK(e.parameterValue(id, "roi/mode").toString() == "quad" &&
              std::abs(e.parameterValue(id, "roi/point/4/x").toDouble() - .20) < 1e-6);
        e.newProject();
    }
    // Test card: a viewport shows it instead of its picture: the corners 1 red, 2 green, 3 blue, 4 yellow clockwise from
    // the top left, a dark plate in the middle, and motion
    {
        e.newProject();
        e.fadeCompositionOpacity(1.0, 0);
        e.setBlackout(false, 0);
        const quint64 vp = e.mainViewportId();
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(vp))->testCard = true;
        }
        e.renderFrame();
        const QImage a = e.grabViewport(vp);
        CHECK(!a.isNull());
        if (!a.isNull()) {
            const int w = a.width(), h = a.height(), d = std::max(3, std::min(w, h) / 40);
            const QColor tl = a.pixelColor(d, d), tr = a.pixelColor(w - 1 - d, d), br = a.pixelColor(w - 1 - d, h - 1 - d),
                         bl = a.pixelColor(d, h - 1 - d);
            CHECK(tl.red() > 200 && tl.green() < 80 && tl.blue() < 80);
            CHECK(tr.green() > 150 && tr.red() < 80 && tr.blue() < 120);
            CHECK(br.blue() > 200 && br.red() < 80);
            CHECK(bl.red() > 200 && bl.green() > 180 && bl.blue() < 80);
            QThread::msleep(300);
            e.renderFrame();
            CHECK(e.grabViewport(vp) != a); // it moves
        }
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(vp))->testCard = false;
        }
        e.renderFrame();
        const QImage off = e.grabViewport(vp);
        CHECK(!off.isNull() && off.pixelColor(2, 2).red() < 5); // its picture again (an empty composition)
        const QImage card = TestCard::still(QStringLiteral("Front"), QSize(320, 180));
        CHECK(card.size() == QSize(320, 180) && card.pixelColor(4, 4).red() > 200);
    }
    // Live inputs: a layer's source by URI (a camera, NDI, OMT, Syphon); the test one is a solid color
    {
        e.newProject();
        e.fadeCompositionOpacity(1.0, 0);
        e.setBlackout(false, 0);
        e.setCompositionSize(QSize(64, 36));
        const int li = e.addLayer("Live");
        const quint64 lid = e.layerId(li);
        CHECK(e.setLayerInput(li, "input:test:0,255,0", &err));
        for (int k = 0; k < 3; ++k) e.renderFrame();
        QImage out = e.grabOutput();
        CHECK(out.pixelColor(32, 18).green() > 250 && out.pixelColor(32, 18).red() < 5);
        {
            Engine::Lock lk(&e.mutex());
            const Layer *l = e.layer(e.indexOfId(lid));
            CHECK(l->type == SourceType::Input && l->srcWidth == 64 && l->srcHeight == 36);
        }
        const QJsonObject src = e.layerJson(e.indexOfId(lid)).value("source").toObject();
        CHECK(src.value("type") == "input" && src.value("uri") == "input:test:0,255,0");
        CHECK(liveInputKind("input:ndi:HOST (Cam)") == "NDI" && liveInputName("input:ndi:HOST (Cam)") == "HOST (Cam)" &&
              isLiveInputUri("input:camera:x") && !isLiveInputUri("/media/a.mp4"));
        // Not there: refused, with why; an unknown kind too
        CHECK(!e.setLayerInput(li, "input:nothing:x", &err) && !err.isEmpty());
        // Saved and loaded; a snapshot holding another input changes the source
        CHECK(e.saveProject(tmp + "/input.nyxmap", {}, &err));
        e.newProject();
        CHECK(e.loadProject(tmp + "/input.nyxmap", nullptr, &err));
        CHECK(e.indexOfId(lid) >= 0);
        QJsonObject state = e.layerJson(e.indexOfId(lid));
        QJsonObject s2 = state.value("source").toObject();
        s2["uri"] = "input:test:255,0,0";
        state["source"] = s2;
        e.applyLayers(QJsonArray{state}, 0.0);
        for (int k = 0; k < 3; ++k) e.renderFrame();
        out = e.grabOutput();
        CHECK(out.pixelColor(32, 18).red() > 250 && out.pixelColor(32, 18).green() < 5);
        // Listing does not fail without devices or libraries
        (void)Engine::liveInputs();
        e.newProject();
    }
    // 4d'. Blend modes that take away: Subtract and Difference (against what is drawn below)
    {
        e.newProject();
        e.fadeCompositionOpacity(1.0, 0);
        e.setBlackout(false, 0);
        e.setCompositionSize(QSize(16, 16));
        QImage up(16, 16, QImage::Format_RGB32), down(16, 16, QImage::Format_RGB32);
        up.fill(qRgb(50, 200, 20));
        down.fill(qRgb(200, 120, 50));
        up.save(tmp + "/bl_up.png");
        down.save(tmp + "/bl_down.png");
        const int low = e.addLayer("Bottom");
        const quint64 bottomId = e.layerId(low);
        const int high = e.addLayer("Top"); // new layers go to the top of the list
        const quint64 topId = e.layerId(high);
        CHECK(e.setLayerImage(e.indexOfId(topId), tmp + "/bl_up.png", &err));
        CHECK(e.setLayerImage(e.indexOfId(bottomId), tmp + "/bl_down.png", &err));
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(topId))->mapping.resetCorners();
            e.layer(e.indexOfId(bottomId))->mapping.resetCorners();
        }
        auto grab = [&](BlendMode m) {
            {
                Engine::Lock lk(&e.mutex());
                e.layer(e.indexOfId(topId))->blend = m;
            }
            for (int k = 0; k < 2; ++k) e.renderFrame();
            return e.grabOutput().pixelColor(8, 8);
        };
        auto near = [](const QColor &c, int r, int g, int b) {
            return std::abs(c.red() - r) <= 3 && std::abs(c.green() - g) <= 3 && std::abs(c.blue() - b) <= 3;
        };
        CHECK(near(grab(BlendMode::Subtract), 150, 0, 30));   // below minus above, never under zero
        CHECK(near(grab(BlendMode::Difference), 150, 80, 30)); // |below - above|
        CHECK(near(grab(BlendMode::Difference), 150, 80, 30)); // Difference, once more
        CHECK(near(grab(BlendMode::Normal), 50, 200, 20));
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(topId))->opacity = 0.5f;
        }
        CHECK(near(grab(BlendMode::Difference), 175, 20, 40)); // the layer at half strength (its color halfway to black)
        CHECK(blendModeFromKey(blendModeKey(BlendMode::Subtract)) == BlendMode::Subtract &&
              blendModeFromKey(blendModeKey(BlendMode::Difference)) == BlendMode::Difference);
    }

    // 4d-bis. Color depth: the render targets follow the project's setting
    {
        e.newProject();
        e.fadeCompositionOpacity(1.0, 0);
        e.setBlackout(false, 0);
        e.setCompositionSize(QSize(16, 16));
        QImage col(16, 16, QImage::Format_RGB32);
        col.fill(qRgb(200, 100, 50));
        col.save(tmp + "/dp_col.png");
        const int li = e.addLayer("Depth");
        CHECK(e.setLayerImage(li, tmp + "/dp_col.png", &err));
        {
            Engine::Lock lk(&e.mutex());
            e.layer(li)->mapping.resetCorners();
            e.layer(li)->opacity = 0.5f;
        }
        { // nothing chosen on this machine: 16 bits
            Engine::RenderSettings none = e.renderDefaults();
            none.depth = -1;
            e.setRenderDefaults(none);
            for (int k = 0; k < 2; ++k) e.renderFrame();
            CHECK(e.effectiveRender().depth == 10);
            none.depth = 8; // 8 bits chosen
            e.setRenderDefaults(none);
        }
        for (int k = 0; k < 2; ++k) e.renderFrame();
        const QColor c8 = e.grabOutput().pixelColor(8, 8);
        CHECK(e.effectiveRender().depth == 8);
        Engine::RenderSettings rs = e.renderSettings();
        rs.depth = 10;
        e.setRenderSettings(rs);
        for (int k = 0; k < 3; ++k) e.renderFrame();
        const QColor c10 = e.grabOutput().pixelColor(8, 8);
        CHECK(e.effectiveRender().depth == 10);
        CHECK(std::abs(c10.red() - c8.red()) <= 1 && std::abs(c10.green() - c8.green()) <= 1 && std::abs(c10.blue() - c8.blue()) <= 1);
        CHECK(std::abs(c10.red() - 100) <= 1 && std::abs(c10.green() - 50) <= 1); // half of (200, 100, 50)
        // Rendering is the machine's (Settings): a project does not keep it
        const QString p = tmp + "/depth.nyxmap";
        CHECK(e.saveProject(p, QJsonObject(), &err));
        e.newProject();
        CHECK(e.renderSettings().depth == -1);
        CHECK(e.loadProject(p, nullptr, &err));
        CHECK(e.renderSettings().depth == -1 && !readJson(p).contains("render"));
        Engine::RenderSettings d = e.renderDefaults();
        d.depth = 10;
        e.setRenderDefaults(d);
        e.newProject();
        CHECK(e.renderSettings().depth == -1 && e.effectiveRender().depth == 10);
        d.depth = 8;
        e.setRenderDefaults(d);
        for (int k = 0; k < 2; ++k) e.renderFrame();
        CHECK(e.effectiveRender().depth == 8);
    }

    // 4e. Viewports: windows onto one composition, routing, groups inside groups
    {
        e.newProject();
        e.fadeCompositionOpacity(1.0, 0);
        e.setBlackout(false, 0);
        e.setCompositionSize(QSize(64, 16));
        const int v1 = e.viewports().first();
        e.setViewportSize(v1, QSize(32, 16));
        {
            Engine::Lock lk(&e.mutex());
            Mapping &m = e.layer(v1)->mapping; // left half of the composition
            m.position = {0.25, 0.5};
            m.size = {0.5, 1};
        }
        const int v2i = e.addViewport(QStringLiteral("Right"), QSize(32, 16));
        const quint64 vp1 = e.layerId(e.viewports().first()), vp2 = e.layerId(v2i);
        {
            Engine::Lock lk(&e.mutex());
            const QRectF r = e.layer(e.indexOfId(vp2))->mapping.bounds(); // placed to the right of the first
            CHECK(std::abs(r.left() - 0.5) < 1e-9 && std::abs(r.width() - 0.5) < 1e-9);
        }
        CHECK(e.viewports().size() == 2 && e.viewports()[0] == 0 && e.viewports()[1] == 1); // they come first
        // One layer over the whole composition: red on the left half, blue on the right half
        QImage wide(64, 16, QImage::Format_RGB32);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 64; ++x) wide.setPixel(x, y, x < 32 ? qRgb(255, 0, 0) : qRgb(0, 0, 255));
        wide.save(tmp + "/wide.png");
        const int li = e.addLayer("Wide");
        CHECK(li == 2 && e.setLayerImage(li, tmp + "/wide.png", &err));
        {
            Engine::Lock lk(&e.mutex());
            e.layer(li)->mapping.resetCorners();
        }
        for (int k = 0; k < 3; ++k) e.renderFrame();
        QImage a = e.grabViewport(vp1), b = e.grabViewport(vp2);
        CHECK(a.size() == QSize(32, 16) && b.size() == QSize(32, 16));
        CHECK(a.pixelColor(16, 8).red() > 250 && a.pixelColor(16, 8).blue() < 5); // each sees its part
        CHECK(b.pixelColor(16, 8).blue() > 250 && b.pixelColor(16, 8).red() < 5);
        // Each viewport in a window of its own: both windows get their picture (each one has its own context)
        {
            QWindow w1, w2;
            int x = 100;
            for (QWindow *w : {&w1, &w2}) { // side by side: a window under another one would be grabbed as it
                w->setSurfaceType(e.outputSurfaceType());
                rhidevice::prepareWindow(w);
                w->setGeometry(x, 100, 64, 32);
                x += 200;
                w->create();
                w->show();
            }
            QElapsedTimer t;
            t.start();
            while ((!w1.isExposed() || !w2.isExposed()) && t.elapsed() < 3000) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            e.setViewportWindow(vp1, &w1);
            e.setViewportWindow(vp2, &w2);
            CHECK(w1.isExposed() && w2.isExposed());
            e.setViewportExposed(vp1, w1.isExposed(), w1.size() * w1.devicePixelRatio());
            e.setViewportExposed(vp2, w2.isExposed(), w2.size() * w2.devicePixelRatio());
            // What each window was given, read back from its swapchain
            e.setCapturePresentedForTests(true);
            const auto before1 = e.windowFrames(vp1), before2 = e.windowFrames(vp2);
            QColor c1, c2;
            int frames = 0;
            const auto centre = [](const QImage &p) { return p.isNull() ? QColor() : p.pixelColor(p.width() / 2, p.height() / 2); };
            // A swapchain's first frames can show what it was cleared with: up to 30 frames, until both show their part
            do {
                e.renderFrame();
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                c1 = centre(e.presentedForTests(vp1));
                c2 = centre(e.presentedForTests(vp2));
            } while (++frames < 30 && !(c1.isValid() && c1.red() > 200 && c2.isValid() && c2.blue() > 200));
            e.setCapturePresentedForTests(false);
            std::printf("      presented after %d frames: %s / %s\n", frames, qPrintable(c1.name()), qPrintable(c2.name()));
            CHECK(e.windowFrames(vp1) > before1 && e.windowFrames(vp2) > before2);
            CHECK(c1.isValid() && c1.red() > 200 && c1.blue() < 50);
            CHECK(c2.isValid() && c2.blue() > 200 && c2.red() < 50);
            e.setViewportWindow(vp1, nullptr);
            e.setViewportWindow(vp2, nullptr);
        }
        // Publishing follows a viewport changed without going through setPublishSettings (undo, snapshots, load)
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(vp2))->vpPublish[PublishKind::Syphon].enabled = true;
        }
        e.renderFrame();
        CHECK(e.publishState(vp2, PublishKind::Syphon).level != PublishState::Off);
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(vp2))->vpPublish[PublishKind::Syphon].enabled = false;
        }
        e.renderFrame();
        CHECK(e.publishState(vp2, PublishKind::Syphon).level == PublishState::Off);
        // Left out of the second viewport: the first still shows it
        e.setOpacityIn(li, vp2, 0.0f);
        for (int k = 0; k < 2; ++k) e.renderFrame();
        a = e.grabViewport(vp1);
        b = e.grabViewport(vp2);
        CHECK(a.pixelColor(16, 8).red() > 250 && b.pixelColor(16, 8).blue() < 5 && b.pixelColor(16, 8).red() < 5);
        CHECK(e.layerJson(li).value("viewports").toObject().size() == 1);
        // Half of it in the second viewport: the blue is halfway to black, the first viewport is unchanged
        e.setOpacityIn(li, vp2, 0.5f);
        for (int k = 0; k < 2; ++k) e.renderFrame();
        a = e.grabViewport(vp1);
        b = e.grabViewport(vp2);
        CHECK(std::abs(b.pixelColor(16, 8).blue() - 128) < 4 && a.pixelColor(16, 8).red() > 250);
        e.setOpacityIn(li, vp2, 1.0f);
        CHECK(e.layerJson(li).value("viewports").toObject().isEmpty());
        // A viewport has its own color and opacity
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(vp2))->opacity = 0.5f;
        }
        for (int k = 0; k < 2; ++k) e.renderFrame();
        b = e.grabViewport(vp2);
        CHECK(std::abs(b.pixelColor(16, 8).blue() - 128) < 8);
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(vp2))->opacity = 1.0f;
        }
        // Groups inside groups: the layer goes into an inner group, held by an outer group
        const quint64 lid = e.layerId(li);
        const quint64 outer = e.layerId(e.addGroup("Outer", e.layerCount()));
        const quint64 inner = e.layerId(e.addGroup("Inner", e.layerCount()));
        e.setStructure(tree::intoGroup(e.structure(), {inner}, outer));
        e.setStructure(tree::intoGroup(e.structure(), {lid}, inner));
        CHECK(e.layer(e.indexOfId(lid))->parent == inner && e.layer(e.indexOfId(inner))->parent == outer);
        CHECK(tree::depthOf(e.structure(), lid) == 2);
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(outer))->opacity = 0.5f;
        }
        for (int k = 0; k < 3; ++k) e.renderFrame();
        a = e.grabViewport(vp1);
        CHECK(std::abs(a.pixelColor(16, 8).red() - 128) < 8); // through both groups, at the outer's opacity
        // Routing belongs to the top: a layer inside a group cannot be routed on its own
        e.setOpacityIn(e.indexOfId(lid), vp1, 0.0f);
        CHECK(e.layer(e.indexOfId(lid))->viewportOpacity.empty());
        // Removing a group: its contents go up one level only
        e.removeLayer(e.indexOfId(inner));
        CHECK(e.layer(e.indexOfId(lid))->parent == outer);
        // Snapshots leave the viewports alone, but recall the routing of the layers
        e.setOpacityIn(e.indexOfId(outer), vp2, 0.0f);
        Engine::Snapshot mem;
        mem.layers = e.captureLayers();
        bool hasViewport = false;
        for (const QJsonValue &v : mem.layers) hasViewport |= v.toObject().value("viewport").toBool();
        CHECK(!hasViewport);
        e.setOpacityIn(e.indexOfId(outer), vp2, 1.0f);
        e.applyLayers(mem.layers, 0);
        CHECK(!e.layer(e.indexOfId(outer))->shownIn(vp2));
        // Saved and read back: sizes, places, screens, routing
        e.setViewportOutput(e.indexOfId(vp2), QStringLiteral("HDMI-1"), 2);
        CHECK(e.saveProject(tmp + "/viewports.nyxmap", {}, &err));
        const QJsonObject saved = readJson(tmp + "/viewports.nyxmap");
        CHECK(e.loadProject(tmp + "/viewports.nyxmap", nullptr, &err));
        CHECK(e.viewports().size() == 2);
        {
            Engine::Lock lk(&e.mutex());
            const Layer *v = e.layer(e.indexOfId(vp2));
            CHECK(v && v->isViewport && v->viewportSize() == QSize(32, 16) && v->vpScreen == "HDMI-1" && v->vpMode == 2);
            CHECK(std::abs(v->mapping.bounds().left() - 0.5) < 1e-9);
            CHECK(!e.layer(e.indexOfId(outer))->shownIn(vp2));
        }
        CHECK(e.saveProject(tmp + "/viewports2.nyxmap", {}, &err));
        CHECK(saved.value("layers") == readJson(tmp + "/viewports2.nyxmap").value("layers"));
        // A hidden outer group silences what is inside its inner groups too
        {
            const quint64 in2 = e.layerId(e.addGroup("Inner 2", e.layerCount()));
            e.setStructure(tree::intoGroup(e.structure(), {in2}, outer));
            e.setStructure(tree::intoGroup(e.structure(), {lid}, in2));
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(outer))->enabled = false;
        }
        e.renderFrame();
        CHECK(!e.layer(e.indexOfId(lid))->parentEnabled);
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(outer))->enabled = true;
        }
        e.renderFrame();
        CHECK(e.layer(e.indexOfId(lid))->parentEnabled);
        // Undoing the deletion of the first viewport puts it back first
        {
            const QJsonObject first = e.layerJson(0);
            e.removeLayer(0);
            CHECK(e.layerId(0) == vp2);
            e.insertLayerJson(0, first);
            CHECK(e.layerId(0) == vp1 && e.layerId(1) == vp2);
        }
        // A viewport can go as long as another one stays
        e.removeLayer(e.indexOfId(vp2));
        CHECK(e.viewports().size() == 1);
        e.removeLayer(e.viewports().first());
        CHECK(e.viewports().size() == 1);
        // A new project shows its composition through one viewport
        e.newProject();
        CHECK(e.viewports().size() == 1 && e.layerCount() == 1);
    }

    // 4g. Antialiasing: multisampled edges, mipmaps for pictures drawn smaller; the project's choice or the default
    {
        e.newProject();
        e.fadeCompositionOpacity(1.0, 0);
        e.setBlackout(false, 0);
        e.setCompositionSize(QSize(64, 64));
        e.setViewportSize(e.viewports().first(), QSize(64, 64));
        QImage white(64, 64, QImage::Format_RGB32), checker(64, 64, QImage::Format_RGB32);
        white.fill(Qt::white);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x) checker.setPixel(x, y, (x + y) % 2 ? qRgb(255, 255, 255) : qRgb(0, 0, 0));
        white.save(tmp + "/aawhite.png");
        checker.save(tmp + "/aachecker.png");
        const int li = e.addLayer("Edge");
        CHECK(e.setLayerImage(li, tmp + "/aawhite.png", &err));
        {
            Engine::Lock lk(&e.mutex());
            Mapping &m = e.layer(li)->mapping; // a slanted edge
            m.setCorner(0, QPointF(0.1, 0.0)), m.setCorner(1, QPointF(0.6, 0.0)), m.setCorner(2, QPointF(0.9, 1.0)),
                m.setCorner(3, QPointF(0.1, 1.0));
        }
        auto greys = [&] {
            for (int k = 0; k < 2; ++k) e.renderFrame();
            const QImage g = e.grabViewport(e.mainViewportId());
            int n = 0;
            for (int y = 0; y < g.height(); ++y)
                for (int x = 0; x < g.width(); ++x) {
                    const int v = qGray(g.pixel(x, y));
                    n += v > 25 && v < 230;
                }
            return n;
        };
        Engine::RenderSettings rs;
        rs.samples = 0;
        e.setRenderSettings(rs);
        const int hard = greys();
        rs.samples = 4;
        e.setRenderSettings(rs);
        const int soft = greys();
        std::printf("       edge pixels between black and white: %d without antialiasing, %d with 4x\n", hard, soft);
        CHECK(soft > hard + 20);
        // The project says "default": the machine's default applies
        rs.samples = -1;
        e.setRenderSettings(rs);
        e.setRenderDefaults({0, 4, 0});
        CHECK(e.effectiveRender().samples == 4 && greys() > hard + 20);
        e.setRenderDefaults({0, 0, 0});
        // Mipmaps: a fine checker drawn at an eighth of its size averages to grey instead of aliasing
        CHECK(e.setLayerImage(li, tmp + "/aachecker.png", &err));
        {
            Engine::Lock lk(&e.mutex());
            Mapping &m = e.layer(li)->mapping;
            m.setCorner(0, QPointF(0, 0)), m.setCorner(1, QPointF(0.125, 0)), m.setCorner(2, QPointF(0.125, 0.125)),
                m.setCorner(3, QPointF(0, 0.125));
        }
        auto spread = [&] {
            for (int k = 0; k < 2; ++k) e.renderFrame();
            const QImage g = e.grabViewport(e.mainViewportId());
            int lo = 255, hi = 0;
            for (int y = 1; y < 7; ++y)
                for (int x = 1; x < 7; ++x) {
                    lo = std::min(lo, qGray(g.pixel(x, y)));
                    hi = std::max(hi, qGray(g.pixel(x, y)));
                }
            return std::pair<int, int>{lo, hi};
        };
        rs = Engine::RenderSettings{-1, 0, 1};
        e.setRenderSettings(rs);
        const auto [lo, hi] = spread();
        CHECK(lo > 90 && hi < 165); // grey everywhere
        // Made once per frame of the render, however many viewports draw the layer (audit P2; before: each one)
        {
            const int v2 = e.addViewport(QStringLiteral("Twin"), QSize(64, 64));
            {
                Engine::Lock lk(&e.mutex());
                e.layer(v2)->mapping = e.layer(e.viewports().first() == v2 ? e.viewports()[1] : e.viewports().first())->mapping;
            }
            e.renderFrame();
            const quint64 before = e.mipmapsMade();
            for (int k = 0; k < 3; ++k) e.renderFrame();
            std::printf("       mipmaps made in 3 frames with 2 viewports: %llu\n", (unsigned long long)(e.mipmapsMade() - before));
            CHECK(e.mipmapsMade() - before == 3);
            CHECK(spread().first > 90 && spread().second < 165); // still grey in the first viewport
            e.removeLayer(e.indexOfId(e.layerId(v2)));
        }
        // The frame rate is the project's (composition/fps); samples, mipmaps and depth are the machine's
        rs = Engine::RenderSettings{Engine::RenderSettings::UncappedFrameRate, 8, 1};
        e.setRenderSettings(rs);
        CHECK(e.saveProject(tmp + "/render.nyxmap", {}, &err));
        e.newProject();
        CHECK(e.renderSettings().frameRate < 0 && e.renderSettings().samples < 0); // a new project: the defaults
        CHECK(e.loadProject(tmp + "/render.nyxmap", nullptr, &err));
        CHECK(e.effectiveRender().frameRate == Engine::RenderSettings::UncappedFrameRate &&
              e.renderSettings().samples < 0 && e.renderSettings().mipmaps < 0);
        e.setRenderSettings({});
    }
    } // rendering

    // 5. Render thread
    auto waitFrames = [&](quint64 n) {
        const quint64 target = e.frameCount() + n;
        QElapsedTimer t;
        t.start();
        while (e.frameCount() < target && t.elapsed() < 10000) QThread::msleep(5);
        return e.frameCount() >= target;
    };
    // The render thread's own cases
    {
    e.newProject();
    // The render thread cannot start its QRhi device: what waits on it returns at once (nothing hangs), and
    // a new start works
    {
        Engine::failNextRenderStartForTests();
        CHECK(e.start());
        QElapsedTimer t;
        t.start();
        while (!e.renderFailed() && t.elapsed() < 5000) QThread::msleep(5);
        bool ran = false;
        e.runGl([&] { ran = true; }, true);
        CHECK(e.renderFailed() && !ran);
        e.stop();
        CHECK(!e.isThreaded());
    }
    CHECK(e.start());
    CHECK(e.isThreaded() && !e.renderFailed());
    CHECK(waitFrames(5));
    if (area("thread")) {
    { // A window gets the viewport's picture from the render thread, through its swapchain
        QWindow w;
        w.setSurfaceType(e.outputSurfaceType());
        rhidevice::prepareWindow(&w);
        w.setGeometry(100, 100, 160, 90);
        w.create();
        w.show();
        QElapsedTimer t;
        t.start();
        while (!w.isExposed() && t.elapsed() < 3000) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        const quint64 vp = e.mainViewportId();
        e.setViewportWindow(vp, &w);
        e.setViewportExposed(vp, true, w.size() * w.devicePixelRatio(), 50.0); // its screen: 50 Hz
        CHECK(waitFrames(10));
        std::printf("       window frames: %llu\n", (unsigned long long)e.windowFrames(vp));
        CHECK(e.windowFrames(vp) >= 5);
        // The output in the frame timing (sampled once a second): its screen's rate is the render's pace, its pictures
        // shown and those not shown by cause
        QThread::msleep(1200);
        {
            const QJsonObject t = e.frameTimingJson();
            const QJsonArray outs = t.value("outputs").toArray();
            QJsonObject mine;
            for (const QJsonValue &v : outs)
                if (v.toObject().value("shown").toBool()) mine = v.toObject();
            std::printf("       output: %s\n", QJsonDocument(mine).toJson(QJsonDocument::Compact).constData());
            CHECK(!mine.isEmpty() && mine.value("screen_hz").toDouble() == 50.0 && mine.value("presented").toDouble() >= 1 &&
                  mine.contains("no_picture"));
            CHECK(t.value("pace_hz").toDouble() == 50.0 && t.value("main_screen_hz").toDouble() > 0);
        }
        e.setViewportWindow(vp, nullptr);
    }
    {
        // The main thread "blocks": output keeps being produced.
        const quint64 before = e.frameCount();
        QThread::msleep(500);
        std::printf("       %llu frames during 500 ms of main-thread blocking\n",
                    static_cast<unsigned long long>(e.frameCount() - before));
        CHECK(e.frameCount() - before >= 2); // still rendering (the rate depends on the machine: a software GPU gives ~8)
    }
    // The frame rate chosen paces the render thread
    {
        e.setRenderSettings({4, -1, -1});
        QThread::msleep(300);
        const quint64 before = e.frameCount();
        QThread::msleep(1000);
        const quint64 n = e.frameCount() - before;
        std::printf("       %llu frames in 1 s at 4 fps\n", static_cast<unsigned long long>(n));
        CHECK(n >= 2 && n <= 6);
        e.setRenderSettings({});
    }
    // The image changes over time (animated generator) in threaded mode
    {
        int pl = e.addLayer("anim");
        e.setLayerIsf(pl, root + "/../isf/generators/Plasma.fs", &err);
        CHECK(waitFrames(5));
        const QImage a = e.grabOutput();
        QThread::msleep(400);
        CHECK(waitFrames(5));
        const QImage b = e.grabOutput();
        std::printf("       identical frames 400 ms apart: %s\n", a == b ? "yes" : "no");
        CHECK(a != b);
        e.removeLayer(pl);
    }
    // Concurrent changes during rendering (small composition: the software GPU used for tests is slow)
    {
        e.setCompositionSize(QSize(320, 180));
        QElapsedTimer t;
        t.start();
        int ops = 0;
        while (t.elapsed() < 3000) {
            int a = e.addLayer("stress");
            e.setLayerIsf(a, root + "/../isf/generators/Plasma.fs", &err);
            const int stressFx = e.addEffect(a, root + "/../isf/effects/Separable Gaussian Blur.fs", &err);
            CHECK(stressFx == 0);
            if (stressFx < 0) { qWarning("Unable to load the threaded FX fixture: %s", qPrintable(err)); return 1; }
            {
                Engine::Lock lk(&e.mutex());
                Layer *l = e.layer(a);
                l->mapping.setCorner(1, QPointF(0.7, 0.1));
                l->mapping.resetMesh(6, 5);
                IsfInput *radius = l->effects[size_t(stressFx)]->input(QStringLiteral("radius"));
                CHECK(radius);
                if (!radius) return 1;
                radius->fValue = 12;
                l->opacity = 0.8f;
            }
            int b = e.insertLayerJson(V + 0, e.layerJson(a + 1 > e.layerCount() - 1 ? a : a));
            e.setEffectsJson(b, QJsonArray());
            if (e.layerCount() > 6) {
                e.removeLayer(e.layerCount() - 1);
                e.removeLayer(V + 0);
            }
            e.fadeCompositionOpacity(ops % 2 ? 1.0 : 0.5, 0.1);
            ++ops;
        }
        std::printf("       %d rounds of concurrent changes\n", ops);
        CHECK(ops >= 1); // a software GPU (CI) is slow: a round is enough to cross the render thread
        CHECK(waitFrames(5));
    }
    // A layer made while the render thread is in a frame is found at once (the frame's layer index is not the interface's)
    {
        e.newProject();
        bool found = true;
        for (int k = 0; k < 300 && found; ++k) {
            const quint64 id = e.layerId(e.addLayer("Meanwhile"));
            found = e.indexOfId(id) >= 0;
            e.removeLayer(e.indexOfId(id));
            if (k % 7 == 0) QThread::msleep(1);
        }
        CHECK(found);
    }
    // Video in threaded mode
    {
        e.newProject();
        e.setCompositionSize(QSize(640, 360));
        int v2 = e.addLayer("v");
        CHECK(e.setLayerVideo(v2, root + "/media/h264.mp4", &err));
        // Wait for actual video uploads, not an arbitrary number of composition frames:
        // software GPUs may render slowly even though decoding and uploading work correctly.
        // Two uploads also prove playback progresses beyond the first decoded picture.
        QElapsedTimer videoWait;
        videoWait.start();
        uint64_t uploads = 0;
        QSize videoSize;
        while (videoWait.elapsed() < 10000) {
            uploads = e.videoFramesShown(v2);
            videoSize = e.videoPictureSize(v2);
            if (uploads >= 2 && videoSize == QSize(1280, 720)) break;
            QThread::msleep(5); // never hold the engine lock while waiting for the render thread
        }
        std::printf("       %llu video uploads, %dx%d, after %lld ms\n",
                    static_cast<unsigned long long>(uploads), videoSize.width(), videoSize.height(),
                    static_cast<long long>(videoWait.elapsed()));
        std::printf("      frame timing: %s\n", QJsonDocument(e.frameTiming().json()).toJson(QJsonDocument::Compact).constData());
        std::printf("      render loop: %s\n", qPrintable(e.renderLoopSummary()));
        CHECK(uploads >= 2);
        CHECK(videoSize == QSize(1280, 720));
    }
    // Master: full blackout
    {
        e.newProject();
        int c = e.addLayer("white");
        e.setLayerIsf(c, root + "/../isf/generators/SolidColor.fs", &err);
        e.fadeCompositionOpacity(1.0, 0);
        CHECK(waitFrames(4));
        QImage lit = e.grabOutput();
        CHECK(!lit.isNull() && qGray(lit.pixel(lit.width() / 2, lit.height() / 2)) > 240);
        e.fadeCompositionOpacity(0.0, 0);
        CHECK(waitFrames(4));
        QImage dark = e.grabOutput();
        CHECK(!dark.isNull() && qGray(dark.pixel(dark.width() / 2, dark.height() / 2)) < 2);
        e.fadeCompositionOpacity(1.0, 1.0); // fade back up in 1 s
        QThread::msleep(500);
        const double mid = e.compositionOpacity();
        std::printf("       composition opacity at mid-fade: %.2f\n", mid);
        CHECK(mid > 0.1 && mid < 0.9); // on its way (frames of a software GPU come late)
    }
    // Color switches: a parameter that is off keeps its value but is not applied
    {
        e.newProject();
        e.fadeCompositionOpacity(1.0, 0);
        const int w = e.addLayer("white");
        e.setLayerIsf(w, root + "/../isf/generators/SolidColor.fs", &err);
        CHECK(waitFrames(4));
        auto center = [&] {
            const QImage im = e.grabOutput();
            return im.isNull() ? QColor() : QColor(im.pixel(im.width() / 2, im.height() / 2));
        };
        CHECK(center().green() > 240);
        {
            Engine::Lock lk(&e.mutex());
            Layer *l = e.layer(w);
            l->color.remove[1] = 1.0f; // green removed
            l->color.removeOn = false;
        }
        CHECK(waitFrames(4));
        CHECK(center().green() > 240); // switched off: the picture is left alone
        {
            Engine::Lock lk(&e.mutex());
            e.layer(w)->color.removeOn = true;
        }
        CHECK(waitFrames(4));
        CHECK(center().green() < 40 && center().red() > 240);
        {
            Engine::Lock lk(&e.mutex());
            e.layer(w)->color.enabled = false; // the whole section
        }
        CHECK(waitFrames(4));
        CHECK(center().green() > 240);
        {
            Engine::Lock lk(&e.mutex());
            CHECK(std::abs(e.layer(w)->color.remove[1] - 1.0f) < 1e-6); // the value is kept
        }
        // Switches saved with the project
        CHECK(e.saveProject(tmp + "/colorswitch.nyxmap", {}, &err));
        CHECK(e.loadProject(tmp + "/colorswitch.nyxmap", nullptr, &err));
        {
            Engine::Lock lk(&e.mutex());
            Layer *l = e.layer(V + 0);
            CHECK(l && !l->color.enabled && l->color.removeOn && std::abs(l->color.remove[1] - 1.0f) < 1e-6);
        }
        QJsonObject partial = e.layerJson(V + 0); // switches left out: their defaults, on
        QJsonObject params = partial.value("params").toObject();
        for (const QString &k : {QStringLiteral("color/enable"), QStringLiteral("remove/enable")}) params.remove(k);
        partial["params"] = params;
        e.replaceLayerJson(V + 0, partial);
        {
            Engine::Lock lk(&e.mutex());
            CHECK(e.layer(V + 0)->color.enabled && e.layer(V + 0)->color.removeOn);
        }
    }
    } // thread
    if (area("publishing")) {
    // 6. Publishing: GPU readback -> send thread (BGRA, rows top to bottom)
    {
        e.newProject();
        e.fadeCompositionOpacity(1.0, 0);
        e.setCompositionSize(QSize(64, 32));
        e.setViewportSize(e.viewports().first(), QSize(64, 32)); // what is published is the viewport's picture
        QImage img(64, 32, QImage::Format_RGBA8888);
        img.fill(QColor(255, 0, 0));
        for (int y = 16; y < 32; ++y)
            for (int x = 0; x < 64; ++x) img.setPixelColor(x, y, QColor(0, 0, 255));
        img.save(tmp + "/topred.png");
        int li = e.addLayer("img");
        CHECK(e.setLayerImage(li, tmp + "/topred.png", &err));
        {
            Engine::Lock lk(&e.mutex());
            e.layer(li)->mapping.resetCorners();
        }
        // Shared with the send thread, which may still deliver a frame after the tap is removed
        struct TapState {
            std::mutex m;
            CpuFrame last;
            int frames = 0;
        };
        auto tap = std::make_shared<TapState>();
        e.setTestTap([tap](const CpuFrame &f) {
            std::lock_guard<std::mutex> lk(tap->m);
            tap->last = f;
            ++tap->frames;
        });
        CHECK(waitFrames(20));
        // The send thread runs on its own: on a loaded machine it may come later than the frames rendered
        QElapsedTimer sent;
        sent.start();
        while (sent.elapsed() < 5000) {
            {
                std::lock_guard<std::mutex> lk(tap->m);
                if (tap->frames >= 10) break;
            }
            waitFrames(1);
        }
        std::lock_guard<std::mutex> lk(tap->m);
        const CpuFrame &last = tap->last;
        const int frames = tap->frames;
        std::printf("       %d frames received by the send thread\n", frames);
        CHECK(frames >= 10);
        CHECK(last.width == 64 && last.height == 32 && last.stride == 256);
        // Nothing to read the pixels of: the failures above are reported, the other areas still run (returning from
        // here left the engine's threads running while main's objects were destroyed: a crash hid the cause)
        if (last.bgra.size() >= size_t(last.stride) * 32 && last.stride >= 64 * 4) {
            auto px = [&](int x, int y) { const uint8_t *p = last.bgra.data() + y * last.stride + x * 4; return QColor(p[2], p[1], p[0]); };
            std::printf("       top pixel %s, bottom %s\n", qPrintable(px(10, 2).name()), qPrintable(px(10, 29).name()));
            CHECK(px(10, 2) == QColor(255, 0, 0));  // top: red
            CHECK(px(10, 29) == QColor(0, 0, 255)); // bottom: blue
            CHECK(last.timestamp100ns > 0);
        }
    }
    e.setTestTap(nullptr);
    {
        // Settings: disabled by default, Syphon/Spout reported according to platform, JSON round trip
        PublishSettings ps;
        ps[PublishKind::Ndi].enabled = true;
        ps[PublishKind::Ndi].name = "Stage — Main";
        ps[PublishKind::Syphon].enabled = true;
        ps.omtQuality = 50;
        CHECK(PublishSettings::fromJson(ps.toJson()) == ps);
        const quint64 vp = e.mainViewportId(); // each viewport publishes its own picture
        e.setPublishSettings(vp, ps);
        CHECK(waitFrames(3));
        const PublishState syphon = e.publishState(vp, PublishKind::Syphon);
        std::printf("       Syphon: %s\n       NDI: %s\n", qPrintable(syphon.text), qPrintable(e.publishState(vp, PublishKind::Ndi).text));
        CHECK(publishCompiledIn(PublishKind::Syphon) ? syphon.level != PublishState::Unavailable
                                                     : syphon.level == PublishState::Unavailable);
        CHECK(e.publishState(vp, PublishKind::Omt).level == PublishState::Off);
        e.setPublishSettings(vp, PublishSettings());
        CHECK(waitFrames(3));
        CHECK(e.publishState(vp, PublishKind::Ndi).level == PublishState::Off);
    }
    {
        // DeckLink: its settings (the first port by default), the modes, the picture in 4:2:2, a port that is not there
        PublishSettings ps;
        CHECK(ps[PublishKind::DeckLink].name.isEmpty() && !ps[PublishKind::DeckLink].enabled);
        ps[PublishKind::DeckLink].enabled = true;
        ps.decklinkMode = "Hp25";
        CHECK(PublishSettings::fromJson(ps.toJson()) == ps && PublishSettings::fromJson(QJsonObject()) == PublishSettings());
        CHECK(publishKindName(PublishKind::DeckLink) == "DeckLink");
        std::vector<pxs::av::DisplayMode> modes = {{"Hp25", "1080p25", 1920, 1080, 25, false},
                                             {"Hi50", "1080i50", 1920, 1080, 25, true},
                                             {"Hp30", "1080p30", 1920, 1080, 30, false},
                                             {"Hp29", "1080p29.97", 1920, 1080, 30000.0 / 1001, false},
                                             {"hp50", "720p50", 1280, 720, 50, false},
                                             {"4k25", "2160p25", 3840, 2160, 25, false}};
        CHECK(pxs::av::bestMode(modes, 1920, 1080, 25)->key == "Hp25");
        CHECK(pxs::av::bestMode(modes, 1920, 1080, 60)->key == "Hp30"); // the closest rate, a whole one first
        CHECK(pxs::av::bestMode(modes, 1280, 720, 60)->key == "hp50");
        CHECK(pxs::av::bestMode(modes, 1000, 500, 25)->key == "Hp25"); // no such size: 1080
        // The driver is asked for its ports once, not at every look (the interface looks every two seconds): a
        // rescan asks again. Without the SDK or a driver, nothing is asked at all
        {
            const int before = decklink::lookups();
            for (int k = 0; k < 20; ++k) {
                decklink::outputPorts();
                decklink::inputPorts();
                decklink::outputModes(QStringLiteral("no such port"));
            }
            const int asked = decklink::lookups() - before;
            CHECK(asked <= 1);
            decklink::rescan();
            decklink::outputPorts();
            decklink::outputPorts();
            CHECK(decklink::lookups() - before <= asked + 1);
            CHECK(!decklink::compiledIn() || decklink::lookups() - before == asked + 1);
        }
        CHECK(pxs::av::bestMode({}, 1920, 1080, 25) == nullptr);
        // White, black and red (BT.709, video range): Cb Y Cr Y
        auto uyvy = [](QColor c, int h) {
            std::vector<uint8_t> in(2 * 4), out(4);
            for (int x = 0; x < 2; ++x) {
                in[size_t(x * 4)] = uint8_t(c.blue());
                in[size_t(x * 4 + 1)] = uint8_t(c.green());
                in[size_t(x * 4 + 2)] = uint8_t(c.red());
                in[size_t(x * 4 + 3)] = 255;
            }
            pxs::av::bgraToUyvy(in.data(), 8, 2, 1, out.data(), 4);
            (void)h;
            return out;
        };
        auto near = [](const std::vector<uint8_t> &v, std::initializer_list<int> want) {
            size_t i = 0;
            for (int w : want)
                if (std::abs(int(v[i++]) - w) > 1) return false;
            return true;
        };
        CHECK(near(uyvy(Qt::white, 1080), {128, 235, 128, 235}));
        CHECK(near(uyvy(Qt::black, 1080), {128, 16, 128, 16}));
        // (the conversion takes the matrix from the picture's height: one line here is SD, BT.601)
        CHECK(near(uyvy(QColor(255, 0, 0), 1), {90, 82, 240, 82}));
        // No such port (no card, or no driver on the test machine): an error, not a crash
        const quint64 vp = e.mainViewportId();
        ps[PublishKind::DeckLink].name = "p-not-a-port";
        e.setPublishSettings(vp, ps);
        CHECK(waitFrames(3));
        const PublishState st = e.publishState(vp, PublishKind::DeckLink);
        std::printf("       DeckLink: %s (driver %s)\n", qPrintable(st.text),
                    qPrintable(decklink::driverVersion().isEmpty() ? QStringLiteral("none") : decklink::driverVersion()));
        CHECK(decklink::compiledIn() ? st.level == PublishState::Error : st.level == PublishState::Unavailable);
        e.setPublishSettings(vp, PublishSettings());
        CHECK(waitFrames(3));
        CHECK(e.publishState(vp, PublishKind::DeckLink).level == PublishState::Off);
    }
    } // publishing

    if (area("media")) {
    // 7. Media: usage, missing file kept, relink, media bin
    {
        e.newProject();
        // A picture Qt has usually no reader for (OpenEXR): decoded by FFmpeg then, deeper than 8 bits
        {
            const QImage exr = readImageFile(root + "/media/red.exr");
            CHECK(exr.width() == 32 && exr.height() == 16 && exr.depth() > 32);
            const QColor c = exr.pixelColor(16, 8);
            CHECK(c.red() > 250 && c.green() < 5 && c.blue() < 5);
        }
        QFile::copy(root + "/media/h264.mp4", tmp + "/clip.mp4");
        int v = e.addLayer("Clip");
        CHECK(e.setLayerVideo(v, tmp + "/clip.mp4", &err));
        int g = e.addLayer("Mask");
        e.setLayerIsf(g, root + "/../isf/generators/TestPattern.fs", &err);
        int fx = e.addEffect(g, root + "/../isf/effects/Mask.fs", &err);
        CHECK(fx == 0);
        {
            IsfInstance *inst;
            {
                Engine::Lock lk(&e.mutex());
                inst = e.layer(g)->effects[0].get();
            }
            CHECK(e.setIsfImageInput(inst, 1, tmp + "/topred.png", &err));
        }
        e.addBinItems({root + "/media/bars.png", tmp + "/clip.mp4"});
        auto usage = e.mediaUsage();
        CHECK(usage.size() == 3);
        auto find = [&](const QString &p) -> const Engine::MediaRef * {
            for (const auto &r : usage) if (r.path == p) return &r;
            return nullptr;
        };
        const Engine::MediaRef *clip = find(tmp + "/clip.mp4");
        CHECK(clip && clip->video && clip->users == QStringList{"Clip"} && clip->imported && !clip->missing);
        const Engine::MediaRef *mask = find(tmp + "/topred.png");
        CHECK(mask && !mask->video && mask->users.size() == 1 && mask->users[0].contains("Mask"));
        CHECK(e.layersUsingMedia(tmp + "/topred.png") == QList<int>{g});

        // Save, delete the video, reopen: the path is kept and reported
        CHECK(e.saveProject(tmp + "/media.nyxmap", {}, &err));
        e.newProject(); // the video closed (Windows does not move a file that is open)
        CHECK(QFile::rename(tmp + "/clip.mp4", tmp + "/clip_moved.mp4"));
        QString warn;
        CHECK(e.loadProject(tmp + "/media.nyxmap", nullptr, &warn));
        std::printf("       warning: %s\n", qPrintable(warn));
        CHECK(warn.contains("not found"));
        int vi = -1;
        for (int i = 0; i < e.layerCount(); ++i) if (e.layer(i)->name == "Clip") vi = i;
        CHECK(vi >= 0);
        usage = e.mediaUsage();
        clip = find(tmp + "/clip.mp4");
        CHECK(clip && clip->missing && clip->video);
        CHECK(e.layerJson(vi).value("source").toObject().value("type").toString() == "video");
        CHECK(paramOf(e.layerJson(vi), "play_mode").isString()); // its transport's values are kept for when it comes back
        CHECK(e.binItems().size() == 2);
        // Relink: the video comes back, the mapping is kept
        Mapping before = e.layer(vi)->mapping;
        CHECK(e.relinkLayerMedia(vi, tmp + "/clip.mp4", tmp + "/clip_moved.mp4", &err));
        e.relinkBinItem(tmp + "/clip.mp4", tmp + "/clip_moved.mp4");
        CHECK(e.layer(vi)->type == SourceType::Video && e.layer(vi)->error.isEmpty());
        CHECK(e.layer(vi)->mapping == before);
        CHECK(paramOf(e.layerJson(vi), "play_mode").isString() && e.layer(vi)->extraParams.isEmpty());
        e.layer(vi)->extraParams = QJsonObject{{"speed", -1.0}}; // kept from a missing file: not for another media
        CHECK(e.setLayerImage(vi, root + "/media/bars.png", &err) && e.layer(vi)->extraParams.isEmpty());
        CHECK(e.binItems().contains(tmp + "/clip_moved.mp4"));
        QFile::remove(tmp + "/clip_moved.mp4");
        // Replace an ISF generator (Media Bin): every layer using it takes the other shader, values kept by name
        {
            QFile::remove(tmp + "/genA.fs");
            QFile::remove(tmp + "/genB.fs");
            CHECK(QFile::copy(root + "/../isf/generators/SolidColor.fs", tmp + "/genA.fs"));
            CHECK(QFile::copy(root + "/../isf/generators/SolidColor.fs", tmp + "/genB.fs"));
            const quint64 id1 = e.layer(e.addLayer("Solid 1"))->id, id2 = e.layer(e.addLayer("Solid 2"))->id;
            const int s1i = e.indexOfId(id1), s2 = e.indexOfId(id2);
            const bool solidsLoaded = e.setLayerIsf(s1i, tmp + "/genA.fs", &err) && e.setLayerIsf(s2, tmp + "/genA.fs", &err);
            if (!solidsLoaded) std::printf("      ISF load failed: \"%s\" (layers %d and %d, threaded %d)\n", qPrintable(err), s1i, s2, int(e.isThreaded()));
            CHECK(solidsLoaded);
            if (!solidsLoaded) return 1; // what follows reads these layers
            {
                Engine::Lock lk(&e.mutex());
                e.layer(s1i)->generator->inputs()[0].cValue[0] = 0.25f;
            }
            const QList<int> users = e.layersUsingMedia(tmp + "/genA.fs");
            CHECK(users.size() == 2);
            for (int i : users) CHECK(e.relinkLayerMedia(i, tmp + "/genA.fs", tmp + "/genB.fs", &err));
            CHECK(e.layersUsingMedia(tmp + "/genA.fs").isEmpty() && e.layersUsingMedia(tmp + "/genB.fs").size() == 2);
            for (int i : users) {
                const QString sp = e.layer(i)->sourcePath;
                CHECK(e.layer(i)->type == SourceType::Isf && sp == QDir::cleanPath(tmp + "/genB.fs"));
            }
            CHECK(e.layer(s1i)->generator->inputs()[0].cValue[0] == 0.25f); // its value kept
            // A generator replaced by an image: the layer becomes an image layer
            CHECK(e.relinkLayerMedia(s2, tmp + "/genB.fs", root + "/media/bars.png", &err));
            CHECK(e.layer(s2)->type == SourceType::Image);
            // An effect is not a generator: refused, the layer keeps its shader
            CHECK(!e.relinkLayerMedia(s1i, tmp + "/genB.fs", root + "/../isf/effects/Mask.fs", &err));
            CHECK(e.layer(s1i)->sourcePath == QDir::cleanPath(tmp + "/genB.fs"));
        }
        // A snapshot, a preset and the project name the Media Bin's item, never the file: the item given another file
        // (Replace…), they have it without being touched
        {
            e.newProject();
            const QString fileA = tmp + "/linkA.mp4", fileB = tmp + "/linkB.mp4";
            QFile::remove(fileA);
            QFile::remove(fileB);
            CHECK(QFile::copy(root + "/media/h264.mp4", fileA) && QFile::copy(root + "/media/h264.mp4", fileB));
            const quint64 clip = e.layerId(e.addLayer("Linked"));
            CHECK(e.setLayerVideo(e.indexOfId(clip), fileA, &err));
            auto sourceOf = [&](const QJsonArray &layers) {
                for (const QJsonValue &v : layers)
                    if (v.toObject().value("id").toString().toULongLong() == clip) return v.toObject().value("source").toObject();
                return QJsonObject();
            };
            Engine::Snapshot held;
            held.name = "Held";
            held.fade = 0;
            held.layers = e.captureLayers();
            const int si = e.addSnapshot(held);
            Engine::Preset part;
            part.name = "Source";
            part.fade = 0;
            part.categories[QStringLiteral("%1:%2").arg(clip).arg(int(Engine::PartSource))] =
                QJsonObject{{"source", e.layerJson(e.indexOfId(clip)).value("source")}};
            const int pi = e.addPreset(part);
            auto presetSource = [&] { return e.preset(pi).categories.begin().value().toObject().value("source").toObject(); };
            // Given with their paths (what the interface and a recall read)
            CHECK(sourceOf(e.snapshot(si).layers).value("path").toString() == fileA);
            CHECK(presetSource().value("path").toString() == fileA);
            const quint64 item = e.mediaId(fileA);
            CHECK(item && e.mediaPath(item) == fileA && e.mediaId(fileA) == item);

            // Replaced in the Media Bin: the layer shows the other file, the snapshot and the preset name it too
            CHECK(e.relinkLayerMedia(e.indexOfId(clip), fileA, fileB, &err));
            e.relinkBinItem(fileA, fileB);
            CHECK(e.mediaPath(item) == fileB);
            CHECK(sourceOf(e.snapshot(si).layers).value("path").toString() == fileB);
            CHECK(presetSource().value("path").toString() == fileB);
            e.recallSnapshot(si);
            CHECK(waitFrames(3));
            {
                Engine::Lock lk(&e.mutex());
                const Layer *l = e.layer(e.indexOfId(clip));
                CHECK(l && l->type == SourceType::Video && l->sourcePath == fileB && l->error.isEmpty());
            }
            CHECK(e.snapshotMatches(e.snapshot(si).id));

            // A file only a snapshot names: listed in the Media Bin, and replaced there
            CHECK(e.setLayerImage(e.indexOfId(clip), root + "/media/bars.png", &err));
            bool listed = false;
            for (const auto &r : e.mediaUsage())
                listed |= r.path == fileB && r.video && r.users.size() == 2 && r.users[0].contains("Held");
            CHECK(listed);
            CHECK(e.layersUsingMedia(fileB).isEmpty());
            e.relinkBinItem(fileB, fileA);
            CHECK(sourceOf(e.snapshot(si).layers).value("path").toString() == fileA);
            e.recallSnapshot(si);
            CHECK(waitFrames(3));
            {
                Engine::Lock lk(&e.mutex());
                const Layer *l = e.layer(e.indexOfId(clip));
                CHECK(l && l->type == SourceType::Video && l->sourcePath == fileA && l->error.isEmpty());
            }
            e.recallPreset(pi);
            CHECK(waitFrames(3));
            {
                Engine::Lock lk(&e.mutex());
                const Layer *l = e.layer(e.indexOfId(clip));
                CHECK(l && l->type == SourceType::Video && l->sourcePath == fileA);
            }

            // In the project file: the file's place is written once, in the Media Bin; the layer, the snapshot and the
            // preset name its item. An item nothing names any more is not written.
            e.mediaId(tmp + "/nobody.mov");
            CHECK(e.saveProject(tmp + "/linked.nyxmap", {}, &err));
            QFile saved(tmp + "/linked.nyxmap");
            CHECK(saved.open(QIODevice::ReadOnly));
            const QByteArray text = saved.readAll();
            saved.close();
            const QJsonObject root_ = QJsonDocument::fromJson(text).object();
            CHECK(text.count("linkA.mp4") == 2 && !text.contains("nobody.mov")); // its path and its relative path
            QJsonObject savedItem;
            for (const QJsonValue &v : root_.value("media").toArray())
                if (v.toObject().value("path").toString() == fileA) savedItem = v.toObject();
            CHECK(savedItem.value("id").toString().toULongLong() == item && savedItem.value("relative_path").toString() == "linkA.mp4");
            const QJsonObject savedSnapshot = sourceOf(root_.value("snapshots").toArray()[0].toObject().value("layers").toArray());
            CHECK(savedSnapshot.value("media").toString().toULongLong() == item && !savedSnapshot.contains("path"));
            const QJsonObject savedLayer = sourceOf(root_.value("layers").toArray());
            CHECK(savedLayer.value("media").toString().toULongLong() == item && !savedLayer.contains("path"));

            // Read again: the same links; the file moved meanwhile is replaced once, for all of them
            e.newProject();
            QString warn;
            CHECK(e.loadProject(tmp + "/linked.nyxmap", nullptr, &warn) && warn.isEmpty());
            CHECK(e.mediaPath(item) == fileA && e.snapshotCount() == 1 && e.presetCount() == 1);
            CHECK(sourceOf(e.snapshot(0).layers).value("path").toString() == fileA);
            CHECK(e.preset(0).categories.begin().value().toObject().value("source").toObject().value("path").toString() == fileA);
            {
                Engine::Lock lk(&e.mutex());
                const Layer *l = e.layer(e.indexOfId(clip));
                CHECK(l && l->type == SourceType::Video && l->sourcePath == fileA && l->error.isEmpty());
            }
            for (int i : e.layersUsingMedia(fileA)) CHECK(e.relinkLayerMedia(i, fileA, fileB, &err));
            e.relinkBinItem(fileA, fileB);
            CHECK(sourceOf(e.snapshot(0).layers).value("path").toString() == fileB);
            CHECK(e.snapshotMatches(e.snapshot(0).id));
            // The items as they were (the undo of a replacement)
            auto items = e.mediaItems();
            for (auto &m : items) if (m.id == item) m.path = fileA;
            e.setMediaItems(items);
            CHECK(sourceOf(e.snapshot(0).layers).value("path").toString() == fileA);
            e.newProject();
            CHECK(e.mediaItems().empty());
        }
        VideoDecoder::Info info;
        CHECK(VideoDecoder::probe(root + "/media/prores.mov", &info) && info.width == 1920 && info.codec == "prores");
    }
    } // media

    if (area("sound")) {
    // --- Sound: audio layer, sound of a video layer, synchronized with the playhead. Not on the CI's macOS virtual
    // machine (named "Apple Paravirtual device" by Metal, "Apple Software Renderer" by the old OpenGL renderer): three shared cores, its
    // timings mean nothing there. The test never ran on it: it was skipped under the old name.
    if (e.gpuRenderer().contains(QLatin1String("Apple Software Renderer")) || e.gpuRenderer().contains(QLatin1String("Paravirtual"), Qt::CaseInsensitive)) {
        std::printf("SKIP sound timings: %s\n", qPrintable(e.gpuRenderer()));
    } else {
        CHECK(e.startAudio(QString(), &err, true)); // null device: no sound card, but the callback runs in real time
        std::mutex capMutex;
        std::vector<float> cap; // last second of mixed output (stereo)
        std::atomic<long long> tapFrames{0};
        QElapsedTimer tapClock;
        tapClock.start();
        e.audioOutput().setTap([&](const float *s, int n) {
            tapFrames += n;
            std::lock_guard<std::mutex> lk(capMutex);
            cap.insert(cap.end(), s, s + size_t(n) * 2);
            const size_t keep = 48000 * 2;
            if (cap.size() > keep) cap.erase(cap.begin(), cap.begin() + long(cap.size() - keep));
        });
        auto last = [&](double seconds) { // left channel of the last `seconds`
            std::lock_guard<std::mutex> lk(capMutex);
            const size_t n = std::min(cap.size() / 2, size_t(seconds * 48000));
            std::vector<float> l(n);
            for (size_t i = 0; i < n; ++i) l[i] = cap[cap.size() - 2 * n + 2 * i];
            return l;
        };
        auto rms = [](const std::vector<float> &v) {
            double a = 0;
            for (float x : v) a += double(x) * x;
            return v.empty() ? 0.0 : std::sqrt(a / double(v.size()));
        };
        auto freq = [](const std::vector<float> &v) { // zero crossings
            int z = 0;
            for (size_t i = 1; i < v.size(); ++i) z += (v[i - 1] < 0) != (v[i] < 0);
            return v.empty() ? 0.0 : z / 2.0 / (double(v.size()) / 48000);
        };
        auto settle = [](int ms) { QThread::msleep(ms); };
        // Waits (up to 2 s) for a condition on the output: robust on slow machines where frames are late
        auto waitFor = [&](const std::function<bool()> &ok) {
            QElapsedTimer t;
            t.start();
            while (!ok() && t.elapsed() < 2000) QThread::msleep(50);
            return ok();
        };
        auto silent = [&] { return waitFor([&] { return rms(last(0.1)) < 1e-4; }); };
        auto tone = [&](double hz, double tol) {
            return waitFor([&] { return std::abs(freq(last(0.15)) - hz) < tol && rms(last(0.15)) > 0.05; });
        };

        const int a = e.addLayer("Tone");
        CHECK(e.setLayerAudio(a, root + "/media/tone.wav", &err));
        CHECK(e.layer(a)->type == SourceType::Audio && e.layer(a)->audio && std::abs(e.layer(a)->duration() - 4.0) < 0.05);
        CHECK(tone(440, 15));
        CHECK(waitFor([&]{return e.audioOutput().spectrum().band(400,480)>.15f;}));
        CHECK(e.audioOutput().spectrum().band(6000,16000)<.01f);
        Interaction audioBand=Interaction::made(InteractionSource::Audio);
        audioBand.audioLow=400;audioBand.audioHigh=480;audioBand.path="opacity";
        audioBand.filters={InteractionStage::remap(0,1,.2,.8)};
        CHECK(e.setParameter(0,"opacity",.05)); // outside either expected range: missing routing cannot pass
        const auto audioMapping=e.addInteraction(audioBand);
        Interaction duplicateBand=audioBand;duplicateBand.holder=e.layerId(e.addLayer("Band mapping target",e.layerCount()));
        CHECK(e.setParameter(duplicateBand.holder,"opacity",.05));
        e.addInteraction(duplicateBand);
        // This area uses Engine::start(): only the render thread steps interactions.
        // Wait for the observable result, not an arbitrary sleep or renderFrame()
        // (the latter deliberately does nothing while the render thread is running).
        CHECK(waitFor([&]{const double v=e.parameterValue(0,"opacity").toDouble();return v>.28 && v<=.8;}));
        CHECK(waitFor([&]{const double v=e.parameterValue(duplicateBand.holder,"opacity").toDouble();return v>.28 && v<=.8;}));
        for(auto it:e.interactions())if(it.id==audioMapping){it.audioLow=6000;it.audioHigh=16000;CHECK(e.setInteraction(it));}
        CHECK(waitFor([&]{const double v=e.parameterValue(0,"opacity").toDouble();return v>=.2 && v<.22;}));
        CHECK(e.parameterValue(duplicateBand.holder,"opacity").toDouble()>.28); // changing one route leaves its former duplicate intact
        e.setInteractions({});e.setParameter(0,"opacity",1.);
        e.removeLayer(e.indexOfId(duplicateBand.holder));
        settle(400); // let the stream settle before measuring the synchronization
        double worst = 0;
        for (int k = 0; k < 20; ++k) {
            worst = std::max(worst, std::abs(e.layer(a)->audio->syncError()));
            QThread::msleep(50);
        }
        // The test sound card is clocked in software: on an overloaded machine (CI) it runs late, as a real card
        // would during dropouts. A real card is clocked by its quartz (within a few ppm).
        const double cardSpeed = double(tapFrames) / 48000.0 / (tapClock.nsecsElapsed() / 1e9); // since the start
        const bool accurateCard = std::abs(cardSpeed - 1.0) < 0.005;
        std::printf("      worst sync error over 1 s: %.1f ms (test sound card speed %.4f)\n", worst * 1000, cardSpeed);
        // Accurate clock: within 12 ms. Late clock: below the realignment threshold (40 ms), far under the
        // lip-sync detectability threshold (about 45 ms ahead / 125 ms behind, ITU-R BT.1359).
        CHECK(worst < (accurateCard ? 0.012 : 0.045));

        e.seekLayer(a, 3.0); // the sound follows the playhead
        CHECK(tone(880, 20));
        e.seekLayer(a, 0.5);
        CHECK(tone(440, 15));

        e.setLayerPlaying(a, false); // pause: silence, the position stays put
        CHECK(silent());
        double paused;
        {
            Engine::Lock lk(&e.mutex());
            paused = e.layer(a)->position();
        }
        settle(200);
        {
            Engine::Lock lk(&e.mutex());
            CHECK(std::abs(e.layer(a)->position() - paused) < 1e-9);
        }
        e.setLayerPlaying(a, true);
        waitFor([&] { return rms(last(0.2)) > 0.2; });
        settle(100);
        const double full = rms(last(0.2));
        CHECK(full > 0.2);

        e.setLayerVolume(a, 0.5f);
        waitFor([&] { return std::abs(rms(last(0.2)) / full - 0.5) < 0.05; });
        const double half = rms(last(0.2));
        std::printf("      volume 0.5: rms ratio %.3f\n", half / full);
        CHECK(std::abs(half / full - 0.5) < 0.05);
        e.setLayerVolume(a, 1.0f);
        e.setLayerMuted(a, true);
        CHECK(silent());
        e.setLayerMuted(a, false);
        {
            Engine::Lock lk(&e.mutex());
            e.layer(a)->enabled = false; // layer off = no sound either
        }
        CHECK(silent());
        {
            Engine::Lock lk(&e.mutex());
            e.layer(a)->enabled = true;
        }
        e.setAudioVolume(0.0f); // master
        CHECK(silent());
        e.setAudioVolume(1.0f);
        CHECK(waitFor([&] { return rms(last(0.2)) > 0.2; }));

        // Loop: across the end of the file, no gap and no resync
        e.seekLayer(a, 3.6);
        settle(250);
        const int resyncs = e.layer(a)->audio->resyncCount();
        settle(500); // wraps around at 4 s
        std::vector<float> wrapped = last(0.5);
        double minRms = 1;
        for (size_t k = 0; k + 2400 <= wrapped.size(); k += 2400)
            minRms = std::min(minRms, rms(std::vector<float>(wrapped.begin() + long(k), wrapped.begin() + long(k + 2400))));
        CHECK(minRms > 0.2);
        CHECK(e.layer(a)->audio->resyncCount() == resyncs);
        CHECK(std::abs(freq(last(0.1)) - 440) < 20);

        // Speed: tape-style, the pitch follows
        {
            Engine::Lock lk(&e.mutex());
            e.layer(a)->speed = 1.5;
        }
        e.seekLayer(a, 0.2);
        CHECK(tone(660, 25));
        {
            Engine::Lock lk(&e.mutex());
            e.layer(a)->speed = 1.0;
        }

        // Save / load
        const QJsonObject j = e.layerJson(a);
        CHECK(j.value("source").toObject().value("type").toString() == "audio");
        CHECK(paramOf(j, "volume").isDouble() && paramOf(j, "mute").isBool());

        // Video with a sound track
        e.removeLayer(a);
        CHECK(silent());
        const int v = e.addLayer("AV");
        CHECK(e.setLayerVideo(v, root + "/media/av.mp4", &err));
        CHECK(e.layer(v)->video && e.layer(v)->audio);
        CHECK(tone(660, 20));
        settle(500);
        CHECK(std::abs(e.layer(v)->audio->syncError()) < 0.045);
        const int nv = e.addLayer("Silent video");
        CHECK(e.setLayerVideo(nv, root + "/media/h264.mp4", &err));
        CHECK(!e.layer(nv)->audio); // no audio track: no stream
        e.removeLayer(nv);

        // Media bin
        e.addBinItems({root + "/media/tone.wav"});
        bool sawAudio = false;
        for (const auto &r : e.mediaUsage()) sawAudio |= r.path.endsWith("tone.wav") && r.audio && !r.video;
        CHECK(sawAudio);
        e.removeBinItem(root + "/media/tone.wav");
        AudioStream::Info ai;
        CHECK(AudioStream::probe(root + "/media/tone.wav", &ai) && ai.sampleRate == 44100 && ai.channels == 1);
        CHECK(!AudioStream::probe(root + "/media/h264.mp4", &ai));

        // The audio callback takes no lock: streams added and removed from another thread while it mixes, and
        // streams seeking all the time, never stop it (it keeps its pace) and nothing is used after removal
        {
            AudioOutput out;
            CHECK(out.start(QString(), &err, true));
            std::atomic<long long> mixed{0};
            out.setTap([&](const float *, int n) { mixed += n; });
            std::vector<std::shared_ptr<AudioStream>> streams;
            for (int k = 0; k < 4; ++k) {
                auto st = std::make_shared<AudioStream>();
                CHECK(st->open(root + "/media/tone.wav", AudioOutput::kSampleRate, &err));
                streams.push_back(st);
            }
            QElapsedTimer t;
            t.start();
            uint64_t id = 1;
            int cycles = 0;
            while (t.elapsed() < 1500) {
                for (auto &st : streams) {
                    // A new timeline id each time: the callback asks its stream to seek
                    st->setTransport(double(cycles % 7) * 0.3, true, 1.0, Timeline{}, ++id, 1.0f);
                    out.addStream(st);
                }
                QThread::msleep(3);
                for (auto &st : streams) out.removeStream(st.get());
                ++cycles;
            }
            const double expected = t.elapsed() / 1000.0 * AudioOutput::kSampleRate;
            // The loop's sleeps are as long as the machine's timer lets them be (15 ms on a Windows runner: fewer turns)
            std::printf("      callback test: %d add/remove turns, mixed %.0f%% of the time asked\n", cycles, 100.0 * double(mixed.load()) / expected);
            CHECK(cycles > 20 && double(mixed.load()) > expected * 0.8); // the callback kept its pace
            for (auto &st : streams) st->close(); // removed: closing cannot race the callback
            out.setTap(nullptr);
            out.stop();
        }

        // --- Play modes (the video with sound of the previous test is muted meanwhile)
        e.setLayerMuted(v, true);
        { // Video ping-pong: the backward leg delivers the frames in reverse order (across GOPs)
            VideoDecoder d;
            CHECK(d.open(root + "/media/index.mp4", &err));
            Timeline tl;
            tl.mode = Timeline::PingPong;
            d.setTimeline(tl);
            d.seek(0);
            std::vector<uint8_t> buf;
            int w = 0, h = 0, wrong = 0, missing = 0;
            const double dt = 1.0 / 25, span = 2.0;
            for (int k = 0; k < 150; ++k) { // forward, backward, forward again
                const double t = k * dt + dt / 2;
                QElapsedTimer tm;
                tm.start();
                bool got = false;
                while (!(got = d.fetchRgba(t, buf, &w, &h)) && tm.elapsed() < 3000) QThread::msleep(1);
                if (!got) {
                    ++missing;
                    continue;
                }
                const double x = std::fmod(t, 2 * span);
                const int expected = x < span ? int(x / dt) : std::min(49, int((2 * span - x) / dt));
                const int r = buf[size_t((h / 2) * w + w / 2) * 4];
                const int frame = int(std::lround((r * 219.0 / 255.0 + 16.0 - 20.0) / 4.0));
                if (std::abs(frame - expected) > 1) {
                    if (wrong < 5) std::printf("      t=%.2f frame %d expected %d\n", t, frame, expected);
                    ++wrong;
                }
            }
            CHECK(missing == 0);
            CHECK(wrong == 0);
        }
        { // Sound in ping-pong: backwards after the end (880 Hz part), then the start (440 Hz), no resync at the turns
            const int p = e.addLayer("Ping-pong");
            CHECK(e.setLayerAudio(p, root + "/media/tone.wav", &err));
            e.setLayerPlayMode(p, PlayMode::PingPong);
            e.seekLayer(p, 3.5);
            CHECK(tone(880, 20));
            settle(200);
            const int resyncs = e.layer(p)->audio->resyncCount();
            QElapsedTimer t;
            t.start();
            double minRms = 1;
            while (t.elapsed() < 1000) { // the turn at 4 s
                minRms = std::min(minRms, rms(last(0.05)));
                QThread::msleep(40);
            }
            double phase;
            {
                Engine::Lock lk(&e.mutex());
                phase = e.layer(p)->clock;
                CHECK(e.layer(p)->position() > 2.5 && e.layer(p)->position() < 3.9); // on the way back
            }
            std::printf("      ping-pong clock %.2f, min rms %.3f\n", phase, minRms);
            CHECK(minRms > 0.2);
            CHECK(std::abs(freq(last(0.15)) - 880) < 20);
            CHECK(tone(440, 15)); // backwards below 2 s
            CHECK(e.layer(p)->audio->resyncCount() == resyncs);
            e.removeLayer(p);
        }
        { // Negative speed, video: backwards from 1 s, then the loop goes on backwards from the end
            VideoDecoder d;
            CHECK(d.open(root + "/media/index.mp4", &err));
            Timeline tl;
            tl.mode = Timeline::Loop;
            tl.origin = 1.0;
            tl.dir = -1;
            d.setTimeline(tl);
            d.seek(0);
            tl.duration = 2.0;
            std::vector<uint8_t> buf;
            int w = 0, h = 0, wrong = 0, missing = 0;
            const double dt = 1.0 / 25;
            for (int k = 0; k < 120; ++k) {
                const double c = k * dt + dt / 2;
                QElapsedTimer tm;
                tm.start();
                bool got = false;
                while (!(got = d.fetchRgba(c, buf, &w, &h)) && tm.elapsed() < 3000) QThread::msleep(1);
                if (!got) {
                    ++missing;
                    continue;
                }
                const int expected = std::min(49, int(tl.position(c) / dt));
                const int r = buf[size_t((h / 2) * w + w / 2) * 4];
                const int frame = int(std::lround((r * 219.0 / 255.0 + 16.0 - 20.0) / 4.0));
                if (std::abs(frame - expected) > 1) {
                    if (wrong < 5) std::printf("      reverse c=%.2f frame %d expected %d\n", c, frame, expected);
                    ++wrong;
                }
            }
            CHECK(missing == 0);
            CHECK(wrong == 0);
        }
        { // Negative speed, sound: backwards (880 Hz part, then 440 Hz), across 0 in Loop, then forwards again
            const int r = e.addLayer("Reverse");
            CHECK(e.setLayerAudio(r, root + "/media/tone.wav", &err));
            {
                // Backwards from its start: round to its end (Loop). Under the lock: the render thread, playing it
                // already, would otherwise move it off its start in between
                Engine::Lock lk(&e.mutex());
                e.seekLayer(r, 0);
                e.setLayerSpeed(r, -1.0);
                CHECK(e.layer(r)->dir == -1 && e.layer(r)->position() > 3.9);
            }
            e.seekLayer(r, 2.8);
            CHECK(tone(880, 20));
            CHECK(tone(440, 15)); // below 2 s, backwards
            double p1, p2;
            {
                Engine::Lock lk(&e.mutex());
                p1 = e.layer(r)->position();
            }
            settle(300);
            {
                Engine::Lock lk(&e.mutex());
                p2 = e.layer(r)->position();
            }
            std::printf("      backwards: %.2f -> %.2f\n", p1, p2);
            CHECK(p2 < p1 - 0.2);
            e.seekLayer(r, 0.3); // Loop: after 0, backwards from the end (880 Hz)
            CHECK(tone(440, 15));
            settle(100);
            const int resyncs = e.layer(r)->audio->resyncCount();
            CHECK(tone(880, 20));
            std::printf("      resyncs over the wrap: %d\n", e.layer(r)->audio->resyncCount() - resyncs);
#ifdef Q_OS_WIN
            // miniaudio's null device on Windows paces its callbacks with the system's coarse timer (about 15 ms):
            // the backwards wrap may be caught once there; a real device calls back on time
            CHECK(e.layer(r)->audio->resyncCount() - resyncs <= 1);
#else
            CHECK(e.layer(r)->audio->resyncCount() == resyncs); // the wrap is seamless
#endif
            // Direction change keeps the position
            e.seekLayer(r, 2.5);
            settle(150);
            double before, after;
            {
                Engine::Lock lk(&e.mutex());
                before = e.layer(r)->position();
            }
            e.setLayerSpeed(r, 1.0);
            {
                Engine::Lock lk(&e.mutex());
                after = e.layer(r)->position();
                CHECK(e.layer(r)->dir == 1);
            }
            CHECK(std::abs(after - before) < 0.05);
            settle(400);
            {
                Engine::Lock lk(&e.mutex());
                CHECK(e.layer(r)->position() > after + 0.25);
            }
            CHECK(waitFor([&] { return rms(last(0.1)) > 0.2; }));
            // One-shot backwards: stops at the start
            e.setLayerPlayMode(r, PlayMode::OneShot);
            e.setLayerSpeed(r, -2.0);
            e.seekLayer(r, 0.4);
            CHECK(waitFor([&] {
                Engine::Lock lk(&e.mutex());
                return !e.layer(r)->playing;
            }));
            {
                Engine::Lock lk(&e.mutex());
                CHECK(e.layer(r)->position() < 1e-6);
            }
            CHECK(paramOf(e.layerJson(r), "speed").toDouble() == -2.0);
            e.removeLayer(r);
        }
        { // In / out points, video: the loop stays within [0.4, 1.2] s, frame by frame
            VideoDecoder d;
            CHECK(d.open(root + "/media/index.mp4", &err));
            Timeline tl;
            tl.mode = Timeline::Loop;
            tl.in = 0.4;
            tl.out = 1.2;
            tl.origin = 0.4;
            d.setTimeline(tl);
            d.seek(0);
            tl.duration = 2.0;
            std::vector<uint8_t> buf;
            int w = 0, h = 0, wrong = 0, missing = 0, outside = 0;
            const double dt = 1.0 / 25;
            for (int k = 0; k < 60; ++k) { // 3 loops of 0.8 s
                const double c = k * dt + dt / 2;
                QElapsedTimer tm;
                tm.start();
                bool got = false;
                while (!(got = d.fetchRgba(c, buf, &w, &h)) && tm.elapsed() < 3000) QThread::msleep(1);
                if (!got) {
                    ++missing;
                    continue;
                }
                const int expected = int(tl.position(c) / dt);
                const int r = buf[size_t((h / 2) * w + w / 2) * 4];
                const int frame = int(std::lround((r * 219.0 / 255.0 + 16.0 - 20.0) / 4.0));
                if (frame < 10 - 1 || frame > 29 + 1) ++outside;
                if (std::abs(frame - expected) > 1) {
                    if (wrong < 5) std::printf("      in/out c=%.2f frame %d expected %d\n", c, frame, expected);
                    ++wrong;
                }
            }
            CHECK(missing == 0);
            CHECK(wrong == 0 && outside == 0);
        }
        { // In / out points, sound: loop over [1.5, 2.5] s straddling the 440 / 880 Hz change, seamless
            const int a2 = e.addLayer("Range");
            CHECK(e.setLayerAudio(a2, root + "/media/tone.wav", &err));
            e.setLayerInOut(a2, 1.5, 2.5);
            {
                Engine::Lock lk(&e.mutex());
                CHECK(e.layer(a2)->position() >= 1.5 - 1e-9 && e.layer(a2)->position() <= 2.5 + 1e-9);
            }
            e.seekLayer(a2, 1.6);
            CHECK(tone(440, 15));
            settle(150);
            const int resyncs = e.layer(a2)->audio->resyncCount();
            bool saw880 = false, saw440After = false, outside = false;
            double minRms = 1;
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 1800) { // more than one loop
                double pos;
                {
                    Engine::Lock lk(&e.mutex());
                    pos = e.layer(a2)->position();
                }
                outside |= pos < 1.5 - 1e-6 || pos > 2.5 + 1e-6;
                const double f = freq(last(0.08));
                if (std::abs(f - 880) < 30) saw880 = true;
                if (saw880 && std::abs(f - 440) < 20) saw440After = true; // back to the in point
                minRms = std::min(minRms, rms(last(0.05)));
                QThread::msleep(40);
            }
            CHECK(!outside);
            CHECK(saw880 && saw440After);
            CHECK(minRms > 0.2);
            CHECK(e.layer(a2)->audio->resyncCount() == resyncs);
            // One-shot stops at the out point; backwards, at the in point
            e.setLayerPlayMode(a2, PlayMode::OneShot);
            e.seekLayer(a2, 2.3);
            e.setLayerPlaying(a2, true);
            CHECK(waitFor([&] {
                Engine::Lock lk(&e.mutex());
                return !e.layer(a2)->playing;
            }));
            {
                Engine::Lock lk(&e.mutex());
                CHECK(std::abs(e.layer(a2)->position() - 2.5) < 1e-6);
            }
            e.setLayerSpeed(a2, -1.0);
            e.setLayerPlaying(a2, true); // at its end: starts again from the out point, backwards
            CHECK(waitFor([&] {
                Engine::Lock lk(&e.mutex());
                return !e.layer(a2)->playing;
            }));
            {
                Engine::Lock lk(&e.mutex());
                CHECK(std::abs(e.layer(a2)->position() - 1.5) < 1e-6);
            }
            const QJsonObject j = e.layerJson(a2);
            CHECK(std::abs(paramOf(j, "in").toDouble() - 1.5) < 1e-9 && std::abs(paramOf(j, "out").toDouble() - 2.5) < 1e-9);
            CHECK(e.setLayerAudio(a2, root + "/media/tone.wav", &err)); // a new media is played whole
            CHECK(e.layer(a2)->inPoint == 0 && e.layer(a2)->outPoint < 0);
            CHECK(paramOf(e.layerJson(a2), "out").toDouble() == -1.0); // to its end, whatever its length
            {
                Engine::Lock lk(&e.mutex());
                const Parameter *in = e.layer(a2)->parameter("in");
                CHECK(in && !in->animatable() && in->info().ramp == ParamInfo::Ramp::Cut); // each change repositions the media
            }
            e.removeLayer(a2);
        }
        { // Stop: black and silent at the end; One-shot: last frame kept
            const int s1 = e.addLayer("Stop");
            CHECK(e.setLayerVideo(s1, root + "/media/av.mp4", &err));
            e.setLayerPlayMode(s1, PlayMode::Stop);
            e.seekLayer(s1, 3.7);
            CHECK(waitFor([&] {
                Engine::Lock lk(&e.mutex());
                return e.layer(s1)->ended;
            }));
            settle(100);
            {
                const quint64 sid = e.layerId(s1);
                const bool shown = e.layerPicture(sid, Engine::LayerPicture::Final) != nullptr; // the render thread needs the mutex
                Engine::Lock lk(&e.mutex());
                CHECK(!e.layer(s1)->playing && !shown);
            }
            CHECK(silent());
            e.setLayerPlayMode(s1, PlayMode::OneShot);
            e.seekLayer(s1, 3.7);
            e.setLayerPlaying(s1, true);
            CHECK(waitFor([&] {
                Engine::Lock lk(&e.mutex());
                return !e.layer(s1)->playing;
            }));
            settle(100);
            {
                const bool shown = e.layerPicture(e.layerId(s1), Engine::LayerPicture::Final) != nullptr;
                Engine::Lock lk(&e.mutex());
                CHECK(!e.layer(s1)->ended && shown);
            }
            CHECK(paramOf(e.layerJson(s1), "play_mode").toString() == "oneshot");
            // Default mode (preference) given to a newly loaded video
            e.setDefaultPlayMode(PlayMode::PingPong);
            CHECK(e.setLayerVideo(s1, root + "/media/h264.mp4", &err));
            CHECK(e.layer(s1)->mode == PlayMode::PingPong);
            e.setDefaultPlayMode(PlayMode::Loop);
            e.removeLayer(s1);
        }
        std::printf("      frame timing: %s\n", QJsonDocument(e.frameTiming().json()).toJson(QJsonDocument::Compact).constData());
        std::printf("      render loop: %s\n", qPrintable(e.renderLoopSummary()));
        e.setLayerMuted(v, false);

        e.removeLayer(e.layerCount() > v ? v : 0);
        e.audioOutput().setTap(nullptr);
        e.stopAudio();
    }
    } // sound

    e.stop();
    CHECK(!e.isThreaded());
    } // threaded
    e.renderFrame(); // back to manual mode
    CHECK(!e.grabOutput().isNull());

    if (area("timecode")) {
    // The device defaults belong to a new project. Reopening one honors removals.
    {
        const auto outputs = e.dmxOutputs();
        CHECK(outputs.size() == 2 && outputs[0].protocol == pxs::dmx::Protocol::ArtNet && outputs[0].enabled &&
              outputs[1].protocol == pxs::dmx::Protocol::Sacn && outputs[1].enabled);
        // The devices made by hand: an OSC device and a MIDI device NyxMap (see default_devices.cpp); the ones found on the
        // network (OSCQuery, Bonjour) depend on the machine
        auto ownDevices = [&] {
            std::vector<const pxs::devices::Device *> own;
            for (const auto *d : e.devices().all())
                if (d->manual) own.push_back(d);
            return own;
        };
        const auto devices = ownDevices();
        CHECK(devices.size() == 2 &&
              std::any_of(devices.begin(), devices.end(), [](const auto *d) { return d->kind == pxs::devices::Kind::Osc; }) &&
              std::any_of(devices.begin(), devices.end(), [](const auto *d) { return d->kind == pxs::devices::Kind::Midi; }));
        std::vector<quint64> ids;
        for (const auto *d : devices) ids.push_back(d->id);
        for (const quint64 id : ids) e.devices().remove(id);
        e.devices().setDmxOutputs({});
        const QString project = tmp + "/device-defaults.nyxmap";
        CHECK(e.saveProject(project, {}, &err));
        CHECK(e.loadProject(project, nullptr, &err));
        CHECK(e.dmxOutputs().empty());
        // pxs-core currently assigns the default MIDI device and its endpoint the same id. Removing that id clears the
        // endpoint first and leaves the device. Accept only that documented state until the pxs-core fix is pinned.
        const auto remaining = ownDevices();
        CHECK(remaining.empty() ||
              (remaining.size() == 1 && remaining.front()->kind == pxs::devices::Kind::Midi && remaining.front()->name == "NyxMap"));
        e.newProject();
    }
    // Timecode: numbers and drop frame, LTC frames through audio (each rate, two sample rates, inverted, quieter), MTC
    {
        const Timecode a{0, 1, 0, 2, TcRate::Fps2997Df};
        CHECK(a.valid() && a.toFrames() == 1800 && Timecode::fromFrames(1800, TcRate::Fps2997Df) == a);
        CHECK(!(Timecode{0, 1, 0, 0, TcRate::Fps2997Df}.valid()) && (Timecode{0, 10, 0, 0, TcRate::Fps2997Df}.valid()));
        CHECK(Timecode::fromFrames(17982, TcRate::Fps2997Df) == (Timecode{0, 10, 0, 0, TcRate::Fps2997Df}));
        bool round = true;
        for (int64_t n = 0; n < 200000 && round; n += 7) {
            const Timecode t = Timecode::fromFrames(n, TcRate::Fps2997Df);
            round = t.valid() && t.toFrames() == n;
        }
        CHECK(round);
        CHECK(Timecode::fromFrames(-1, TcRate::Fps25) == (Timecode{23, 59, 59, 24, TcRate::Fps25}));
        CHECK((Timecode{1, 2, 3, 4, TcRate::Fps2997Df}.toString()) == "01:02:03;04");
        CHECK(Timecode::parse("10:00:00:12", TcRate::Fps25) == (Timecode{10, 0, 0, 12, TcRate::Fps25}) &&
              !Timecode::parse("10:00:00:25", TcRate::Fps25));
        for (TcRate r : {TcRate::Fps24, TcRate::Fps25, TcRate::Fps2997Df, TcRate::Fps30})
            for (int sr : {48000, 44100})
                for (float gain : {1.0f, -0.3f}) {
                    ltc::Encoder enc(sr);
                    ltc::Decoder dec(sr);
                    std::vector<float> audio;
                    const int64_t s0 = Timecode{10, 59, 58, 0, r}.toFrames();
                    int got = 0, wrong = 0;
                    int64_t expect = -1;
                    for (int k = 0; k < 120; ++k) {
                        audio.clear();
                        enc.frame(Timecode::fromFrames(s0 + k, r), audio);
                        for (float &x : audio) x *= gain;
                        dec.push(audio.data(), audio.size());
                        if (auto t = dec.take()) {
                            ++got;
                            if ((expect >= 0 && t->toFrames() != expect) || t->rate != r) ++wrong;
                            expect = t->toFrames() + 1;
                        }
                    }
                    CHECK(got >= 115 && wrong == 0);
                }
        mtc::Decoder md;
        const Timecode q{1, 2, 3, 4, TcRate::Fps25};
        bool changed = false;
        for (int p = 0; p < 8; ++p) {
            const uint8_t msg[2] = {0xF1, mtc::quarterFrame(q, p)};
            changed = md.push(msg, 2);
        }
        CHECK(changed && md.current() && *md.current() == (Timecode{1, 2, 3, 6, TcRate::Fps25})); // two frames on
        const std::vector<uint8_t> ff = mtc::fullFrame(Timecode{23, 59, 59, 29, TcRate::Fps30});
        CHECK(md.push(ff.data(), ff.size()) && *md.current() == (Timecode{23, 59, 59, 29, TcRate::Fps30}));
    }
    // The Timecode generator: a text layer showing its clock; saved, restored, its settings changed
    {
        e.newProject();
        const int li = e.addLayer("TC");
        TimecodeSettings ts;
        ts.internal = TimecodeSettings::Internal::FreeRun;
        ts.offset = Timecode{1, 0, 0, 0, TcRate::Fps25}.toFrames();
        CHECK(e.setLayerTimecode(li, ts));
        CHECK(e.layerTimecode(li) && *e.layerTimecode(li) == ts);
        {
            Engine::Lock lk(&e.mutex());
            const Layer *l = e.layer(li);
            CHECK(l->type == SourceType::Text && l->tcClock && l->text.width == 1600);
            const QString shown = l->tcClock->display();
            CHECK(shown.startsWith("01:00:0") && shown.size() == 11);
        }
        { // what it shows, in seconds, whatever its source (Position is the free run's transport only)
            Engine::Lock lk(&e.mutex());
            const Parameter *p = e.layer(li)->parameter(QStringLiteral("tc/time"));
            CHECK(p && pxs::convert::toVariant(p->value()).toDouble() >= 3600.0 && pxs::convert::toVariant(p->value()).toDouble() < 3601.0);
        }
        for (int k = 0; k < 3; ++k) e.renderFrame();
        CHECK(e.layerTimecodeStatus(li).startsWith("Free run"));
        const QJsonObject j = e.layerJson(li);
        CHECK(j.value("source").toObject().value("timecode").toObject().value("internal") == "free_run");
        ts.source = TimecodeSettings::Source::Mtc;
        CHECK(e.setLayerTimecode(li, ts) && e.layerTimecodeStatus(li).startsWith("No MTC"));
        {
            Engine::Lock lk(&e.mutex());
            const Layer *l = e.layer(li);
            CHECK(l->text.width == 1600 && l->tcClock->display() == "--:--:--:--"); // its style kept; nothing received
            l->tcClock->received(Timecode{10, 0, 0, 0, TcRate::Fps25});
            CHECK(l->tcClock->display().startsWith("11:00:00")); // with its offset
        }
        e.replaceLayerJson(li, j); // back as it was saved
        CHECK(e.layerTimecode(li) && e.layerTimecode(li)->source == TimecodeSettings::Source::Internal);
        CHECK(e.setLayerImage(li, tmp + "/redblue.png", &err) && !e.layerTimecode(li)); // another source: no clock
        CHECK(TimecodeSettings::fromJson(ts.toJson()) == ts);
        ts.output = 42;
        CHECK(TimecodeSettings::fromJson(ts.toJson()) == ts && TimecodeSettings::fromJson(QJsonObject()) == TimecodeSettings());
    }
    // Sending: the sequence runs on evenly, jumps when the clock does; LTC and MTC as a receiver reads them
    {
        TcSequence seq;
        const Timecode t0{10, 0, 0, 0, TcRate::Fps25};
        auto at = [&](int64_t n) { return Timecode::fromFrames(t0.toFrames() + n, TcRate::Fps25); };
        CHECK(seq.next(t0) == t0 && !seq.jumped());
        CHECK(seq.next(at(2)) == at(1) && !seq.jumped()); // the clock a little ahead: one frame on all the same
        CHECK(seq.next(at(1)) == at(2));                  // a little behind: on too
        CHECK(seq.next(at(100)) == at(100) && seq.jumped());
        CHECK(!seq.next(std::nullopt) && seq.next(t0) == t0 && !seq.jumped()); // after none: a start, not a jump
        CHECK(TcSequence().next(Timecode{23, 59, 59, 24, TcRate::Fps25}) && [] {
            TcSequence w;
            w.next(Timecode{23, 59, 59, 24, TcRate::Fps25});
            return w.next(Timecode{0, 0, 0, 0, TcRate::Fps25}) == (Timecode{0, 0, 0, 0, TcRate::Fps25}) && !w.jumped();
        }()); // midnight: on, not a jump

        // LTC: a clock read per frame, generated in blocks of any size, decoded back in order
        for (TcRate r : {TcRate::Fps25, TcRate::Fps2997Df, TcRate::Fps30}) {
            ltc::Generator gen(48000);
            ltc::Decoder dec(48000);
            int64_t reads = 0;
            const int64_t start = Timecode{1, 0, 0, 0, r}.toFrames();
            auto clock = [&]() -> std::optional<TcReading> {
                TcReading x;
                x.rate = r;
                x.running = true;
                x.frames = double(start + reads++);
                return x;
            };
            std::vector<float> st(2 * 997);
            int got = 0, wrong = 0;
            int64_t expect = -1;
            for (int b = 0; b < 200; ++b) {
                gen.render(st.data(), 997, 2, clock);
                std::vector<float> mono(997);
                for (int i = 0; i < 997; ++i) mono[size_t(i)] = st[size_t(2 * i + 1)]; // the right channel too
                dec.push(mono.data(), mono.size());
                if (auto t = dec.take()) {
                    if ((expect >= 0 && t->toFrames() != expect) || t->rate != r) ++wrong;
                    expect = t->toFrames() + 1;
                    ++got;
                }
            }
            CHECK(got > 90 && wrong == 0);
        }
        // LTC held (a pause) or backwards: the frame it shows, again; nothing shown: silence
        {
            ltc::Generator gen(48000);
            ltc::Decoder dec(48000);
            TcReading x;
            x.rate = TcRate::Fps25;
            x.frames = Timecode{3, 0, 0, 10, TcRate::Fps25}.toFrames() + 0.5;
            std::vector<float> buf(1920);
            int same = 0, other = 0;
            for (int b = 0; b < 50; ++b) {
                gen.render(buf.data(), 1920, 1, [&]() -> std::optional<TcReading> { return x; });
                dec.push(buf.data(), buf.size());
                if (auto t = dec.take()) (*t == (Timecode{3, 0, 0, 10, TcRate::Fps25}) ? same : other)++;
            }
            CHECK(same > 40 && other == 0);
            float peak = 0;
            gen.render(buf.data(), 1920, 1, [] { return std::optional<TcReading>(); }); // the end of the frame begun
            gen.render(buf.data(), 1920, 1, [] { return std::optional<TcReading>(); });
            for (float f : buf) peak = std::max(peak, std::abs(f));
            CHECK(peak == 0.0f);
        }
    }
    // ATC: the timecode of the layer that sends it goes with the viewports' published pictures
    {
        e.newProject();
        const int li = e.addLayer("TC");
        TimecodeSettings ts;
        ts.output = e.addTimecodeOutput();
        CHECK(e.setLayerTimecode(li, ts));
        quint64 vp = 0;
        for (int i = 0; i < e.layerCount() && !vp; ++i)
            if (e.isViewport(i)) vp = e.layerId(i);
        TimecodeOutput to = e.timecodeOutputs()[0];
        to.routes = {tcroute::viewport(vp), tcroute::viewport(987654)}; // a viewport, and one that is not there
        CHECK(e.setTimecodeOutput(to) && e.timecodeOutputs()[0].routes == QStringList({tcroute::viewport(vp)}));
        CHECK(e.timecodeOutputStatus(ts.output).contains("ATC to"));
        struct Got {
            std::mutex m;
            std::optional<Timecode> tc;
            int frames = 0;
        };
        auto got = std::make_shared<Got>();
        e.setTestTap([got](const CpuFrame &f) {
            std::lock_guard<std::mutex> lk(got->m);
            got->tc = f.timecode;
            ++got->frames;
        });
        for (int k = 0; k < 20; ++k) {
            e.renderFrame();
            QThread::msleep(10);
        }
        {
            std::lock_guard<std::mutex> lk(got->m);
            const Timecode wall = Timecode::fromSeconds(QTime::currentTime().msecsSinceStartOfDay() / 1000.0, TcRate::Fps25);
            CHECK(got->frames > 5 && got->tc && std::llabs(got->tc->toFrames() - wall.toFrames()) < 50);
        }
        to.routes.clear(); // not patched to it any more
        CHECK(e.setTimecodeOutput(to));
        for (int k = 0; k < 6; ++k) {
            e.renderFrame();
            QThread::msleep(10);
        }
        {
            std::lock_guard<std::mutex> lk(got->m);
            CHECK(!got->tc);
        }
        e.setTestTap(nullptr);
    }
    // The transport of a free run: play, pause, seek, in / out points and the play modes, on a test clock
    {
        TimecodeSettings fs;
        fs.internal = TimecodeSettings::Internal::FreeRun;
        TimecodeClock c(fs);
        auto at = [&](qint64 ms) { c.setTestTime(ms); };
        auto near = [](double a, double b) { return std::abs(a - b) < 1e-6; };
        at(0);
        c.rewind();
        CHECK(c.usesTransport() && c.playing() && near(c.position(), 0));
        at(2000);
        CHECK(near(c.position(), 2) && c.running());
        c.setPlaying(false);
        at(5000);
        CHECK(near(c.position(), 2) && !c.running() && !c.reading()->running);
        c.setPlaying(true);
        at(6000);
        CHECK(near(c.position(), 3));
        c.setInOut(10, 12); // the position is kept within them
        CHECK(near(c.inPoint(), 10) && near(c.outPoint(), 12) && near(c.position(), 10));
        at(8500); // loop: 10 → 12, then 10 → 10.5
        CHECK(near(c.position(), 10.5) && c.reading()->forward);
        c.setPlayMode(TcPlayMode::PingPong);
        at(10500); // to 12 in 1.5 s, then back 0.5 s
        CHECK(near(c.position(), 11.5) && !c.reading()->forward);
        c.seek(11); // a seek keeps its way
        at(11000);
        CHECK(near(c.position(), 10.5) && !c.reading()->forward);
        c.setPlayMode(TcPlayMode::OneShot); // backwards to the in point, and it ends there
        at(13000);
        CHECK(near(c.position(), 10) && !c.running() && c.now());
        c.setPlaying(true); // played to its end: from its in point again, forwards
        at(13500);
        CHECK(near(c.position(), 10.5) && c.running() && c.reading()->forward);
        CHECK(c.now() == (Timecode{0, 0, 10, 12, TcRate::Fps25}));
        c.setPlayMode(TcPlayMode::Stop);
        at(20000);
        CHECK(!c.now() && !c.reading() && c.display().startsWith("--")); // stopped at its end: nothing shown or sent
        c.rewind();
        CHECK(c.now() == (Timecode{0, 0, 10, 0, TcRate::Fps25}));
        c.setInOut(10, 24 * 3600.0); // to the end of the day: no out point
        CHECK(c.outPoint() < 0);
        TimecodeSettings fs2 = fs;
        fs2.rate = TcRate::Fps30;
        TimecodeClock d(fs2); // settings changed: a new clock takes the transport over
        d.setTestTime(0);
        d.takeTransport(c);
        CHECK(near(d.position(), 10) && near(d.inPoint(), 10) && d.playMode() == TcPlayMode::Stop && d.playing());
        CHECK(tcPlayModeFromKey(tcPlayModeKey(TcPlayMode::PingPong)) == TcPlayMode::PingPong);
    }
    // MTC sent from a clock's readings: a full frame at the start, then four quarter frames a frame, each sequence of
    // eight on an even frame; held: a full frame when the frame changes; a jump: a full frame again
    {
        MtcSender s;
        mtc::Decoder dec;
        std::vector<MtcSender::Message> out;
        TcReading r;
        r.rate = TcRate::Fps25;
        r.running = true;
        r.frames = 1001.5;
        s.step(r, out);
        CHECK(out.size() == 1 && out[0].size() == 10 && out[0][0] == 0xF0);
        CHECK(dec.push(out[0].data(), out[0].size()) && dec.current()->toFrames() == 1001);
        out.clear();
        int quarters = 0, sequences = 0, wrong = 0;
        for (int k = 1; k <= 400; ++k) { // 20 frames, a step of 0.05 frame
            r.frames = 1001.5 + k * 0.05;
            s.step(r, out);
            for (const auto &m : out) {
                if (m.size() != 2 || m[0] != 0xF1) {
                    ++wrong;
                    continue;
                }
                ++quarters;
                if (dec.push(m.data(), m.size())) { // piece 7: two frames after its sequence began, an even frame
                    ++sequences;
                    const int64_t got = dec.current()->toFrames();
                    if (got % 2 != 0 || std::abs(double(got) - r.frames) > 1.0) ++wrong;
                }
            }
            out.clear();
        }
        CHECK(wrong == 0 && quarters == 80 && sequences >= 9);
        r.running = false;
        s.step(r, out);
        CHECK(out.size() == 1 && out[0][0] == 0xF0); // stopped: where it is
        out.clear();
        s.step(r, out);
        CHECK(out.empty()); // still there: nothing
        r.frames += 3;
        s.step(r, out);
        CHECK(out.size() == 1 && dec.push(out[0].data(), out[0].size()) && dec.current()->toFrames() == int64_t(r.frames));
        out.clear();
        r.running = true;
        s.step(r, out);
        CHECK(out.size() == 1 && out[0][0] == 0xF0); // runs again
        out.clear();
        r.frames += 50; // a seek
        s.step(r, out);
        CHECK(out.size() == 1 && out[0][0] == 0xF0);
        out.clear();
        r.forward = false; // backwards: full frames
        r.frames -= 1;
        s.step(r, out);
        CHECK(out.size() == 1 && out[0][0] == 0xF0);
        out.clear();
        s.step(std::nullopt, out);
        CHECK(out.empty());
    }
    // Timecode outputs and the MIDI patch: one layer per output, an output to several destinations, the protocol given
    // by the destination; the transport in the layer's values (snapshots); saved and opened again; sent by the router
    {
        e.newProject();
        for (const MidiOutput &m : e.midiOutputs()) e.removeMidiOutput(m.id); // the new project's own port, NyxMap: not this test's
        CHECK(e.timecodeOutputs().empty() && e.midiOutputs().empty());
        const quint64 o1 = e.addTimecodeOutput(), o2 = e.addTimecodeOutput();
        const quint64 m1 = e.addMidiOutput(), m2 = e.addMidiOutput("Desk");
        // The MIDI ports are the devices' endpoints, listed by name: found by id
        auto midiOf = [&](quint64 id) {
            for (const MidiOutput &m : e.midiOutputs())
                if (m.id == id) return m;
            return MidiOutput();
        };
        CHECK(e.timecodeOutputs().size() == 2 && e.timecodeOutputs()[1].name == "Timecode 2");
        CHECK(midiOf(m1).name == "MIDI 1" && midiOf(m2).name == "Desk");
        const quint64 m3 = e.addMidiOutput("Desk");
        CHECK(m3 && midiOf(m3).name == "Desk 2"); // names stay apart
        e.removeMidiOutput(m3);
        TimecodeOutput t = e.timecodeOutputs()[0];
        t.name = "Show";
        t.routes = {tcroute::midi(m1), tcroute::midi(m2), tcroute::midi(m1), "midi:999", "audio:x"};
        CHECK(e.setTimecodeOutput(t));
        t = e.timecodeOutputs()[0];
        CHECK(t.name == "Show" && t.routes == QStringList({tcroute::midi(m1), tcroute::midi(m2)})); // known ones, once
        CHECK(tcroute::protocol(tcroute::kind(t.routes[0])) == "MTC" && tcroute::kind("audio:x") == tcroute::Kind::None);
        CHECK(tcroute::protocol(tcroute::kind(tcroute::audio(3))) == "LTC" && tcroute::protocol(tcroute::kind("viewport:7")) == "ATC");
        // An LTC device (an audio endpoint): its channels are the timecodes' routes (channel 1, and 3 of the same device); a
        // destination takes one timecode output
        const quint64 a1 = e.addAudioChannelOutput();
        CHECK(a1 && e.audioChannelOutputStatus(a1) != "Sending LTC" && e.audioChannelOutputs().empty()); // not patched: no channel yet
        t.routes << tcroute::audio(a1) << tcroute::audio(a1 + 2);
        CHECK(e.setTimecodeOutput(t) && e.timecodeOutputs()[0].routes.contains(tcroute::audio(a1 + 2)));
        CHECK(e.audioChannelOutputs().size() == 2 && e.audioChannelOutputs()[1].channel == 2);
        AudioChannelOutput ao = e.audioChannelOutputs()[0];
        ao.device = "No Such Device";
        CHECK(e.setAudioChannelOutput(ao) && e.audioChannelOutputs()[0].device == "No Such Device");
        TimecodeOutput t2 = e.timecodeOutputs()[1];
        t2.routes = {tcroute::audio(a1), tcroute::midi(m2)};
        CHECK(e.setTimecodeOutput(t2) && e.timecodeOutputs()[1].routes.isEmpty()); // both are Show's
        CHECK(e.routeName(tcroute::audio(a1)) == "LTC 1 · channel 1" && e.routeName(tcroute::midi(m2)) == "Desk");
        MidiOutput mo = midiOf(m1);
        mo.port = MidiOutput::kVirtualPort;
        CHECK(e.setMidiOutput(mo) && midiOf(m1).port == MidiOutput::kVirtualPort);
        (void)Engine::midiPorts(); // whatever this machine has (none without a MIDI system)

        const quint64 idA = e.layerId(e.addLayer("A")), idB = e.layerId(e.addLayer("B"));
        auto a = [&] { return e.indexOfId(idA); };
        auto b = [&] { return e.indexOfId(idB); };
        TimecodeSettings fs;
        fs.internal = TimecodeSettings::Internal::FreeRun;
        fs.output = o1;
        CHECK(e.setLayerTimecode(a(), fs) && e.timecodeOutputUser(o1) == a());
        CHECK(!e.setLayerTimecode(b(), fs)); // o1 is A's
        fs.output = 12345;
        CHECK(!e.setLayerTimecode(b(), fs)); // not an output of the composition
        fs.output = o2;
        CHECK(e.setLayerTimecode(b(), fs) && e.timecodeOutputUser(o2) == b());
        CHECK(e.timecodeOutputStatus(o1).startsWith("From A") && e.timecodeOutputStatus(o1).contains("MTC to Desk"));
        e.removeTimecodeOutput(o2);
        CHECK(e.timecodeOutputs().size() == 1 && e.layerTimecode(b())->output == 0 && e.timecodeOutputUser(o2) < 0);
        e.removeMidiOutput(m2);
        CHECK(e.timecodeOutputs()[0].routes == QStringList({tcroute::midi(m1), tcroute::audio(a1), tcroute::audio(a1 + 2)}));

        // The transport is in the layer's values: a snapshot holds it
        auto clockA = [&] { return e.layerTimecodeClock(e.indexOfId(idA)); };
        auto param = [&](const char *path) {
            Engine::Lock lk(&e.mutex());
            return e.layer(e.indexOfId(idA))->parameter(path);
        };
        CHECK(param("tc/play") && param("tc/position") && param("tc/in") && param("tc/out") && param("tc/play_mode") &&
              param("tc/rewind"));
        clockA()->setTestTime(0);
        clockA()->setPlaying(false);
        clockA()->seek(100);
        clockA()->setPlayMode(TcPlayMode::PingPong);
        Engine::Snapshot snap;
        snap.fade = 0;
        snap.layers = e.captureLayers();
        e.addSnapshot(snap); // 0: paused at 100
        clockA()->setPlaying(true);
        clockA()->setTestTime(5000);
        snap.layers = e.captureLayers();
        e.addSnapshot(snap); // 1: playing, stored at 105
        clockA()->seek(300);
        clockA()->setPlayMode(TcPlayMode::Loop);
        e.recallSnapshot(0);
        CHECK(!clockA()->playing() && std::abs(clockA()->position() - 100) < 1e-6 && clockA()->playMode() == TcPlayMode::PingPong);
        e.recallSnapshot(1); // it plays there: from where it was stored, playing
        CHECK(clockA()->playing() && std::abs(clockA()->position() - 105) < 1e-6);
        clockA()->seek(200);
        e.recallSnapshot(1); // playing already: it goes on
        CHECK(clockA()->playing() && std::abs(clockA()->position() - 200) < 1e-6);
        CHECK(param("tc/rewind")->setValue(pxs::core::Value()) && std::abs(clockA()->position()) < 1e-6);
        // A new clock (its settings changed) keeps the transport
        clockA()->seek(42);
        clockA()->setPlaying(false);
        fs.output = o1;
        fs.rate = TcRate::Fps30;
        CHECK(e.setLayerTimecode(e.indexOfId(idA), fs));
        CHECK(clockA()->settings().rate == TcRate::Fps30 && !clockA()->playing() && std::abs(clockA()->position() - 42) < 1e-6);

        // Saved and opened again: the patch, and which layer drives which output
        CHECK(e.saveProject(tmp + "/tcout.nyxmap", {}, &err));
        e.newProject();
        CHECK(e.timecodeOutputs().empty());
        CHECK(e.loadProject(tmp + "/tcout.nyxmap", nullptr, &err));
        CHECK(e.timecodeOutputs().size() == 1 && e.timecodeOutputs()[0].name == "Show" &&
              e.timecodeOutputs()[0].routes == QStringList({tcroute::midi(m1), tcroute::audio(a1), tcroute::audio(a1 + 2)}));
        CHECK(e.audioChannelOutputs().size() == 2 && e.audioChannelOutputs()[0].device == "No Such Device" &&
              e.audioChannelOutputs()[1].channel == 2);
        CHECK(e.midiOutputs().size() == 1 && e.midiOutputs()[0].id == m1 && e.midiOutputs()[0].port == MidiOutput::kVirtualPort);
        const int a2 = e.indexOfId(idA);
        CHECK(a2 >= 0 && e.layerTimecode(a2) && e.layerTimecode(a2)->output == o1 && e.timecodeOutputUser(o1) == a2);
        const quint64 fresh = e.addTimecodeOutput(); // a new id: none of the saved ones
        CHECK(fresh && fresh != o1 && fresh != o2 && e.timecodeOutputs().size() == 2);
        {
            QElapsedTimer w;
            w.start();
            // Opening the device runs on its own thread (the audio system may take seconds to list its devices)
            while (w.elapsed() < 15000 && e.audioChannelOutputStatus(a1).isEmpty()) QThread::msleep(20);
            const QString st = e.audioChannelOutputStatus(a1);
            std::printf("       LTC 1: %s (%lld ms)\n", qPrintable(st), qint64(w.elapsed()));
            CHECK(st.contains("not found") || st.contains("audio system") || st.startsWith("cannot"));
        }
        // A copy of the layer drives nothing (one layer per output)
        const int copy = e.insertLayerJson(e.layerCount(), e.layerJson(a2));
        CHECK(e.layerTimecode(copy) && e.layerTimecode(copy)->output == 0 && e.timecodeOutputUser(o1) == a2);

        // The router sends the clock's MTC to the MIDI output (to a test sink here, not to a port)
        std::mutex sentMutex;
        std::vector<std::vector<uint8_t>> sent;
        e.timecodeRouter().setTestSink([&](quint64 midi, const std::vector<uint8_t> &msg) {
            std::lock_guard<std::mutex> lk(sentMutex);
            if (midi == m1) sent.push_back(msg);
        });
        e.layerTimecodeClock(a2)->setPlaying(true);
        e.layerTimecodeClock(a2)->seek(3600); // 01:00:00:00
        QElapsedTimer wait;
        wait.start();
        std::optional<Timecode> got;
        while (wait.elapsed() < 3000 && !got) {
            QThread::msleep(20);
            std::lock_guard<std::mutex> lk(sentMutex);
            mtc::Decoder dec;
            int quarters = 0;
            for (const auto &m : sent) quarters += m[0] == 0xF1 && dec.push(m.data(), m.size());
            if (quarters >= 2) got = dec.current();
        }
        CHECK(got && got->rate == TcRate::Fps30 && got->h == 1 && got->m == 0 && got->s < 4);
        CHECK(e.midiOutputStatus(m1) == "Test");
        {
            std::lock_guard<std::mutex> lk(sentMutex);
            CHECK(!sent.empty() && sent.front()[0] == 0xF0); // a full frame first
        }
        e.timecodeRouter().setTestSink(nullptr);
    }
    }

    if (area("interactions")) {
    // An Audio interaction listening to the live input: a 440 Hz tone fed to the input drives it, not one listening
    // to the program mix (silent here); the choice survives a save
    {
        Interaction live = Interaction::made(InteractionSource::Audio);
        live.audioInput = true;
        live.audioLow = 400;
        live.audioHigh = 480;
        live.filters = {InteractionStage::remap(0, 1, .2, .8)};
        live.holder = e.layerId(e.addLayer(QStringLiteral("Live input target")));
        live.path = ss(QStringLiteral("opacity"));
        CHECK(interactionFromJson(interactionToJson(live)).audioInput && !interactionFromJson(interactionToJson(Interaction())).audioInput);
        CHECK(interactionLabel(live).startsWith(QStringLiteral("Audio in ")));
        Interaction program = live;
        program.audioInput = false;
        program.holder = e.layerId(e.addLayer(QStringLiteral("Program mix target")));
        e.addInteraction(live);
        e.addInteraction(program);
        std::vector<float> tone(2400);
        double phase = 0;
        for (int k = 0; k < 40; ++k) { // 2 s, in 50 ms blocks, as a device delivers it
            for (float &x : tone) {
                x = float(0.5 * std::sin(phase));
                phase += 2 * M_PI * 440 / 48000;
            }
            e.audioInput().feed(tone.data(), int(tone.size()));
        }
        CHECK(e.audioInput().spectrum().band(400, 480) > .15f && e.audioInput().spectrum().band(6000, 16000) < .01f);
        CHECK(e.audioInput().peak() > .4f);
        for (int k = 0; k < 5; ++k) e.renderFrame();
        const double fromLive = e.parameterValue(live.holder, "opacity").toDouble();
        const double fromProgram = e.parameterValue(program.holder, "opacity").toDouble();
        CHECK(fromLive > .28 && fromLive <= .8);
        CHECK(fromProgram >= .2 && fromProgram < .22);
        e.setInteractions({});
        e.stopAudioInput(); // also clears what was analysed
        CHECK(e.audioInput().spectrum().band(400, 480) < .01f && !e.audioInput().isRunning());
        e.newProject();
    }
    // The chain of an interaction, on its own: as it comes, a Remap, a Toggle, filters, curve, master, pick-up
    {
        auto near = [](double a, double b, double eps = 1e-6) { return std::abs(a - b) < eps; };
        Interaction it = Interaction::made(InteractionSource::Midi);
        CHECK(it.takeover == Takeover::PickUp && Interaction::made(InteractionSource::Keyboard).takeover == Takeover::Jump);
        pxs::core::interaction::Processor pr;
        CHECK(!pr.step(it, 0.016));
        pr.input(it, 7.5);
        CHECK(near(*pr.step(it, 0.016), 7.5)); // no filter: the value as it comes (no range of its own)
        it.filters = {InteractionStage::remap(0.2, 0.8, 0, 1)};
        pr.input(it, 0.5);
        CHECK(near(*pr.step(it, 0.016), 0.5));
        pr.input(it, 0.95);
        CHECK(near(*pr.step(it, 0.016), 1.0)); // beyond the range: held at its end
        it.filters = {InteractionStage::remap(0, 1, 100, 300)};
        pr.input(it, 0.25);
        CHECK(near(*pr.step(it, 0.016), 150)); // into the target's units
        it.filters = {InteractionStage::remap(0, 1, 1, 0)};
        pr.input(it, 0.25);
        CHECK(near(*pr.step(it, 0.016), 0.75)); // either way round
        it.filters.clear();
        it.master = 0.5;
        pr.input(it, 0.8);
        CHECK(near(*pr.step(it, 0.016), 0.4));
        it.master = 1;
        InteractionStage inverted = InteractionStage::made(InteractionFilter::Curve); // an inverted curve
        inverted.curve[0].v = 1;
        inverted.curve[1].v = 0;
        it.filters = {inverted};
        pr.input(it, 0.25);
        CHECK(near(*pr.step(it, 0.016), 0.75));
        it.filters.clear();
        // Toggle: up past its threshold flips
        it.filters = {InteractionStage::made(InteractionFilter::Toggle)};
        pxs::core::interaction::Processor tg;
        std::vector<double> outs;
        for (double x : {1.0, 0.0, 1.0, 0.0, 0.3, 1.0}) {
            tg.input(it, x);
            outs.push_back(*tg.step(it, 0.016));
        }
        CHECK(outs == std::vector<double>({1, 1, 0, 0, 0, 1}));
        it.filters.clear();
        // Filters: from 0, a step to 1, sixty frames a second
        auto run = [&](InteractionFilter f, double a, double b, double seconds, double *peak = nullptr) {
            Interaction x = it;
            InteractionStage s = InteractionStage::made(f);
            s.a = a;
            s.b = b;
            x.filters = {s};
            pxs::core::interaction::Processor q;
            q.input(x, 0);
            for (int k = 0; k < 120; ++k) q.step(x, 1.0 / 60); // at rest for two seconds
            q.input(x, 1);
            double y = 0, top = 0;
            for (double t = 0; t < seconds; t += 1.0 / 60) {
                y = *q.step(x, 1.0 / 60);
                top = std::max(top, y);
            }
            if (peak) *peak = top;
            return y;
        };
        CHECK(run(InteractionFilter::Average, 0.5, 0, 0.25) > 0.4 && run(InteractionFilter::Average, 0.5, 0, 0.25) < 0.6);
        CHECK(run(InteractionFilter::Average, 0.5, 0, 1.0) > 0.99);
        CHECK(run(InteractionFilter::WeightedAverage, 0.5, 0, 0.1) < 0.6 && run(InteractionFilter::WeightedAverage, 0.5, 0, 1.0) > 0.98);
        CHECK(run(InteractionFilter::AttackRelease, 0.01, 2, 0.1) > 0.99); // a fast attack
        double peak = 0;
        CHECK(run(InteractionFilter::PulseDetection, 0.2, 0.3, 0.6, &peak) < 1e-9 && peak > 0.9); // a pulse, gone in 0.3 s
        CHECK(std::abs(run(InteractionFilter::Damper, 0.3, 0.7, 3.0) - 1.0) < 0.01); // settles where it is sent
        // Pick-up: the target at 0.5 is left alone until the controller meets it
        Interaction pu = Interaction::made(InteractionSource::Midi);
        pxs::core::interaction::TargetState ts;
        CHECK(!ts.numberToWrite(pu, 0.1, 0.5, 0.01) && !ts.numberToWrite(pu, 0.3, 0.5, 0.01));
        CHECK(ts.numberToWrite(pu, 0.6, 0.5, 0.01) && near(*ts.written, 0.6)); // crossed it
        CHECK(ts.numberToWrite(pu, 0.7, 0.6, 0.01) && near(*ts.written, 0.7));
        CHECK(!ts.numberToWrite(pu, 0.75, 0.2, 0.01)); // moved elsewhere (a snapshot): let go again
        Interaction jp = Interaction::made(InteractionSource::Keyboard);
        pxs::core::interaction::TargetState tj;
        CHECK(tj.numberToWrite(jp, 0.1, 0.5, 0.01) && near(*tj.written, 0.1));
        // A file and back
        it.name = "Fader";
        it.midiPort = "nanoKONTROL";
        it.midiChannel = 3;
        it.midiNumber = 14;
        it.filters = {InteractionStage::made(InteractionFilter::Damper)};
        it.holder = 42;
        it.path = "opacity";
        const Interaction back = interactionFromJson(interactionToJson(it));
        CHECK(interactionToJson(back) == interactionToJson(it) && back.midiPort == "nanoKONTROL" && back.filters.size() == 1 &&
              back.filters[0].kind == InteractionFilter::Damper);
    }
    // In the engine: MIDI, a key, OSC and another value drive the show's values, each frame
    {
        e.newProject();
        const quint64 a = e.layerId(e.addLayer("A")), b = e.layerId(e.addLayer("B"));
        CHECK(e.setLayerImage(e.indexOfId(a), tmp + "/redblue.png", &err));
        auto opacity = [&](quint64 id) { return e.parameterValue(id, "opacity").toDouble(); };
        auto midiCc = [&](int ch, int cc, double v) {
            InteractionEvent ev;
            ev.source = InteractionSource::Midi;
            ev.port = "Test Port";
            ev.channel = ch;
            ev.message = MidiMessageKind::ControlChange;
            ev.number = cc;
            ev.value = v;
            e.feedInteraction(ev);
        };
        Interaction fader = Interaction::made(InteractionSource::Midi);
        fader.midiChannel = 1;
        fader.midiNumber = 7;
        fader.holder = a;
        fader.path = "opacity";
        fader.takeover = Takeover::Jump;
        const quint64 f = e.addInteraction(fader);
        CHECK(e.interactions().size() == 1 && e.interactions()[0].id == f && e.interactions()[0].name == "Interaction 1");
        midiCc(1, 7, 0.25);
        e.renderFrame();
        CHECK(std::abs(opacity(a) - 0.25) < 1e-6);
        midiCc(2, 7, 0.9); // another channel: not this one
        midiCc(1, 8, 0.9); // another controller
        e.renderFrame();
        CHECK(std::abs(opacity(a) - 0.25) < 1e-6);
        double level = 0, output = 0;
        CHECK(e.interactionLevels(f, &level, &output) && std::abs(level - 0.25) < 1e-6);
        std::vector<Engine::InteractionLevel> sampledLevels;
        CHECK(e.sampleInteractionLevels(&sampledLevels));
        const auto sampledFader=std::find_if(sampledLevels.begin(),sampledLevels.end(),[f](const auto &s){return s.id==f;});
        CHECK(sampledFader!=sampledLevels.end() && std::abs(sampledFader->input-level)<1e-6 && std::abs(sampledFader->output-output)<1e-6);
        // Pick-up: moved by hand to 0.8, the fader at 0.1 leaves it; brought past it, it takes it
        fader.id = f;
        fader.takeover = Takeover::PickUp;
        CHECK(e.setInteraction(fader));
        CHECK(e.setParameter(a, "opacity", 0.8));
        midiCc(1, 7, 0.1);
        e.renderFrame();
        CHECK(std::abs(opacity(a) - 0.8) < 1e-6);
        midiCc(1, 7, 0.5);
        e.renderFrame();
        CHECK(std::abs(opacity(a) - 0.8) < 1e-6);
        midiCc(1, 7, 0.85);
        e.renderFrame();
        CHECK(std::abs(opacity(a) - 0.85) < 1e-6);
        // A Remap: 0..1 lands on 0.2..0.4; disabled: nothing
        fader.takeover = Takeover::Jump;
        fader.filters = {InteractionStage::remap(0, 1, 0.2, 0.4)};
        CHECK(e.setInteraction(fader));
        midiCc(1, 7, 0.5);
        e.renderFrame();
        CHECK(std::abs(opacity(a) - 0.3) < 1e-6);
        fader.enabled = false;
        CHECK(e.setInteraction(fader));
        midiCc(1, 7, 1.0);
        e.renderFrame();
        CHECK(std::abs(opacity(a) - 0.3) < 1e-6);
        // A locked layer is left alone
        fader.enabled = true;
        CHECK(e.setInteraction(fader));
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(a))->locked = true;
        }
        midiCc(1, 7, 0.0);
        e.renderFrame();
        CHECK(std::abs(opacity(a) - 0.3) < 1e-6);
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(a))->locked = false;
        }
        e.removeInteraction(f);
        CHECK(e.interactions().empty());

        // A key toggling a switch (a picture layer's effects)
        Interaction key = Interaction::made(InteractionSource::Keyboard);
        key.key = "Space";
        key.filters = {InteractionStage::made(InteractionFilter::Toggle)};
        key.holder = a;
        key.path = "fx/enable";
        e.addInteraction(key);
        auto press = [&](const QString &k, double v) {
            InteractionEvent ev;
            ev.source = InteractionSource::Keyboard;
            ev.address = ss(k);
            ev.value = v;
            e.feedInteraction(ev);
        };
        CHECK(e.parameterValue(a, "fx/enable").toBool());
        press("Space", 1);
        press("Space", 0); // pressed and let go within a frame: one press, the toggle at 1
        e.renderFrame();
        CHECK(e.parameterValue(a, "fx/enable").toBool());
        press("Space", 1); // the second: 0
        e.renderFrame();
        press("Space", 0);
        e.renderFrame();
        CHECK(!e.parameterValue(a, "fx/enable").toBool());
        press("Space", 1); // the third: 1 again
        press("Space", 0);
        e.renderFrame();
        CHECK(e.parameterValue(a, "fx/enable").toBool());

        // OSC: a message's argument
        OscServer server(&e);
        Interaction osc = Interaction::made(InteractionSource::Osc);
        osc.oscAddress = "/fader/1";
        osc.oscArgument = 1;
        osc.takeover = Takeover::Jump;
        osc.filters = {InteractionStage::remap(0, 100, 0, 1)};
        osc.holder = b;
        osc.path = "opacity";
        e.addInteraction(osc);
        osc::Message m;
        m.address = "/fader/1";
        setArgs(m, {QVariant(5), QVariant(40.0)});
        server.handleMessage(m);
        e.renderFrame();
        CHECK(std::abs(opacity(b) - 0.4) < 1e-6);
        // A time tag decodes as an integer but is no value: it does not drive the interaction
        {
            osc::Message tagged;
            tagged.address = "/fader/1";
            tagged.types = "it";
            setArgs(tagged, {QVariant(5), QVariant(qlonglong(1) << 62)});
            server.handleMessage(tagged);
            e.renderFrame();
            CHECK(std::abs(opacity(b) - 0.4) < 1e-6);
        }

        // OSC -> whole ISF color: never clobber the target's alpha unless
        // the user explicitly enabled the RGBA mapping option.
        const quint64 colorLayer = e.layerId(e.addLayer("Interaction Color"));
        CHECK(e.setLayerIsf(e.indexOfId(colorLayer), root + "/../isf/generators/SolidColor.fs", &err));
        auto component = [&](const char *channel) {
            return e.parameterValue(colorLayer, QStringLiteral("param/color/") + QString::fromLatin1(channel)).toDouble();
        };
        CHECK(e.setParameter(colorLayer, "param/color/a", 0.75));
        Interaction color = Interaction::made(InteractionSource::Osc);
        color.oscAddress = ss(QStringLiteral("/chataigne/color"));
        color.holder = colorLayer;
        color.path = ss(QStringLiteral("param/color")); // the natural group address
        color.takeover = Takeover::Jump;
        CHECK(!color.colorMapAlpha);
        color.id = e.addInteraction(color);
        CHECK(!interactionFromJson(interactionToJson(color)).colorMapAlpha); // old projects default to preserving alpha

        osc::Message colorMessage;
        colorMessage.address = color.oscAddress;
        colorMessage.types = ss(QStringLiteral("f"));
        setArgs(colorMessage, {QVariant(0.25)});
        server.handleMessage(colorMessage);
        e.renderFrame();
        CHECK(std::abs(component("r") - 0.25) < 1e-6 &&
              std::abs(component("g") - 0.25) < 1e-6 &&
              std::abs(component("b") - 0.25) < 1e-6 &&
              std::abs(component("a") - 0.75) < 1e-6);

        colorMessage.types = ss(QStringLiteral("fff"));
        setArgs(colorMessage, {QVariant(0.1), QVariant(0.6), QVariant(0.9)});
        server.handleMessage(colorMessage);
        e.renderFrame();
        CHECK(std::abs(component("r") - 0.1) < 1e-6 &&
              std::abs(component("g") - 0.6) < 1e-6 &&
              std::abs(component("b") - 0.9) < 1e-6 &&
              std::abs(component("a") - 0.75) < 1e-6);

        // Even if a sender includes an unused fourth value of ZERO, alpha is
        // kept unless explicitly mapped (common with Chataigne / OSC color).
        colorMessage.types = ss(QStringLiteral("ffff"));
        setArgs(colorMessage, {QVariant(0.8), QVariant(0.2), QVariant(0.4), QVariant(0.0)});
        server.handleMessage(colorMessage);
        e.renderFrame();
        CHECK(std::abs(component("r") - 0.8) < 1e-6 &&
              std::abs(component("g") - 0.2) < 1e-6 &&
              std::abs(component("b") - 0.4) < 1e-6 &&
              std::abs(component("a") - 0.75) < 1e-6);

        // Decode from real native OSC bytes (r = 0xRRGGBBAA).
        colorMessage.types = ss(QStringLiteral("r"));
        setArgs(colorMessage, {QVariant(qlonglong(0x3366CC00))});
        CHECK(server.handlePacket(oscPacket(colorMessage)) == 0);
        e.renderFrame();
        CHECK(std::abs(component("r") - 0x33 / 255.0) < 1e-6 &&
              std::abs(component("g") - 0x66 / 255.0) < 1e-6 &&
              std::abs(component("b") - 0xCC / 255.0) < 1e-6 &&
              std::abs(component("a") - 0.75) < 1e-6);

        // Opt-in must be stored in projects and snapshot state.
        color.colorMapAlpha = true;
        CHECK(interactionFromJson(interactionToJson(color)).colorMapAlpha);
        CHECK(interactionFromJson(interactionToJson(color)).colorMapAlpha);
        CHECK(e.setInteraction(color));
        colorMessage.types = ss(QStringLiteral("ffff"));
        setArgs(colorMessage, {QVariant(0.8), QVariant(0.2), QVariant(0.4), QVariant(0.0)});
        server.handleMessage(colorMessage);
        e.renderFrame();
        CHECK(std::abs(component("a")) < 1e-6); // deliberately mapped zero alpha
        colorMessage.types = ss(QStringLiteral("r"));
        setArgs(colorMessage, {QVariant(qlonglong(0x3366CC80))});
        CHECK(server.handlePacket(oscPacket(colorMessage)) == 0);
        e.renderFrame();
        CHECK(std::abs(component("a") - 0x80 / 255.0) < 1e-6);

        // Turning it off again immediately preserves alpha on further RGBA packets.
        color.colorMapAlpha = false;
        CHECK(e.setInteraction(color));
        setArgs(colorMessage, {QVariant(qlonglong(0x3366CC00))});
        CHECK(server.handlePacket(oscPacket(colorMessage)) == 0);
        e.renderFrame();
        CHECK(std::abs(component("a") - 0x80 / 255.0) < 1e-6);

        // The native OSCQuery address of a color, and an interaction listening on that same address (audit P0):
        // the interaction owns it, the direct write is not made as well, so its alpha stays as Map alpha says.
        {
            e.setInteractions({});
            const quint64 cl = e.layerId(e.addLayer("Chataigne"));
            CHECK(e.setLayerIsf(e.indexOfId(cl), root + "/../isf/generators/SolidColor.fs", &err));
            auto ch = [&](const char *c) {
                return e.parameterValue(cl, QStringLiteral("param/color/") + QString::fromLatin1(c)).toDouble();
            };
            const QString native = QStringLiteral("/layer/Chataigne/source/param/color");
            osc::Message direct;
            direct.address = ss(native);
            // No interaction: the address writes RGBA directly (its public API), bytes read as 0..255
            direct.types = ss(QStringLiteral("iiii"));
            setArgs(direct, {QVariant(255), QVariant(0), QVariant(51), QVariant(204)});
            CHECK(server.handleMessage(direct));
            CHECK(std::abs(ch("r") - 1.0) < 1e-6 && std::abs(ch("g")) < 1e-6 &&
                  std::abs(ch("b") - 0.2) < 1e-6 && std::abs(ch("a") - 0.8) < 1e-6);
            direct.types = ss(QStringLiteral("ffff"));
            setArgs(direct, {QVariant(0.5), QVariant(0.5), QVariant(0.5), QVariant(0.6)});
            CHECK(server.handleMessage(direct) && std::abs(ch("a") - 0.6) < 1e-6);

            Interaction own = Interaction::made(InteractionSource::Osc);
            own.oscAddress = ss(native);
            own.holder = cl;
            own.path = ss(QStringLiteral("param/color"));
            own.takeover = Takeover::Jump;
            own.id = e.addInteraction(own);
            CHECK(e.oscAddressClaimed(native) && !e.oscAddressClaimed(native + "/r"));
            // Chataigne's RGBA with an unused alpha of 0: RGB follows, alpha stays (Map alpha off)
            setArgs(direct, {QVariant(0.1), QVariant(0.2), QVariant(0.3), QVariant(0.0)});
            CHECK(!server.handleMessage(direct)); // nothing written directly
            CHECK(std::abs(ch("a") - 0.6) < 1e-6); // not even before the frame
            e.renderFrame();
            CHECK(std::abs(ch("r") - 0.1) < 1e-6 && std::abs(ch("g") - 0.2) < 1e-6 &&
                  std::abs(ch("b") - 0.3) < 1e-6 && std::abs(ch("a") - 0.6) < 1e-6);
            // The same as raw bytes, and as OSC 'r'
            CHECK(server.handlePacket(oscPacket(direct)) == 0);
            direct.types = ss(QStringLiteral("r"));
            setArgs(direct, {QVariant(qlonglong(0x3366CC00))});
            CHECK(server.handlePacket(oscPacket(direct)) == 0);
            e.renderFrame();
            CHECK(std::abs(ch("r") - 0x33 / 255.0) < 1e-6 && std::abs(ch("a") - 0.6) < 1e-6);
            // Bytes reach the interaction as they reach the native address: 0..255
            direct.types = ss(QStringLiteral("iiii"));
            setArgs(direct, {QVariant(0), QVariant(255), QVariant(0), QVariant(0)});
            CHECK(!server.handleMessage(direct));
            e.renderFrame();
            CHECK(std::abs(ch("g") - 1.0) < 1e-6 && std::abs(ch("r")) < 1e-6 && std::abs(ch("a") - 0.6) < 1e-6);
            // Map alpha on: the zero alpha is meant, it is applied — by the interaction, still the only writer
            own.colorMapAlpha = true;
            CHECK(e.setInteraction(own));
            direct.types = ss(QStringLiteral("ffff"));
            setArgs(direct, {QVariant(0.4), QVariant(0.4), QVariant(0.4), QVariant(0.0)});
            CHECK(!server.handleMessage(direct));
            e.renderFrame();
            CHECK(std::abs(ch("a")) < 1e-6);
            // Disabled, it lets the address go: the direct write is back
            own.enabled = false;
            CHECK(e.setInteraction(own));
            CHECK(!e.oscAddressClaimed(native));
            setArgs(direct, {QVariant(0.4), QVariant(0.4), QVariant(0.4), QVariant(0.9)});
            CHECK(server.handleMessage(direct) && std::abs(ch("a") - 0.9) < 1e-6);
            // A scalar of the same layer, not listened to, is still written directly
            CHECK(server.handleMessage(oscMessage("/layer/Chataigne/opacity", "f", {0.5})));
            e.setInteractions({});
        }

        // A whole color through the whole chain (audit P1/P2): each channel with its own target range, master,
        // curve and filter; pick-up on the whole color; the alpha without the master
        {
            e.setInteractions({});
            CHECK(e.setParameter(colorLayer, "param/color/a", 0.75));
            Interaction chain = Interaction::made(InteractionSource::Osc);
            chain.oscAddress = ss(QStringLiteral("/chataigne/chain"));
            chain.holder = colorLayer;
            chain.path = ss(QStringLiteral("param/color"));
            chain.takeover = Takeover::Jump;
            chain.filters = {InteractionStage::remap(0, 1, 0.2, 0.6)};
            chain.id = e.addInteraction(chain);
            osc::Message cm;
            cm.address = chain.oscAddress;
            cm.types = ss(QStringLiteral("fff"));
            auto send = [&](double r, double g, double b) {
                setArgs(cm, {QVariant(r), QVariant(g), QVariant(b)});
                server.handleMessage(cm);
                e.renderFrame();
            };
            auto rgbNear = [&](double r, double g, double b, double tol = 1e-6) {
                return std::abs(component("r") - r) < tol && std::abs(component("g") - g) < tol &&
                       std::abs(component("b") - b) < tol;
            };
            send(0.0, 0.5, 1.0); // the Remap, per channel
            CHECK(rgbNear(0.2, 0.4, 0.6) && std::abs(component("a") - 0.75) < 1e-6);
            chain.filters.clear();
            chain.master = 0.5;
            chain.colorMapAlpha = true;
            CHECK(e.setInteraction(chain));
            cm.types = ss(QStringLiteral("ffff"));
            setArgs(cm, {QVariant(1.0), QVariant(1.0), QVariant(1.0), QVariant(1.0)});
            server.handleMessage(cm);
            e.renderFrame();
            CHECK(rgbNear(0.5, 0.5, 0.5) && std::abs(component("a") - 1.0) < 1e-6); // master on RGB, not on alpha
            chain.master = 1;
            chain.colorMapAlpha = false;
            InteractionStage inverted = InteractionStage::made(InteractionFilter::Curve);
            inverted.curve[0].v = 1; // inverted: 0 → 1, 1 → 0
            inverted.curve[1].v = 0;
            chain.filters = {inverted};
            CHECK(e.setInteraction(chain));
            cm.types = ss(QStringLiteral("fff"));
            send(0.25, 0.5, 1.0); // the curve, per channel
            CHECK(rgbNear(0.75, 0.5, 0.0, 1e-3));
            // A filter: every channel smoothed by its own state, together
            InteractionStage smooth = InteractionStage::made(InteractionFilter::WeightedAverage);
            smooth.a = 1.0; // ~95% of the way in a second
            chain.filters = {smooth};
            CHECK(e.setInteraction(chain)); // another kind of filter: its state starts again
            send(0.0, 0.0, 0.0);
            CHECK(rgbNear(0.0, 0.0, 0.0, 1e-3));
            send(1.0, 1.0, 1.0);
            const double first = component("r");
            CHECK(first < 0.9 && std::abs(component("g") - first) < 1e-9 && std::abs(component("b") - first) < 1e-9);
            for (int k = 0; k < 10; ++k) { // no message any more: the filter keeps moving the color
                QThread::msleep(200);
                e.renderFrame();
            }
            CHECK(component("r") > 0.97 && component("r") > first && std::abs(component("g") - component("r")) < 1e-9);
            // Pick-up: the color moved elsewhere is held until every channel has met it
            chain.filters.clear();
            chain.takeover = Takeover::PickUp;
            CHECK(e.setInteraction(chain));
            send(0.9, 0.9, 0.9);
            CHECK(e.setParameter(colorLayer, "param/color/r", 0.3) && e.setParameter(colorLayer, "param/color/g", 0.3) &&
                  e.setParameter(colorLayer, "param/color/b", 0.3)); // moved by something else (a snapshot)
            send(0.8, 0.8, 0.8);
            CHECK(rgbNear(0.3, 0.3, 0.3)); // not met: left alone
            send(0.3, 0.3, 0.8); // red and green met, not blue
            CHECK(rgbNear(0.3, 0.3, 0.3));
            send(0.2, 0.2, 0.1); // blue crossed it: the whole color is taken over
            CHECK(rgbNear(0.2, 0.2, 0.1));
            send(0.6, 0.7, 0.8); // and follows from now on
            CHECK(rgbNear(0.6, 0.7, 0.8));
            e.setInteractions({});
            // The color the checks below start from (the packed 'r' above)
            CHECK(e.setParameter(colorLayer, "param/color/r", 0x33 / 255.0) &&
                  e.setParameter(colorLayer, "param/color/g", 0x66 / 255.0) &&
                  e.setParameter(colorLayer, "param/color/b", 0xCC / 255.0) &&
                  e.setParameter(colorLayer, "param/color/a", 0x80 / 255.0));
        }

        // Existing scalar OSC argument mapping continues to work alongside
        // composite colors; only the selected component is changed.
        e.setInteractions({});
        Interaction green = Interaction::made(InteractionSource::Osc);
        green.oscAddress = ss(QStringLiteral("/chataigne/components"));
        green.oscArgument = 1;
        green.holder = colorLayer;
        green.path = ss(QStringLiteral("param/color/g"));
        green.takeover = Takeover::Jump;
        e.addInteraction(green);
        colorMessage.address = green.oscAddress;
        colorMessage.types = ss(QStringLiteral("fff"));
        setArgs(colorMessage, {QVariant(0.2), QVariant(0.7), QVariant(0.4)});
        server.handleMessage(colorMessage);
        e.renderFrame();
        CHECK(std::abs(component("g") - 0.7) < 1e-6 &&
              std::abs(component("r") - 0x33 / 255.0) < 1e-6);

        // Internal: B's opacity follows A's, inverted
        e.setInteractions({});
        Interaction link = Interaction::made(InteractionSource::Internal);
        link.sourceHolder = a;
        link.sourcePath = "opacity";
        link.holder = b;
        link.path = "opacity";
        link.filters = {InteractionStage::remap(0, 1, 1, 0)};
        e.addInteraction(link);
        CHECK(e.setParameter(a, "opacity", 0.3));
        e.renderFrame();
        CHECK(std::abs(opacity(b) - 0.7) < 1e-6);
        CHECK(e.setParameter(a, "opacity", 0.9));
        e.renderFrame();
        CHECK(std::abs(opacity(b) - 0.1) < 1e-6);

        // Internal color: one interaction takes a whole color (a layer's Add) to another (the ISF's color), per channel
        {
            const std::vector<Interaction> before = e.interactions(); // what the next checks expect
            Interaction link2 = Interaction::made(InteractionSource::Internal);
            link2.sourceHolder = a;
            link2.sourcePath = "add"; // the three of add/r, add/g, add/b
            link2.holder = colorLayer;
            link2.path = "param/color";
            InteractionStage inverted2 = InteractionStage::made(InteractionFilter::Curve);
            inverted2.curve[0].v = 1; // inverted: 0 → 1, 1 → 0
            inverted2.curve[1].v = 0;
            link2.filters = {inverted2};
            CHECK(e.addInteraction(link2) != 0);
            CHECK(e.setParameter(a, "add/r", 0.2) && e.setParameter(a, "add/g", 0.5) && e.setParameter(a, "add/b", 1.0));
            e.renderFrame();
            CHECK(std::abs(component("r") - 0.8) < 1e-3 && std::abs(component("g") - 0.5) < 1e-3 && std::abs(component("b") - 0.0) < 1e-3);
            CHECK(e.setParameter(a, "add/g", 0.25));
            e.renderFrame();
            CHECK(std::abs(component("g") - 0.75) < 1e-3 && std::abs(component("r") - 0.8) < 1e-3); // the one that moved, and the others kept
            e.setInteractions(before);
        }

        // Learn: the distinct sources heard, once settled (a key: when pressed); of one kind when asked
        e.setInteractionLearn(true);
        press("F5", 0);
        CHECK(e.takeLearnedInteractions(0).empty());
        midiCc(4, 21, 0.5);
        midiCc(4, 21, 0.6); // the same one again
        midiCc(4, 22, 0.1); // another, at the same time
        CHECK(e.takeLearnedInteractions(10000).empty()); // not settled yet
        std::vector<InteractionEvent> heard = e.takeLearnedInteractions(0);
        CHECK(heard.size() == 2 && heard[0].number == 21 && std::abs(heard[0].value - 0.6) < 1e-9 && heard[1].number == 22);
        CHECK(e.takeLearnedInteractions(0).empty());
        e.setInteractionLearn(true, InteractionSource::Keyboard); // keys only
        midiCc(4, 23, 0.5);
        press("F6", 1);
        heard = e.takeLearnedInteractions(0);
        CHECK(heard.size() == 1 && heard[0].source == InteractionSource::Keyboard && heard[0].address == "F6");
        e.setInteractionLearn(false);
        midiCc(4, 24, 0.5);
        CHECK(e.takeLearnedInteractions(0).empty() && !e.interactionLearning());
        e.renderFrame();

        // Saved with the project
        CHECK(e.saveProject(tmp + "/interactions.nyxmap", {}, &err));
        e.newProject();
        CHECK(e.interactions().empty());
        CHECK(e.loadProject(tmp + "/interactions.nyxmap", nullptr, &err));
        CHECK(e.interactions().size() == 1 && e.interactions()[0].source == InteractionSource::Internal &&
              e.interactions()[0].sourceHolder == a && e.interactions()[0].holder == b &&
              e.interactions()[0].filters.size() == 1 && e.interactions()[0].filters[0].c == 1);
        CHECK(e.addInteraction(Interaction::made(InteractionSource::Keyboard)) > e.interactions()[0].id);
    }
    // In the snapshots and the presets: each interaction's values are the composition's ("interaction/<id>/…")
    {
        e.newProject();
        const quint64 a = e.layerId(e.addLayer("A"));
        Interaction fader = Interaction::made(InteractionSource::Midi);
        fader.midiChannel = 1;
        fader.midiNumber = 7;
        fader.holder = a;
        fader.path = "opacity";
        fader.takeover = Takeover::Jump;
        fader.filters = {InteractionStage::remap(0, 1, 0, 1)};
        const quint64 f = e.addInteraction(fader);
        const QString master = QStringLiteral("interaction/%1/master").arg(f), on = QStringLiteral("interaction/%1/enable").arg(f);
        // Available in the composition's target picker, while stored under Interactions in snapshots.
        int masterTargets = 0;
        for (const ParamInfo &p : e.parameters(0)) if (p.path == master) ++masterTargets;
        ParamInfo mi;
        CHECK(masterTargets == 1 && e.parameterInfo(0, master, &mi) && mi.animatable &&
              mi.label == "Interactions › Interaction 1 › Master Level");
        CHECK(!e.captureComposition().contains(master));
        CHECK(e.parameterValue(0, master).toDouble() == 1.0 && e.parameterValue(0, on).toBool());
        auto value = [&](quint64 id) {
            for (const Interaction &x : e.interactions())
                if (x.id == id) return x;
            return Interaction();
        };
        // A preset holding its master level
        CHECK(e.setParameter(0, master, 0.4) && std::abs(value(f).master - 0.4) < 1e-9);
        Engine::Preset pr;
        pr.name = "Half";
        pr.fade = 0;
        pr.values.push_back(e.presetValue(0, master));
        pr.values.push_back(e.presetValue(0, QStringLiteral("interaction/%1/filters/1/d").arg(f))); // its Remap's Out Max
        e.addPreset(pr);
        CHECK(e.setParameter(0, master, 1.0));
        e.recallPreset(e.presetCount() - 1);
        CHECK(std::abs(value(f).master - 0.4) < 1e-9);
        // The master level scales what it sends
        InteractionEvent ev;
        ev.source = InteractionSource::Midi;
        ev.channel = 1;
        ev.number = 7;
        ev.value = 1.0;
        e.feedInteraction(ev);
        e.renderFrame();
        CHECK(std::abs(e.parameterValue(a, "opacity").toDouble() - 0.4) < 1e-6);
        // A snapshot holds them all: off, and another master
        CHECK(e.setParameter(0, on, false) && e.setParameter(0, master, 0.7));
        Engine::Snapshot snap;
        snap.fade = 0;
        snap.layers = e.captureLayers();
        snap.composition = e.captureComposition();
        snap.interactions = e.captureInteractions();
        CHECK(!snap.composition.contains("interactions") && snap.interactions.size() == 1); // a part of their own
        CHECK(snap.interactions[0].toObject().value("name").toString() == "Interaction 1");
        e.addSnapshot(snap);
        CHECK(e.setParameter(0, on, true) && e.setParameter(0, master, 0.1));
        Interaction later = Interaction::made(InteractionSource::Keyboard); // made after the snapshot: switched off
        const quint64 k = e.addInteraction(later);
        e.recallSnapshot(e.snapshotCount() - 1);
        CHECK(!value(f).enabled && std::abs(value(f).master - 0.7) < 1e-9 && !value(k).enabled);
        CHECK(value(f).midiNumber == 7 && value(f).path == "opacity"); // its source and target stay
        // Off: the controller moves nothing
        ev.value = 0.2;
        e.feedInteraction(ev);
        e.renderFrame();
        CHECK(std::abs(e.parameterValue(a, "opacity").toDouble() - 0.4) < 1e-6);
        // An interaction can drive another's master level (Internal)
        Interaction link = Interaction::made(InteractionSource::Internal);
        link.sourceHolder = a;
        link.sourcePath = "opacity";
        link.holder = 0;
        link.path = ss(master);
        e.addInteraction(link);
        CHECK(e.setParameter(a, "opacity", 0.25));
        e.renderFrame();
        CHECK(std::abs(value(f).master - 0.25) < 1e-6);
        e.removeInteraction(e.interactions().back().id);

        // Names: their own, unique, editable; their address in OSC
        Interaction renamed = value(f);
        renamed.name = "Fader 1";
        CHECK(e.setInteraction(renamed) && value(f).name == "Fader 1");
        Interaction twin = value(k);
        twin.name = "Fader 1";
        CHECK(e.setInteraction(twin) && value(k).name == "Fader 1 2"); // taken: another
        CHECK(OscNamespace::addressOf(&e, 0, master) == "/interaction/Fader_1/master");
        CHECK(OscNamespace::addressOf(&e, a, "opacity").endsWith("/A/opacity"));
        {
            OscServer server(&e);
            osc::Message m;
            m.address = "/interaction/Fader_1/master";
            m.types = "d";
            setArgs(m, {QVariant(0.6)});
            CHECK(server.handleMessage(m) && std::abs(value(f).master - 0.6) < 1e-9);
        }

        // Faded as any value: a snapshot's master level, then a preset's, in their time
        e.setFadesManual(true);
        CHECK(e.setParameter(0, master, 0.0));
        Engine::Snapshot slow;
        slow.fade = 2;
        slow.interactions = e.captureInteractions();
        QJsonObject state = slow.interactions[0].toObject();
        QJsonObject params = state.value("params").toObject();
        params["master"] = 1.0;
        state["params"] = params;
        slow.interactions[0] = state;
        e.addSnapshot(slow);
        e.recallSnapshot(e.snapshotCount() - 1);
        e.advanceFades(1.0);
        const double half = value(f).master;
        e.advanceFades(1.5);
        CHECK(half > 0.2 && half < 0.8 && std::abs(value(f).master - 1.0) < 1e-9);
        Engine::Preset down;
        down.fade = 1;
        down.values.push_back({0, master, QJsonValue(0.0), -1, QString()});
        e.addPreset(down);
        e.recallPreset(e.presetCount() - 1);
        e.advanceFades(0.5);
        CHECK(value(f).master > 0.1 && value(f).master < 0.9);
        e.advanceFades(1.0);
        CHECK(std::abs(value(f).master) < 1e-9);
        e.setFadesManual(false);

        // Its source, its target, its name and its curve are values too (presets, snapshots, OSC)
        const QString pre = QStringLiteral("interaction/%1/").arg(f);
        CHECK(e.parameterValue(0, pre + "source/kind").toString() == "midi");
        CHECK(e.parameterValue(0, pre + "target").toString() == QStringLiteral("%1:opacity").arg(a));
        CHECK(e.setParameter(0, pre + "source/midi/number", 9) && value(f).midiNumber == 9);
        CHECK(e.setParameter(0, pre + "target", QStringLiteral("%1:scale").arg(a)) && value(f).path == "scale");
        CHECK(e.setParameter(0, pre + "name", "Knob") && value(f).name == "Knob");
        CHECK(e.setParameter(0, pre + "source/kind", "osc") && value(f).source == InteractionSource::Osc);
        CHECK(e.setParameter(0, pre + "source/osc/address", "/knob") && value(f).oscAddress == "/knob");
        CHECK(e.setParameter(0, pre + "source/kind", "midi") && e.setParameter(0, pre + "source/midi/number", 7) &&
              e.setParameter(0, pre + "target", QStringLiteral("%1:opacity").arg(a)) && e.setParameter(0, pre + "name", "Fader 1"));

        // Recalled when it no longer exists: made again, the same, with its source and its target
        Engine::Snapshot whole;
        whole.fade = 0;
        whole.interactions = e.captureInteractions();
        e.addSnapshot(whole);
        e.removeInteraction(f);
        CHECK(value(f).id == 0);
        e.recallSnapshot(e.snapshotCount() - 1);
        CHECK(value(f).id == f && value(f).name == "Fader 1" && value(f).source == InteractionSource::Midi &&
              value(f).midiChannel == 1 && value(f).midiNumber == 7 && value(f).holder == a && value(f).path == "opacity");
        ev.value = 0.5;
        ev.number = 7;
        e.feedInteraction(ev);
        e.renderFrame();
        CHECK(std::abs(e.parameterValue(a, "opacity").toDouble()) < 1.0); // it drives its target again
        // A preset of its source and target makes it again too
        Engine::Preset again;
        again.fade = 0;
        for (const char *key : {"source/kind", "source/midi/channel", "source/midi/number", "target", "name"})
            again.values.push_back(e.presetValue(0, pre + key));
        e.addPreset(again);
        e.removeInteraction(f);
        e.recallPreset(e.presetCount() - 1);
        CHECK(value(f).id == f && value(f).name == "Fader 1" && value(f).source == InteractionSource::Midi &&
              value(f).midiNumber == 7 && value(f).holder == a && value(f).path == "opacity");
        const quint64 next = e.addInteraction(Interaction::made(InteractionSource::Keyboard));
        CHECK(next > f && next != k); // ids go on after the one made again
        // Made after a snapshot: switched off by its recall (one holding none switches them all off)
        CHECK(e.setParameter(0, pre + "enable", true));
        Engine::Snapshot none;
        none.fade = 0;
        e.addSnapshot(none); // holds no interaction
        e.recallSnapshot(e.snapshotCount() - 1);
        CHECK(!value(f).enabled && !value(next).enabled);
        // The same once saved and opened again (a snapshot holding none stores no part for them)
        CHECK(e.setParameter(0, pre + "enable", true));
        CHECK(e.saveProject(tmp + "/interactions-off.nyxmap", {}, &err));
        CHECK(e.loadProject(tmp + "/interactions-off.nyxmap", nullptr, &err));
        CHECK(value(f).enabled);
        e.recallSnapshot(e.snapshotCount() - 1);
        CHECK(!value(f).enabled);
    }
    }

    if (area("layersource")) {
    // 12. Copy / paste of layer parameters, and a layer used as the source of another (pre-FX / post-FX)
    {
        e.newProject();
        const QString isfDir = root + "/../isf";
        const quint64 idA = e.layerId(e.addLayer("A"));
        CHECK(e.setLayerIsf(e.indexOfId(idA), isfDir + "/generators/TestPattern.fs", &err));
        // B is above A in the list: the render pass must still render A first (B's source)
        const quint64 idB = e.layerId(e.addLayer("B", V + 0));
        CHECK(e.setLayerIsf(e.indexOfId(idB), isfDir + "/generators/SolidColor.fs", &err));
        auto A = [&] { return e.indexOfId(idA); };
        auto B = [&] { return e.indexOfId(idB); };
        CHECK(A() == V + 1 && B() == V + 0);

        // A: a distinctive value in every part
        {
            Engine::Lock lk(&e.mutex());
            Layer *l = e.layer(A());
            l->roi = QRectF(QPointF(0.25, 0.1), QPointF(0.75, 0.6));
            l->color.temp = 1000;
            l->color.tintOn = false;
            l->opacity = 0.25f;
            l->blend = BlendMode::Multiply;
            l->mapping.setCorner(1, QPointF(0.8, 0.2));
        }
        CHECK(e.addEffect(A(), isfDir + "/effects/Hue.fs", &err) == 0);
        const QJsonObject clip = e.layerJson(A());

        // One part at a time: nothing else moves
        CHECK(e.applyLayerParts(B(), clip, Engine::PartRoi));
        {
            Engine::Lock lk(&e.mutex());
            const Layer *l = e.layer(B());
            CHECK(l->roi == QRectF(QPointF(0.25, 0.1), QPointF(0.75, 0.6)));
            CHECK(l->color.temp == 0.f && l->opacity == 1.f && l->effects.empty());
            CHECK(QLineF(l->mapping.corner(1), QPointF(1, 0)).length() < 1e-9);
            CHECK(l->type == SourceType::Isf && l->sourcePath.endsWith("SolidColor.fs")); // its own media kept
        }
        CHECK(e.applyLayerParts(B(), clip, Engine::PartColor));
        {
            Engine::Lock lk(&e.mutex());
            CHECK(e.layer(B())->color.temp == 1000.f && !e.layer(B())->color.tintOn);
            CHECK(e.layer(B())->opacity == 1.f);
        }
        CHECK(e.applyLayerParts(B(), clip, Engine::PartSpatial | Engine::PartCompositing));
        {
            Engine::Lock lk(&e.mutex());
            CHECK(QLineF(e.layer(B())->mapping.corner(1), QPointF(0.8, 0.2)).length() < 1e-9);
            CHECK(e.layer(B())->opacity == 0.25f && e.layer(B())->blend == BlendMode::Multiply);
            CHECK(e.layer(B())->effects.empty());
        }
        CHECK(e.applyLayerParts(B(), clip, Engine::PartEffects));
        {
            Engine::Lock lk(&e.mutex());
            CHECK(e.layer(B())->effects.size() == 1 && e.layer(B())->effects[0]->name() == "Hue");
            CHECK(e.layer(B())->type == SourceType::Isf && e.layer(B())->sourcePath.endsWith("SolidColor.fs"));
        }
        // Everything, the source included: B becomes a copy of A, with its own name and place
        CHECK(e.applyLayerParts(B(), clip, Engine::PartAll));
        {
            Engine::Lock lk(&e.mutex());
            CHECK(e.layer(B())->name == "B" && e.layer(B())->sourcePath.endsWith("TestPattern.fs"));
        }
        CHECK(B() == V + 0 && e.layerId(V + 0) == idB);
        // A locked layer refuses a paste
        {
            Engine::Lock lk(&e.mutex());
            e.layer(B())->locked = true;
        }
        CHECK(!e.applyLayerParts(B(), clip, Engine::PartRoi));
        {
            Engine::Lock lk(&e.mutex());
            e.layer(B())->locked = false;
            e.layer(B())->roi = Layer::fullRoi();
        }

        // The other parts, one at a time: shape masks, routing in the viewports, animations, transport; nothing else
        {
            const quint64 vp = e.mainViewportId();
            e.setLayerMasks(idA, {Mask::ellipse(QRectF(0.2, 0.2, 0.5, 0.5))});
            {
                Engine::Lock lk(&e.mutex());
                e.layer(A())->viewportOpacity[vp] = 0.4f;
            }
            Engine::Animation pulse = e.makeLayerAnim(idA, "opacity", int(pxtime::Wave::Sine));
            e.setLayerAnims(idA, {pulse});
            const QJsonObject more = e.layerJson(A());
            unsigned rev = 0;
            {
                Engine::Lock lk(&e.mutex());
                rev = e.layer(B())->masksRevision;
            }
            CHECK(e.applyLayerParts(B(), more, Engine::PartMasks));
            {
                Engine::Lock lk(&e.mutex());
                const Layer *l = e.layer(B());
                CHECK(l->masks.size() == 1 && l->masks[0].shape == Mask::Shape::Ellipse && l->masksRevision != rev);
                CHECK(l->viewportOpacity.empty() && l->anims.empty()); // not the other parts
            }
            CHECK(e.applyLayerParts(B(), more, Engine::PartViewports));
            {
                Engine::Lock lk(&e.mutex());
                CHECK(std::abs(e.layer(B())->opacityIn(vp) - 0.4f) < 1e-6 && e.layer(B())->anims.empty());
            }
            CHECK(e.applyLayerParts(B(), more, Engine::PartAnimations));
            {
                Engine::Lock lk(&e.mutex());
                CHECK(e.layer(B())->anims.size() == 1 && e.layer(B())->anims[0].tracks.front().path == "opacity" &&
                      e.layer(B())->anims[0].tracks.front().holder == idB);
            }
            CHECK(Engine::partOf("in") == Engine::PartTransport && Engine::partOf("volume") == Engine::PartTransport &&
                  Engine::partOf("text/content") == Engine::PartSource && (Engine::PartAll & Engine::PartMasks));
            // Cleared again for what follows
            e.setLayerMasks(idA, {});
            e.setLayerMasks(idB, {});
            e.setLayerAnims(idA, {});
            e.setLayerAnims(idB, {});
            Engine::Lock lk(&e.mutex());
            e.layer(A())->viewportOpacity.clear();
            e.layer(B())->viewportOpacity.clear();
        }
        // Transport alone between two videos: the in / out points and the speed, each keeping its own media
        {
            const int v1 = e.addLayer("T1"), v2 = e.addLayer("T2");
            const quint64 t1 = e.layerId(v1), t2 = e.layerId(v2);
            CHECK(e.setLayerVideo(e.indexOfId(t1), root + "/media/h264.mp4", &err) &&
                  e.setLayerVideo(e.indexOfId(t2), root + "/media/av.mp4", &err));
            e.setLayerInOut(e.indexOfId(t1), 0.5, 1.5);
            e.setLayerSpeed(e.indexOfId(t1), 0.5);
            CHECK(e.applyLayerParts(e.indexOfId(t2), e.layerJson(e.indexOfId(t1)), Engine::PartTransport));
            {
                Engine::Lock lk(&e.mutex());
                const Layer *l = e.layer(e.indexOfId(t2));
                CHECK(std::abs(l->inPoint - 0.5) < 1e-6 && std::abs(l->outPoint - 1.5) < 1e-6 && std::abs(l->speed - 0.5) < 1e-6);
                CHECK(l->sourcePath.endsWith("av.mp4"));
            }
            e.removeLayer(e.indexOfId(t1));
            e.removeLayer(e.indexOfId(t2));
        }

        // B's picture is A's, after A's effect chain
        CHECK(e.setLayerSourceLayer(B(), idA, LayerTap::PostFx, &err));
        e.renderFrame();
        {
            Engine::Lock lk(&e.mutex());
            CHECK(e.layer(B())->type == SourceType::Layer && e.layerPicture(idB, Engine::LayerPicture::Source));
            CHECK(e.layerPicture(idB, Engine::LayerPicture::Source) == e.layerPicture(idA, Engine::LayerPicture::Final));
            CHECK(e.layerPicture(idA, Engine::LayerPicture::PreFx) != e.layerPicture(idA, Engine::LayerPicture::Final)); // A has a ROI, a color and an effect
        }
        // ... or before it
        CHECK(e.setLayerTap(B(), LayerTap::PreFx));
        e.renderFrame();
        {
            CHECK(e.layerPicture(idB, Engine::LayerPicture::Source) == e.layerPicture(idA, Engine::LayerPicture::PreFx));
        }
        // ... or its source's own picture, before its ROI, its color and its effects (nothing made again)
        CHECK(e.setLayerTap(B(), LayerTap::Source));
        e.renderFrame();
        {
            QSize sizeA;
            CHECK(e.layerPicture(idA, Engine::LayerPicture::Source, &sizeA) && e.layerPicture(idB, Engine::LayerPicture::Source) == e.layerPicture(idA, Engine::LayerPicture::Source));
            CHECK(e.layerPicture(idA, Engine::LayerPicture::Source) != e.layerPicture(idA, Engine::LayerPicture::PreFx)); // A's ROI and color make another picture
            Engine::Lock lk(&e.mutex());
            CHECK(e.layer(B())->srcWidth == sizeA.width() && e.layer(B())->srcHeight == sizeA.height());
        }
        {
            const QJsonObject saved = e.layerJson(B());
            CHECK(saved.value("source").toObject().value("tap").toString() == "source");
            CHECK(layerTapFromKey("source") == LayerTap::Source && layerTapKey(LayerTap::Source) == "source");
        }
        CHECK(e.setLayerTap(B(), LayerTap::PreFx));
        // Refused: itself, and anything that would feed the picture back on itself
        CHECK(!e.setLayerSourceLayer(B(), idB, LayerTap::PostFx, &err) && !err.isEmpty());
        CHECK(!e.setLayerSourceLayer(A(), idB, LayerTap::PostFx, &err) && !err.isEmpty());
        {
            Engine::Lock lk(&e.mutex());
            CHECK(e.layerDependsOn(idB, idA) && !e.layerDependsOn(idA, idB));
        }
        // A group has no source of its own
        const int g = e.addGroup("G", V + 0);
        CHECK(!e.setLayerSourceLayer(g, idA, LayerTap::PostFx, &err));
        // A hidden group used as a source is rendered all the same
        const quint64 idG = e.layerId(g);
        e.setStructure(tree::intoGroup(e.structure(), {idA}, idG));
        CHECK(e.setLayerSourceLayer(B(), idG, LayerTap::PostFx, &err));
        {
            Engine::Lock lk(&e.mutex());
            e.layer(e.indexOfId(idG))->enabled = false;
        }
        e.renderFrame();
        {
            CHECK(e.layerPicture(idG, Engine::LayerPicture::Final) != nullptr);
            CHECK(e.layerPicture(idB, Engine::LayerPicture::Source) == e.layerPicture(idG, Engine::LayerPicture::Final));
            Engine::Lock lk(&e.mutex());
            CHECK(e.layer(e.indexOfId(idG))->referenced);
        }
        // A member of a group cannot use its own group: the group is made of it
        CHECK(!e.setLayerSourceLayer(e.indexOfId(idA), idG, LayerTap::PostFx, &err));

        // Saved and read back
        CHECK(e.saveProject(tmp + "/layersrc.nyxmap", {}, &err));
        const QJsonObject saved = readJson(tmp + "/layersrc.nyxmap");
        err.clear(); // the refusals above left their message there
        CHECK(e.loadProject(tmp + "/layersrc.nyxmap", nullptr, &err) && err.isEmpty());
        {
            Engine::Lock lk(&e.mutex());
            const Layer *l = e.layer(e.indexOfId(idB));
            CHECK(l && l->type == SourceType::Layer && l->sourceLayer == idG && l->sourceTap == LayerTap::PostFx);
        }
        CHECK(e.saveProject(tmp + "/layersrc2.nyxmap", {}, &err));
        CHECK(saved.value("layers") == readJson(tmp + "/layersrc2.nyxmap").value("layers"));

        // The layer it used is gone, or a hand-edited project loops: the source is dropped, with a warning
        e.removeLayer(e.indexOfId(idG)); // removes the group and its member
        QStringList warnings;
        e.fixLayerReferences(&warnings);
        CHECK(warnings.size() == 1 && warnings[0].contains("gone"));
        {
            Engine::Lock lk(&e.mutex());
            CHECK(e.layer(e.indexOfId(idB))->type == SourceType::None);
        }
        e.newProject();
    }
    } // layersource

    std::printf("\n%s (%d failure(s))\n", failures ? "FAILED" : "ALL OK", failures);
    e.shutdown();
    return failures ? 1 : 0;
}
