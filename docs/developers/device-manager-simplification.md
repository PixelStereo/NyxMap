# Device Manager simplification: working notes

Status: **in progress**. Written to resume the work in another session. Nothing here is user documentation; it records the analysis, what was decided, what was built, and what is still open. Line numbers are as of NyxMap commit `9ebb293` and pxs-qt commit `8735202`; re-check them before relying on them.

## 1. The question

The Device Manager (DM) has devices, endpoints ("ports") and patches. Goal: simplify and clarify the concept, ideally so that OSC addresses and MIDI messages can be created **where they are used** instead of being declared in the DM first. Constraints stated by the user: no migration of old projects (the project format may change freely); the DM work already done should be kept where it holds; be direct and cross-check claims with several sources.

## 2. How it works today

Code lives in three repositories, which matters for every change:

| Repo | What | Notes |
|---|---|---|
| `PixelStereo/pxs-core` | Model: `Device`, `Endpoint`, `Patch`, `Address`, `Registry`, the `allowed()` table (`include/pxs/core/device/device.h`, `docs/device-io.md`) | submodule of pxs-qt |
| `PixelStereo/pxs-qt` | Transport and UI: `Devices` (`src/devices/Devices.cpp`, 1346 lines), `DevicesPanel` (1380), `DeviceTargetMenu` | submodule of NyxMap at `third_party/pxs-qt`; also used by OSCQlock |
| `PixelStereo/NyxMap` | Engine and menus: `DeviceOutputs.cpp`, `Animations.cpp`, `PixelMapping.cpp`, `InteractionPanel.cpp`, `TimelinePanel.cpp` | |

Model in one table:

- **Endpoint** (a "port"): a transport point, no direction. Kinds: OSC, OSCQuery, MIDI, Audio, DMX output.
- **Device**: what is driven or read. Kinds: OSC, OSCQuery, MIDI, DMX, Timecode. Carries its declared `Address`es (path, range, tag; DMX channel; MIDI message).
- **Patch**: connects a device to an endpoint, with a direction (IN/OUT) and a place (DMX universe + start, audio channel).

A target in an interaction or timeline is a path `output/<protocol>/<base64 json>` (`src/engine/InteractionOutput.h`). Four protocols exist: `device`, `osc`, `dmx`, `midi`.

## 3. Findings (with evidence)

1. **Two output systems coexist.** `device` goes through the DM. `osc`, `dmx` and `midi` are older "raw" outputs that bypass declared devices (`InteractionsEngine.cpp:307-335`, menus in `InteractionPanel.cpp:1930-2011`).
2. **Three DMX write paths plus pixel mapping**, reconciled by hand in `PixelMapping.cpp:208-260`: raw (`m_actionDmx`, `m_interactionDmx`), DM devices (`m_deviceDmx`, `m_deviceDmxActions`, `m_timelineDeviceDmx`), and the pixel-mapping frame, with a per-channel "ownership" mask.
3. **`Devices::send` only sends to the first OUT patch** (`firstOut`, pxs-qt `Devices.cpp:1064`). For OSC, MIDI and OSCQuery a second OUT patch is silently ignored, so Patch is dead weight for those kinds. A new project creates 1:1 device/endpoint pairs (`test/default_devices.cpp`).
4. **Timecode and DMX genuinely need Device + Patch.** A Timecode device is one clock with N routes (MTC on a MIDI port and LTC on an audio channel, `TimecodeRoutes.cpp:1-3`). A DMX device has N patches (universe + start), a footprint and overlap checks. So the model does not collapse to "device = renamed port" everywhere.
5. **`Engine::midiOutputs()` is not a separate registry**: it filters DM endpoints (`TimecodeRoutes.cpp:219`). MIDI ports are already unified at the endpoint level.
6. **Inputs are already on the fly** for `midi` and `osc` sources, with a Learn button (`InteractionPanel.cpp:261`). Only the `Device` source requires declared addresses (`InteractionPanel.cpp:1530`).
7. **Changing the hardware behind a port already works**: `Devices::setEndpoint` keeps the id and re-keys (`Devices.cpp:668`, pxs-core `device.cpp:566`). Not a benefit of any redesign.
8. **Fixtures already model DMX circuits**: address, universe, output, 8/16-bit channels, Fixed values, GDTF import, per-fixture channel map, conflict display (`src/engine/Fixtures.h`). DM "DMX devices" duplicate this.

## 4. Corrections made along the way (do not repeat these claims)

- *"The project does not store its OSC destination."* **False.** The chosen `host:port` is written into the interaction's target; only the menu's *list of choices* comes from QSettings `osc/feedback/targets` (shared with cue feedback).
- *"Device, Patch and `allowed` disappear."* **False.** Timecode and DMX keep them (finding 4).
- *"With on-the-fly addresses, raw OSC and MIDI lose nothing."* **False.** Raw `osc` sends **multi-argument typed messages** (`$value`, strings, ints, bools; `InteractionsEngine.cpp:257-300`), which a device address (one numeric value) cannot express. Raw `midi` sends directly to a **port**, with no device or patch, which is the behaviour the user wants. Deleting the raw protocols moves *away* from the goal.
- *"Changing the MIDI hardware behind a port in one field is a gain of the merge."* False (finding 7).

## 5. Decisions

- **Model stays.** Do not merge Device into Endpoint in pxs-core (three repos, tests, OSCQlock, modest gain). Possible later, UI-level only: show OSC, MIDI and OSCQuery as one row (device + its single patch + endpoint) and keep Device/Patch UI only for DMX and Timecode. User said "on verra".
- **Do not touch** the user-facing idea that a Port is a connection and the object to rename/replace.
- **Reference model (Chataigne)**: a module is a connection with inputs auto-learned as values and outputs written inline; commands need no prior declaration. Sources: [Anatomy of a Module](https://benkuper.notion.site/The-Modules-abfdbd8f4dee43ed8c25d935b778fff8), [The Modules](https://bkuperberg.gitbook.io/chataigne-docs/getting-started-1/the-modules), [MIDI module](https://benkuper.notion.site/MIDI-2684d9b2181b44d3b6c040b5b4e8809c) (Auto-Add, Auto Feedback), [OSC module](https://benkuper.notion.site/OSC-d755809316c8471ab3ae63d3ce6f3373) (custom message, values created on receive). The web search did not surface the OSC page's detail; the command-browser behaviour is from memory.
- **DMX direction (user's idea, endorsed):** circuits are created in the **Fixtures** only, with a way to control them without pixel mapping. See section 8.

## 6. Done

| Change | Where | State |
|---|---|---|
| "New address…" (OSC) / "New message…" (MIDI) at the end of each manual OSC/MIDI device submenu, in target and source menus; dialog validates and says why; declared via `Devices::addAddress`; one undo step via `declareOnDevices` | pxs-qt [PR #105](https://github.com/PixelStereo/pxs-qt/pull/105), branch `claude/affectionate-edison-dzkckk` | CI green on macOS/Windows/Linux/oldest-qt; **merged** (squash) as `1bc59db` on pxs-qt `main` |
| Wired into the interaction target menu, the Device source menu and the timeline track target menu; pins pxs-qt on that branch | NyxMap [PR #481](https://github.com/PixelStereo/NyxMap/pull/481), same branch name | open; **not built nor run** (see section 9) |

pxs-qt tests added in `test/devices_test.cpp` (`declareAddress`): add OSC/MIDI, duplicate path, bad path, bad number, timecode refused, unknown device, menu entry only with `declare` and only on OSC/MIDI, undo/redo. Full pxs-qt `ctest` was green except `oscclient`, which fails in the Qt 6.4 sandbox and passes on CI.

**Pin:** pxs-qt #105 was squash-merged and its branch deleted, so the branch commit `8735202` is no longer on `main`. NyxMap is pinned on the merge commit `1bc59db` (on `main`). The usual convention is a release tag (the previous pin was `v0.70.0`): once a pxs-qt tag exists after `1bc59db`, re-pin NyxMap to it before or after merging #481.

## 7. Next: "point 2", revised

The original idea (delete the raw `osc`/`midi`/`dmx` protocols) is **withdrawn** (section 4). Revised scope, awaiting the user's go:

- Keep raw `osc` (arguments) and `midi` (to a port).
- In the target menus, present OSC and MIDI **under the DM ports** (`Port → New message…`) instead of a separate list from Settings, so OSC targets are project ports with online status rather than a bare `host:port` string. The Settings list stays for cue feedback only.
- Fix stale menu texts (`InteractionPanel.cpp:2000-2011`: "Add a DMX output in Composition", "Add an OSC sender in Settings"; DMX outputs now live in DM Ports).
- Tests that cover the raw paths: `test/interaction_graph_engine.cpp:149-151`.

## 8. Next: Fixtures chantier (DMX circuits only in Fixtures)

Goal: one DMX model. The DM keeps only DMX **outputs** (ports). Everything that writes DMX channels is a fixture or a pixel-mapped fixture.

Proposed design (to validate before coding):

- A fixture gets a **control-only mode**: not sampled from the composition, no pixels, hidden from the mapping view. A one-channel dimmer or a moving head needs no picture.
- Its channels become **targets** `output/fixture/<id>/<channel>` for interactions, timelines and UI sliders. Needs a **named, controllable channel role**: today's roles (`Dimmer, Red, Green, Blue, White, Amber, Uv, Fixed, Ignore, Cyan, Magenta, Yellow`) do not name Pan, Tilt, Gobo. GDTF import already knows the names; expose them (a `Control` role with a name, 8/16-bit).
- **Priority rule:** an override (interaction, action, timeline) wins over the pixel-mapping value on that channel, as today. No HTP/LTP.
- **Timeline readback:** `animParamValue` / `externalAnimationRange` (`Animations.cpp:351`) must read the fixture channel's value and range.
- **Removed once done:** DM DMX devices, `m_dmxDevices`, `m_deviceDmx*`, `m_timelineDeviceDmx`, raw `m_actionDmx` / `m_interactionDmx`, `Kind::Dmx` in pxs-core and its `dmxChannels` / `writeDmx` / `footprint` / `dmxOverlaps`, the DMX device pages of `DevicesPanel`. The raw `dmx` protocol goes with them.
- **Check before deleting:** the DM has DMX **IN** patches (Art-Net/sACN receive, `Devices` `m_dmxReceivers`). Decide where DMX input lives afterwards (a port's learned values) so it is not lost.
- **Cross-repo:** pxs-core (`Kind::Dmx`), pxs-qt (`Devices`, `DevicesPanel`, `DeviceTargetMenu`), NyxMap (engine, fixtures UI, project format). OSCQlock also depends on pxs-qt/pxs-core and must still build.
- **Project format:** bump it, no migration (user decision).

Open design questions: how a control-only fixture appears in the Fixtures list; whether the same fixture can be both sampled and overridden per channel (current behaviour says yes); how Fixed channels interact with controllable ones.

## 9. Environment constraints

- This cloud environment has **Qt 6.4.2 only**. pxs-qt builds and tests here (`apt-get update && apt-get install -y qt6-base-dev`, `git submodule update --init --depth 1 third_party/pxs-core`, then CMake with `-DPXS_BUILD_TESTS=ON` and `QT_QPA_PLATFORM=offscreen`). **NyxMap needs Qt 6.7** and cannot be configured here. Only a `g++ -fsyntax-only` check of the changed UI files was possible. An attempt to install a newer Qt via an external tool was refused by the session's permission classifier and was not worked around.
- pxs-qt and pxs-core are separate repositories: reading is free, writing needs `add_repo` with push access (done for pxs-qt in the session that wrote this).
- A large chantier on the DMX core without the ability to build NyxMap would be unverified. Either obtain Qt 6.7+ in the environment, or deliver small PRs that the user builds and tests, or stop at design.

## 10. How to resume

1. Read this file, then the two PRs above (state, CI, review comments).
2. Ask the user for: the go on section 7, and the environment choice of section 9.
3. If starting Fixtures: validate section 8's open questions with the user first; confirm whether DM DMX devices and pixel-mapping fixtures can be unified without losing DMX input; then plan the three-repo change in order pxs-core → pxs-qt → NyxMap (re-pin) with tests in each.
