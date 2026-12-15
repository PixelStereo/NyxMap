#pragma once
// The sequences (the cue lists) are pxs's (pxs/Sequencer.h over pxs-core's sequencer), shared with OSCQlock. The Engine is their host
// (EngineSequencerHost in Engine.cpp).
//
// The sequencer lives on the Engine's own thread and has no lock: that thread alone reads and edits it. The other threads (the render
// thread, OSC, the remote control) read a SequencesView, the copy the Engine takes at each change (Engine::sequences()), and send their
// commands through post() (Engine::onSequencer()).
#include <pxs/BeatClock.h>
#include <pxs/Sequencer.h>

#include <memory>
#include <vector>

#include "AnnotatedMutex.h"
#include "FrameTiming.h"

using pxs::BeatClock;
using pxs::Sequencer;
using StepFade = pxs::core::sequence::StepFade;

struct SequencesView {
    struct Item {
        quint64 id = 0;
        Sequencer::Sequence sequence;
        std::vector<double> durations; // each step's action (seconds; infinity: a frozen timeline)
        int position = -1;
        bool active = false;
    };
    std::vector<Item> items;
    int current = -1, position = -1, next = -1, previous = -1;
    bool running = false; // the selected sequence has waits or follows pending
    double elapsed = 0;   // since the GO of the selected sequence's step
    std::vector<Sequencer::Run> runs; // the selected sequence's
    pxs::core::sequence::TimingHistogram late, recall;
    quint64 revision = 0; // of the definitions

    int count() const { return int(items.size()); }
    int indexOf(quint64 id) const
    {
        for (int i = 0; i < count(); ++i)
            if (items[std::size_t(i)].id == id) return i;
        return -1;
    }
};
