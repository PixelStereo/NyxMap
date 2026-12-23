// The inputs of a timecode clock (TimecodeIo.h):
//  - LTC: an audio input decoded (pxs-core's audio);
//  - MTC: a MIDI input decoded (RtMidi, Midi.h);
//  - ATC: the timecode an NDI source's frames carry, or a DeckLink input's (RP188 / VITC).
// And the audio devices of the timecode, inputs and outputs (tcaudio::Device), used by the LTC outputs too.
#include "TimecodeIo.h"
#include "DeckLink.h"
#include <pxs/Midi.h>
#include "NetVideo.h"

#include <pxs/core/audio/audio.h>

#include <atomic>
#include <cmath>
#include <thread>

// ---------------------------------------------------------------------------
// Audio devices
// ---------------------------------------------------------------------------
struct tcaudio::Device::Impl {
    std::unique_ptr<pxs::core::audio::Stream> stream; // pxs-core's; gone once its callback has returned
};

tcaudio::Device::Device() : d(std::make_unique<Impl>()) {}
tcaudio::Device::~Device() = default;

bool tcaudio::Device::openCapture(const QString &name, Capture cb, QString *err)
{
    std::string error;
    // One channel: the first one (or a mix down)
    d->stream = pxs::core::audio::openInput({ss(name), kRate, 1}, [cb = std::move(cb)](const float *mono, int frames, int) { cb(mono, frames); }, &error);
    if (!d->stream && err) *err = qs(error);
    return bool(d->stream);
}

bool tcaudio::Device::openPlayback(const QString &name, Playback cb, QString *err)
{
    std::string error;
    d->stream = pxs::core::audio::openOutput({ss(name), kRate, 0}, std::move(cb), &error); // 0, the device's own channels: each LTC on its own
    if (!d->stream && err) *err = qs(error);
    return bool(d->stream);
}

QString tcaudio::Device::name() const { return d->stream ? qs(d->stream->deviceName()) : QString(); }
int tcaudio::Device::channels() const { return d->stream ? d->stream->channels() : 0; }
bool tcaudio::Device::connected() { return d->stream && d->stream->connected(); }

// ---------------------------------------------------------------------------
// Inputs
// ---------------------------------------------------------------------------
struct TimecodeIo::Impl {
    TimecodeClock *clock = nullptr;
    TimecodeSettings s;

    // LTC
    std::unique_ptr<tcaudio::Device> ltcIn;
    std::unique_ptr<ltc::Decoder> ltcDecoder;

    // MTC
    std::unique_ptr<pxs::midi::Input> mtcIn;
    mtc::Decoder mtcDecoder;

    // ATC
    std::atomic<bool> quit{false};
    std::thread ndiThread;
    std::unique_ptr<pxs::av::decklink::Input> deckLinkIn;

    void startNdiIn()
    {
        const pxs::av::Runtime runtime = pxs::av::ndi::runtime();
        if (!runtime.ok) {
            clock->setInputStatus(QString::fromStdString(runtime.error));
            return;
        }
        if (s.input.isEmpty()) {
            clock->setInputStatus(QStringLiteral("no NDI source chosen"));
            return;
        }
        pxs::av::ReceiverOptions o;
        o.name = "NyxMap timecode";
        o.preferred = pxs::av::PixelFormat::Rgba;
        o.lowBandwidth = true; // only its timecode is read
        std::string error;
        auto receiver = pxs::av::ndi::createReceiver(s.input.toStdString(), o, &error);
        if (!receiver) {
            clock->setInputStatus(QString::fromStdString(error));
            return;
        }
        clock->setInputStatus(s.input);
        ndiThread = std::thread([this, receiver = std::move(receiver)] {
            while (!quit) {
                const pxs::av::VideoFrame *f = receiver->capture(100);
                if (!f || f->timecode == pxs::av::kNoTimecode || f->timecode < 0) continue;
                const double secs = std::fmod(double(f->timecode) / 1e7, 86400.0);
                clock->received(Timecode::fromSeconds(secs, s.rate));
            }
        });
    }

    ~Impl()
    {
        quit = true;
        if (ndiThread.joinable()) ndiThread.join();
        deckLinkIn.reset();
        mtcIn.reset();
        ltcIn.reset();
    }
};

TimecodeIo::TimecodeIo(TimecodeClock *clock, const TimecodeSettings &s) : d(std::make_unique<Impl>())
{
    d->clock = clock;
    d->s = s;
    QString err;
    using Src = TimecodeSettings::Source;
    switch (s.source) {
    case Src::Internal: break;
    case Src::Ltc: {
        d->ltcDecoder = std::make_unique<ltc::Decoder>(tcaudio::kRate);
        d->ltcIn = std::make_unique<tcaudio::Device>();
        Impl *impl = d.get();
        if (d->ltcIn->openCapture(s.input, [impl](const float *mono, int frames) {
                impl->ltcDecoder->push(mono, size_t(frames));
                if (std::optional<Timecode> tc = impl->ltcDecoder->take()) // read at its end: one frame on already
                    impl->clock->received(Timecode::fromFrames(tc->toFrames() + 1, tc->rate));
            }, &err)) {
            clock->setInputStatus(d->ltcIn->name());
        } else {
            clock->setInputStatus(QStringLiteral("audio input: ") + err);
            d->ltcIn.reset();
        }
        break;
    }
    case Src::Mtc: {
        d->mtcIn = std::make_unique<pxs::midi::Input>();
        std::string midiError;
        if (d->mtcIn->open(ss(s.input), [this](const uint8_t *m, size_t n) {
                if (d->mtcDecoder.push(m, n))
                    if (std::optional<Timecode> tc = d->mtcDecoder.current()) d->clock->received(*tc);
            }, &midiError)) {
            clock->setInputStatus(qs(d->mtcIn->name()));
        } else {
            clock->setInputStatus(qs(midiError));
            d->mtcIn.reset();
        }
        break;
    }
    case Src::AtcNdi: d->startNdiIn(); break;
    case Src::AtcDeckLink:
        d->deckLinkIn = decklink::openInput(s.input, [clock](const pxs::av::decklink::InputFrame &frame) {
            if (const auto tc = decklink::inputTimecode(frame)) clock->received(*tc);
        }, &err);
        clock->setInputStatus(d->deckLinkIn ? decklink::inputStatus(d->deckLinkIn->status()) : err);
        break;
    }
}

TimecodeIo::~TimecodeIo() = default;

QString TimecodeIo::status() const
{
    if (d->deckLinkIn) {
        const QString in = decklink::inputStatus(d->deckLinkIn->status());
        if (!in.isEmpty()) d->clock->setInputStatus(in); // the mode coming in, as it changes
    }
    return QString();
}
