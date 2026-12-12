#pragma once
// Qt-facing port names, status and ATC for the live inputs and viewport publishers.
// pxs-av owns the driver, device cache, shared capture and scheduled playout.

#include <pxs/Timecode.h>
#include <pxs/av/decklink.h>

#include <QString>

namespace decklink {

struct Port {
    QString id;
    QString name;
};

bool compiledIn();
QString driverVersion();
std::vector<Port> outputPorts();
std::vector<pxs::av::DisplayMode> outputModes(const QString &port);
std::vector<Port> inputPorts();
void rescan();
int lookups();

std::unique_ptr<pxs::av::decklink::Input> openInput(const QString &port, pxs::av::decklink::InputCallback callback, QString *error);
QString inputStatus(const pxs::av::decklink::InputStatus &status);
std::optional<Timecode> inputTimecode(const pxs::av::decklink::InputFrame &frame);
pxs::av::decklink::Timecode outputTimecode(const Timecode &tc);

} // namespace decklink
