#pragma once
// The names of pxs-core and pxs-qt that NyxMap says without their namespace
#include <QJsonObject>
#include <pxs/Parameter.h> // pxs::ParamInfo
#include <pxs/core/animation/animation.h>
#include <pxs/core/timecode/timecode.h>
#include <pxs/core/tree/parameter.h>

#include <InteractionGraph.h>
#include <Interactions.h>

#include "ParamQt.h"

#include <QString>

namespace pxanim = pxs::core::animation; // timelines: Track, Player, Sink, Mode
namespace pxtime = pxs::core::timeline;  // their keys and transport: Key, Wave, Loop, State, Action

namespace pxs::devicemanager { class EventLog; }
using pxs::devicemanager::EventLog; // what the Logs tab shows, written from any thread

using pxs::core::animation::Animation;
using pxs::core::timecode::TcRate;
using pxs::core::timecode::TcReading;
using pxs::core::timecode::TcSequence;
using pxs::core::timecode::Timecode;
namespace ltc = pxs::core::timecode::ltc;
namespace mtc = pxs::core::timecode::mtc;
using pxs::core::tree::ParamInfo;
using pxs::core::tree::Parameter;

using pxs::interaction::ConditionOp;
using pxs::interaction::Interaction;
using pxs::interaction::InteractionCondition;
using pxs::interaction::InteractionConsequence;
using pxs::interaction::InteractionEvent;
using pxs::interaction::InteractionFilter;
using pxs::interaction::InteractionGraph;
using pxs::interaction::InteractionGroup;
using pxs::interaction::InteractionMode;
using pxs::interaction::InteractionSource;
using pxs::interaction::InteractionTelemetry;
using pxs::interaction::MathOp;
using pxs::interaction::MidiMessageKind;
using pxs::interaction::Takeover;
using InteractionStage = pxs::core::interaction::Stage;

// Text of pxs-core (UTF-8) as a widget or a QJson says it, and back
inline QString qs(const std::string &s) { return QString::fromStdString(s); }
inline QStringList qsList(const std::vector<std::string> &list)
{
    QStringList out;
    for (const std::string &s : list) out << QString::fromStdString(s);
    return out;
}
inline std::string ss(const QString &s) { return s.toStdString(); }

// pxs-qt's Qt face of the interactions
using pxs::interaction::kInteractionSourceCount;
using pxs::interaction::kInteractionFilterCount;
using pxs::interaction::kFilterSettingCount;
using pxs::interaction::kMathOpCount;
using pxs::interaction::kConditionOpCount;
using pxs::interaction::FilterSetting;
using pxs::interaction::interactionFilterSetting;
using pxs::interaction::mathOpName;
using pxs::interaction::mathOpUsesValue;
using pxs::interaction::conditionOpName;
using pxs::interaction::interactionSourceName;
using pxs::interaction::interactionFilterName;
using pxs::interaction::midiMessageName;
using pxs::interaction::interactionFilterKey;
using pxs::interaction::interactionFilterFromKey;
using pxs::interaction::interactionLabel;
using pxs::interaction::interactionStageName;
using pxs::interaction::interactionStageSpan;
using pxs::interaction::interactionToJson;
using pxs::interaction::interactionFromJson;
using pxs::interaction::interactionFiltersToJson;
using pxs::interaction::interactionFiltersFromJson;
using pxs::interaction::interactionStageToJson;
using pxs::interaction::interactionStageFromJson;
using pxs::interaction::straightCurve;
using pxs::interaction::interactionGraphToJson;
using pxs::interaction::interactionGraphFromJson;

// A folder of the interactions' list, as the project keeps it (ids are strings in files)
inline QJsonObject interactionGroupToJson(const InteractionGroup &g)
{
    QJsonObject o{{"id", QString::number(g.id)}, {"name", QString::fromStdString(g.name)}};
    if (g.parent) o["parent"] = QString::number(g.parent);
    return o;
}
inline InteractionGroup interactionGroupFromJson(const QJsonObject &o)
{
    InteractionGroup g;
    g.id = o.value("id").toString().toULongLong();
    g.name = o.value("name").toString().toStdString();
    g.parent = o.value("parent").toString().toULongLong();
    return g;
}
