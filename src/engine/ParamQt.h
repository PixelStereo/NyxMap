#pragma once
// A pxs-core Parameter declared with Qt types: its name as QString, its value read and written as QVariant. What is written is told to
// the application's change feed (pxs/ChangeFeed.h).
#include <pxs/ChangeFeed.h>
#include <pxs/Convert.h>
#include <pxs/core/tree/parameter.h>

#include <QString>
#include <QStringList>
#include <QVariant>

#include <functional>

inline pxs::core::tree::Parameter parameter(const QString &path, const QString &label, pxs::core::tree::Parameter::Type type)
{
    pxs::core::tree::Parameter p(path.toStdString(), label.toStdString(), type);
    p.feed(&pxs::changeFeed());
    return p;
}

inline std::vector<std::string> utf8List(const QStringList &list)
{
    std::vector<std::string> out;
    out.reserve(std::size_t(list.size()));
    for (const QString &s : list) out.push_back(s.toStdString());
    return out;
}

// The getter and setter of a Parameter written on QVariant (nullptr: none), as pxs::convert::getter and setter do for a node
inline pxs::core::tree::Parameter::Getter qget(std::function<QVariant()> f)
{
    if (!f) return {};
    return [f = std::move(f)] { return pxs::convert::toValue(f()); };
}
inline pxs::core::tree::Parameter::Setter qset(std::function<void(const QVariant &)> f)
{
    if (!f) return {};
    return [f = std::move(f)](const pxs::core::Value &v) { f(pxs::convert::toVariant(v)); };
}
