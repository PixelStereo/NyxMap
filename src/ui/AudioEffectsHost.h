#pragma once
#include <pxs/EffectsView.h>
#include <QJsonArray>
#include <QJsonValue>
#include <QString>
#include <functional>

class Engine;
class QWidget;

// The audio FX chain of a layer, as the shared effects view (pxs::EffectsView, the one Krumb shows) edits it: the cards, their fields and the
// response of the filters are the view's; what an effect is, how a change reaches the sound and how it is undone is the layer's. A field's
// address is the layer's own ("audio_fx/<id>/<key>"), so that what the application does with a number (animate it, put it in a preset)
// reaches these too.
class AudioEffectsHost final : public pxs::EffectsHost
{
public:
    struct Edits {
        std::function<bool()> locked;
        // The chain as it is saved, and a new one as one undo step; false: refused
        std::function<QJsonArray()> state;
        std::function<bool(const QJsonArray &, const QString &text)> replace;
        // A value of the layer by its address (the interface's way: undoable, animatable), told to the application
        std::function<void(const QString &address, const QJsonValue &value, const QString &text)> setValue;
    };
    AudioEffectsHost(Engine *engine, quint64 layer, Edits edits, QWidget *dialogParent);

    static QString fieldAddress(const QString &effectId, const QString &key);

    bool effectsEnabled() const override;
    QString effectsEnabledPath() const override;
    void setEffectsEnabled(bool enabled) override;
    int effectCount() const override;
    pxs::EffectEditor effect(int row) const override;
    std::vector<std::pair<QString, QString>> effectCatalog() const override;
    bool addEffect(const QString &key) override;
    void removeEffect(int row) override;
    void moveEffect(int row, int target) override;
    void setEffectEnabled(int row, bool enabled) override;
    void setEffectValue(int row, int field, double value) override;
    QJsonArray exportEffects(const std::vector<int> &rows) const override;
    bool importEffects(const QJsonArray &entries, int at) override;

private:
    Engine *m_engine;
    quint64 m_layer;
    Edits m_edits;
    QWidget *m_parent;
};
