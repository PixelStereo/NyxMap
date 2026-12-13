// The Logs panel's events: a bounded ring (EventLog.h).
#include "EventLog.h"

#include <QDateTime>
#include <algorithm>

static const char *const kNames[EventLog::ChannelCount] = {"OSC IN", "OSC OUT", "MIDI IN", "MIDI OUT", "KEYBOARD"};

QString EventLog::channelName(int c)
{
    return c >= 0 && c < ChannelCount ? QString::fromLatin1(kNames[c]) : QString();
}

int EventLog::channelOf(const QString &name)
{
    for (int c = 0; c < ChannelCount; ++c)
        if (name == QLatin1String(kNames[c])) return c;
    return -1;
}

EventLog::EventLog(int capacity, int maxPerSecond)
    : journal(capacity, maxPerSecond) {}

EventLog &EventLog::instance()
{
    static EventLog log;
    return log;
}

bool EventLog::wants(int channel) const
{
    return channel >= 0 && channel < ChannelCount && (m_wanted.load(std::memory_order_relaxed) >> channel & 1u);
}

void EventLog::setWanted(int channel, bool on)
{
    if (channel < 0 || channel >= ChannelCount) return;
    if (on) m_wanted.fetch_or(1u << channel, std::memory_order_relaxed);
    else m_wanted.fetch_and(~(1u << channel), std::memory_order_relaxed);
}

QString EventLog::keyOf(const QString &message)
{
    int cut = message.indexOf(QLatin1String("  "));
    const int eq = message.indexOf(QLatin1String(" = "));
    if (cut < 0 || (eq >= 0 && eq < cut)) cut = eq;
    return cut < 0 ? message : message.left(cut);
}

void EventLog::append(const QString &channel, const QString &message, qint64 nowMs)
{
    append(channelOf(channel), message, nowMs);
}

void EventLog::append(int channel, const QString &message, qint64 nowMs)
{
    if (channel < 0 || channel >= ChannelCount || !wants(channel)) return;
    if (nowMs < 0) nowMs = QDateTime::currentMSecsSinceEpoch();
    journal.append(channel, message, nowMs, [](const QString &a, const QString &b) { return keyOf(a) == keyOf(b); });
}

void EventLog::clear() { journal.clear(); }
std::vector<EventLog::Entry> EventLog::entries() const { return journal.entries(); }
EventLog::Counters EventLog::counters() const { return journal.counters(); }
