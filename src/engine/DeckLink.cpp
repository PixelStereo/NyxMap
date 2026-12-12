#include "DeckLink.h"
#include "Publish.h"

#include <utility>

namespace dl = pxs::av::decklink;

std::optional<Timecode> decklink::inputTimecode(const dl::InputFrame &frame)
{
    if (!frame.timecode || frame.video.fpsD <= 0 || frame.video.fpsN <= 0) return std::nullopt;
    const auto &tc = *frame.timecode;
    // pxs-av has already decoded the frame pair and field mark. Only the rate needs folding.
    double fps = double(frame.video.fpsN) / frame.video.fpsD;
    while (fps > 31) fps /= 2;
    const TcRate rate = tc.dropFrame ? TcRate::Fps2997Df : fps < 24.5 ? TcRate::Fps24 : fps < 27.5 ? TcRate::Fps25 : TcRate::Fps30;
    return Timecode{tc.hours, tc.minutes, tc.seconds, tc.frames, rate};
}

dl::Timecode decklink::outputTimecode(const Timecode &tc)
{
    return {tc.h, tc.m, tc.s, tc.f, Timecode::dropFrame(tc.rate)};
}

QString decklink::inputStatus(const dl::InputStatus &s)
{
    const QString port = QString::fromStdString(s.port);
    if (s.receiving && !s.signal) return QStringLiteral("%1: no signal").arg(port);
    if (s.mode.empty()) return port;
    QString text = QStringLiteral("%1: %2").arg(port, QString::fromStdString(s.mode));
    if (s.format == pxs::av::PixelFormat::Bgra) text += QStringLiteral(" (RGB)");
    if (s.format == pxs::av::PixelFormat::V210) text += QStringLiteral(" (10-bit)");
    return text;
}

#ifndef NYXMAP_HAS_DECKLINK

bool decklink::compiledIn() { return false; }
QString decklink::driverVersion() { return {}; }
std::vector<decklink::Port> decklink::outputPorts() { return {}; }
std::vector<pxs::av::DisplayMode> decklink::outputModes(const QString &) { return {}; }
std::vector<decklink::Port> decklink::inputPorts() { return {}; }
void decklink::rescan() {}
int decklink::lookups() { return 0; }
std::unique_ptr<CpuPublisher> createDeckLinkPublisher() { return nullptr; }
std::unique_ptr<dl::Input> decklink::openInput(const QString &, dl::InputCallback, QString *error)
{
    if (error) *error = QStringLiteral("built without DeckLink");
    return nullptr;
}

#else

static std::vector<decklink::Port> ports(const std::vector<pxs::av::Source> &sources)
{
    std::vector<decklink::Port> result;
    result.reserve(sources.size());
    for (const auto &source : sources)
        result.push_back({QString::fromStdString(source.id), QString::fromStdString(source.name)});
    return result;
}

bool decklink::compiledIn() { return true; }
QString decklink::driverVersion() { return QString::fromStdString(dl::driverVersion()); }
std::vector<decklink::Port> decklink::outputPorts() { return ports(dl::outputPorts()); }
std::vector<decklink::Port> decklink::inputPorts() { return ports(dl::inputPorts()); }
std::vector<pxs::av::DisplayMode> decklink::outputModes(const QString &port) { return dl::outputModes(port.toStdString()); }
void decklink::rescan() { dl::rescan(); }
int decklink::lookups() { return dl::lookups(); }

std::unique_ptr<dl::Input> decklink::openInput(const QString &port, dl::InputCallback callback, QString *error)
{
    std::string reason;
    auto input = dl::openInput(port.toStdString(), std::move(callback), &reason);
    if (!input && error) *error = QString::fromStdString(reason);
    return input;
}

class DeckLinkPublisher final : public CpuPublisher
{
public:
    bool start(const QString &name, const PublishSettings &settings, QString *error) override
    {
        std::string reason;
        m_output = dl::createOutput({name.toStdString(), settings.decklinkMode.toStdString()}, &reason);
        if (!m_output && error) *error = QString::fromStdString(reason);
        return bool(m_output);
    }

    void send(const CpuFrame &f) override
    {
        const pxs::av::VideoFrame picture{f.bgra.data(), f.width, f.height, f.stride, pxs::av::PixelFormat::Bgra,
                                          f.fpsN, f.fpsD, f.timestamp100ns};
        if (f.timecode) {
            const auto tc = decklink::outputTimecode(*f.timecode);
            m_output->send(picture, &tc);
        } else {
            m_output->send(picture);
        }
    }

    bool liveState(PublishState *state) const override
    {
        const auto s = m_output->status();
        if (!s.error.empty()) {
            *state = {PublishState::Error, QString::fromStdString(s.error), -1};
            return true;
        }
        const QString port = QString::fromStdString(s.port);
        if (!s.playing) {
            *state = {PublishState::Ok, QStringLiteral("%1: waiting for the picture").arg(port), -1};
            return true;
        }
        QString text = QStringLiteral("%1: %2 (%3)").arg(port, QString::fromStdString(s.mode.name),
            s.format == pxs::av::PixelFormat::Bgra ? QStringLiteral("RGB") : QStringLiteral("YUV 4:2:2"));
        if (s.sourceWidth && (s.sourceWidth != s.mode.width || s.sourceHeight != s.mode.height))
            text += QStringLiteral(" — scaled from %1 × %2").arg(s.sourceWidth).arg(s.sourceHeight);
        if (s.late) text += QStringLiteral(" — %1 late").arg(s.late);
        *state = {PublishState::Ok, text, -1};
        return true;
    }

private:
    std::unique_ptr<dl::Output> m_output;
};

std::unique_ptr<CpuPublisher> createDeckLinkPublisher() { return std::make_unique<DeckLinkPublisher>(); }

#endif
