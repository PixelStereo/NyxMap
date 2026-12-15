#include "AudioEffectsHost.h"
#include "AudioEffects.h"
#include "Engine.h"

#include <QFileDialog>

#include <algorithm>
#include <cmath>

AudioEffectsHost::AudioEffectsHost(Engine *engine, quint64 layer, Edits edits, QWidget *dialogParent)
    : m_engine(engine), m_layer(layer), m_edits(std::move(edits)), m_parent(dialogParent)
{
}

QString AudioEffectsHost::fieldAddress(const QString &effectId, const QString &key)
{
    return QStringLiteral("audio_fx/") + effectId + QLatin1Char('/') + key;
}

bool AudioEffectsHost::effectsEnabled() const
{
    Engine::Lock lock(&m_engine->mutex());
    const auto *layer = m_engine->layer(m_engine->indexOfId(m_layer));
    return !layer || !layer->audioEffects || layer->audioEffects->enabled();
}

QString AudioEffectsHost::effectsEnabledPath() const
{
    return QStringLiteral("audio_fx/enable");
}

void AudioEffectsHost::setEffectsEnabled(bool enabled)
{
    if (m_edits.locked()) return;
    m_edits.setValue(QStringLiteral("audio_fx/enable"), enabled, QStringLiteral("Enable / Disable Audio FX"));
}

int AudioEffectsHost::effectCount() const { return int(m_engine->audioEffects(m_layer).size()); }

pxs::EffectEditor AudioEffectsHost::effect(int row) const
{
    const auto effects = m_engine->audioEffects(m_layer);
    pxs::EffectEditor editor;
    if (row < 0 || row >= int(effects.size())) return editor;
    const auto fx = effects[size_t(row)];
    editor.name = fx->name();
    editor.id = fx->id();
    editor.enabled = fx->enabled();
    editor.takeOutputPeak = [fx] { return std::max(fx->meter().peak(0), fx->meter().peak(1)); };
    pxs::EffectField wet{QStringLiteral("Dry / Wet"), {}, 0., 1., fx->wet(), 0.01};
    wet.path = fieldAddress(editor.id, QStringLiteral("wet"));
    wet.initial = 1.;
    editor.fields.push_back(wet);
    int cutoff = -1, resonance = -1;
    if (fx->error().isEmpty()) {
        const auto &controls = fx->parameters();
        for (size_t i = 0; i < controls.size(); ++i) {
            const auto &p = controls[i];
            const QString suffix = p.unit.isEmpty() ? QString() : QStringLiteral(" ") + p.unit;
            pxs::EffectField field{p.label, suffix, p.low, p.high, fx->value(int(i)), p.step,
                                   p.logarithmic ? pxs::core::tree::DisplayScale::Logarithmic : pxs::core::tree::DisplayScale::Linear};
            field.path = fieldAddress(editor.id, p.key);
            field.initial = p.initial;
            editor.fields.push_back(field);
            if (p.label == QLatin1String("cutoff")) cutoff = int(i) + 1;
            if (p.label == QLatin1String("resonance")) resonance = int(i) + 1;
        }
    }
    if (const auto *builtin = fx->builtin(); builtin && builtin->model().plot != pxs::faust::Plot::None) {
        const int rate = fx->sampleRate();
        editor.maximumHz = pxs::faust::Effect::responseMaximumHz(rate);
        editor.response = [fx, rate] { return fx->builtin()->frequencyResponse(rate); };
        if (cutoff >= 0 && resonance >= 0) {
            editor.handles.push_back({cutoff, resonance, 0., true});
        } else if (builtin->model().plot == pxs::faust::Plot::Equalizer) {
            const auto &controls = fx->parameters();
            for (size_t i = 0; i < controls.size(); ++i) {
                const QString key = controls[i].label;
                const double frequency = key == QLatin1String("bass_dB")  ? 200.
                                         : key == QLatin1String("mid_dB") ? 1000.
                                                                           : std::min(5000., rate * .4);
                editor.handles.push_back({-1, int(i) + 1, frequency, false});
            }
        }
    }
    return editor;
}

std::vector<std::pair<QString, QString>> AudioEffectsHost::effectCatalog() const
{
    std::vector<std::pair<QString, QString>> items;
    for (const auto &model : pxs::faust::models)
        items.push_back({QStringLiteral("preset:") + QString::fromUtf8(model.key.data(), qsizetype(model.key.size())),
                         QString::fromUtf8(model.name.data(), qsizetype(model.name.size()))});
    items.push_back({QStringLiteral("file:"), QStringLiteral("Load Faust stereo FX (.dsp)…")});
    return items;
}

bool AudioEffectsHost::addEffect(const QString &key)
{
    if (m_edits.locked()) return false;
    auto next = m_edits.state();
    if (next.size() >= qsizetype(pxs::faust::Chain::maxEffects)) return false;
    QString text = QStringLiteral("Add Audio FX");
    if (key == QLatin1String("file:")) {
        const auto path = QFileDialog::getOpenFileName(m_parent, QStringLiteral("Faust Audio FX"), {}, QStringLiteral("Faust programs (*.dsp)"));
        if (path.isEmpty()) return false;
        next.append(QJsonObject{{"kind", "faust"}, {"path", path}});
        text = QStringLiteral("Load Faust Audio FX");
    } else {
        next.append(QJsonObject{{"kind", key.mid(int(strlen("preset:")))}});
    }
    return m_edits.replace(next, text);
}

void AudioEffectsHost::removeEffect(int row)
{
    if (m_edits.locked()) return;
    auto next = m_edits.state();
    if (row < 0 || row >= next.size()) return;
    next.removeAt(row);
    m_edits.replace(next, QStringLiteral("Remove Audio FX"));
}

void AudioEffectsHost::moveEffect(int row, int target)
{
    if (m_edits.locked()) return;
    auto next = m_edits.state();
    if (row < 0 || row >= next.size() || target < 0 || target >= next.size() || row == target) return;
    const auto entry = next.takeAt(row);
    next.insert(target, entry);
    m_edits.replace(next, QStringLiteral("Reorder Audio FX"));
}

void AudioEffectsHost::setEffectEnabled(int row, bool enabled)
{
    const auto effects = m_engine->audioEffects(m_layer);
    if (row < 0 || row >= int(effects.size()) || m_edits.locked()) return;
    m_edits.setValue(fieldAddress(effects[size_t(row)]->id(), QStringLiteral("enabled")), enabled,
                     enabled ? QStringLiteral("Enable Audio FX") : QStringLiteral("Bypass Audio FX"));
}

void AudioEffectsHost::setEffectValue(int row, int field, double value)
{
    const auto effects = m_engine->audioEffects(m_layer);
    if (row < 0 || row >= int(effects.size()) || field < 0 || m_edits.locked()) return;
    const auto &fx = effects[size_t(row)];
    QString key;
    if (field == 0) key = QStringLiteral("wet");
    else if (size_t(field - 1) < fx->parameters().size() && fx->error().isEmpty()) key = fx->parameters()[size_t(field - 1)].key;
    if (key.isEmpty()) return;
    m_edits.setValue(fieldAddress(fx->id(), key), value, QStringLiteral("Change Audio FX parameter"));
}

// Copy: the chain's own saved form of each effect (its kind, file, switch, dry / wet and values)
QJsonArray AudioEffectsHost::exportEffects(const std::vector<int> &rows) const
{
    const auto state = m_edits.state();
    QJsonArray out;
    for (int row : rows)
        if (row >= 0 && row < state.size()) out.append(state[row]);
    return out;
}

// Paste: new effects (their ids made again, so that they are no copy of the ones they come from), as one undo step
bool AudioEffectsHost::importEffects(const QJsonArray &entries, int at)
{
    if (m_edits.locked() || entries.isEmpty()) return false;
    auto next = m_edits.state();
    if (next.size() + entries.size() > qsizetype(pxs::faust::Chain::maxEffects)) return false;
    at = std::clamp(at, 0, int(next.size()));
    for (const auto &entry : entries) {
        if (!entry.isObject()) return false;
        auto object = entry.toObject();
        object.remove(QStringLiteral("id"));
        next.insert(at++, object);
    }
    return m_edits.replace(next, QStringLiteral("Paste Audio FX"));
}
