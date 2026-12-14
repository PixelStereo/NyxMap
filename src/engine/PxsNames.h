#pragma once
// The names of pxs-core and pxs-qt that NyxMap says without their namespace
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
inline std::string ss(const QString &s) { return s.toStdString(); }
