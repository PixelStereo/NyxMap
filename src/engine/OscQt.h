#pragma once
// pxs-core's OSC (codec, names) as NyxMap holds things: addresses as QString, arguments as QVariant
#include <pxs/Convert.h>
#include <pxs/core/osc/codec.h>
#include <pxs/core/osc/names.h>
#include <pxs/core/tree/osc_bridge.h>

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVariant>

#include "PxsNames.h"

namespace osc = pxs::core::osc;

// A message of these arguments, one type tag each ("i", "f", "s", "T"…)
inline osc::Message oscMessage(const QString &address, const QString &types, const QVariantList &args)
{
    osc::Message m{ss(address), ss(types), {}};
    m.args.reserve(std::size_t(args.size()));
    for (qsizetype i = 0; i < args.size(); ++i)
        m.args.push_back(pxs::core::tree::toOsc(i < m.types.size() ? char(m.types[std::size_t(i)]) : 'f', pxs::convert::toValue(args[i])));
    return m;
}

inline QVariantList oscArguments(const osc::Message &m)
{
    QVariantList out;
    for (const auto &a : m.args) out << pxs::convert::toVariant(pxs::core::tree::fromOsc(a));
    return out;
}

inline QByteArray oscPacket(const osc::Message &m)
{
    const osc::Bytes bytes = osc::encode(m);
    return QByteArray(reinterpret_cast<const char *>(bytes.data()), qsizetype(bytes.size()));
}

inline bool oscDecode(const QByteArray &packet, std::vector<osc::Message> &out)
{
    return osc::decode(reinterpret_cast<const std::uint8_t *>(packet.constData()), std::size_t(packet.size()), out);
}

inline QString oscSafeName(const QString &name) { return qs(osc::safeName(ss(name))); }

inline QStringList oscUniqueSegments(const QStringList &names)
{
    std::vector<std::string> in;
    for (const QString &n : names) in.push_back(ss(n));
    QStringList out;
    for (const std::string &s : osc::uniqueSegments(in)) out << qs(s);
    return out;
}
