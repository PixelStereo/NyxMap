#include "Engine.h"
#include <pxs/Midi.h>
#include <QApplication>
#include <QTimer>
#include <QElapsedTimer>
#include <QThread>
#include <atomic>
#include <thread>
#include <cstdio>
int main(int argc,char **argv) {
QApplication app(argc,argv);
    Engine engine;
    QString error;
    if (!engine.initialize(&error)) return 1;
    const QSize dispatchSize(64, 32);
    engine.setCompositionSize(dispatchSize);
    // Viewport outputs have independent dimensions. Reducing only the
    // composition still leaves a full-HD software-GPU blit on every frame.
    for (int viewport : engine.viewports()) engine.setViewportSize(viewport, dispatchSize);
    if (!engine.start()) return 1;
    const auto surfaceId=engine.layerId(engine.addLayer("Surface"));Engine::Snapshot snapshot;snapshot.name="Slow cue";snapshot.layers=engine.captureLayers();snapshot.fade=0;
    const int index=engine.addSnapshot(snapshot);const auto id=engine.snapshot(index).id;
    // A cue is recalled through the interface's recaller, once, on the engine's thread
    int recorded = 0;
    bool correctThread = false;
    engine.setCueRecallers(
        [&](int cue, const StepFade &) { ++recorded; correctThread = QThread::currentThread() == app.thread() && cue == index; },
        nullptr);
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL cue_dispatch: %s\n", why); } };
    QElapsedTimer wait;
    const auto run = [&](int ms, const std::function<bool()> &done = {}) {
        wait.restart();
        while (wait.elapsed() < ms && !(done && done())) { app.processEvents(); QThread::msleep(1); }
    };
    // Asked from another thread (OSC, the remote pages): it runs on the engine's
    std::thread asking([&] { engine.onSequencer([id](auto &sq) { sq.requestSnapshot(id); }); });
    asking.join();
    check(recorded == 0, "a command from another thread waits for the engine's");
    run(5000, [&] { return recorded > 0; });
    check(recorded == 1 && correctThread, "one recall delivered on the engine's thread");
    // STOP drops a step still in its pre-wait
    {
        Sequencer::Sequence pending;
        Sequencer::Step later;
        later.snapshot = id;
        later.preWait = .05;
        pending.steps = {later};
        engine.sequencer().add(pending);
        engine.sequencer().go();
        engine.sequencer().stopAll();
        run(250);
        check(recorded == 1, "STOP cancels a recall still waiting");
    }
    engine.setCueRecallers(nullptr, nullptr);
    // A delayed preset restores MIDI definitions: its port and timer
    // reconfiguration happen on the Engine's QObject thread.
    Interaction midi = Interaction::made(InteractionSource::Midi);
    midi.holder = surfaceId; midi.path = "opacity";
    midi.id = engine.addInteraction(midi);
    pxs::midi::Inputs *scan = nullptr;
    for (QObject *child : engine.children()) {
        if ((scan = dynamic_cast<pxs::midi::Inputs *>(child))) break;
    }
    check(scan && scan->thread() == app.thread() && scan->wanted(), "MIDI scan belongs to the GUI thread");
    engine.removeInteraction(midi.id);
    check(scan && !scan->wanted(), "removing the last MIDI definition stops scanning");
    Engine::Preset preset; preset.name = "MIDI preset"; preset.fade = 0; preset.interactions = {midi};
    const auto presetId = engine.preset(engine.addPreset(preset)).id;
    engine.sequencer().clear();
    Sequencer::Sequence sequence; Sequencer::Step step; step.preset = presetId; step.preWait = .02;
    sequence.steps = {step}; engine.sequencer().add(sequence); engine.sequencer().go();
    wait.restart();
    while ((!scan || !scan->wanted() || engine.interactions().empty()) && wait.elapsed() < 5000) {
        app.processEvents(); QThread::msleep(1);
    }
    check(scan && scan->thread() == app.thread() && scan->wanted() && !engine.interactions().empty(),
          "a delayed preset safely restarts MIDI scanning on its owner thread");
    engine.sequencer().stopAll();
    const QString master = QStringLiteral("interaction/%1/master").arg(midi.id);
    check(engine.setParameter(0, master, 0.0), "interaction settings are available after preset recall");
    app.processEvents();
    // Keep the owner thread blocked while a producer changes settings. One
    // coalesced notification must arrive on the owner thread when events resume.
    std::atomic<int> notifications{0};
    std::atomic<bool> ownerThread{true}, writesOk{true};
    auto feedback = QObject::connect(&engine, &Engine::interactionValuesChanged, &engine, [&] {
        ++notifications;
        if (QThread::currentThread() != app.thread()) ownerThread = false;
    }, Qt::DirectConnection);
    std::thread producer([&] {
        for (int n = 1; n <= 64; ++n)
            if (!engine.setParameter(0, master, double(n) / 64)) writesOk = false;
    });
    producer.join();
    check(notifications == 0, "interaction feedback remains queued while the owner thread is blocked");
    wait.restart();
    while (notifications == 0 && wait.elapsed() < 5000) { app.processEvents(); QThread::msleep(1); }
    check(writesOk && notifications == 1 && ownerThread,
          "a burst of cross-thread interaction edits emits once on the owner thread");
    check(engine.parameterValue(0, master).toDouble() == 1.0, "coalesced feedback preserves the final interaction value");
    QObject::disconnect(feedback);
    engine.shutdown();
    return failures?1:0;
}
