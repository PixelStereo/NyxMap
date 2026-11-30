// A new project starts with its devices: an OSC device out to 127.0.0.1:1234, a MIDI device NyxMap in and out, and the
// Art-Net and sACN outputs, all patched on the ports.
#include "Engine.h"
#include <cstdio>

int runDefaultDevicesTests(Engine &engine)
{
    int failures = 0;
    auto check = [&](bool ok, const char *reason) {
        if (!ok) { ++failures; std::printf("FAIL default_devices: %s\n", reason); }
    };
    engine.newProject();
    auto &devices = engine.devices();
    const pxs::devices::Device *osc = nullptr, *midi = nullptr;
    for (const pxs::devices::Device *d : devices.all()) {
        if (d->kind == pxs::devices::Kind::Osc) osc = d;
        if (d->kind == pxs::devices::Kind::Midi) midi = d;
    }
    check(osc && osc->patches.size() == 1 && osc->patches.front().direction == pxs::devices::Direction::Out,
          "an OSC device is patched out");
    if (osc && !osc->patches.empty()) {
        const pxs::devices::Endpoint *port = devices.endpoint(osc->patches.front().endpoint);
        check(port && port->kind == pxs::devices::Kind::Osc && port->host == "127.0.0.1" && port->port == 1234,
              "the OSC device is on 127.0.0.1:1234");
    }
    check(midi && midi->name == "NyxMap", "a MIDI device is named NyxMap");
    if (midi) {
        bool in = false, out = false;
        for (const auto &p : midi->patches) {
            in |= p.direction == pxs::devices::Direction::In;
            out |= p.direction == pxs::devices::Direction::Out;
        }
        check(in && out, "the MIDI device is patched in and out");
    }
    const auto &outputs = devices.dmxOutputs();
    bool artNet = false, sacn = false;
    for (const auto &o : outputs) {
        artNet |= o.protocol == pxs::dmx::Protocol::ArtNet;
        sacn |= o.protocol == pxs::dmx::Protocol::Sacn;
    }
    check(artNet && sacn, "a new project has an Art-Net and an sACN output");
    return failures;
}
