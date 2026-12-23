// Engine: the project file — a layer to and from JSON, saving and opening a .nyxmap.
#include "EngineInternal.h"
#include "InteractionOutput.h"

#include <set>
#include <functional>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSignalBlocker>
#include <cmath>

static constexpr int kProjectFormat = 1; // the project file's format: the version that writes it reads only this one

QString Engine::projectPath() const
{
    Lock lk(&m_mutex);
    return m_projectPath;
}

void Engine::setProjectPath(const QString &p)
{
    Lock lk(&m_mutex);
    m_projectPath = p;
}

static QString missingMessage(const QString &path, const QString &err)
{
    return QFileInfo::exists(path) ? err : QStringLiteral("File not found: ") + path;
}

// A video source's sequence or stream settings, from a layer's "source" object
static VideoSource videoSourceFromJson(const QJsonObject &src)
{
    VideoSource v;
    if (src.value("type").toString() != QLatin1String("video")) return v;
    v.live = src.value("live").toBool(false);
    v.rtspTcp = src.value("rtsp_tcp").toBool(true);
    const QJsonObject seq = src.value("sequence").toObject();
    if (!v.live && !seq.isEmpty()) {
        v.pattern = seq.value("pattern").toString();
        v.start = seq.value("start").toInt(0);
        v.fps = std::clamp(seq.value("fps").toDouble(25.0), 1.0, 240.0);
    }
    return v;
}

static void markMissing(Layer &l, SourceType type, const QString &path, const QString &err)
{
    l.missingType = type;
    l.sourcePath = path;
    l.error = missingMessage(path, err);
}

void Engine::newProject()
{
    clearProject();
    using pxs::devices::Direction;
    using pxs::devices::Kind;
    // The devices a new project starts with, patched on the ports: an OSC device on this machine's port 1234, and a MIDI device
    // NyxMap on the MIDI port, in and out
    pxs::devices::Endpoint oscPort;
    oscPort.kind = Kind::Osc;
    oscPort.name = "OSC 127.0.0.1:1234";
    oscPort.host = "127.0.0.1";
    oscPort.port = 1234;
    pxs::devices::Device oscDevice;
    oscDevice.kind = Kind::Osc;
    oscDevice.name = "OSC";
    oscDevice.patches.push_back(pxs::devices::Patch{m_devices->addEndpoint(oscPort), Direction::Out, 1, 1, 1});
    m_devices->add(oscDevice);
    // A new project has an Art-Net and an sACN output, in the Ports; the devices keep them
    DmxOutput artNet = DmxOutput::defaults(pxs::dmx::Protocol::ArtNet);
    artNet.id = 1;
    artNet.name = QStringLiteral("Art-Net 1");
    artNet.sourceName = QStringLiteral("NyxMap");
    DmxOutput sacn = DmxOutput::defaults(pxs::dmx::Protocol::Sacn);
    sacn.id = 2;
    sacn.name = QStringLiteral("sACN 1");
    sacn.sourceName = QStringLiteral("NyxMap");
    m_devices->setDmxOutputs({artNet, sacn});
    setFixturePatch(FixturePatch());
    ensureViewport(); // a new project shows its composition through one viewport
    ensureSequence();
    emit layersChanged();
    emit snapshotsChanged();
    emit presetsChanged();
    emit animationsChanged();
    emit controlsChanged(); // the Controls panel made again: another project's controls
    emit m_sequencer->changed();
    emit m_sequencer->positionChanged();
}

void Engine::ensureSequence()
{
    if (m_sequencer->count() == 0) {
        Sequencer::Sequence first;
        first.name = "Sequence 1";
        m_sequencer->add(first);
    }
    if (m_sequencer->current() < 0) m_sequencer->setCurrent(0);
}

// Empties everything (layers, viewports, snapshots, media bin)
void Engine::clearProject()
{
    std::vector<std::unique_ptr<Layer>> old;
    {
        Lock lk(&m_mutex);
        ++m_deviceProjectGeneration;
        old.swap(m_layers);
        m_materials.clear();
        m_projectPath.clear();
        m_media.clear();
        m_nextMediaId = 1;
        m_binStreamsUdp.clear();
        m_snapshots.clear();
        m_nextSnapshotId = 1;
        m_libraryTree.clear();
        m_nextSnapshotGroupId = 1;
        m_presets.clear();
        m_timelineTree.clear();
        m_nextPresetId = 1;
        m_render = RenderSettings(); // the machine's defaults
        m_paused = false;
        m_emergencyHeld = false;
        m_compositionSpeed = 1.0;
        m_quality3d = Scene3DQuality();
        updateTimeScale();
        m_sequencer->clear();
        m_controls.clear();
        m_nextControlId = 1;
        ++m_controlsRevision;
        m_animations.clear();
        m_player.clear();
        m_nextAnimationId = 1;
        m_fades.clear();
        m_deferredRecall.clear();
        m_deferredRecallIndex.clear();
        m_recallClock = 0;
        m_recalledSnapshot = 0;
        m_recalledPreset = 0;
        m_recallTotal = 0;
        for (auto &[id, t] : m_transitions) retireTransition(std::move(t));
        m_transitions.clear();
        m_audio->setVolume(1.0f);
        m_tcViewports.clear();
        m_atc.clear();
        m_interactionGraph = {};
        m_interactionGraphDirty = true;
        m_interactions.clear();
        m_interactionGroups.clear();
        m_interactionDefinitionsDirty = true;
        resetInteractionRuntime();
        m_interactionFades.clear();
        m_actionFades.clear();
        m_interactionParamsDirty = true;
        m_nextInteractionId = 1;
        m_fixtures = FixturePatch();
        m_devices->setDmxOutputs({});
        m_fixtureDmx.clear();
        m_actionDmx.clear();
        m_deviceDmx.clear();
        m_timelineDeviceDmx.clear();
        m_deviceLastSent.clear();
        m_deviceDmxActions.clear();
        m_interactionDmx.clear();
        ++m_fixturesVersion;
        m_fixtureParamsDirty = true;
    }
    loadDevices({});
    emit fixturesChanged();
    for (auto &l : old) {
        if (l->video) l->video->close();
        releaseAudio(*m_audio, l->audio);
        auto g = std::make_shared<Garbage>();
        g->layer = std::move(l);
        runGl([this, g] { releaseLayer(*g->layer); }, false);
    }
    setCompositionSize(QSize(1920, 1080));
    emit layersChanged();
    emit snapshotsChanged();
    emit presetsChanged();
    emit animationsChanged();
    emit controlsChanged(); // the Controls panel made again: another project's controls
    emit timecodeRoutingChanged();
    emit interactionsChanged();
    updateMidiInputs();
}

QString Engine::resolvePath(const QJsonObject &o, const QString &projectDir) const
{
    const QString abs = o.value("path").toString();
    if (!abs.isEmpty() && (QFile::exists(abs) || !builtInIsfSource(abs).isEmpty() || Model3D::isPrimitivePath(abs)))
        return abs; // a file, or built in
    if (!projectDir.isEmpty()) {
        const QString rel = o.value("relative_path").toString();
        if (!rel.isEmpty()) {
            const QString p = QDir(projectDir).absoluteFilePath(rel);
            if (QFile::exists(p)) return QDir::cleanPath(p);
        }
        const QString same = QDir(projectDir).absoluteFilePath(QFileInfo(abs).fileName());
        if (QFile::exists(same)) return same;
    }
    const QString lib = m_library.findByFileName(QFileInfo(abs).fileName());
    if (!lib.isEmpty()) return lib;
    return abs;
}

// A layer in a file: what it is (its source, its effects, its mesh, where it is routed…) and the values of its
// parameters under "params", each at its address (the same as its OSC address, its timelines' and its snapshots'
// timing keys)
QJsonObject Engine::layerToJson(Layer &l, const QString &projectDir) const
{
    QJsonObject o;
    // Ids are strings: JSON numbers are doubles
    o["id"] = QString::number(l.id);
    if (l.isMappingZone) {
        o["is_mapping_zone"] = true;
        o["zone_fill"] = l.zoneFill;
        o["zone_color"] = l.zoneColor.name();
        o["zone_show_name"] = l.zoneShowName;
    }
    if (l.mappingZone) o["mapping_zone"] = QString::number(l.mappingZone);
    if (!l.fx3d.empty()) { // its 3D FX, in the order they apply: what each is and the layer it reads (its values are parameters)
        QJsonArray fx;
        for (const Fx3dEntry &e : l.fx3d) {
            QJsonObject entry{{"id", QString::number(e.id)}, {"kind", fx3dKey(e.kind)}};
            if (e.s.layer) {
                entry["layer"] = QString::number(e.s.layer);
                entry["stage"] = e.s.stage;
            }
            fx.append(entry);
        }
        o["fx3d"] = fx;
        o["fx3d_next"] = QString::number(l.fx3dNext);
    }
    if (l.parent) o["parent"] = QString::number(l.parent);
    if (l.isGroup) {
        o["group"] = true;
        o["collapsed"] = l.collapsed;
        if (l.scene3d) { o["scene3d"] = true; o["default_material"] = QString::number(l.sceneDefaultMaterial); }
        if (l.merge3d) o["merge3d"] = true; // its transform: its params
        if (l.scene3d && l.activeCamera) o["active_camera"] = QString::number(l.activeCamera); // seen through it
        if (l.scene3d && l.sceneEnvironment) // the layer that surrounds and lights it
            o["environment"] = QJsonObject{{"layer", QString::number(l.sceneEnvironment)}, {"stage", l.sceneEnvironmentStage}};
    }
    if (l.isViewport) {
        o["viewport"] = true;
        o["output"] = QJsonObject{{"width", l.vpWidth}, {"height", l.vpHeight}, {"screen", l.vpScreen}, {"mode", l.vpMode}};
        o["publish"] = l.vpPublish.toJson();
    }
    // How much of it each viewport shows (always there, so that a snapshot sets it)
    QJsonObject vo;
    for (const auto &[v, a] : l.viewportOpacity) vo[QString::number(v)] = double(a);
    o["viewports"] = vo;
    o["name"] = l.name;
    o["enable"] = l.enabled;
    o["locked"] = l.locked;
    if (!l.masks.empty()) o["masks"] = masks::toJson(l.masks, l.compSize ? *l.compSize : QSize(1920, 1080));
    if (l.matte.layer) o["matte"] = l.matte.toJson();
    if (l.color.maskLayer) o["mask"] = QString::number(l.color.maskLayer);

    QJsonObject src;
    const SourceType type = l.type != SourceType::None ? l.type : l.missingType;
    switch (type) {
    case SourceType::Video: src["type"] = "video"; break;
    case SourceType::Audio: src["type"] = "audio"; break;
    case SourceType::Image: src["type"] = "image"; break;
    case SourceType::Layer:
        src["type"] = "layer";
        src["layer"] = QString::number(l.sourceLayer);
        src["tap"] = layerTapKey(l.sourceTap);
        break;
    case SourceType::Isf:
        if (l.generator) src = l.generator->save(projectDir, false);
        src["type"] = "isf";
        if (isLineGeneratorPath(l.sourcePath)) src["lines"] = linePathsToJson(l.lines);
        src["width"] = l.genWidth;
        src["height"] = l.genHeight;
        break;
    case SourceType::Text:
        src["type"] = "text";
        if (l.timecode) src["timecode"] = l.timecode->toJson();
        // A Countdown, Stopwatch or Clock: its kind (its settings and its transport come with the values: clock/*)
        if (l.clockGen) src["clock"] = clockKindKey(l.clockGen->kind());
        if (l.text.cursive) src["cursive"] = true;
        break;
    case SourceType::Input:
        src["type"] = "input";
        src["uri"] = l.sourcePath;
        break;
    case SourceType::Tox:
        src = l.tox.toJson();
        src["type"] = "tox";
        break;
    case SourceType::Model:
        if (l.instanceOf) { // an Instance: its original (its own material, a param)
            src["type"] = "instance";
            src["of"] = QString::number(l.instanceOf);
            break;
        }
        src["type"] = "model";
        if (l.model && !l.model->hiddenObjects().isEmpty()) src["hidden_objects"] = QJsonArray::fromStringList(l.model->hiddenObjects());
        if (l.modelMaterial) src["material"] = QString::number(l.modelMaterial);
        if (l.modelPicture) src["picture"] = QString::number(l.modelPicture); // the layer shown on it
        if (l.modelPicture) src["picture_stage"] = l.modelPictureStage;   // where its picture is taken
        break;
    case SourceType::Light:
        src["type"] = "light";
        if (l.lightLookAt) src["look_at"] = QString::number(l.lightLookAt);
        break;
    case SourceType::Path: // its settings and place: its params
        src["type"] = "path";
        break;
    case SourceType::Camera: // its settings and place: its params
        src["type"] = "camera";
        if (l.lookAtObject) src["look_at"] = QString::number(l.lookAtObject);
        break;
    case SourceType::Web:
        src = l.web.toJson();
        src["type"] = "web";
        break;
    default: src["type"] = "none"; break;
    }
    if (type == SourceType::Video || type == SourceType::Audio) o["play"] = l.playing;
    if (type == SourceType::Video && l.videoSource.live) { // a stream: its URL, nothing relative
        src["path"] = l.sourcePath;
        src["live"] = true;
        src["rtsp_tcp"] = l.videoSource.rtspTcp;
    } else if (type == SourceType::Video || type == SourceType::Audio || type == SourceType::Image || type == SourceType::Isf || type == SourceType::Tox ||
               type == SourceType::Model) {
        src["path"] = l.sourcePath;
        if (!projectDir.isEmpty() && builtInIsfSource(l.sourcePath).isEmpty() && !isAudioInputUri(l.sourcePath) &&
            !Model3D::isPrimitivePath(l.sourcePath))
            src["relative_path"] = QDir(projectDir).relativeFilePath(l.sourcePath);
    }
    if (type == SourceType::Video && l.videoSource.isSequence()) // an image sequence: the folder is the path
        src["sequence"] = QJsonObject{{"pattern", l.videoSource.pattern}, {"start", l.videoSource.start},
                                      {"fps", l.videoSource.fps}};
    if (type == SourceType::Image && l.psdLayer >= 0) { // one layer of a Photoshop file
        src["psd_layer"] = l.psdLayer;
        src["psd_layer_name"] = l.psdLayerName;
    }
    if (!l.transition.isEmpty()) {
        src["transition"] = l.transition;
        if (!projectDir.isEmpty()) src["relative_transition"] = QDir(projectDir).relativeFilePath(l.transition);
    }
    o["source"] = src;
    QJsonArray fx;
    for (const auto &e : l.effects) fx.append(e->save(projectDir, false));
    o["fx"] = fx;
    if (!l.isViewport) o["mesh"] = l.mapping.meshJson();
    else o["warp"] = l.warp.meshJson(); // the points of its output's mesh (its corners are parameters)

    QJsonObject params = pxs::convert::parametersToJson(l.parameters());
    for (auto it = l.extraParams.constBegin(); it != l.extraParams.constEnd(); ++it)
        if (!params.contains(it.key())) params.insert(it.key(), it.value());
    // Animation definitions below are authoritative. Their virtual control addresses remain writable by
    // presets/OSC, but capturing them twice would overwrite edited snapshot animation settings on recall.
    for (auto it = params.begin(); it != params.end();) {
        if (it.key().startsWith("animation/"))
            it = params.erase(it);
        else
            ++it;
    }
    o["params"] = params;
    if (l.audioEffects) {
        QJsonArray effects;
        for (const auto &value : l.audioEffects->toJson()) {
            auto entry = value.toObject();
            if (!projectDir.isEmpty() && !entry.value("path").toString().isEmpty())
                entry["relative_path"] = QDir(projectDir).relativeFilePath(entry.value("path").toString());
            effects.append(entry);
        }
        if (!effects.isEmpty())
            o["audio_fx"] = effects;
    }
    if (l.sonificationViewport) o["sonification_viewport"] = QString::number(l.sonificationViewport);
    if (!l.anims.empty()) {
        QJsonArray anims;
        for (const Animation &a : l.anims) {
            QJsonObject saved = layerAnimToJson(a);
            if (a.tracks.empty()) continue;
            if (const auto view = l.animViews.find(qs(a.tracks.front().path)); view != l.animViews.end()) {
                if (view->second.pinned) saved["pinned"] = true;
                if (view->second.folded) saved["folded"] = true;
            }
            anims.append(saved);
        }
        o["anims"] = anims;
    }
    return o;
}

void Engine::layerFromJson(int index, const QJsonObject &stored, const QString &projectDir, QStringList *warnings)
{
    const QJsonObject o = resolveMedia(stored); // a project names its files by their Media Bin items
    QString name;
    {
        Lock lk(&m_mutex);
        Layer *l = layer(index);
        if (!l) return;
        l->name = o.value("name").toString(l->name);
        l->enabled = o.value("enable").toBool(true);
        l->locked = o.value("locked").toBool(false);
        l->masks = masks::fromJson(o.value("masks").toArray(), m_compSize);
        ++l->masksRevision;
        l->matte = LayerMatte::fromJson(o.value("matte").toObject());
        l->isMappingZone = o.value("is_mapping_zone").toBool(false);
        if (l->isMappingZone) {
            l->zoneFill = o.value("zone_fill").toBool(false);
            if (const QColor c(o.value("zone_color").toString()); c.isValid()) l->zoneColor = c;
            l->zoneShowName = o.value("zone_show_name").toBool(true);
        }
        l->mappingZone = l->isMappingZone ? 0 : o.value("mapping_zone").toString().toULongLong();
        l->isGroup = o.value("group").toBool(false);
        l->scene3d = l->isGroup && o.value("scene3d").toBool(false);
        l->merge3d = l->isGroup && o.value("merge3d").toBool(false);
        if (l->scene3d) { // ids of this project, checked when drawn
            l->activeCamera = o.value("active_camera").toString().toULongLong();
        }

        l->sceneDefaultMaterial = l->scene3d ? o.value("default_material").toString().toULongLong() : 0;
        if (l->scene3d) {
            const QJsonObject env = o.value("environment").toObject();
            l->sceneEnvironment = env.value("layer").toString().toULongLong();
            l->sceneEnvironmentStage = env.value("stage").toInt(-1);
        }
        l->collapsed = o.value("collapsed").toBool(false);
        l->isViewport = o.value("viewport").toBool(false);
        if (l->isViewport) {
            const QJsonObject out = o.value("output").toObject();
            l->vpWidth = std::clamp(out.value("width").toInt(1920), 1, 16384);
            l->vpHeight = std::clamp(out.value("height").toInt(1080), 1, 16384);
            l->vpScreen = out.value("screen").toString();
            l->vpMode = std::clamp(out.value("mode").toInt(0), 0, 2);
            l->vpPublish = PublishSettings::fromJson(o.value("publish").toObject());
        }
        l->viewportOpacity.clear();
        const QJsonObject vo = o.value("viewports").toObject();
        for (auto it = vo.begin(); it != vo.end(); ++it)
            l->viewportOpacity[it.key().toULongLong()] = float(std::clamp(it.value().toDouble(1.0), 0.0, 1.0));
        {
            const QJsonObject src = o.value("source").toObject();
            const QString t = src.value("transition").toString();
            l->transition = t.isEmpty() ? QString() : resolvePath(
                QJsonObject{{"path", t}, {"relative_path", src.value("relative_transition")}}, projectDir);
        }
        l->color.maskLayer = o.value("mask").toString().toULongLong();
        // Saved id kept unless another layer already has it
        const quint64 id = o.value("id").toString().toULongLong();
        bool taken = false;
        for (const auto &other : m_layers) taken |= other.get() != l && other->id == id;
        if (id && !taken) {
            l->id = id;
            m_nextId = std::max(m_nextId, id + 1);
        }
        l->parent = o.value("parent").toString().toULongLong();
        name = l->name;
    }

    const QJsonObject src = o.value("source").toObject();
    const QString type = src.value("type").toString();
    const VideoSource videoSource = videoSourceFromJson(src);
    // A stream's URL is used as it is (no file to look for)
    const QString path = videoSource.live || isAudioInputUri(src.value("path").toString()) ? src.value("path").toString().trimmed()
                         : type != "none"  ? resolvePath(src, projectDir)
                                           : QString();
    QString err;
    if (type == "video" || type == "audio") {
        const bool video = type == "video";
        const bool ok = video ? setLayerVideo(index, path, &err, videoSource) : setLayerAudio(index, path, &err);
        if (!ok && warnings) *warnings << name + ": " + (videoSource.live ? err : missingMessage(path, err));
        if (!ok) {
            Lock lk(&m_mutex);
            markMissing(*layer(index), video ? SourceType::Video : SourceType::Audio, path, err);
            if (video) layer(index)->videoSource = videoSource; // kept with its path, for when it is there again
        }
    } else if (type == "image") {
        const int psdLayer = src.value("psd_layer").toInt(-1);
        const QString psdLayerName = src.value("psd_layer_name").toString();
        const bool ok = setLayerImage(index, path, &err, psdLayer, psdLayerName);
        if (!ok && warnings) *warnings << name + ": " + missingMessage(path, err);
        Lock lk(&m_mutex);
        Layer *l = layer(index);
        if (l && !ok) {
            markMissing(*l, SourceType::Image, path, err);
            l->psdLayer = psdLayer; // kept with its path, for when the file is there again
            l->psdLayerName = psdLayerName;
        } else if (l && !l->error.isEmpty() && warnings) { // its Photoshop layer is not there any more
            *warnings << name + ": " + l->error;
        }
    } else if (type == "layer") {
        // The referenced layer may not be loaded yet: the id is kept as it is and checked once the project is read
        // (fixLayerReferences); an unknown id simply shows nothing.
        Lock lk(&m_mutex);
        Layer *l = layer(index);
        l->type = SourceType::Layer;
        l->sourceLayer = src.value("layer").toString().toULongLong();
        l->sourceTap = layerTapFromKey(src.value("tap").toString());
    } else if (type == "light") {
        setLayerLight(index);
        Lock lk(&m_mutex); // what it looks at: a layer of this project (ids kept), checked when drawn
        if (Layer *l = layer(index)) {
            l->lightLookAt = src.value("look_at").toString().toULongLong();
        }
    } else if (type == "path") {
        setLayerPath(index);
    } else if (type == "instance") { // its original may come later in the file: the id is kept, checked when drawn
        Lock lk(&m_mutex);
        if (Layer *l = layer(index)) {
            l->type = SourceType::Model;
            l->instanceOf = src.value("of").toString().toULongLong();
        }
    } else if (type == "camera") {
        setLayerCamera(index);
        Lock lk(&m_mutex); // what it looks at: a layer of this project (ids kept), checked when drawn
        if (Layer *l = layer(index)) l->lookAtObject = src.value("look_at").toString().toULongLong();
    } else if (type == "model") {
        {
            Lock lk(&m_mutex); // its picture: a layer of this project (ids kept), checked when drawn
            if (Layer *l = layer(index)) {
                l->modelMaterial = src.value("material").toString().toULongLong();
                l->material.reset();
                l->modelPicture = src.value("picture").toString().toULongLong();
                l->modelPictureStage = src.value("picture_stage").toInt(-1);
            }
        }
        QStringList hidden;
        for (const auto &key : src.value("hidden_objects").toArray()) if (key.isString()) hidden << key.toString();
        const bool ok = setLayerModel(index, path, &err, hidden);
        if (!ok && warnings) *warnings << name + ": " + missingMessage(path, err);
        if (!ok) {
            Lock lk(&m_mutex);
            markMissing(*layer(index), SourceType::Model, path, err);
        }
    } else if (type == "isf") {
        {
            Lock lk(&m_mutex);
            // Bounded as setGeneratorSize() bounds them: a hand-edited 0 or a size no GPU takes would leave it black
            layer(index)->genWidth = std::clamp(src.value("width").toInt(m_compSize.width()), 1, 16384);
            layer(index)->genHeight = std::clamp(src.value("height").toInt(m_compSize.height()), 1, 16384);
        }
        // A project: the generator stays even when its shader is missing or broken (path, values, error shown)
        if (!setLayerIsf(index, path, &err, IsfFailure::KeepWithError) && warnings) *warnings << name + ": " + err;
        IsfInstance *gen;
        {
            Lock lk(&m_mutex);
            gen = layer(index)->generator.get();
        }
        if (gen) runGl([gen, src, projectDir] { gen->restore(src, projectDir); });
        if (isLineGeneratorPath(path)) { // a Line generator: its lines
            Lock lk(&m_mutex);
            Layer *l = layer(index);
            l->lines = linePathsFromJson(src.value("lines").toArray());
            ++l->linesRevision;
        }
    } else if (type == "input") { // a live input: kept even when it is not there now (it may come later)
        const QString uri = src.value("uri").toString();
        if (!setLayerInput(index, uri, &err)) {
            if (warnings) *warnings << name + ": " + err;
            Lock lk(&m_mutex);
            Layer *l = layer(index);
            l->type = SourceType::Input;
            l->sourcePath = uri;
            l->error = err;
        }
    } else if (type == "tox") {
        setLayerTox(index, path, ToxSettings::fromJson(src), &err);
        if (!err.isEmpty() && warnings) *warnings << name + ": " + err;
    } else if (type == "web") { // a web page: kept even where there is no browser (its error says so)
        QSize comp;
        {
            Lock lk(&m_mutex);
            comp = m_compSize;
        }
        setLayerWeb(index, WebSource::fromJson(src, comp), &err, true);
        if (!err.isEmpty() && warnings) *warnings << name + ": " + err;
    } else if (type == "text") {
        {
            Lock lk(&m_mutex);
            Layer *l = layer(index);
            l->type = SourceType::Text;
            l->text = TextSource{};
            l->text.cursive = src.value("cursive").toBool();
            l->clockGen.reset();
        }
        if (src.contains("timecode")) { // a Timecode generator: its clock (its text style comes with the values)
            TimecodeSettings ts = TimecodeSettings::fromJson(src.value("timecode").toObject());
            // One layer per output (a copy drives none), and an output of the composition. A layer made to take the
            // place of another (buildLayer) takes over the output that one drives.
            if (ts.output) {
                Lock lk(&m_mutex);
                const int user = timecodeOutputUser(ts.output);
                const bool replaced = user >= 0 && index == kBuildSlot && t_layerBuild.replaces &&
                                      m_layers[size_t(user)]->id == t_layerBuild.replaces;
                if ((user >= 0 && !replaced) || !hasTimecodeOutput(ts.output)) ts.output = 0;
            }
            auto clock = std::make_shared<TimecodeClock>(ts);
            Lock lk(&m_mutex);
            Layer *l = layer(index);
            l->timecode = ts;
            l->tcClock = clock;
        } else if (const std::optional<ClockKind> kind = clockKindFromKey(src.value("clock").toString())) {
            // A Countdown, Stopwatch or Clock: its values (below) set it as it was saved, paused or running from there
            Lock lk(&m_mutex);
            layer(index)->clockGen = std::make_shared<ClockGenerator>(*kind);
        }
    }

    if (o.contains("sonification_viewport")) { // kept as saved: a viewport not (yet) there falls back to the first one
        Lock lk(&m_mutex);
        if (Layer *l = layer(index)) l->sonificationViewport = o.value("sonification_viewport").toString().toULongLong();
    }
    if (o.contains("audio_fx")) {
        QJsonArray effects;
        for (const auto &value : o.value("audio_fx").toArray()) {
            auto entry = value.toObject();
            if (entry.contains("path"))
                entry["path"] = resolvePath(entry, projectDir);
            effects.append(entry);
        }
        QString why;
        if (!setAudioEffectsJson(index, effects, &why, true) && warnings)
            *warnings << name + QStringLiteral(" / Audio FX: ") + why;
        if (warnings) {
            Lock lock(&m_mutex);
            if (auto *l = layer(index); l && l->audioEffects)
                for (const auto &effect : l->audioEffects->effects())
                    if (!effect->error().isEmpty())
                        *warnings << name + QStringLiteral(" / Audio FX: ") + effect->error();
        }
    }
    for (const QJsonValue &v : o.value("fx").toArray()) {
        const QJsonObject e = v.toObject();
        const QString p = resolvePath(e, projectDir);
        const int fi = addEffect(index, p, &err, IsfFailure::KeepWithError); // kept, broken or not (see IsfFailure)
        if (fi < 0) continue;
        IsfInstance *inst;
        {
            Lock lk(&m_mutex);
            inst = layer(index)->effects[size_t(fi)].get();
        }
        if (!inst->isValid() && warnings) *warnings << name + " / " + QFileInfo(p).fileName() + ": " + inst->error();
        runGl([inst, e, projectDir] { inst->restore(e, projectDir); });
    }
    // Its values once it is all there (the source would otherwise fit the mapping to its aspect ratio), in the order
    // of its parameters; the mesh's points; then its animations, the ones that are on playing from the start
    Lock lk(&m_mutex);
    Layer *l = layer(index);
    if (o.contains("mesh")) l->mapping.setMeshJson(o.value("mesh").toObject());
    if (l->isViewport && o.contains("warp")) l->warp.setMeshJson(o.value("warp").toObject());
    l->fx3d.clear(); // its 3D FX, in the order they apply (once its source is there: loading a model resets them)
    for (const QJsonValue &v : o.value("fx3d").toArray()) {
        const QJsonObject entry = v.toObject();
        const std::optional<Fx3d> kind = fx3dFromKey(entry.value("kind").toString());
        const quint64 id = entry.value("id").toString().toULongLong();
        if (!kind || !id || l->fx3dById(id)) continue;
        Fx3dEntry e;
        e.id = id;
        e.kind = *kind;
        e.s = Fx3dSettings::defaults(*kind);
        e.s.layer = entry.value("layer").toString().toULongLong();
        e.s.stage = entry.value("stage").toInt(-1);
        l->fx3d.push_back(e);
    }
    l->fx3dNext = std::max<quint64>(o.value("fx3d_next").toString().toULongLong(), 1);
    for (const Fx3dEntry &e : l->fx3d) l->fx3dNext = std::max(l->fx3dNext, e.id + 1);
    const auto layerParams = o.value("params").toObject();
    pxs::convert::parametersFromJson(l->parameters(), layerParams, &l->extraParams);
    if (l->hasTransport()) {
        // Played or paused: its parameter (a snapshot that rewinds it plays it)
        const QJsonObject params = o.value("params").toObject();
        l->playing = params.value("rewind").toBool(false) || params.value("play").toBool(true);
        startMedia(*l); // its speed: backwards starts from the end
    }
    loadLayerAnims(*l, o.value("anims").toArray());
}

void Engine::loadLayerAnims(Layer &layer, const QJsonArray &anims)
{
    Layer *l = &layer;
    l->anims.clear();
    l->animViews.clear();
    for (const QJsonValue &v : anims) {
        const Animation a = layerAnimFromJson(v.toObject(), l->id);
        const std::string &param = a.tracks.front().path;
        const bool twice = std::any_of(l->anims.begin(), l->anims.end(), [&](const Animation &x) { return x.tracks.front().path == param; });
        if (param.empty() || twice) continue;
        l->anims.push_back(a);
        const LayerAnimView view{v.toObject().value("pinned").toBool(false), v.toObject().value("folded").toBool(false)};
        if (view.pinned || view.folded) l->animViews[qs(param)] = view;
    }

    for (Animation &a : l->anims)
        if (a.tracks.front().enabled) startLayerAnim(a);
}


bool Engine::saveProject(const QString &path, const QJsonObject &uiState, QString *err)
{
    const QJsonObject root = projectToJson(QFileInfo(path).absolutePath(), uiState);
    // Atomic write: a crash during save does not corrupt the existing file.
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (err) *err = f.errorString();
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        if (err) *err = f.errorString();
        return false;
    }
    return true;
}

static void collectDeviceReferences(const QJsonValue &value, std::set<quint64> &ids)
{
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        if (const auto id = object.value("source_device").toString().toULongLong()) ids.insert(id);
        for (const auto &child : object) collectDeviceReferences(child, ids);
    } else if (value.isArray()) {
        const QJsonArray array = value.toArray();
        for (const auto &child : array) collectDeviceReferences(child, ids);
    } else if (value.isString()) {
        const QString path = value.toString();
        if (!path.startsWith(QLatin1String("output/device/"))) return;
        const quint64 id = InteractionOutput::fromPath(path).destination.toULongLong();
        if (id) ids.insert(id);
    }
}

void Engine::updateDeviceReferences()
{
    std::set<quint64> ids;
    {
        Lock lock(&m_mutex);
        for (const auto &interaction : m_interactions) collectDeviceReferences(interactionToJson(interaction), ids);
        collectDeviceReferences(interactionGraphToJson(m_interactionGraph), ids);
        collectDeviceReferences(animationsToJson(), ids);
        for (const auto &preset : m_presets) collectDeviceReferences(presetToJson(preset), ids);
        for (const auto &snapshot : m_snapshots) collectDeviceReferences(snapshotToJson(snapshot, {}), ids);
    }
    m_devices->setReferencedDevices(std::move(ids));
}

QJsonObject Engine::projectToJson(const QString &dir, const QJsonObject &uiState) const
{
    QJsonObject root;
    {
        Lock lk(&m_mutex);
        root["app"] = "NyxMap";
        root["format_version"] = kProjectFormat;
        root["composition"] = QJsonObject{{"width", m_compSize.width()}, {"height", m_compSize.height()},
                                    {"fps", renderSettings().frameRate}, {"speed", m_compositionSpeed.load()},
                                    {"quality_3d", QJsonArray{m_quality3d.antialiasing, m_quality3d.shadows, m_quality3d.contact, m_quality3d.reflections, m_quality3d.glow, m_quality3d.atmosphere}}};
        QJsonArray layers;
        for (const auto &l : m_layers) layers.append(linkMedia(layerToJson(*l, dir))); // files: by their Media Bin items
        root["layers"] = layers;
        QJsonArray materials;
        for (const auto &[id, material] : m_materials) materials.append(material->toJson(dir));
        root["materials"] = materials;
        root["audio"] = QJsonObject{{"volume", double(m_audio->volume())}};
        QJsonArray mems;
        for (const Snapshot &m : m_snapshots) mems.append(snapshotToJson(m, dir));
        root["snapshots"] = mems;
        root["library_tree"] = snapshotTreeToJson(m_libraryTree); // snapshots, presets and their groups
        QJsonArray presets;
        for (const Preset &p : m_presets) presets.append(presetToJson(p));
        root["presets"] = presets;
        // The Media Bin: the items the user put there, and those the layers, the snapshots and the presets name (one
        // that only an undo still names is not kept). Where each file is: here, and nowhere else in the project.
        QSet<quint64> named;
        std::function<void(const QJsonValue &, bool)> names = [&](const QJsonValue &v, bool id) {
            if (v.isString()) {
                if (id) named.insert(v.toString().toULongLong());
            } else if (v.isArray()) {
                for (const QJsonValue &x : v.toArray()) names(x, false);
            } else if (v.isObject()) {
                const QJsonObject o = v.toObject();
                for (auto it = o.begin(); it != o.end(); ++it) {
                    if (it.key() == QLatin1String("image_media"))
                        for (const QJsonValue &image : it.value().toObject()) names(image, true);
                    else
                        names(it.value(), it.key() == QLatin1String("media") || it.key() == QLatin1String("transition_media"));
                }
            }
        };
        names(layers, false);
        names(mems, false);
        for (const Preset &p : m_presets) names(p.categories, false);
        QJsonArray media;
        for (const MediaItem &item : m_media) {
            if (!item.imported && !named.contains(item.id)) continue;
            QJsonObject o{{"id", QString::number(item.id)}, {"path", item.path}};
            if (item.imported) o["imported"] = true;
            if (isStreamUrl(item.path)) {
                o["live"] = true;
                o["rtsp_tcp"] = !m_binStreamsUdp.contains(item.path);
            } else if (QFileInfo(item.path).isAbsolute() && builtInIsfSource(item.path).isEmpty()) {
                o["relative_path"] = QDir(dir).relativeFilePath(item.path);
            }
            media.append(o);
        }
        root["media"] = media;
        root["timeline_tree"] = snapshotTreeToJson(m_timelineTree);
        root["timelines"] = animationsToJson();
        // The timecode outputs, MIDI ports and LTC channels are the devices' (saved with them); the viewport routes are here
        QJsonObject viewports;
        for (const auto &[timecode, routes] : m_tcViewports) viewports[QString::number(timecode)] = QJsonArray::fromStringList(routes);
        root["timecode_viewports"] = viewports;
        QJsonArray interactions;
        for (const Interaction &it : this->interactions()) interactions.append(interactionToJson(it));
        root["interactions"] = interactions;
        if (!m_interactionGroups.empty()) {
            QJsonArray groups;
            for (const InteractionGroup &g : m_interactionGroups) groups.append(interactionGroupToJson(g));
            root["interaction_groups"] = groups;
        }
        root["interaction_graph"] = interactionGraphToJson(m_interactionGraph);
        // The sequences and their timing profiles: one document (pxs-core's)
        root["sequences"] = QJsonDocument::fromJson(QByteArray::fromStdString(m_sequencer->toJson())).object();
        root["clock"] = m_beatClock.toJson();
        if (!m_controls.empty()) root["controls"] = controlsJson();
        root["current_sequence"] = m_sequencer->current();
        root["startup_sequence"] = m_sequencer->startupSequence();
        root["startup_step"] = m_sequencer->startupStep();
        root["startup_go"] = m_sequencer->startupGo();
        if (!m_fixtures.types.empty() || !m_fixtures.fixtures.empty())
            root["pixel_mapping"] = m_fixtures.toJson();
    }
    std::set<quint64> deviceRefs;
    for (const char *key : {"interactions", "interaction_graph", "timelines", "presets", "snapshots"})
        collectDeviceReferences(root.value(QLatin1String(key)), deviceRefs);
    m_devices->setReferencedDevices(std::move(deviceRefs));
    const QJsonObject devices = m_devices->toJson();
    if (!devices.value("devices").toArray().isEmpty() || !devices.value("ids").toObject().isEmpty() || !devices.value("dmx_outputs").toArray().isEmpty())
        root["devices"] = devices;
    root["ui"] = uiState;
    return root;
}

// The previous Qt sequencer saved the target in the key itself. Keep old
// format-1 cues playable when passing them to pxs-core's document reader.
static QJsonArray legacySteps(const QJsonArray &steps, bool inGroup = false)
{
    QJsonArray result;
    for (const auto &value : steps) {
        auto step = value.toObject();
        if (!inGroup && step.value("actions").isArray()) {
            step["kind"] = "group";
            step["steps"] = legacySteps(step.take("actions").toArray(), true);
        } else {
            for (const char *key : {"sequence", "preset", "timeline", "snapshot"}) {
                if (!step.contains(key)) continue;
                step["kind"] = QString::fromLatin1(key);
                step["id"] = step.take(key);
                break;
            }
        }
        if (step.value("continue") == "auto_follow") step["follow"] = true;
        QJsonObject fade;
        if (step.contains("fade_override")) fade["seconds"] = step.take("fade_override");
        for (const char *field : {"mode", "curve", "rules"}) {
            const QString key = QStringLiteral("fade_") + QString::fromLatin1(field);
            if (step.contains(key)) fade[QString::fromLatin1(field)] = step.take(key);
        }
        if (step.contains("profile")) fade["profile"] = step.take("profile");
        if (!fade.isEmpty()) step["fade"] = fade;
        if (step.contains("preset_overrides"))
            step["overrides"] = QJsonDocument::fromJson(step.take("preset_overrides").toString().toUtf8()).object();
        result.append(step);
    }
    return result;
}

static QJsonObject sequenceDocument(const QJsonObject &root)
{
    const auto value = root.value("sequences");
    if (!value.isArray()) return value.toObject();
    QJsonArray sequences;
    for (const auto &entry : value.toArray()) {
        auto sequence = entry.toObject();
        if (sequence.contains("timecode")) sequence["clock"] = sequence.take("timecode");
        sequence["steps"] = legacySteps(sequence.value("steps").toArray());
        sequences.append(sequence);
    }
    return {{"sequences", sequences}, {"profiles", root.value("timing_profiles").toArray()}};
}

// Preflight is deliberately limited to structural errors: missing media and
// unplugged hardware must remain recoverable, reported per layer as warnings.
// Never clear the live show for a malformed but otherwise valid .nyxmap JSON.
static QString projectPreflightError(const QJsonObject &root)
{
    auto invalid = [](const QString &at, const QString &expect) {
        return QStringLiteral("Invalid NyxMap project at %1: expected %2").arg(at, expect);
    };
    auto optionalObject = [&](const QJsonObject &o, const QString &k, const QString &at) -> QString {
        return o.contains(k) && !o.value(k).isObject() ? invalid(at + "/" + k, QStringLiteral("object")) : QString();
    };
    auto optionalArray = [&](const QJsonObject &o, const QString &k, const QString &at) -> QString {
        return o.contains(k) && !o.value(k).isArray() ? invalid(at + "/" + k, QStringLiteral("array")) : QString();
    };
    const QString rootPath = QStringLiteral("$");
    for (const QString &key : {QStringLiteral("composition"), QStringLiteral("audio"), QStringLiteral("devices"), QStringLiteral("ui")}) {
        const QString error = optionalObject(root, key, rootPath);
        if (!error.isEmpty()) return error;
    }
    const QJsonObject composition = root.value(QStringLiteral("composition")).toObject();
    for (const QString &dim : {QStringLiteral("width"), QStringLiteral("height")}) {
        const QJsonValue v = composition.value(dim);
        if (!v.isUndefined() && (!v.isDouble() || v.toDouble() < 1 || v.toDouble() > 16384))
            return invalid(QStringLiteral("$/composition/") + dim, QStringLiteral("size in [1, 16384]"));
    }
    for (const QString &key : {QStringLiteral("fps"), QStringLiteral("speed")}) {
        const QJsonValue v = composition.value(key);
        if (!v.isUndefined() && !v.isDouble())
            return invalid(QStringLiteral("$/composition/") + key, QStringLiteral("number"));
    }
    // snapshot_tree is intentionally heterogeneous: snapshot leaves are
    // string IDs, while nested groups are objects with a children array.
    // Do not validate it as a homogeneous array of objects.
    for (const QString &key : {QStringLiteral("layers"), QStringLiteral("media"),
                               QStringLiteral("snapshots"),
                               QStringLiteral("presets"), QStringLiteral("timelines"),
                               QStringLiteral("interactions")}) {
        const QString error = optionalArray(root, key, rootPath);
        if (!error.isEmpty()) return error;
        const QJsonArray arr = root.value(key).toArray();
        for (int i = 0; i < arr.size(); ++i) {
            if (!arr[i].isObject())
                return invalid(QStringLiteral("$/%1/%2").arg(key).arg(i), QStringLiteral("object"));
        }
    }
    const auto sequences = root.value("sequences");
    if (!sequences.isUndefined()) {
        const auto document = sequences.isArray() ? QJsonObject{{"sequences", sequences}} : sequences.toObject();
        if (!document.value("sequences").isArray())
            return invalid(QStringLiteral("$/sequences"), QStringLiteral("sequence array or document"));
        for (const QString &key : {QStringLiteral("sequences"), QStringLiteral("profiles")}) {
            if (!document.contains(key)) continue;
            const QString path = sequences.isArray() ? QStringLiteral("$/sequences") : QStringLiteral("$/sequences/") + key;
            if (!document.value(key).isArray()) return invalid(path, QStringLiteral("array"));
            const auto entries = document.value(key).toArray();
            for (int i = 0; i < entries.size(); ++i)
                if (!entries[i].isObject()) return invalid(path + "/" + QString::number(i), QStringLiteral("object"));
        }
    }
    const QJsonValue mapping = root.value("pixel_mapping");
    if (!mapping.isUndefined()) {
        if (!mapping.isObject()) return invalid(QStringLiteral("$/pixel_mapping"), QStringLiteral("object"));
        for (const QString &key : {QStringLiteral("fixture_types"), QStringLiteral("fixtures")}) {
            const QJsonValue v = mapping.toObject().value(key);
            if (v.isUndefined()) continue;
            if (!v.isArray()) return invalid(QStringLiteral("$/pixel_mapping/") + key, QStringLiteral("array"));
            const QJsonArray arr = v.toArray();
            for (int i = 0; i < arr.size(); ++i)
                if (!arr[i].isObject())
                    return invalid(QStringLiteral("$/pixel_mapping/%1/%2").arg(key).arg(i), QStringLiteral("object"));
        }
    }
    const QString treeKey = QStringLiteral("snapshot_tree");
    const QString treeError = optionalArray(root, treeKey, rootPath);
    if (!treeError.isEmpty()) return treeError;
    // A snapshot leaf has the form "123"; a group is
    // {"group":"Name","id":"123","open":true,"children":[...]}.
    // Validate nested children too, and bound recursion on untrusted files.
    std::function<QString(const QJsonArray &, const QString &, int)> checkTree =
        [&](const QJsonArray &nodes, const QString &at, int depth) -> QString {
        if (depth > 64) return invalid(at, QStringLiteral("snapshot tree nesting <= 64"));
        for (int i = 0; i < nodes.size(); ++i) {
            const QString nodeAt = at + QLatin1Char('/') + QString::number(i);
            const QJsonValue v = nodes.at(i);
            if (v.isString()) {
                bool ok = false;
                const quint64 id = v.toString().toULongLong(&ok);
                if (!ok || !id) return invalid(nodeAt, QStringLiteral("nonzero snapshot ID string"));
                continue;
            }
            if (!v.isObject()) return invalid(nodeAt, QStringLiteral("snapshot ID string or group object"));
            const QJsonObject group = v.toObject();
            if (!group.value(QStringLiteral("group")).isString() ||
                !group.value(QStringLiteral("id")).isString())
                return invalid(nodeAt, QStringLiteral("group name and ID strings"));
            const QString childPath = nodeAt + QStringLiteral("/children");
            const QString childError = optionalArray(group, QStringLiteral("children"), nodeAt);
            if (!childError.isEmpty()) return childError;
            if (group.contains(QStringLiteral("children"))) {
                const QString nested = checkTree(group.value(QStringLiteral("children")).toArray(), childPath, depth + 1);
                if (!nested.isEmpty()) return nested;
            }
        }
        return {};
    };
    const QString invalidTree = checkTree(root.value(treeKey).toArray(), rootPath + QLatin1Char('/') + treeKey, 0);
    if (!invalidTree.isEmpty()) return invalidTree;

    const QJsonArray layers = root.value(QStringLiteral("layers")).toArray();
    for (int i = 0; i < layers.size(); ++i) {
        const QString where = QStringLiteral("$/layers/%1").arg(i);
        const QJsonObject l = layers[i].toObject();
        for (const QString &key : {QStringLiteral("source"), QStringLiteral("params"),
                                   QStringLiteral("mesh"), QStringLiteral("warp"), QStringLiteral("output"),
                                   QStringLiteral("publish"), QStringLiteral("viewports")}) {
            const QString error = optionalObject(l, key, where);
            if (!error.isEmpty()) return error;
        }
        for (const QString &key :
             {QStringLiteral("audio_fx"), QStringLiteral("fx"), QStringLiteral("masks"), QStringLiteral("anims")}) {
            const QString error = optionalArray(l, key, where);
            if (!error.isEmpty()) return error;
            const QJsonArray list = l.value(key).toArray();
            for (int j = 0; j < list.size(); ++j)
                if (!list[j].isObject())
                    return invalid(QStringLiteral("%1/%2/%3").arg(where, key).arg(j), QStringLiteral("object"));
        }
        const QJsonObject src = l.value(QStringLiteral("source")).toObject();
        if (!src.isEmpty()) {
            const QJsonValue typeValue = src.value(QStringLiteral("type"));
            const QString type = typeValue.toString();
            if (!typeValue.isString() ||
                (type != QLatin1String("none") && type != QLatin1String("video") &&
                 type != QLatin1String("audio") && type != QLatin1String("image") &&
                 type != QLatin1String("layer") && type != QLatin1String("isf") &&
                 type != QLatin1String("input") && type != QLatin1String("text") && type != QLatin1String("web") && type != QLatin1String("tox") &&
                 type != QLatin1String("model") && type != QLatin1String("light") && type != QLatin1String("path") &&
                 type != QLatin1String("camera") && type != QLatin1String("instance")))
                return invalid(where + QStringLiteral("/source/type"), QStringLiteral("known source type"));
            for (const QString &field : {QStringLiteral("path"), QStringLiteral("relative_path"),
                                         QStringLiteral("uri"), QStringLiteral("layer"), QStringLiteral("url")}) {
                const QJsonValue value = src.value(field);
                if (!value.isUndefined() && !value.isString())
                    return invalid(where + QStringLiteral("/source/") + field, QStringLiteral("string"));
            }
        }
    }
    return {};
}

bool Engine::loadProjectAsTemplate(const QString &path, QJsonObject *uiState, QString *err)
{
    if (!loadProject(path, uiState, err)) return false;
    setProjectPath(QString()); // untitled: its media keep their absolute paths, made relative again where it is saved
    return true;
}

bool Engine::loadProject(const QString &path, QJsonObject *uiState, QString *err)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (err) *err = f.errorString();
        return false;
    }
    QJsonParseError pe;
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (!doc.isObject()) {
        if (err) *err = QStringLiteral("Unreadable project: ") + pe.errorString();
        return false;
    }
    const QJsonObject root = doc.object();
    // A NyxMap project, which this version reads, before anything of the current one is let go
    if (root.value("app").toString() != QLatin1String("NyxMap") || !root.value("layers").isArray()) {
        if (err) *err = QStringLiteral("Not a NyxMap project: ") + QFileInfo(path).fileName();
        return false;
    }
    const int version = root.value("format_version").toInt(0);
    if (version != kProjectFormat) {
        if (err)
            *err = QStringLiteral("%1: project format %2, this version of NyxMap reads format %3")
                       .arg(QFileInfo(path).fileName())
                       .arg(version)
                       .arg(kProjectFormat);
        return false;
    }
    // Validate the complete JSON structure before detaching the current show.
    // A missing media file is still a warning, not an invalid project.
    const QString preflightError = projectPreflightError(root);
    if (!preflightError.isEmpty()) {
        if (err) *err = preflightError;
        return false;
    }
    clearProject();
    loadDevices(root.value("devices").toObject());
    std::set<quint64> deviceRefs;
    for (const char *key : {"interactions", "interaction_graph", "timelines", "presets", "snapshots"})
        collectDeviceReferences(root.value(QLatin1String(key)), deviceRefs);
    m_devices->setReferencedDevices(std::move(deviceRefs));
    const QJsonObject comp = root.value("composition").toObject();
    setCompositionSize(QSize(comp.value("width").toInt(1920), comp.value("height").toInt(1080)));
    setCompositionSpeed(comp.value("speed").toDouble(1.0));
    {
        const QJsonArray q = comp.value("quality_3d").toArray();
        m_quality3d = Scene3DQuality();
        if (q.size() == 6) {
            const auto level = [&](int k) { return std::clamp(q[k].toInt(2), 0, 3); };
            m_quality3d = {level(0), level(1), level(2), level(3), level(4), level(5)};
        }
    }
    {
        RenderSettings rs;
        rs.frameRate = comp.value("fps").toDouble(-1); // -1: the machine's default
        setRenderSettings(rs);
    }
    { // the viewport routes of the timecodes (their devices are read above); checked once the layers are there
        Lock lk(&m_mutex);
        const QJsonObject viewports = root.value("timecode_viewports").toObject();
        for (auto it = viewports.begin(); it != viewports.end(); ++it) {
            QStringList routes;
            for (const QJsonValue &v : it.value().toArray()) routes << v.toString();
            if (quint64 timecode = it.key().toULongLong()) m_tcViewports[timecode] = routes;
        }
    }
    const QString dir = QFileInfo(path).absolutePath();
    QStringList warnings;
    for (const auto &value : root.value("materials").toArray()) {
        const auto material = Material3D::fromJson(value.toObject(), dir);
        for (int i = 0; i < MaterialMapCount; ++i)
            if (material.images[i].isNull() && (!material.paths[i].isEmpty() || !material.embeddedMaps[i].isEmpty()))
                warnings << QStringLiteral("%1: cannot load material image %2").arg(
                    material.name, material.paths[i].isEmpty() ? QString::fromLatin1(materialMapNames[i]) : material.paths[i]);
        restoreMaterial(material);
    }
    // The Media Bin first: the layers, the snapshots and the presets name its items
    for (const QJsonValue &v : root.value("media").toArray()) {
        const QJsonObject item = v.toObject();
        const bool live = item.value("live").toBool();
        const QString file = item.value("path").toString();
        MediaItem m;
        m.id = item.value("id").toString().toULongLong();
        m.path = !live && QFileInfo(file).isAbsolute() ? resolvePath(item, dir) : file; // a file: found again where it is
        m.imported = item.value("imported").toBool();
        if (!m.id || m.path.isEmpty()) continue;
        Lock lk(&m_mutex);
        if (std::any_of(m_media.begin(), m_media.end(), [&](const MediaItem &other) { return other.id == m.id; })) continue;
        m_media.push_back(m);
        m_nextMediaId = std::max(m_nextMediaId, m.id + 1);
        if (live && !item.value("rtsp_tcp").toBool(true)) m_binStreamsUdp.insert(m.path);
    }
    const QJsonArray layers = root.value("layers").toArray();
    {
        Lock lock(&m_mutex);
        for (const auto &entry : layers)
            m_nextId = std::max(m_nextId, entry.toObject().value("id").toString().toULongLong() + 1);
    }
    {
        // The layer list is incomplete here. Publish it once after the project and its references are restored.
        const QSignalBlocker batch(this);
        for (const auto &entry : layers) {
            const int idx = addLayer(QString(), layerCount());
            layerFromJson(idx, entry.toObject(), dir, &warnings);
        }
    }
    {
        Lock lk(&m_mutex);
        normalizeLocked();
    }
    ensureViewport();
    fixLayerReferences(&warnings);
    claimTimecodeRoutes();
    {
        Lock lk(&m_mutex);
    }
    const QJsonObject audio = root.value("audio").toObject();
    m_audio->setVolume(float(std::clamp(audio.value("volume").toDouble(1.0), 0.0, 2.0)));
    {
        Lock lk(&m_mutex);
        for (const QJsonValue &v : root.value("snapshots").toArray()) {
            Snapshot m = snapshotFromJson(v.toObject(), dir);
            bool taken = !m.id;
            for (const Snapshot &o : m_snapshots) taken = taken || o.id == m.id;
            if (taken) m.id = 0; // given below, after the saved ones
            m_snapshots.push_back(linkMedia(m));
        }
        for (const Snapshot &m : m_snapshots) m_nextSnapshotId = std::max(m_nextSnapshotId, m.id + 1);
        for (Snapshot &m : m_snapshots)
            if (!m.id) m.id = m_nextSnapshotId++;
        m_libraryTree = snapshotTreeFromJson(root.value("library_tree").toArray());
        if (!root.contains("library_tree")) { // a project of the two lists: the snapshots' tree, then the presets'
            m_libraryTree = snapshotTreeFromJson(root.value("snapshot_tree").toArray());
            std::function<void(std::vector<SnapshotNode> &)> toPresets = [&](std::vector<SnapshotNode> &nodes) {
                for (SnapshotNode &n : nodes)
                    if (n.snapshot) {
                        n.preset = n.snapshot;
                        n.snapshot = 0;
                    } else toPresets(n.children);
            };
            auto presetNodes = snapshotTreeFromJson(root.value("preset_tree").toArray());
            toPresets(presetNodes);
            m_libraryTree.insert(m_libraryTree.end(), presetNodes.begin(), presetNodes.end());
        }
        m_timelineTree = snapshotTreeFromJson(root.value("timeline_tree").toArray());
        {
            std::function<void(const std::vector<SnapshotNode> &)> bump = [&](const std::vector<SnapshotNode> &nodes) {
                for (const SnapshotNode &n : nodes)
                    if (!n.snapshot) {
                        m_nextSnapshotGroupId = std::max(m_nextSnapshotGroupId, quint64(n.group) + 1);
                        bump(n.children);
                    }
            };
            bump(m_libraryTree);
            bump(m_timelineTree);
        }
        for (const QJsonValue &v : root.value("presets").toArray()) {
            Preset p = presetFromJson(v.toObject());
            bool taken = !p.id;
            for (const Preset &o : m_presets) taken = taken || o.id == p.id;
            if (taken) p.id = 0;
            m_presets.push_back(linkMedia(p));
        }
        for (const Preset &p : m_presets) m_nextPresetId = std::max(m_nextPresetId, p.id + 1);
        for (Preset &p : m_presets)
            if (!p.id) p.id = m_nextPresetId++;
        normalizeLibraryTree(); // the snapshots and the presets are in: each once, in the tree's order
        animationsFromJson(root.value("timelines").toArray());
        if (!m_sequencer->fromJson(QJsonDocument(sequenceDocument(root)).toJson(QJsonDocument::Compact).toStdString(),
                                   root.value("current_sequence").toInt(0)))
            m_sequencer->clear();
        m_beatClock.fromJson(root.value("clock").toObject());
        m_sequencer->setStartupSequence(root.value("startup_sequence").toInt(-1));
        m_sequencer->setStartupStep(root.value("startup_step").toInt(0));
        m_sequencer->setStartupGo(root.value("startup_go").toBool(true));
    }
    setControlsJson(root.value("controls").toArray()); // before the interactions below: they follow and drive its parameters
    emit snapshotsChanged();
    emit presetsChanged();
    emit animationsChanged();
    emit controlsChanged(); // the Controls panel made again: another project's controls
    emit m_sequencer->changed();
    emit m_sequencer->positionChanged();
    if (uiState) *uiState = root.value("ui").toObject();
    setProjectPath(QFileInfo(path).absoluteFilePath());
    {
        std::vector<Interaction> interactions;
        for (const QJsonValue &v : root.value("interactions").toArray()) {
            Interaction it = interactionFromJson(v.toObject());
            if (std::any_of(interactions.begin(), interactions.end(), [&](const Interaction &x) { return x.id == it.id; }))
                it.id = 0; // given one
            interactions.push_back(it);
        }
        std::vector<InteractionGroup> groups;
        for (const QJsonValue &v : root.value("interaction_groups").toArray()) groups.push_back(interactionGroupFromJson(v.toObject()));
        setInteractions(interactions, groups);
    }
    if (root.contains("interaction_graph")) {
        InteractionGraph graph;
        QString graphError;
        if (interactionGraphFromJson(root.value("interaction_graph").toObject(), &graph, &graphError))
            setInteractionGraph(graph, &graphError);
        if (!graphError.isEmpty()) warnings << QStringLiteral("Interaction graph: ") + graphError;
    }
    setFixturePatch(FixturePatch::fromJson(root.value("pixel_mapping").toObject()));
    emit layersChanged();
    emit timecodeRoutingChanged();
    if (!warnings.isEmpty() && err) *err = warnings.join('\n');
    return true;
}
