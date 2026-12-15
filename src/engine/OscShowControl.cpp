#include "Osc.h"
#include "Engine.h"
#include "ShowDesk.h"
#include <QJsonDocument>
#include <cmath>

namespace {
QString json(const QJsonObject &value) { return QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact)); }
QString idText(quint64 id) { return QString::number(id); }
bool trigger(const QVariantList &args) { return args.isEmpty() || !args[0].isValid() || args[0].toDouble() != 0; }
}

void OscNamespace::addShowControl()
{
    Engine *e = m_e;
    add("/show/catalog", "s", 1, "Show catalog (JSON, schema version 1)").get = getter([e] { return QVariantList{json(showdesk::catalog(e))}; });
    add("/show/state", "s", 1, "Show playback state (JSON, schema version 1)").get = getter([e] { return QVariantList{json(showdesk::state(e))}; });
    add("/sequence/count", "i", 1, "Sequence count").get = getter([e] { return QVariantList{e->sequences()->count()}; });
    add("/timeline/count", "i", 1, "Timeline count").get = getter([e] { return QVariantList{e->animationCount()}; });

    for (int k = 0; k < e->snapshotCount(); ++k) {
        const quint64 id = e->snapshot(k).id;
        add(QStringLiteral("/snapshot/%1/id").arg(k + 1), "s", 1, "Stable snapshot ID").get = getter([id] { return QVariantList{idText(id)}; });
        add("/snapshot/by-id/" + idText(id) + "/recall", "N", 2, "Recall snapshot").set = setter([e, id](const QVariantList &args) {
            if (!trigger(args)) return false;
            if (e->indexOfSnapshot(id) < 0) return false;
            e->onSequencer([id](auto &sq) { sq.requestSnapshot(id); });
            return true;
        });
    }
    for (int k = 0; k < e->presetCount(); ++k) {
        const quint64 id = e->preset(k).id;
        add(QStringLiteral("/preset/%1/id").arg(k + 1), "s", 1, "Stable preset ID").get = getter([id] { return QVariantList{idText(id)}; });
        add("/preset/by-id/" + idText(id) + "/recall", "N", 2, "Recall preset").set = setter([e, id](const QVariantList &args) {
            if (!trigger(args)) return false;
            const int index = e->indexOfPreset(id);
            if (index < 0) return false;
            e->recallPreset(index);
            return true;
        });
    }
    for (int k = 0; k < e->animationCount(); ++k) {
        const quint64 id = e->animation(k).id;
        add(QStringLiteral("/timeline/%1/id").arg(k + 1), "s", 1, "Stable timeline ID").get = getter([id] { return QVariantList{idText(id)}; });
        add(QStringLiteral("/timeline/%1/name").arg(k + 1), "s", 1, "Timeline name").get = getter([e, id] {
            return QVariantList{qs(e->animation(e->indexOfAnimation(id)).name)};
        });
        const QString base = "/timeline/by-id/" + idText(id);
        for (const auto &[word, action] : {std::pair{"play", pxtime::Action::Play}, {"pause", pxtime::Action::Pause},
                                         {"stop", pxtime::Action::Stop}, {"rewind", pxtime::Action::Rewind}})
            add(base + '/' + word, "N", 2, word).set = setter([e, id, act = action](const QVariantList &args) {
                if (!trigger(args) || e->indexOfAnimation(id) < 0) return false;
                e->controlAnimation(id, act); return true;
            });
        for (const auto &[word, action] : {std::pair{"seek", pxtime::Action::Seek}, {"speed", pxtime::Action::Speed}})
            add(base + '/' + word, "f", 2, word).set = setter([e, id, act = action](const QVariantList &args) {
                bool ok = false;
                const double value = args.value(0).toDouble(&ok);
                if (!ok || !std::isfinite(value) || e->indexOfAnimation(id) < 0) return false;
                e->controlAnimation(id, act, value); return true;
            });
    }
    const auto view = e->sequences();
    for (int k = 0; k < view->count(); ++k) {
        const quint64 id = view->items[std::size_t(k)].id;
        add(QStringLiteral("/sequence/%1/id").arg(k + 1), "s", 1, "Stable sequence ID").get = getter([id] { return QVariantList{idText(id)}; });
        const QString base = "/sequence/by-id/" + idText(id);
        for (const auto &word : {"go", "back", "stop", "select"})
            add(base + '/' + word, "N", 2, word).set = setter([e, id, word = QString::fromLatin1(word)](const QVariantList &args) {
                if (!trigger(args)) return false;
                if (e->sequences()->indexOf(id) < 0) return false;
                e->onSequencer([id, word](auto &seq) {
                    if (word == "go") seq.goById(id);
                    else if (word == "back") seq.backById(id);
                    else if (word == "stop") seq.stopById(id);
                    else seq.selectById(id);
                });
                return true;
            });
        add(base + "/cue/go", "s", 2, "GO to cue by runtime ID").set = setter([e, id](const QVariantList &args) {
            bool ok = false;
            const quint64 cue = args.value(0).toString().toULongLong(&ok);
            if (!ok || e->sequences()->indexOf(id) < 0) return false;
            e->onSequencer([id, cue](auto &sq) { sq.cueById(id, cue); });
            return true;
        });
    }
}
