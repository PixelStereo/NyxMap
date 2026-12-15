// A virtual MIDI output (the timecode's MTC to other software): made, seen by others, sent to, without an error.
#include <pxs/Midi.h>

#include <QCoreApplication>
#include <QFile>
#include <QThread>
#include <cstdio>
#include "PxsNames.h"

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (!pxs::midi::available() || !pxs::midi::virtualPorts()) {
        std::printf("midi_virtual: skipped (no virtual MIDI ports here)\n");
        return 0;
    }
#ifdef Q_OS_LINUX
    if (!QFile::exists(QStringLiteral("/dev/snd/seq"))) { // no ALSA sequencer (CI containers)
        std::printf("midi_virtual: skipped (no ALSA sequencer)\n");
        return 0;
    }
#endif
    int failures = 0;
    auto check = [&](bool ok, const char *why) {
        if (!ok) {
            ++failures;
            std::printf("FAIL midi_virtual: %s\n", why);
        }
    };
    const QString name = QStringLiteral("NyxMap virtual test %1").arg(QCoreApplication::applicationPid());
    pxs::midi::Output out;
    std::string err;
    check(out.openVirtual(ss(name), &err), qPrintable(QStringLiteral("a virtual port is made (%1)").arg(qs(err))));
    check(err.empty() && out.name() == ss(name), "no error reported, its name kept");
    // Our own virtual port is never listed as a port of the machine to receive from (pxs-qt 0.64): the interactions' inputs do not hear
    // what NyxMap itself sends
    bool listed = false;
    for (int i = 0; i < 25 && !listed; ++i) {
        listed = qsList(pxs::midi::inputNames()).join('\n').contains(name);
        if (!listed) QThread::msleep(20);
    }
    check(!listed, "our own virtual port is not one of the machine's inputs");
    out.send({0xF1, 0x00}); // an MTC quarter frame
    std::printf("midi_virtual: %s (%d failure%s)\n", failures ? "FAIL" : "OK", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
