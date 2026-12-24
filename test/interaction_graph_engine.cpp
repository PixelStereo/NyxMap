#include "Engine.h"
#include "OscQt.h"
#include <pxs/core/osc/codec.h>
#include "InteractionOutput.h"
#include "SequenceFeedback.h"
#include <pxs/Midi.h>
#include <atomic>
#include <QElapsedTimer>
#include <QFile>
#include <QThread>
#include <QNetworkDatagram>
#include <QUdpSocket>
#include <QApplication>
#include <QTemporaryDir>
#include <cstdio>
int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    Engine engine;
    QString error;
    if (!engine.initialize(&error)) { std::fprintf(stderr, "%s\n", qPrintable(error)); return 1; }
    engine.setCompositionSize(QSize(64, 32));
    engine.setFadesManual(true);
    int failures = 0;
    auto check = [&](bool ok, const char *why) { if (!ok) { ++failures; std::printf("FAIL: %s\n", why); } };
    const auto aid = engine.layerId(engine.addLayer("Graph A"));
    const auto bid = engine.layerId(engine.addLayer("Graph B"));
    Interaction source = Interaction::made(InteractionSource::Osc);
    source.oscAddress = "/graph";
    Interaction first, second, filter;
    first.holder = aid; first.path = "opacity";
    second.holder = bid; second.path = "opacity";
    auto multiply = InteractionStage::made(InteractionFilter::Math);
    multiply.op = MathOp::Multiply; multiply.a = 2;
    filter.filters = {multiply};
    using Kind = InteractionGraph::Kind;
    InteractionGraph graph;
    graph.nodes = {{1, Kind::Source, source}, {2, Kind::Filter, filter},
                   {3, Kind::Destination, first}, {4, Kind::Destination, second}};
    check(graph.connect(1, 2) && graph.connect(2, 3) && graph.connect(2, 4), "wire graph");
    check(engine.setInteractionGraph(graph, &error), "install graph");
    InteractionEvent event;
    event.source = InteractionSource::Osc; event.address = "/graph"; event.value = .3;
    engine.feedInteraction(event);
    engine.renderFrame();
    check(std::abs(engine.parameterValue(aid, "opacity").toDouble() - .6) < 1e-5, "graph writes first layer");
    check(std::abs(engine.parameterValue(bid, "opacity").toDouble() - .6) < 1e-5, "graph writes second layer");
    check(engine.setParameter(bid, "opacity", .9), "manual edit after graph input");
    engine.renderFrame();
    check(std::abs(engine.parameterValue(bid, "opacity").toDouble() - .9) < 1e-5, "stationary graph leaves a manual edit alone");
    engine.feedInteraction(event);
    engine.renderFrame();
    check(std::abs(engine.parameterValue(bid, "opacity").toDouble() - .6) < 1e-5, "fresh input reclaims its destination");
    QTemporaryDir dir;
    check(engine.saveProject(dir.filePath("graph.nyxmap"), {}, &error), "save graph project");
    engine.newProject();
    check(engine.interactionGraph().nodes.empty(), "new project clears graph");
    check(engine.loadProject(dir.filePath("graph.nyxmap"), nullptr, &error), "load graph project");
    check(engine.interactionGraph().nodes.size() == 4, "graph persists");
    event.value = .2;
    engine.feedInteraction(event);
    engine.renderFrame();
    check(std::abs(engine.parameterValue(aid, "opacity").toDouble() - .4) < 1e-5, "loaded graph executes");
    const auto stored = engine.captureInteractions();
    engine.setInteractionGraph({});
    engine.applyInteractions(stored, 0);
    check(engine.interactionGraph().nodes.size() == 4, "snapshot interaction capture restores graph");
    const auto definition = engine.parameterValue(0, "interaction/0/graph");
    engine.setInteractionGraph({});
    check(engine.setParameter(0, "interaction/0/graph", definition), "graph can be recalled as preset parameter");
    check(engine.interactionGraph().nodes.size() == 4, "preset graph definition restores topology");
    Interaction original = source;
    original.holder = aid;
    original.path = "opacity";
    original.sharedFilters = {multiply};
    original.filters = {multiply};
    original.takeover = Takeover::Jump;
    const auto mapping = engine.addInteraction(original);
    Interaction tap;
    tap.source = InteractionSource::Internal;
    tap.sourcePath = "shared";
    second.filters = {multiply};
    second.filters.front().a = .5;
    second.takeover = Takeover::Jump;
    InteractionGraph targets;
    targets.nodes = {{1, Kind::Source, tap}, {2, Kind::Destination, second}};
    targets.nodes.front().mapping = mapping;
    check(targets.connect(1, 2) && engine.setInteractionGraph(targets), "install a second target");
    event.value = .2;
    engine.feedInteraction(event);
    engine.renderFrame();
    check(std::abs(engine.parameterValue(aid, "opacity").toDouble() - .8) < 1e-5, "shared filters run before target 1 filters");
    check(std::abs(engine.parameterValue(bid, "opacity").toDouble() - .2) < 1e-5, "target 2 receives the shared signal and its own filters");
    check(engine.saveProject(dir.filePath("targets.nyxmap"), {}, &error), "save shared and target filters");
    engine.newProject();
    check(engine.loadProject(dir.filePath("targets.nyxmap"), nullptr, &error), "reload targets");
    event.value = .15;
    engine.feedInteraction(event);
    engine.renderFrame();
    check(std::abs(engine.parameterValue(aid, "opacity").toDouble() - .6) < 1e-5 &&
          std::abs(engine.parameterValue(bid, "opacity").toDouble() - .15) < 1e-5, "both chains survive reload");
    QUdpSocket receiver;
    check(receiver.bind(QHostAddress(QHostAddress::LocalHost), 0), "bind OSC test receiver");
    ShowControl button;
    button.name = "Fire OSC";
    button.kind = ShowControl::Kind::Button;
    const auto buttonId = engine.addControl(button);
    Interaction action = Interaction::made(InteractionSource::Internal);
    action.mode = InteractionMode::Action;
    action.sourcePath = ss(QStringLiteral("control/") + qs(engine.control(buttonId)->key));
    action.conditions = {InteractionCondition{}};
    InteractionConsequence message;
    message.oscDestination = ss(QStringLiteral("127.0.0.1:%1").arg(receiver.localPort()));
    message.oscAddress = ss(QStringLiteral("/performance/go"));
    message.oscArguments = R"([7,"cue",true,"$value"])";
    action.onTrue = {message};
    engine.addInteraction(action);
    check(engine.saveProject(dir.filePath("control-osc.nyxmap"), {}, &error), "save OSC action");
    engine.newProject();
    check(engine.loadProject(dir.filePath("control-osc.nyxmap"), nullptr, &error), "reload OSC action");
    engine.renderFrame();
    app.processEvents();
    check(!receiver.hasPendingDatagrams(), "loading an OSC action is silent");
    check(engine.setControlValue(buttonId, 1) && engine.setControlValue(buttonId, 0), "quick control press and release");
    engine.renderFrame();
    app.processEvents();
    std::vector<osc::Message> messages;
    check((receiver.hasPendingDatagrams() || receiver.waitForReadyRead(2000)) &&
          oscDecode(receiver.receiveDatagram().data(), messages) && messages.size() == 1 &&
          messages.front().address == "/performance/go" && messages.front().types == "isTf" &&
          oscArguments(messages.front()).value(0).toInt() == 7 && oscArguments(messages.front()).value(1).toString() == "cue" &&
          oscArguments(messages.front()).value(3).toFloat() == 1.f, "OSC sender receives the saved custom packet on press");
    check(!receiver.hasPendingDatagrams(), "release does not send a second packet");
    const auto mappingFor = [&](const InteractionOutput &output) {
        auto route = Interaction::made(InteractionSource::Osc);
        route.oscAddress = "/test/output";
        route.path = ss(output.path());
        return route;
    };
    FixturePatch patch = engine.fixturePatch();
    DmxOutput dmx;
    dmx.id = 42;
    dmx.name = "Test DMX";
    engine.devices().setDmxOutputs({dmx});
    const auto midi = engine.addMidiOutput("Test MIDI");
    std::atomic<int> cc{-1};
    engine.timecodeRouter().setTestSink([&](quint64 id, const std::vector<uint8_t> &bytes) {
        if (id == midi && bytes.size() == 3 && bytes[0] == 0xb1 && bytes[1] == 10) cc = bytes[2];
    });
    engine.addInteraction(mappingFor({"osc", qs(message.oscDestination), "/mapping/out", {QStringLiteral("$value")}}));
    engine.addInteraction(mappingFor({"dmx", "42", {}, {}, 9, 2}));
    engine.addInteraction(mappingFor({"midi", QString::number(midi), {}, {}, 2, 10}));
    event.address = "/test/output";
    event.value = .5;
    engine.feedInteraction(event);
    engine.renderFrame();
    app.processEvents();
    messages.clear();
    check((receiver.hasPendingDatagrams() || receiver.waitForReadyRead(2000)) &&
          oscDecode(receiver.receiveDatagram().data(), messages) && messages.size() == 1 &&
          messages.front().address == "/mapping/out" && oscArguments(messages.front()).value(0).toFloat() == .5f,
          "a mapping writes its filtered value to an OSC target");
    const auto universe = engine.dmxUniverse(dmx.id, 3); // the mapping names Art-Net's 2: the third of the application
    check(universe.size() == 512 && quint8(universe.at(8)) == 128, "a mapping writes to the selected DMX universe and channel");
    for (int i = 0; i < 100 && cc == -1; ++i) QThread::msleep(5);
    check(cc == 64, "a mapping sends MIDI CC to the selected output");
    engine.timecodeRouter().setTestSink({});

    SequenceFeedback feedback(&engine);
    feedback.setTargets({qs(message.oscDestination)});
    feedback.setEnabled(true);
    const auto receivedControlFeedback = [&](bool expected) {
        bool received = false;
        // A datagram takes a moment to reach the receiver's socket: waited for when one is expected, a short while when not
        if (!receiver.hasPendingDatagrams()) receiver.waitForReadyRead(expected ? 1000 : 40);
        while (receiver.hasPendingDatagrams()) {
            messages.clear();
            if (oscDecode(receiver.receiveDatagram().data(), messages))
                for (const auto &packet : messages)
                    received |= packet.address == '/' + action.sourcePath;
        }
        return received;
    };
    feedback.sendNow(false);
    check(!receivedControlFeedback(false), "an unchanged control sends no feedback");
    engine.setControlValue(buttonId, 1);
    feedback.sendNow(false);
    check(receivedControlFeedback(true), "a changed control is sent as OSC feedback");
    feedback.sendNow(false);
    check(!receivedControlFeedback(false), "feedback does not resend the control's unchanged value");
    // A parameter that is written tells the feedback by itself: no read goes round, nothing is polled
    {
        const int layerIndex = engine.addLayer("Feedback layer");
        const quint64 layerId = engine.layerId(layerIndex);
        feedback.sendNow(false); // the layer is in the namespace: its values are the baseline
        const auto sawOpacity = [&](bool expected) {
            bool seen = false;
            if (!receiver.hasPendingDatagrams()) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50); // the queued read
                receiver.waitForReadyRead(expected ? 1000 : 40);
            }
            while (receiver.hasPendingDatagrams()) {
                messages.clear();
                if (oscDecode(receiver.receiveDatagram().data(), messages))
                    for (const auto &packet : messages) seen |= qs(packet.address).endsWith(QLatin1String("/opacity"));
            }
            return seen;
        };
        while (receiver.hasPendingDatagrams()) receiver.receiveDatagram();
        check(!sawOpacity(false), "nothing written: nothing sent");
        engine.setParameter(layerId, "opacity", 0.3);
        check(sawOpacity(true), "a parameter written is sent as OSC feedback, without a read going round");
        check(!sawOpacity(false), "and not again");
    }
    feedback.setEnabled(false);

    // An OSC message received on a device's IN patch drives an ordinary interaction.
    {
        QUdpSocket probe;
        check(probe.bind(QHostAddress::LocalHost, 0), "reserve a port for the device OSC input");
        auto endpoint = *pxs::core::device::defaultEndpoint(pxs::devices::Kind::Osc);
        endpoint.port = probe.localPort();
        probe.close();
        auto device = *pxs::core::device::defaultDevice(pxs::devices::Kind::Osc);
        device.name = "OSC input";
        pxs::devices::Address address;
        address.path = "/opacity";
        device.addresses = {address};
        const auto port = engine.devices().addEndpoint(endpoint);
        device.patches = {{port, pxs::devices::Direction::In}};
        const auto id = engine.devices().add(device);
        auto mapping = Interaction::made(InteractionSource::Device);
        mapping.sourceHolder = id;
        mapping.sourcePath = "/opacity";
        mapping.holder = aid;
        mapping.path = "opacity";
        engine.addInteraction(mapping);
        const auto packet = oscPacket(oscMessage(QStringLiteral("/opacity"), QStringLiteral("f"), {0.375f}));
        check(engine.devices().online(id) && probe.writeDatagram(packet, QHostAddress::LocalHost, endpoint.port) == packet.size(),
              "send OSC to the device");
        double value = 0;
        QElapsedTimer timeout;
        timeout.start();
        while ((!engine.devices().value(id, "/opacity", &value) || value != .375) && timeout.elapsed() < 1000)
            app.processEvents();
        engine.renderFrame();
        check(engine.devices().value(id, "/opacity", &value) && value == .375 &&
              engine.parameterValue(aid, "opacity").toDouble() == .375, "a device address routes into the interaction runner");
    }

    bool virtualMidi = pxs::midi::available() && pxs::midi::virtualPorts();
#ifdef Q_OS_LINUX
    virtualMidi = virtualMidi && QFile::exists(QStringLiteral("/dev/snd/seq"));
#endif
    if (virtualMidi) {
        engine.newProject();
        const auto id = engine.devices().applicationMidiDevice();
        const auto *device = engine.devices().find(id);
        check(device && engine.devices().online(id), "NyxMap's virtual MIDI device is online");
        pxs::midi::Output external;
        std::string openError;
        const bool opened = external.open("NyxMap Midi In", &openError);
        if (!opened) error = qs(openError);
        check(opened, "an external sender opens NyxMap Midi In");
        if (opened) {
            engine.setInteractionLearn(true, InteractionSource::Midi);
            external.send(pxs::midi::controlChange(2, 21, .5));
            std::vector<InteractionEvent> learned;
            for (int i = 0; i < 100 && learned.empty(); ++i) {
                app.processEvents();
                learned = engine.takeLearnedInteractions(0);
                if (learned.empty()) QThread::msleep(5);
            }
            engine.setInteractionLearn(false);
            check(learned.size() == 1 && learned.front().port == QStringLiteral("NyxMap Midi In") &&
                  learned.front().channel == 2 && learned.front().number == 21,
                  "MIDI learn sees the application's virtual input by name");
        }
    }
    engine.shutdown();
    return failures ? 1 : 0;
}
