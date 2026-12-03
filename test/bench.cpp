// Playback benchmark: several videos at once, as the show plays them.
//
//   nyxmap_bench [--seconds S] [--fps F] [--comp WxH] [--isf filter.fs] [--decode] [--copy] [--software] file...
//
// Default: every file in a layer of one composition (a grid), played by the render thread for S seconds;
// for each layer, the frames it showed per second against the file's own rate, and the rate of the render.
// --decode: the decoders alone (no GPU), each file's frames fetched as fast as they come.
// --copy: hardware frames copied to upload buffers, as before zero copy (macOS), to compare.
// --software: no hardware decoding.
// --isf: add an effect to every video layer; repeat the option to build a chain.
// --capture: save the final composition to an image after collecting timings.
#include "Engine.h"
#include "BenchmarkRates.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

static int decodeOnly(const QStringList &files, double seconds)
{
    std::vector<std::unique_ptr<VideoDecoder>> dec;
    for (const QString &f : files) {
        auto d = std::make_unique<VideoDecoder>();
        QString err;
        if (!d->open(f, &err)) {
            std::printf("%s: %s\n", qPrintable(f), qPrintable(err));
            return 1;
        }
        Timeline t;
        t.mode = Timeline::Loop;
        d->setTimeline(t);
        d->seek(0);
        dec.push_back(std::move(d));
    }
    std::vector<VideoFrame> frames(dec.size());
    std::vector<int> got(dec.size(), 0);
    QElapsedTimer tm;
    tm.start();
    while (tm.elapsed() < seconds * 1000) {
        bool any = false;
        for (size_t i = 0; i < dec.size(); ++i)
            if (dec[i]->fetch((got[i] + 0.5) / dec[i]->fps(), frames[i])) {
                ++got[i];
                any = true;
            }
        if (!any) QThread::usleep(200);
    }
    const double s = tm.elapsed() / 1000.0;
    std::printf("Decoding only, %.1f s, %d CPU threads\n", s, QThread::idealThreadCount());
    for (size_t i = 0; i < dec.size(); ++i) {
        std::printf("  %-34s %-26s %5dx%-5d %6.1f frames/s (file: %.2f)\n", qPrintable(QFileInfo(files[int(i)]).fileName()),
                    qPrintable(dec[i]->codecName()), dec[i]->width(), dec[i]->height(), got[i] / s, dec[i]->fps());
        const VideoDecoder::Metrics m = dec[i]->metrics();
        std::printf("      decode p95/p99/max %.2f/%.2f/%.2f ms; decoded %llu; budget holds %llu; threads %d\n",
                    m.decodeTimeP95Ms, m.decodeTimeP99Ms, m.decodeTimeMaxMs,
                    static_cast<unsigned long long>(m.decodedFrames),
                    static_cast<unsigned long long>(m.budgetHolds), dec[i]->decodeThreads());
    }
    return 0;
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);

    double seconds = 10, fps = 60;
    QSize comp(3840, 2160);
    bool decode = false, copy = false, software = false;
    QStringList files, effects;
    QString capture;
    bool mipmaps = false;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        const QString a = args[i];
        if (a == "--seconds" && i + 1 < args.size()) seconds = args[++i].toDouble();
        else if (a == "--fps" && i + 1 < args.size()) fps = args[++i].toDouble();
        else if (a == "--comp" && i + 1 < args.size()) {
            const QStringList wh = args[++i].split('x');
            if (wh.size() == 2) comp = QSize(wh[0].toInt(), wh[1].toInt());
        } else if (a == "--isf") {
            if (i + 1 >= args.size()) {
                std::fputs("--isf requires an effect file\n", stderr);
                return 1;
            }
            effects << args[++i];
        } else if (a == "--capture" && i + 1 < args.size()) capture = args[++i];
        else if (a == "--decode") decode = true;
        else if (a == "--copy") copy = true;
        else if (a == "--software") software = true;
        else if (a == "--mipmaps") mipmaps = true; // the layers drawn smaller, with mipmaps (off by default)
        else files << a;
    }
    if (files.isEmpty()) {
        std::printf("usage: nyxmap_bench [--seconds S] [--fps F] [--comp WxH] [--isf filter.fs] [--decode] [--copy] [--software] [--mipmaps] file...\n");
        return 1;
    }
    if (!std::isfinite(seconds) || seconds <= 0 || !std::isfinite(fps) || fps <= 0 ||
        comp.width() <= 0 || comp.height() <= 0) {
        std::printf("Duration, frame rate and composition dimensions must be positive finite values.\n");
        return 1;
    }
    if (software) VideoDecoder::setHardwareDecoding(false);
    if (decode) {
        if (!effects.isEmpty()) {
            std::fputs("--isf requires the render benchmark\n", stderr);
            return 1;
        }
        return decodeOnly(files, seconds);
    }

    Engine e;
    QString err;
    if (!e.initialize(&err)) {
        std::printf("Engine: %s\n", qPrintable(err));
        return 1;
    }
    e.setCompositionSize(comp);
    Engine::RenderSettings rs;
    rs.frameRate = fps;
    rs.samples = 0;
    rs.mipmaps = mipmaps ? 1 : 0;
    e.setRenderSettings(rs);
    if (!e.start()) {
        std::puts("No render thread on this platform");
        return 1;
    }
    // The renderer owns the shared hardware video device, so create it before the decoders.
    QElapsedTimer startup;
    startup.start();
    while (!e.frameCount() && startup.elapsed() < 5000) QThread::msleep(5);
    if (!e.frameCount() || e.gpuRenderer().isEmpty()) {
        std::fputs("The graphics device did not start\n", stderr);
        return 1;
    }
    if (copy) VideoDecoder::setZeroCopy(false); // after the engine set it
    std::printf("Hardware decoding: %s, zero copy: %s\n", VideoDecoder::hardwareDecoding() ? "on" : "off",
                VideoDecoder::zeroCopy() ? "on" : "off");
    const int n = int(files.size()), cols = int(std::ceil(std::sqrt(double(n)))), rows = (n + cols - 1) / cols;
    std::vector<quint64> ids;
    for (int k = 0; k < n; ++k) {
        const int i = e.addLayer(QFileInfo(files[k]).fileName(), e.layerCount());
        if (!e.setLayerVideo(i, files[k], &err)) {
            std::printf("%s: %s\n", qPrintable(files[k]), qPrintable(err));
            return 1;
        }
        for (const QString &effect : effects) {
            if (e.addEffect(i, effect, &err) < 0) {
                std::fprintf(stderr, "%s: %s\n", qPrintable(effect), qPrintable(err));
                return 1;
            }
        }
        Engine::Lock lk(&e.mutex());
        Layer *l = e.layer(i);
        const double x = double(k % cols) / cols, y = double(k / cols) / rows, w = 1.0 / cols, h = 1.0 / rows;
        l->mapping.setCorner(0, QPointF(x, y));
        l->mapping.setCorner(1, QPointF(x + w, y));
        l->mapping.setCorner(2, QPointF(x + w, y + h));
        l->mapping.setCorner(3, QPointF(x, y + h));
        ids.push_back(l->id);
    }
    QThread::msleep(effects.isEmpty() ? 1500 : 3000); // allow decoder queues and effect pipelines to warm up
    std::vector<quint64> start(static_cast<size_t>(n), 0);
    for (int k = 0; k < n; ++k) start[size_t(k)] = e.videoFramesShown(e.indexOfId(ids[size_t(k)]));
    std::vector<VideoDecoder::Metrics> before(static_cast<size_t>(n));
    {
        Engine::Lock lk(&e.mutex());
        for (int k = 0; k < n; ++k)
            before[size_t(k)] = e.layer(e.indexOfId(ids[size_t(k)]))->video->metrics();
    }
    const quint64 frames0 = e.frameCount();
    e.resetFrameTiming(); // the warm-up is not counted
    QElapsedTimer tm;
    tm.start();
    std::vector<double> waits; // how long the interface waits for the engine's lock (ms), sampled as it would
    while (tm.elapsed() < seconds * 1000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        e.acknowledgeFrame();
        QElapsedTimer w;
        w.start();
        { Engine::Lock lk(&e.mutex()); }
        waits.push_back(w.nsecsElapsed() / 1e6);
        QThread::msleep(7);
    }
    const double s = tm.elapsed() / 1000.0;
    const double renderFps = (e.frameCount() - frames0) / s;
    std::printf("Renderer: %s; ISF effects per layer: %d\n", qPrintable(e.gpuRenderer()), int(effects.size()));
    std::printf("Playing together: %d layers, composition %dx%d, %.1f s, render asked %.0f fps, got %.1f fps\n", n,
                comp.width(), comp.height(), s, fps, renderFps);
    if (!waits.empty()) {
        std::sort(waits.begin(), waits.end());
        double mean = 0;
        for (double x : waits) mean += x;
        mean /= double(waits.size());
        std::printf("Interface waiting for the lock: mean %.2f ms, p99 %.2f ms, max %.2f ms (%zu samples)\n", mean,
                    waits[std::min(waits.size() - 1, size_t(double(waits.size()) * 0.99))], waits.back(), waits.size());
    }
    {
        const FrameTiming::Stats t = e.frameTiming();
        std::printf("Frames: %llu, missed deadlines %llu, interval p50/p95/p99/max %.2f/%.2f/%.2f/%.2f ms\n",
                    static_cast<unsigned long long>(t.frames), static_cast<unsigned long long>(t.missed),
                    t.interval.percentile(0.5), t.interval.percentile(0.95), t.interval.percentile(0.99), t.interval.max);
        std::printf("      compute p99/max %.2f/%.2f ms, present p99/max %.2f/%.2f ms, outputs dropped %llu\n",
                    t.compute.percentile(0.99), t.compute.max, t.present.percentile(0.99), t.present.max,
                    static_cast<unsigned long long>(e.frameTimingJson().value("outputs_dropped").toDouble()));
    }
    bool allGood = true;
    for (int k = 0; k < n; ++k) {
        const int i = e.indexOfId(ids[size_t(k)]);
        const quint64 shown = e.videoFramesShown(i) - start[size_t(k)];
        QString codec, format;
        bool hardware = false, nativeSurface = false;
        QString effectError;
        double fileFps = 0;
        {
            Engine::Lock lk(&e.mutex());
            const Layer *l = e.layer(i);
            codec = l->video->codecName();
            hardware = l->video->hardwareActive();
            nativeSurface = l->frame.layout && l->frame.layout->surface;
            for (const auto &effect : l->effects)
                if (!effect->error().isEmpty()) effectError = effect->error();
            fileFps = l->video->fps();
            format = l->frame.layout ? l->frame.layout->description : QString();
        }
        const double rate = shown / s;
        const auto rates = benchmarkRates(fps, renderFps, fileFps, rate);
        const bool good = rates.layerPassed;
        allGood = allGood && rates.passed() && effectError.isEmpty();
        if (!effectError.isEmpty()) std::fprintf(stderr, "ISF failed: %s\n", qPrintable(effectError));
        VideoDecoder::Metrics m;
        {
            Engine::Lock lk(&e.mutex());
            const Layer *l = e.layer(i);
            if (l && l->video) m = l->video->metrics();
        }
        std::printf("  %-34s %-26s %6.1f frames/s; target %.2f (source %.2f)  %s  [%s]\n", qPrintable(QFileInfo(files[k]).fileName()),
                    qPrintable(codec), rate, rates.layerTarget, fileFps, good ? "ok" : "DROPS", qPrintable(format));
        std::printf("      decode p95/p99/max %.2f/%.2f/%.2f ms, over a frame %llu; late %llu; skipped %llu; fetch misses %llu; queue high %llu\n",
                    m.decodeTimeP95Ms, m.decodeTimeP99Ms, m.decodeTimeMaxMs,
                    static_cast<unsigned long long>(m.decodesOverFrame),
                    static_cast<unsigned long long>(m.lateFrames),
                    static_cast<unsigned long long>(m.skippedFrames),
                    static_cast<unsigned long long>(m.fetchMisses),
                    static_cast<unsigned long long>(m.queueHighWatermark));
        const auto &initial = before[size_t(k)];
        std::printf("      %s decoding, %s delivery; during sample: %llu late, %llu skipped, %llu fetch misses\n",
                    hardware ? "hardware" : "software", nativeSurface ? "native GPU surface" : "CPU upload",
                    static_cast<unsigned long long>(m.lateFrames - initial.lateFrames),
                    static_cast<unsigned long long>(m.skippedFrames - initial.skippedFrames),
                    static_cast<unsigned long long>(m.fetchMisses - initial.fetchMisses));
        std::printf("      decoded %llu; budget holds %llu; decode total %.1f ms\n",
                    static_cast<unsigned long long>(m.decodedFrames),
                    static_cast<unsigned long long>(m.budgetHolds), m.decodeTimeTotalMs);
    }
    if (!capture.isEmpty() && !e.grabOutput().save(capture)) {
        std::fprintf(stderr, "Failed to write %s\n", qPrintable(capture));
        allGood = false;
    }
    e.stop();
    std::printf(allGood ? "Render and every layer met their requested rates.\n" : "Render or layer delivery missed its requested rate.\n");
    return allGood ? 0 : 2;
}
