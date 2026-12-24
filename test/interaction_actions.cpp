// An interaction in Action mode: the source's value tested against conditions (=, ≠, >, ≥, <, ≤, in / out of range,
// all or any), the "if true" actions done when the answer becomes true, the "if false" ones when it becomes false —
// a switch, a number, a show action. Saved with the project; a snapshot does not hold its definition.
// Standalone CTest area: nyxmap_tests --area interaction_actions.
#include "OscQt.h"
#include "EngineInternal.h"
#include "InteractionOutput.h"
#include "Osc.h"
#include <pxs/core/osc/codec.h>
#include <QNetworkDatagram>
#include <QUdpSocket>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <cstdio>

int runInteractionActionTests(Engine &e, const QString &tmp)
{
    int failures = 0;
    auto check = [&](bool ok, const char *what) {
        if (ok) return;
        std::printf("FAIL interaction_actions: %s\n", what);
        ++failures;
    };
    auto near = [](double a, double b) { return std::abs(a - b) < 1e-6; };
    e.newProject();
    e.setFadesManual(true);
    auto layer = [&](const char *name) {
        const int i = e.addLayer(QString::fromLatin1(name));
        e.layer(i)->type = SourceType::Text; // no GPU source needed
        return e.layerId(i);
    };
    const quint64 a = layer("A"), b = layer("B");
    auto opacity = [&](quint64 id) { return e.parameterValue(id, "opacity").toDouble(); };
    auto visible = [&](quint64 id) { return e.layer(e.indexOfId(id))->enabled; };
    auto press = [&](const char *key, double v) {
        InteractionEvent ev;
        ev.source = InteractionSource::Keyboard;
        ev.address = ss(QString::fromLatin1(key));
        ev.value = v;
        e.feedInteraction(ev);
    };

    // A key: pressed, B is hidden; let go, it shows again
    Interaction key = Interaction::made(InteractionSource::Keyboard);
    key.key = ss(QStringLiteral("H"));
    key.mode = InteractionMode::Action;
    key.conditions = {InteractionCondition{ConditionOp::GreaterOrEqual, 0.5, 1}};
    key.onTrue = {InteractionConsequence{b, ss(QStringLiteral("enable")), 0}};
    key.onFalse = {InteractionConsequence{b, ss(QStringLiteral("enable")), 1}};
    const quint64 keyId = e.addInteraction(key);
    e.renderFrame();
    check(visible(b), "nothing before the key");
    press("H", 1);
    e.renderFrame();
    check(!visible(b), "pressed: the action if true");
    press("H", 0);
    e.renderFrame();
    check(visible(b), "let go: the action if false");
    press("H", 1);
    press("H", 0);
    e.renderFrame();
    check(visible(b), "pressed and let go in one frame: both, in order");
    e.removeInteraction(keyId);

    // A mapping without a target yet: its source is shown moving all the same, and nothing is written
    Interaction loose = Interaction::made(InteractionSource::Keyboard);
    loose.key = ss(QStringLiteral("L"));
    const quint64 looseId = e.addInteraction(loose);
    press("L", 1);
    e.renderFrame();
    std::vector<Engine::InteractionLevel> levels;
    check(e.sampleInteractionLevels(&levels) &&
              std::any_of(levels.begin(), levels.end(), [&](const auto &l) { return l.id == looseId && near(l.input, 1); }),
          "no target: the source is shown");
    check(visible(b) && near(opacity(a), 1) && near(opacity(b), 1), "no target: nothing written");
    e.removeInteraction(looseId);

    // No condition: each value the source gives does the actions if true (counted in the journal)
    Interaction each = key;
    each.conditions.clear();
    each.onTrue = {InteractionConsequence{b, ss(QStringLiteral("enable")), 1}};
    each.onFalse.clear();
    const quint64 eachId = e.addInteraction(each);
    e.takeFrameTimingWindow();
    for (int n = 0; n < 3; ++n) {
        press("H", 1);
        e.renderFrame();
    }
    int acted = 0;
    for (const auto &j : e.takeFrameTimingWindow().journal)
        acted += j.kind == QLatin1String("interaction") && j.detail == QStringLiteral("%1 true").arg(eachId);
    check(acted == 3, "no condition: each press does the actions");
    e.removeInteraction(eachId);

    // Internal: A's opacity in a range sets B's
    Interaction range = Interaction::made(InteractionSource::Internal);
    range.sourceHolder = a;
    range.sourcePath = ss(QStringLiteral("opacity"));
    range.mode = InteractionMode::Action;
    range.conditions = {InteractionCondition{ConditionOp::InRange, 0.2, 0.4}};
    range.onTrue = {InteractionConsequence{b, ss(QStringLiteral("opacity")), 0.9}};
    range.onFalse = {InteractionConsequence{b, ss(QStringLiteral("opacity")), 0.1}};
    check(e.setParameter(a, "opacity", 0.8) && e.setParameter(b, "opacity", 0.5), "set the opacities");
    const quint64 rangeId = e.addInteraction(range);
    e.renderFrame();
    check(near(opacity(b), 0.5), "false at first: nothing to undo");
    e.setParameter(a, "opacity", 0.3);
    e.renderFrame();
    check(near(opacity(b), 0.9), "in the range: if true");
    e.setParameter(b, "opacity", 0.5);
    e.setParameter(a, "opacity", 0.35);
    e.renderFrame();
    check(near(opacity(b), 0.5), "still true: nothing done again");
    e.setParameter(a, "opacity", 0.8);
    e.renderFrame();
    check(near(opacity(b), 0.1), "out of the range: if false");

    // A condition changed: tried again on the source's current value (which does not move)
    Interaction wider = e.interactions().back();
    wider.conditions = {InteractionCondition{ConditionOp::InRange, 0.2, 0.9}};
    check(e.setInteraction(wider), "widen the range");
    e.renderFrame();
    check(near(opacity(b), 0.9), "a changed condition is tried again at once");
    wider.conditions = {InteractionCondition{ConditionOp::InRange, 0.2, 0.4}};
    e.setInteraction(wider);
    e.renderFrame();
    e.setParameter(a, "opacity", 0.3);
    e.renderFrame();
    e.setParameter(a, "opacity", 0.8);
    e.renderFrame();
    check(near(opacity(b), 0.1), "back to the narrow range");

    // Any of them: below 0.2 or above 0.7
    Interaction any = e.interactions().back();
    any.conditions = {InteractionCondition{ConditionOp::Less, 0.2, 0}, InteractionCondition{ConditionOp::Greater, 0.7, 0}};
    any.conditionsAll = false;
    check(e.setInteraction(any), "edit the conditions");
    e.setParameter(a, "opacity", 0.5);
    e.renderFrame();
    e.setParameter(a, "opacity", 0.9);
    e.renderFrame();
    check(near(opacity(b), 0.9), "any condition: one is enough");
    any.conditionsAll = true;
    check(e.setInteraction(any), "all of them");
    e.setParameter(a, "opacity", 0.5);
    e.renderFrame();
    e.setParameter(a, "opacity", 0.95);
    e.renderFrame();
    check(near(opacity(b), 0.1), "all conditions: never both");

    // Each operator
    auto is = [](ConditionOp op, double x, double v, double w = 0) { return InteractionCondition{op, v, w}.test(x); };
    check(is(ConditionOp::Equal, 3, 3) && !is(ConditionOp::Equal, 3.01, 3), "=");
    check(is(ConditionOp::NotEqual, 2, 3) && !is(ConditionOp::NotEqual, 3, 3), "≠");
    check(is(ConditionOp::Greater, 4, 3) && !is(ConditionOp::Greater, 3, 3), ">");
    check(is(ConditionOp::GreaterOrEqual, 3, 3) && !is(ConditionOp::GreaterOrEqual, 2, 3), "≥");
    check(is(ConditionOp::Less, 2, 3) && !is(ConditionOp::Less, 3, 3), "<");
    check(is(ConditionOp::LessOrEqual, 3, 3) && !is(ConditionOp::LessOrEqual, 4, 3), "≤");
    check(is(ConditionOp::InRange, 5, 8, 2) && !is(ConditionOp::InRange, 9, 2, 8), "in range (either order)");
    check(is(ConditionOp::OutOfRange, 9, 2, 8) && !is(ConditionOp::OutOfRange, 5, 2, 8), "out of range");

    // A locked layer is left alone
    e.setParameter(b, "opacity", 0.5);
    e.layer(e.indexOfId(b))->locked = true;
    e.setParameter(a, "opacity", 0.3);
    e.renderFrame();
    check(near(opacity(b), 0.5), "a locked layer is left alone");
    e.layer(e.indexOfId(b))->locked = false;

    // A show action: the blackout, done on the engine's thread
    any.conditions = {InteractionCondition{ConditionOp::Greater, 0.5, 0}};
    any.onTrue = {InteractionConsequence{0, ss(QStringLiteral("show/blackout")), 1}};
    any.onFalse = {InteractionConsequence{0, ss(QStringLiteral("show/blackout")), 0}};
    check(e.setInteraction(any), "a show action");
    e.setParameter(a, "opacity", 0.9);
    e.renderFrame();
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 30) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    check(e.blackout(), "the blackout, set by an action");
    e.setBlackout(false, 0);

    // Saved with its definition; a snapshot's state of it leaves that alone
    const Interaction back = interactionFromJson(interactionToJson(any));
    check(back.isAction() && back.conditions == any.conditions && back.conditionsAll == any.conditionsAll &&
              back.onTrue == any.onTrue && back.onFalse == any.onFalse,
          "an Action read back as it was written");
    Interaction xy = any;
    xy.xyInputs = {Interaction::made(InteractionSource::Osc)};
    check(!interactionFromJson(interactionToJson(xy)).isAction(), "an XY mapping is never read back as an Action");
    bool keptDefinition = false;
    for (const QJsonValue &v : e.captureInteractions()) {
        const QJsonObject state = v.toObject().value("params").toObject();
        keptDefinition |= state.contains("conditions") || state.contains("if_true") || state.contains("mode");
    }
    check(!keptDefinition, "a snapshot keeps its on / off, not its definition");
    QString err;
    const QString file = tmp + QStringLiteral("/interaction-actions.nyxmap");
    check(e.saveProject(file, {}, &err), "save the project");
    e.newProject();
    check(e.loadProject(file, nullptr, &err), "open it again");
    bool found = false;
    for (const Interaction &x : e.interactions())
        if (x.id == rangeId && x.isAction() && x.onTrue.size() == 1 && x.onTrue.front().path == QLatin1String("show/blackout"))
            found = true;
    check(found, "an Action saved with the project");

    // A number over its time: from where it is, eased by its curve; the answer changing midway goes back from there;
    // something else that moves it takes it over; a switch is set at once
    e.newProject();
    e.setFadesManual(true);
    const quint64 c = layer("C");
    e.setParameter(c, "opacity", 1.0);
    Interaction fade = Interaction::made(InteractionSource::Keyboard);
    fade.key = ss(QStringLiteral("F"));
    fade.mode = InteractionMode::Action;
    fade.conditions = {InteractionCondition{ConditionOp::GreaterOrEqual, 0.5, 1}};
    fade.onTrue = {InteractionConsequence{c, ss(QStringLiteral("opacity")), 0, 2, 0}}; // 2 s, linear
    fade.onFalse = {InteractionConsequence{c, ss(QStringLiteral("opacity")), 1, 1, 0}}; // 1 s
    fade.id = e.addInteraction(fade);
    e.renderFrame();
    press("F", 1);
    e.renderFrame();
    check(near(opacity(c), 1), "a fade starts where the value is");
    e.advanceFades(0.5);
    check(near(opacity(c), 0.75), "a quarter of its time: a quarter of the way");
    press("F", 0);
    e.renderFrame();
    e.advanceFades(0.5);
    check(near(opacity(c), 0.875), "let go midway: back from where it was");
    e.advanceFades(1);
    check(near(opacity(c), 1), "there at the end of its time");
    press("F", 1);
    e.renderFrame();
    e.advanceFades(0.5);
    e.setParameter(c, "opacity", 0.2);
    e.advanceFades(1);
    check(near(opacity(c), 0.2), "moved by something else: the fade lets go");
    press("F", 0);
    e.renderFrame();
    e.advanceFades(1);
    fade.onTrue = {InteractionConsequence{c, ss(QStringLiteral("opacity")), 0, 2, 1}}; // ease in
    check(e.setInteraction(fade), "an eased fade");
    press("F", 1);
    e.renderFrame();
    e.advanceFades(1);
    check(near(opacity(c), 0.75), "eased in: slow at first");
    e.advanceFades(1);
    press("F", 0);
    e.renderFrame();
    e.advanceFades(1);
    fade.onTrue = {InteractionConsequence{c, ss(QStringLiteral("enable")), 0, 2, 0}};
    check(e.setInteraction(fade), "a switch with a time");
    press("F", 1);
    e.renderFrame();
    check(!visible(c), "a switch is set at once, whatever its time");
    const Interaction timed = interactionFromJson(interactionToJson(fade));
    check(timed.onTrue == fade.onTrue && timed.onFalse == fade.onFalse && near(timed.onFalse.front().time, 1),
          "an action's time and curve read back as written");

    // A named PXS OSC device receives an interaction using its declared range.
    QUdpSocket receiver;
    check(receiver.bind(QHostAddress::LocalHost, 0), "bind the OSC device receiver");
    pxs::devices::Endpoint endpoint;
    endpoint.kind = pxs::devices::Kind::Osc;
    endpoint.name = "Device receiver";
    endpoint.host = "127.0.0.1";
    endpoint.port = receiver.localPort();
    const quint64 endpointId = e.devices().addEndpoint(endpoint);
    pxs::devices::Device device;
    device.kind = pxs::devices::Kind::Osc;
    device.name = "Device receiver";
    device.patches = {pxs::devices::Patch{endpointId, pxs::devices::Direction::Out, 1, 1, 1}};
    device.addresses = {{"/gain", -20, 20}};
    const quint64 deviceId = e.devices().add(device);
    Interaction mapping = Interaction::made(InteractionSource::Keyboard);
    mapping.key = ss(QStringLiteral("D"));
    mapping.path = ss(InteractionOutput{QStringLiteral("device"), QString::number(deviceId), QStringLiteral("/gain"), {}}.path());
    e.addInteraction(mapping);
    const auto send = [&](double input, double expected) {
        press("D", input);
        e.renderFrame();
        QElapsedTimer wait;
        wait.start();
        while (!receiver.hasPendingDatagrams() && wait.elapsed() < 1000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        std::vector<osc::Message> received;
        if (receiver.hasPendingDatagrams()) oscDecode(receiver.receiveDatagram().data(), received);
        return received.size() == 1 && received.front().address == "/gain" &&
               near(oscArguments(received.front()).value(0).toDouble(), expected);
    };
    check(deviceId && send(1, 20), "interaction sends through the shared OSC device");
    const QString deviceProject = tmp + QStringLiteral("/interaction-devices.nyxmap");
    check(e.saveProject(deviceProject, {}, &err), "save the device and its interaction");
    e.newProject();
    // By its name: its id is free again, and a device found on the network meanwhile moves the ids of the new show
    bool cleared = true;
    for (const pxs::devices::Device *d : e.devices().devices()) cleared = cleared && d->name != device.name;
    check(cleared, "new show clears the manual device");
    check(e.loadProject(deviceProject, nullptr, &err), "load the device show");
    check(e.devices().find(deviceId) && send(0, -20), "reloaded target uses the same device ID and range");

    // An OSCQuery device discovers a writable parameter and writes it using the advertised OSC port.
    Engine remote;
    check(remote.initialize(&err), "initialize the remote OSCQuery show");
    const quint64 remoteLayer = remote.layerId(remote.addLayer("Receiver"));
    OscServer remoteServer(&remote);
    check(remoteServer.start(0, 0, QStringLiteral("Device fixture"), false, QStringLiteral("127.0.0.1")),
          "start the remote OSCQuery server");
    const quint64 queryId = e.devices().addOscQuery(QStringLiteral("127.0.0.1"), remoteServer.queryPort());
    QElapsedTimer queryWait;
    queryWait.start();
    while (!e.devices().online(queryId) && queryWait.elapsed() < 3000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    check(e.devices().online(queryId), "PXS discovers the remote namespace");
    mapping.key = ss(QStringLiteral("Q"));
    mapping.path = ss(InteractionOutput{QStringLiteral("device"), QString::number(queryId),
                                      QStringLiteral("/layer/Receiver/opacity"), {}}.path());
    e.addInteraction(mapping);
    press("Q", 0.25);
    e.renderFrame();
    queryWait.restart();
    while (!near(remote.parameterValue(remoteLayer, "opacity").toDouble(), 0.25) && queryWait.elapsed() < 3000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    check(near(remote.parameterValue(remoteLayer, "opacity").toDouble(), 0.25),
          "interaction drives the external OSCQuery parameter");

    e.setFadesManual(false);
    if (!failures) std::printf("interaction_actions: OK\n");
    return failures;
}
