# Concepts

The few ideas the rest of this documentation builds on.

## Composition and layers

A project holds a **composition**: the picture sent to the outputs. It is a stack of **layers**, each with a source and its own settings, grouped into tabs in the inspector:

| Tab | What it holds |
|---|---|
| **Source** | What the layer shows or plays: a media file, a [generator](../visuals/generators.md), a camera, a [stream](../visuals/media.md#network-streams), a [3D scene](../visuals/3d-scenes.md), a sound or an [audio generator](../audio/generators.md) |
| **Color** / **FX** | Color correction and the effect chain (ISF shaders) |
| **Spatial** | Placement and mapping: corner pin, mesh warp, shared Zones |
| **Audio FX** | The layer's [audio effect chain](../audio/effects.md) |
| **Anim** | The layer's own [animations](../control/animations.md) |

Layers can be grouped, and a layer can reuse another layer's picture before or after its effects.

### Positions and sizes

Everything placed on the composition (layers, groups, viewports, fixtures, composition masks) is positioned in **pixels from the composition's center**, X to the right and Y downwards, and sized in pixels. Resizing the composition keeps those pixels: what is placed stays where it is around the center, and the composition gains or loses room at its edges. Snapshots, presets and animations hold the same pixels, so they stay valid. A layer that filled the composition keeps its size: resize it if it has to fill the new one.

## Everything is a parameter

Every setting of a layer, of the composition or of an interaction is a **parameter** with an address such as `/layer/Background/opacity`. The same address is used by:

- **snapshots and presets**, which store values and recall them, with delays and fades;
- **animations and timelines**, which generate values over time;
- **interactions**, which turn live input (audio, MIDI, OSC, keyboard, camera, another parameter) into values;
- the [OSC API](../reference/osc.md), the [remote](../show/controls-and-remote.md) and [Companion](../integrations/companion.md).

When several of them write the same parameter, the order is defined in [Parameter control](../control/parameters.md).

## The show

- A **snapshot** stores the state of the scene; a **preset** stores selected settings.
- A **sequence** chains steps (snapshots, presets, actions) fired by **GO** or automatically, optionally on timecode.
- **Controls** are the operator's own sliders, toggles and buttons, read by interactions.

See [Editing snapshots, presets and sequences](../show/editing.md) and [Controls, Show Control and the remote](../show/controls-and-remote.md).

## The main window

The left side holds the Media Bin, the Layers, the Fixtures (a tab of their own, after the layers), Interactions and the event log. Controls is a window of its own (⌘M), and Sequences sit in the workspace at the bottom. The left-side tabs have these shortcuts:

| Tab | Shortcut |
|---|---|
| Media Bin | ++shift+1++ |
| Layers | ++shift+2++ |
| Fixtures | ++shift+3++ |
| Interactions | ++shift+4++ |

Drag media from the **Media Bin** onto the Layers list to create a layer. Drop a 3D model there to place it in the first 3D scene (NyxMap creates one if needed). The inspector on the right shows the selected layer's tabs; the **Composition** tab holds the outputs, [DMX](../visuals/pixel-mapping.md) and 3D quality settings.
