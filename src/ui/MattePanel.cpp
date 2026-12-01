#include "MattePanel.h"
#include "Commands.h"
#include "Engine.h"
#include "InspectorWidgets.h"

#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QUndoStack>

MattePanel::MattePanel(Engine *engine, QUndoStack *undo, quint64 layer, bool locked, QWidget *parent)
    : QWidget(parent), m_engine(engine), m_undo(undo), m_layer(layer), m_locked(locked)
{
    setToolTip(QStringLiteral("Another layer's picture sets where this one shows: fully on white (or opaque), not at all "
                              "on black (or transparent), in proportion in between; on top of its masks. The matte "
                              "layer can be switched off: it is still drawn for this one."));
    auto *f = new QFormLayout(this);
    f->setContentsMargins(0, 0, 0, 0);
    m_matteLayer = new QComboBox;
    m_matteLayer->setObjectName(QStringLiteral("matteLayer"));
    f->addRow(QStringLiteral("Matte Layer"), m_matteLayer);
    m_channel = new SegmentedControl;
    m_channel->setObjectName(QStringLiteral("matteChannel"));
    m_channel->addItem(QStringLiteral("Luminance"), int(LayerMatte::Channel::Luma));
    m_channel->addItem(QStringLiteral("Alpha"), int(LayerMatte::Channel::Alpha));
    m_channel->setToolTip(QStringLiteral("Luminance: its brightness (times its alpha) · Alpha: its opacity only"));
    f->addRow(QStringLiteral("Channel"), m_channel);
    // The same word, and the same two choices in the same order, as a mask's Space (Masks tab)
    m_space = new SegmentedControl;
    m_space->setObjectName(QStringLiteral("matteSpace"));
    m_space->addItem(QStringLiteral("Layer"), int(LayerMatte::Space::Picture));
    m_space->addItem(QStringLiteral("Composition"), int(LayerMatte::Space::Composition));
    m_space->setToolTip(QStringLiteral("Layer: stretched over this layer's own picture, before its mapping · Composition: "
                                       "the matte layer as it is on the composition (its place, its mapping): it lines up "
                                       "with what is seen"));
    f->addRow(QStringLiteral("Space"), m_space);
    m_invert = new QPushButton(QStringLiteral("Invert Matte"));
    m_invert->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    m_invert->setObjectName(QStringLiteral("matteInvert"));
    m_invert->setCheckable(true);
    m_invert->setStyleSheet(QStringLiteral("QPushButton:checked { background:#0b5c69; color:white; }"));
    f->addRow(QString(), m_invert);
    m_note = new QLabel;
    m_note->setWordWrap(true);
    m_note->setStyleSheet("color:#ff6b5b;");
    m_note->setVisible(false);
    f->addRow(m_note);

    connect(m_matteLayer, qOverload<int>(&QComboBox::activated), this, [this](int) { set(current()); });
    connect(m_channel, &SegmentedControl::activated, this, [this](int) { set(current()); });
    connect(m_space, &SegmentedControl::activated, this, [this](int) { set(current()); });
    connect(m_invert, &QPushButton::clicked, this, [this] { set(current()); });
    refresh();
}

LayerMatte MattePanel::current() const
{
    LayerMatte m;
    m.layer = m_matteLayer->currentData().toULongLong();
    m.channel = LayerMatte::Channel(m_channel->currentData().toInt());
    m.invert = m_invert->isChecked();
    m.space = LayerMatte::Space(m_space->currentData().toInt());
    return m;
}

void MattePanel::refresh()
{
    LayerMatte m;
    std::vector<std::pair<quint64, QString>> layers;
    {
        Engine::Lock lk(&m_engine->mutex());
        if (const Layer *l = m_engine->layer(m_engine->indexOfId(m_layer))) m = l->matte;
        for (int k = 0; k < m_engine->layerCount(); ++k) {
            const Layer *o = m_engine->layer(k);
            if (o && !o->isViewport && o->id != m_layer) layers.emplace_back(o->id, o->name);
        }
    }
    QSignalBlocker a(m_matteLayer), b(m_channel), c(m_invert), d(m_space);
    m_matteLayer->clear();
    m_matteLayer->addItem(QStringLiteral("None"), qulonglong(0));
    for (const auto &[id, name] : layers) m_matteLayer->addItem(name, qulonglong(id));
    m_matteLayer->setCurrentIndex(std::max(0, m_matteLayer->findData(qulonglong(m.layer))));
    m_channel->setCurrentIndex(std::max(0, m_channel->findData(int(m.channel))));
    m_invert->setChecked(m.invert);
    m_space->setCurrentIndex(std::max(0, m_space->findData(int(m.space))));
    m_matteLayer->setEnabled(!m_locked);
    for (QWidget *w : {static_cast<QWidget *>(m_channel), static_cast<QWidget *>(m_invert), static_cast<QWidget *>(m_space)})
        w->setEnabled(!m_locked && m.layer);
}

void MattePanel::set(const LayerMatte &m)
{
    const QVariant before = cmd::SetLayerProp::read(m_engine, m_layer, cmd::SetLayerProp::Matte);
    QString err;
    int index;
    {
        Engine::Lock lk(&m_engine->mutex());
        index = m_engine->indexOfId(m_layer);
    }
    if (!m_engine->setLayerMatte(index, m, &err)) { // refused (a feedback): shown, nothing done
        m_note->setText(err);
        m_note->setVisible(true);
        refresh();
        return;
    }
    m_note->setVisible(false);
    const QVariant after = cmd::SetLayerProp::read(m_engine, m_layer, cmd::SetLayerProp::Matte);
    if (before != after) m_undo->push(new cmd::SetLayerProp(m_engine, m_layer, cmd::SetLayerProp::Matte, before, after));
    refresh();
    emit edited();
}
