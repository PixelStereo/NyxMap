<div align="center">

<img src="assets/nyxmap.png" alt="" width="112">

# NYXMAP

### Light up anything. Play it live.

**Projection mapping, live visuals, sound and show control in one instrument.**<br>
Free and open source, for macOS, Windows and Linux.

</div>

<p align="center">
  <img src="docs/assets/readme-mapping.png" alt="NyxMap mapping a test pattern, a warped plasma and a floor grid onto a stage" width="100%">
</p>

## Download

<div align="center">

<!-- release-downloads:start -->
**LATEST VERSION · [v0.8.6](https://github.com/PixelStereo/NyxMap/releases/tag/v0.8.6)**

[![macOS Apple Silicon](https://img.shields.io/badge/macOS-Apple_Silicon-6b7787?style=for-the-badge&logo=apple&logoColor=white&labelColor=1a1c20)](https://github.com/PixelStereo/NyxMap/releases/download/v0.8.6/NyxMap-macos-arm64-v0.8.6.zip)&nbsp;&nbsp;[![macOS Intel](https://img.shields.io/badge/macOS-Intel-515b69?style=for-the-badge&logo=apple&logoColor=white&labelColor=1a1c20)](https://github.com/PixelStereo/NyxMap/releases/download/v0.8.6/NyxMap-macos-x64-v0.8.6.zip)&nbsp;&nbsp;[![Windows Installer](https://img.shields.io/badge/Windows-Installer-2b6fb6?style=for-the-badge&logo=windows&logoColor=white&labelColor=1a1c20)](https://github.com/PixelStereo/NyxMap/releases/download/v0.8.6/NyxMap-windows-x64-v0.8.6-Setup.exe)&nbsp;&nbsp;[![Linux AppImage](https://img.shields.io/badge/Linux-AppImage-b8821c?style=for-the-badge&logo=linux&logoColor=white&labelColor=1a1c20)](https://github.com/PixelStereo/NyxMap/releases/download/v0.8.6/NyxMap-linux-x64-v0.8.6.AppImage)

<a href="https://pixelstereo.github.io/NyxMap/"><img alt="Documentation" src="https://img.shields.io/badge/documentation-blue?style=for-the-badge&logo=material%20for%20mkdocs" height="28"></a>


<a href="https://github.com/PixelStereo/NyxMap/releases/download/v0.8.6/NyxMap-Companion-v0.8.6.tgz"><img alt="Companion" src="https://raw.githubusercontent.com/bitfocus/companion-icons/main/Companion/companion.png" height="28"></a> <a href="https://github.com/PixelStereo/NyxMap/releases/download/v0.8.6/NyxMap-Companion-v0.8.6.tgz"><img alt="Module for Companion" src="https://img.shields.io/badge/Module_for-Companion-24272C?style=for-the-badge"></a>

[Setup Guide for the Companion Module](docs/integrations/companion.md)
<!-- release-downloads:end -->

</div>

## From one screen to the whole stage

Design the image, write the sound and run the show without switching tools. NyxMap starts as simply as a clip on a projector and keeps up when the show grows into several outputs, DMX fixtures and timecode.

### 🎬 Anything can be a layer
Video (HAP included), image sequences, Photoshop and SVG files, cameras, network streams (RTSP, RTMP, HLS, and SRT on Windows and Linux), NDI, OMT, Syphon and Spout, ISF shaders, text, clocks and countdowns, and handwriting that writes itself on screen.

### 🎭 Effects exactly where you want them
Apply any effect to a whole layer or through an **RGBA mask**. Group layers, reuse one layer's picture in another, correct colours per layer.

### 📽 Mapping that holds up in the room
Corner pin, mesh warp and shared zones. Several viewports with **soft-edge blending**, warping, flip and alignment patterns to line up your projectors. DeckLink outputs for broadcast hardware.

### 🧊 Real-time 3D
Drop in FBX, glTF or OBJ models, or start from primitives. Physically based materials, up to eight lights per scene, instancing, and your layers wrapped onto the models.

### 💡 Pixel mapping
Place fixtures on the composition and drive them from the picture over **Art-Net or sACN**.

### 🔊 Sound that is part of the picture
Real-time Faust instruments (FM, granular, noise, video sonification), audio effect chains on every layer, and audio-reactive control of anything on screen.

### 🎛 Everything is a parameter
Drive any setting with LFOs, envelopes, timelines, MIDI, OSC, the keyboard, the camera or the sound itself. Store snapshots and presets, chain them into cue sequences, fire them with **GO** or on **timecode** (LTC, MTC, ATC).

### 📱 Run the show from anywhere
Build your own control page and play it from a phone, put your cues on a **Stream Deck** with the Companion module, or talk to NyxMap over OSC and OSCQuery.

<p align="center">
  <img src="docs/assets/readme-show.png" alt="NyxMap's show interface" width="100%">
</p>

## Get started

1. **Download** the build for your computer, above.
2. **Drag a media file** from the Media Bin onto the Layers list.
3. **Map it** in the layer's Spatial tab, then send it to a viewport.

The macOS build is not notarized by Apple: on first launch you may need to allow it in *System Settings → Privacy & Security*. Platform requirements are in [Install and launch](docs/getting-started/install.md); known problems are listed in [Limitations](docs/project/limitations.md).

**[Read the documentation →](https://pixelstereo.github.io/NyxMap/)**

## Build from source

Clone with `git clone --recurse-submodules`, then run `./build.sh` (`build.cmd` on Windows). See the [build instructions](docs/developers/build.md).

## License

[GNU AGPL v3 or later](LICENSE). See the [third-party notices](THIRD-PARTY-NOTICES.md) and the [NDI runtime exception](LICENSE-EXCEPTION.md). A [Pixel Stereo](https://github.com/PixelStereo) project.
