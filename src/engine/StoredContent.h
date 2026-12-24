#pragma once
#include "Engine.h"

// Clipboard fragments contain stored data, never a fresh capture of the live show.
namespace StoredContent {
enum class Owner { Layer, Composition, Interaction, Fixture };
struct Selection {
    Owner owner = Owner::Layer;
    QString id;
    QStringList path; // empty: the whole owner; params addresses remain a single JSON key
};
struct PresetSelection {
    quint64 layer = 0;
    QString key;
};
Engine::Snapshot select(const Engine::Snapshot &, const std::vector<Selection> &);
void remove(Engine::Snapshot &, const std::vector<Selection> &);
// What a snapshot becomes when some of what it holds is taken out: a layer, the composition, an interaction or a fixture whole,
// or a single value of one (a parameter, a source, its effects…). It is no longer the whole scene: its remaining values are a
// preset's, with the snapshot's times
Engine::Preset presetWithout(const Engine::Snapshot &, const std::vector<Selection> &);
// A fragment of a few values (`_partial`) goes into what the snapshot holds; for what it does not, it is completed from `live`
// (the show as it is: its layers, composition, interactions and fixtures), or left out
void merge(Engine::Snapshot &, const Engine::Snapshot &, const Engine::Snapshot *live = nullptr);
Engine::Preset select(const Engine::Preset &, const std::vector<PresetSelection> &);
void remove(Engine::Preset &, const std::vector<PresetSelection> &);
void merge(Engine::Preset &, const Engine::Preset &);
void fold(Engine::Preset &, const Engine::Preset &); // clears values invalidated by source or effect replacement
// Where two contents (as presets: a snapshot goes through toPreset) differ in their values: one that only one of them holds, or
// holds at another value
struct Difference {
    quint64 layer = 0;
    QString path;
    bool inFirst = false, inSecond = false;
    QJsonValue first, second;
};
std::vector<Difference> differences(const Engine::Preset &first, const Engine::Preset &second);
Engine::Snapshot fromPreset(const Engine::Preset &);
Engine::Preset toPreset(const Engine::Snapshot &);
// Remove entries whose final value is already set by the preceding cues.
bool simplify(Engine::Preset &, const Engine::Preset &previous);
QByteArray encode(const Engine::Snapshot &);
bool decode(const QByteArray &, Engine::Snapshot *);
} // namespace StoredContent
