#pragma once
#include <pxs/faust/Processor.h>
#include <QString>
#include <memory>
// A user's .dsp through pxs-faust, with the libfaust of this build. Compile outside the device callback.
std::unique_ptr<pxs::faust::Processor> compileFaustProgram(const QString &source, const QString &directory, int rate,
                                                           QString *error);
