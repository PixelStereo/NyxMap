#pragma once
// NDI and OMT, through pxs-av (third_party/pxs-av), which loads their runtimes when first used: to send (Publish.cpp) and
// to receive (LiveInput.cpp, TimecodeIo.cpp).

#include <pxs/av/ndi.h>
#include <pxs/av/omt.h>

#include <QString>

// Where pxs-av looks for a runtime: the folder chosen in NyxMap first (may be empty), then the usual places.
inline pxs::av::LoadOptions loadOptions(const QString &folder)
{
    pxs::av::LoadOptions o;
    o.folder = folder.toStdString();
    return o;
}
