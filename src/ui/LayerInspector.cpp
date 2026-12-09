#include "LayerInspector.h"
#include "MaterialPanel.h"
#include "AdsrCurve.h"
#include "AudioOutput.h"
#include "AudioStream.h"
#include "ColorPicker.h"
#include "Commands.h"
#include "DeckLink.h"
#include "Engine.h"
#include "LayerTable.h"
#include "LiveInput.h"
#include "MaskPanel.h"
#include "MattePanel.h"
#include "InspectorWidgets.h"
#include <pxs/Midi.h>
#include "ParamAnimPanel.h"
#include "ParamPanel.h"
#include "PresetEditor.h"
#include "Psd.h"
#include "SettingsPanel.h"
#include "SourceColor.h"
#include "ViewportOutput.h"
#include <pxs/FoldBox.h>
#include "Widgets.h"
#include <QFileDialog>
#include <QGroupBox>
#include <QColorDialog>
#include <QTabBar>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QInputDialog>
#include <QDateTime>
#include <QHash>
#include <QJsonDocument>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QStandardItemModel>
#include <QTabWidget>
#include "FxChainPanel.h"
#include "AudioEffectsHost.h"
#include <pxs/EffectsView.h>
#include "ImageFile.h"
#include <QUrl>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QShortcut>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QStyleOptionGroupBox>
#include <QFrame>
#include <QGridLayout>
#include <QGraphicsOpacityEffect>
#include <QStyle>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QDoubleValidator>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QLocale>
#include <QTimer>
#include <QToolButton>
#include <QUndoStack>
#include <QVBoxLayout>
#include <cmath>
#include <memory>

// Copy of a layer's state taken under the lock: widgets are built afterwards without blocking rendering.
struct LayerValues {
    bool valid = false;
    quint64 id = 0;
    bool isGroup = false, isViewport = false, isMappingZone = false, zoneFill = false, zoneShowName = true, locked = false, lockedByGroup = false, merge3d = false;
    QColor zoneColor;
    int members = 0;
    QSize vpSize;
    // Routing: an item at the top of the list chooses its viewports; inside a group, its top group does
    struct Route {
        quint64 id;
        QString name;
        float opacity; // how much of it the viewport shows
    };
    std::vector<Route> routes;
    QString routedBy; // the top group of an item inside a group
    QRectF roi{0, 0, 1, 1};
    int roiMode = 0;
    std::array<QPointF, 4> roiPoints{};
    ColorAdjust color;
    bool effectsEnabled = true;
    bool solo = false;
    double aspect = 16.0 / 9.0; // source picture (before roi)
    QString name, sourcePath, error;
    bool enabled = true;
    float opacity = 1;
    BlendMode blend = BlendMode::Normal;
    SourceType type = SourceType::None;
    bool hasVideo = false, playing = false;
    PlayMode mode = PlayMode::Loop;
    int videoW = 0, videoH = 0;
    double fps = 0, duration = 0, speed = 1;
    double inPoint = 0, outPoint = -1;
    QString codec;
    VideoDecoder::Info sourceVideoInfo;
    QString imageColorInfo;
    QString sourceColorSpace, sourceColorStatus;
    QString inputStatus; // a live input's: why there is no picture (empty: fine)
    bool hasAudio = false, muted = false;
    float volume = 1;
    AudioStream::Info audio;
    bool hasGenerator = false;
    int genW = 0, genH = 0;
    double genSpeed = 1;
    int srcW = 0, srcH = 0; // an image's
    int psdLayer = -1;      // the layer of its Photoshop file it shows (-1: all of them)
    VideoSource videoSource; // a video's image sequence or live stream
    // Another layer as the source, and the layers that could be chosen (id, name; cycles left out)
    quint64 sourceLayer = 0;
    LayerTap sourceTap = LayerTap::PostFx;
    QString transition; // when a snapshot changes the source (empty: the default)
    std::vector<std::pair<quint64, QString>> candidates;
    struct Fx {
        QString name, error;
        bool valid = false, enabled = true, masked = false, maskOnly = false;
    };
    std::vector<Fx> effects;
    bool meshMode = false;
    int cols = 4, rows = 4;
    TextSource text; // Text generator
    std::optional<TimecodeSettings> timecode; // a Timecode generator
    std::optional<ClockSettings> clock;       // a Countdown, Stopwatch or Clock generator
    ToxSettings tox;
    std::vector<ToxControl> toxControls;
    std::vector<std::pair<QString, QString>> toxInputs, toxOutputs;
    QString toxStatus;
    WebSource web;     // Web Page generator
    QString webStatus; // what its page is doing (empty: shown)

    static LayerValues take(Engine *e, int index)
    {
        LayerValues s;
        Engine::Lock lk(&e->mutex());
        Layer *l = e->layer(index);
        if (!l) return s;
        s.valid = true;
        s.id = l->id;
        s.isGroup = l->isGroup;
        s.merge3d = l->merge3d;
        s.isViewport = l->isViewport;
        s.isMappingZone = l->isMappingZone;
        s.zoneFill = l->zoneFill;
        s.zoneShowName = l->zoneShowName;
        s.zoneColor = l->zoneColor;
        s.vpSize = l->viewportSize();
        s.locked = l->locked;
        s.solo = l->solo;
        s.lockedByGroup = !l->locked && e->isLocked(index);
        s.members = e->groupMembers(index).size();
        s.roi = l->roi;
        s.roiMode = l->roiMode;
        s.roiPoints = l->roiPoints;
        s.color = l->color;
        s.effectsEnabled = l->effectsEnabled;
        const QSize comp = e->compositionSize();
        const QSize own = l->isViewport ? l->viewportSize() : l->isGroup ? comp : QSize(l->sourceWidth(), l->sourceHeight());
        const int sw = own.width(), sh = own.height();
        if (sw > 0 && sh > 0) s.aspect = double(sw) / sh;
        s.name = l->name;
        s.sourcePath = l->sourcePath;
        s.error = l->error;
        s.enabled = l->enabled;
        s.opacity = l->opacity;
        s.blend = l->blend;
        s.type = l->type;
        if (l->video) {
            s.hasVideo = true;
            s.videoW = l->video->width();
            s.videoH = l->video->height();
            s.fps = l->video->fps();
            s.codec = l->video->codecName();
            s.sourceVideoInfo = effectiveVideoColorInfo(*l);
            s.duration = l->duration();
        }
        if (l->audio) {
            s.hasAudio = true;
            s.audio = l->audio->info();
            s.duration = l->duration();
        }
        s.volume = l->volume;
        s.muted = l->muted;
        s.playing = l->playing;
        s.mode = l->mode;
        s.speed = l->speed;
        s.inPoint = l->inPoint;
        s.outPoint = l->outPoint;
        s.hasGenerator = l->generator != nullptr;
        s.genW = l->genWidth;
        s.genH = l->genHeight;
        s.genSpeed = l->generator ? l->generator->speed : 1.0;
        s.srcW = l->srcWidth;
        s.srcH = l->srcHeight;
        if (l->input) s.inputStatus = l->input->status();
        s.psdLayer = l->psdLayer;
        s.videoSource = l->videoSource;
        s.imageColorInfo = l->imageColorInfo;
        s.sourceColorSpace = l->sourceColorSpace;
        s.sourceColorStatus = ::sourceColorStatus(*l);
        s.sourceLayer = l->sourceLayer;
        s.sourceTap = l->sourceTap;
        s.transition = l->transition;
        if (!l->isGroup && !l->isViewport)
            for (int k = 0; k < e->layerCount(); ++k) {
                const Layer *o = e->layer(k);
                // Not itself, not a viewport, and not a layer that already depends on this one (the picture would feed back)
                if (!o || o->isViewport || o->id == l->id || e->layerDependsOn(o->id, l->id)) continue;
                s.candidates.push_back({o->id, o->isGroup ? o->name + QStringLiteral(" (group)") : o->name});
            }
        for (const auto &fx : l->effects)
            s.effects.push_back({fx->name(), fx->error(), fx->isValid(), fx->enabled, fx->maskLayer != 0, fx->maskOnly});
        s.meshMode = l->mapping.meshMode;
        s.cols = l->mapping.cols;
        s.rows = l->mapping.rows;
        s.text = l->text;
        s.timecode = l->timecode;
        if (l->clockGen) s.clock = l->clockGen->settings();
        s.tox = l->tox;
        if (l->toxPlayer) {
            s.toxControls = l->toxPlayer->controls();
            s.toxInputs = l->toxPlayer->inputs();
            s.toxOutputs = l->toxPlayer->outputs();
            s.toxStatus = l->toxPlayer->status();
        }
        s.web = l->web;
        s.webStatus = l->webPage ? l->webPage->status() : l->error;
        if (!l->isViewport) {
            const Layer *top = l;
            while (top->parent) {
                const Layer *g = e->layer(e->indexOfId(top->parent));
                if (!g) break;
                top = g;
            }
            if (top != l) s.routedBy = top->name;
            for (int v : e->viewports())
                if (const Layer *vp = e->layer(v)) s.routes.push_back({vp->id, vp->name, top->opacityIn(vp->id)});
        }
        return s;
    }
};

static QString fmtTime(double s)
{
    if (s < 0) s = 0;
    const int m = int(s) / 60;
    const double r = s - m * 60;
    return QStringLiteral("%1:%2").arg(m, 2, 10, QLatin1Char('0')).arg(r, 5, 'f', 2, QLatin1Char('0'));
}

// The layers of a Photoshop file, read again only when the file changes (the inspector is rebuilt often)
static QVector<PsdLayerInfo> cachedPsdLayers(const QString &path, QString *err)
{
    struct Entry {
        QDateTime modified;
        qint64 size = -1;
        QVector<PsdLayerInfo> layers;
        QString error;
    };
    static QHash<QString, Entry> cache;
    const QFileInfo info(path);
    Entry &e = cache[path];
    if (e.modified != info.lastModified() || e.size != info.size()) {
        e.modified = info.lastModified();
        e.size = info.size();
        e.error.clear();
        e.layers = psdLayers(path, &e.error);
    }
    if (err) *err = e.error;
    return e.layers;
}

// Empties a layout, the rows nested in it too (their widgets would stay, hidden, with their connections)
static void clearLayout(QLayout *lay)
{
    while (QLayoutItem *item = lay->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->setParent(nullptr);
            w->deleteLater();
        } else if (QLayout *l = item->layout()) {
            clearLayout(l);
        }
        delete item;
    }
}

// Thin rule between the blocks of a panel
static QWidget *separator()
{
    auto *line = new QFrame;
    line->setFrameShape(QFrame::NoFrame);
    line->setStyleSheet("background:#62626e;");
    line->setFixedHeight(1);
    return line;
}

// Thin rule in the interface's accent color
static QWidget *accentSeparator()
{
    auto *line = new QFrame;
    line->setFrameShape(QFrame::NoFrame);
    line->setFixedHeight(1);
    line->setStyleSheet(QStringLiteral("background:%1;").arg(theme::css()));
    return line;
}

static QLabel *errorLabel(const QString &text)
{
    auto *l = new QLabel(text);
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->setStyleSheet("color:#ff6b5b; font-family:monospace; font-size:11px;");
    return l;
}

static QToolButton *toolButton(const QString &text, const QString &tip)
{
    auto *b = new QToolButton;
    b->setText(text);
    b->setToolTip(tip);
    b->setMinimumWidth(28);
    return b;
}

namespace {
// The interactions list changed in one step (a media made to follow a Timecode, or let go)
class SetFollowList : public QUndoCommand
{
public:
    SetFollowList(Engine *e, std::vector<Interaction> before, std::vector<Interaction> after, const QString &text)
        : m_e(e), m_before(std::move(before)), m_after(std::move(after))
    {
        setText(text);
    }
    void undo() override { m_e->setInteractions(m_before); }
    void redo() override { m_e->setInteractions(m_after); }

private:
    Engine *m_e;
    std::vector<Interaction> m_before, m_after;
};
} // namespace

namespace {
// Drop zone of the source (top of the inspector): a file from the Media Bin or the Finder is loaded into the layer.
class DropZone : public QLabel
{
public:
    std::function<void(const QString &)> onDrop; // a file
    std::function<void(int)> onLayer;           // a layer dragged from the list (its row)
    explicit DropZone(const QString &text) : QLabel(text)
    {
        setAcceptDrops(true);
        setAlignment(Qt::AlignCenter);
        setWordWrap(true);
        setFixedHeight(76); // the same size whatever it shows: the inspector under it does not move
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        setHover(false);
    }
    // Loaded: it stands out (a filled, framed card), empty: a dashed outline; missing: in red
    void setLoaded(bool on, bool missing = false)
    {
        m_loaded = on;
        m_missing = missing;
        setHover(false);
    }

protected:
    void setHover(bool on)
    {
        if (on)
            setStyleSheet(QStringLiteral("QLabel { border:2px dashed %1; border-radius:6px; background:%2;"
                                         " color:%3; padding:8px; }")
                              .arg(theme::css(), theme::css(40), theme::accent().lighter(130).name()));
        else if (m_missing)
            setStyleSheet(QStringLiteral("QLabel { border:2px solid #b4483c; border-radius:6px; background:#3a2422;"
                                         " color:#ffb4a8; padding:8px; }"));
        else if (m_loaded)
            setStyleSheet(QStringLiteral("QLabel { border:2px solid %1; border-radius:6px; background:%2;"
                                         " color:#f4f4f6; padding:8px; }")
                              .arg(theme::css(), theme::css(55)));
        else
            setStyleSheet(QStringLiteral("QLabel { border:2px dashed #55555c; border-radius:6px; "
                                         "color:#9a9aa0; padding:8px; }"));
    }
    bool m_loaded = false, m_missing = false;
    static int layerRow(const QMimeData *m)
    {
        if (!m->hasFormat(kLayerRowsMime)) return -1;
        bool ok = false;
        const int row = m->data(kLayerRowsMime).split(',').value(0).toInt(&ok);
        return ok ? row : -1;
    }
    static QString firstFile(const QMimeData *m)
    {
        for (const QUrl &u : m->urls())
            if (u.isLocalFile()) return u.toLocalFile();
        return {};
    }
    void dragEnterEvent(QDragEnterEvent *e) override
    {
        if (firstFile(e->mimeData()).isEmpty() && (layerRow(e->mimeData()) < 0 || !onLayer)) return e->ignore();
        setHover(true);
        e->acceptProposedAction();
    }
    void dragLeaveEvent(QDragLeaveEvent *) override { setHover(false); }
    void dropEvent(QDropEvent *e) override
    {
        setHover(false);
        const QString f = firstFile(e->mimeData());
        const int row = layerRow(e->mimeData());
        e->acceptProposedAction();
        if (!f.isEmpty() && onDrop) onDrop(f);
        else if (row >= 0 && onLayer) onLayer(row);
    }
};

QWidget *page(QWidget *content)
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(0, 6, 0, 0);
    v->addWidget(content);
    v->addStretch();
    return w;
}

// A short grey summary on the right of a fold box's title row, left of its chevron ("Corners", "2 sides"): a label over
// the box, placed again when the box is resized, letting the clicks through to the title (it still folds)
class FoldSummary : public QObject
{
public:
    FoldSummary(pxs::FoldBox *box, QLabel *label) : QObject(label), m_box(box), m_label(label) { box->installEventFilter(this); }
    void place()
    {
        QStyleOptionGroupBox opt;
        opt.initFrom(m_box);
        opt.rect = m_box->rect();
        opt.text = m_box->title();
        opt.lineWidth = 1;
        opt.textAlignment = Qt::AlignLeft;
        opt.subControls = QStyle::SC_GroupBoxFrame | QStyle::SC_GroupBoxLabel | QStyle::SC_GroupBoxContents;
        const QRect title = m_box->style()->subControlRect(QStyle::CC_GroupBox, &opt, QStyle::SC_GroupBoxLabel, m_box);
        const int left = title.right() + 12, right = m_box->width() - 28; // the chevron is drawn at width() - 14
        const QString full = m_label->property("summary").toString();
        m_label->setText(m_label->fontMetrics().elidedText(full, Qt::ElideRight, std::max(0, right - left)));
        m_label->setGeometry(left, title.top(), std::max(0, right - left), title.height());
        m_label->raise();
    }

protected:
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (o == m_box && (e->type() == QEvent::Resize || e->type() == QEvent::Show || e->type() == QEvent::StyleChange)) place();
        return false;
    }

private:
    pxs::FoldBox *m_box;
    QLabel *m_label;
};

void setFoldSummary(pxs::FoldBox *box, const QString &text)
{
    auto *label = box->findChild<QLabel *>(QStringLiteral("foldSummary"), Qt::FindDirectChildrenOnly);
    if (!label) {
        label = new QLabel(box);
        label->setObjectName(QStringLiteral("foldSummary"));
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        label->setStyleSheet(QStringLiteral("color:#a4a4ad; font-weight:normal; background:transparent;"));
        new FoldSummary(box, label);
    }
    label->setProperty("summary", text);
    label->setToolTip(text);
    for (QObject *c : label->children())
        if (auto *placer = dynamic_cast<FoldSummary *>(c)) placer->place();
    label->show();
}

// The header's line under the name: what the layer is and its size ("ISF generator · 1280 × 720")
QString kindAndSize(const Layer *l)
{
    if (!l) return {};
    QString kind;
    if (l->isViewport) kind = QStringLiteral("Viewport");
    else if (l->isGroup) kind = l->scene3d ? QStringLiteral("3D scene") : QStringLiteral("Group");
    else if (l->merge3d) kind = QStringLiteral("Merge 3D");
    else switch (l->type) {
        case SourceType::None: kind = QStringLiteral("Empty layer"); break;
        case SourceType::Video: kind = QStringLiteral("Video"); break;
        case SourceType::Image: kind = QStringLiteral("Image"); break;
        case SourceType::Isf: kind = isLineGeneratorPath(l->sourcePath) ? QStringLiteral("Line generator") : QStringLiteral("ISF generator"); break;
        case SourceType::Audio: kind = QStringLiteral("Sound"); break;
        case SourceType::Layer: kind = QStringLiteral("Another layer's picture"); break;
        case SourceType::Text: kind = QStringLiteral("Text generator"); break;
        case SourceType::Input: kind = QStringLiteral("Live input"); break;
        case SourceType::Web: kind = QStringLiteral("Web page"); break;
        case SourceType::Tox: kind = QStringLiteral("TouchDesigner component"); break;
        case SourceType::Model: kind = QStringLiteral("3D model"); break;
        case SourceType::Light: kind = QStringLiteral("Light"); break;
        case SourceType::Path: kind = QStringLiteral("Path"); break;
        case SourceType::Camera: kind = QStringLiteral("Camera"); break;
        }
    if (!l->hasPicture() || l->is3dObject()) return kind;
    const QSize size = l->isViewport ? l->viewportSize() : QSize(l->sourceWidth(), l->sourceHeight());
    if (size.width() <= 0 || size.height() <= 0) return kind;
    return QStringLiteral("%1 · %2 × %3").arg(kind).arg(size.width()).arg(size.height());
}
} // namespace

LayerInspector::LayerInspector(Engine *engine, QUndoStack *undo, QWidget *parent)
    : QWidget(parent), m_engine(engine), m_undo(undo)
{
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(8, 8, 8, 8);
    m_pinned = new QWidget;
    m_pinned->setObjectName(QStringLiteral("layerInspectorHeader"));
    m_pinnedLayout = new QVBoxLayout(m_pinned);
    m_pinnedLayout->setContentsMargins(8, 8, 8, 4);
    m_pinnedLayout->setSpacing(6);
    m_layout->addWidget(m_pinned); // on its own, at its top; the main window lays it above its scroll area
    m_bodyRow = new QHBoxLayout;
    m_bodyRow->setContentsMargins(0, 0, 0, 0);
    m_bodyRow->setSpacing(8);
    m_rail = new IconRail;
    m_bodyRow->addWidget(m_rail, 0, Qt::AlignTop); // the main window lays it left of its scroll area
    m_layout->addLayout(m_bodyRow, 1);
    connect(m_rail, &IconRail::picked, this, [this](int tab) {
        if (m_tabs && tab >= 0 && tab < m_tabs->count()) m_tabs->setCurrentIndex(tab);
    });
    connect(m_rail, &IconRail::switchRequested, this, &LayerInspector::switchCategory);
    connect(m_rail, &IconRail::menuRequested, this, &LayerInspector::categoryMenu);
    buildPicker();
    m_multiNote = new QLabel;
    m_multiNote->setObjectName(QStringLiteral("multiSelectionNote"));
    m_multiNote->setWordWrap(true);
    m_multiNote->setStyleSheet("background:#3a3320; color:#f0d890; border-radius:3px; padding:4px 6px;");
    m_multiNote->hide();
    m_pinnedLayout->addWidget(m_multiNote);
    // The mockup's dark header: the layer's picture, its name and what it is, then "Search a parameter"
    m_pinned->setStyleSheet(QStringLiteral(
        "#layerInspectorHeader { background:#1f1f23; border-bottom:1px solid #34343b; }"
        "#layerHeadName { background:transparent; border:1px solid transparent; border-radius:4px; color:#e6e6ea;"
        " font-weight:bold; font-size:14px; padding:0 2px; }"
        "#layerHeadName:hover { border-color:#34343b; } #layerHeadName:focus { border-color:#5ad1e0; background:#17171a; }"
        "#layerHeadSubtitle { color:#a4a4ad; font-size:11px; padding-left:3px; }"
        "#layerHeadPicture { border:1px solid #34343b; border-radius:4px; background:#17171a; }"
        "#inspectorSearchBox { background:#17171a; border:1px solid #34343b; border-radius:6px; }"
        "#inspectorSearch { background:transparent; border:0; color:#e6e6ea; font-size:12px; }"
        "#inspectorSearchHint { color:#a4a4ad; border:1px solid #4a4a52; border-radius:4px; padding:0 5px; font-size:10px; }"));
    m_searchBox = new QWidget;
    m_searchBox->setObjectName(QStringLiteral("inspectorSearchBox"));
    m_searchBox->setAttribute(Qt::WA_StyledBackground);
    {
        auto *h = new QHBoxLayout(m_searchBox);
        h->setContentsMargins(10, 4, 6, 4);
        h->setSpacing(8);
        m_search = new QLineEdit;
        m_search->setObjectName(QStringLiteral("inspectorSearch"));
        m_search->setPlaceholderText(QStringLiteral("Search a parameter"));
        m_search->setClearButtonEnabled(true);
        m_search->setToolTip(QStringLiteral("Shows only the parameters whose name holds this text, in every tab (⌘⇧K; Esc clears it)"));
        m_search->setProperty("allowLocked", true);
        auto *hint = new QLabel(QStringLiteral("⌘⇧K"));
        hint->setObjectName(QStringLiteral("inspectorSearchHint"));
        h->addWidget(m_search, 1);
        h->addWidget(hint);
    }
    m_pinnedLayout->addWidget(m_searchBox);
    connect(m_search, &QLineEdit::textChanged, this, &LayerInspector::applySearch);
    auto *find = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_K), this, nullptr, nullptr, Qt::WindowShortcut);
    auto focusSearch = [this] {
        m_search->setFocus(Qt::ShortcutFocusReason);
        m_search->selectAll();
    };
    connect(find, &QShortcut::activated, this, focusSearch);
    connect(find, &QShortcut::activatedAmbiguously, this, focusSearch); // the Viewports tab's inspector shown as well: one each press
    auto *clear = new QShortcut(QKeySequence(Qt::Key_Escape), m_search, nullptr, nullptr, Qt::WidgetShortcut);
    connect(clear, &QShortcut::activated, m_search, &QLineEdit::clear);
    // A number animated or no longer: the tabs again (the ∿ by its name); an edit of an animation: its card follows
    connect(engine, &Engine::layerAnimsChanged, this, [this](quint64 layer) {
        if (layer != m_layerId) return;
        QStringList now;
        for (const Animation &a : m_engine->layerAnims(layer))
            if (!a.tracks.empty()) now << a.tracks.front().param;
        if (now != m_animated) QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
    });
    rebuild();
}

// The menu at the top of the inspector: every layer and group of the composition (the viewports have their own tab), in the order of the Layers list, a group's
// members indented under it; picking one inspects it (the Layers list and the preview follow). ◀ ▶ step to the one before / after.
void LayerInspector::buildPicker()
{
    auto *row = m_pickerRow = new QWidget;
    row->setObjectName(QStringLiteral("layerPickerRow"));
    auto *h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(4);
    m_pickerPrev = toolButton(QStringLiteral("◀"), QStringLiteral("The layer before"));
    m_pickerNext = toolButton(QStringLiteral("▶"), QStringLiteral("The layer after"));
    m_pickerPrev->setObjectName(QStringLiteral("layerPickerPrev"));
    m_pickerNext->setObjectName(QStringLiteral("layerPickerNext"));
    m_picker = new QComboBox;
    m_picker->setObjectName(QStringLiteral("layerPicker"));
    m_picker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_picker->setMinimumContentsLength(12);
    m_picker->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_picker->setMaxVisibleItems(24);
    m_picker->setToolTip(QStringLiteral("The layer or group inspected: pick another (the Layers list follows)"));
    m_picker->setProperty("allowLocked", true);
    h->addWidget(m_pickerPrev);
    h->addWidget(m_picker, 1);
    h->addWidget(m_pickerNext);
    m_pinnedLayout->addWidget(row);
    connect(m_picker, qOverload<int>(&QComboBox::activated), this, [this](int k) {
        const quint64 id = m_picker->itemData(k).toULongLong();
        if (id && id != m_layerId) emit layerPickRequested(id);
    });
    auto step = [this](int delta) {
        const int k = m_picker->currentIndex() + delta;
        if (k < 0 || k >= m_picker->count()) return;
        const quint64 id = m_picker->itemData(k).toULongLong();
        if (id) emit layerPickRequested(id);
    };
    connect(m_pickerPrev, &QToolButton::clicked, this, [step] { step(-1); });
    connect(m_pickerNext, &QToolButton::clicked, this, [step] { step(1); });
    connect(m_engine, &Engine::layersChanged, this, [this] { QMetaObject::invokeMethod(this, &LayerInspector::refreshPicker, Qt::QueuedConnection); });
    refreshPicker();
}

// The inspector of the Viewports tab: its list picks the viewport, so no menu
void LayerInspector::hidePicker()
{
    if (m_pickerRow) m_pickerRow->hide();
}

void LayerInspector::refreshPicker()
{
    if (!m_picker) return;
    struct Entry {
        quint64 id;
        QString text;
    };
    std::vector<Entry> entries;
    QString key = QString::number(m_layerId) + QLatin1Char('|');
    {
        Engine::Lock lk(&m_engine->mutex());
        std::map<quint64, const Layer *> byId;
        for (int i = 0; i < m_engine->layerCount(); ++i)
            if (const Layer *l = m_engine->layer(i)) byId[l->id] = l;
        auto glyph = [](const Layer &l) -> QString {
            if (l.isGroup) return QStringLiteral("▾ ");
            switch (l.type) {
            case SourceType::Video: return QStringLiteral("▶ ");
            case SourceType::Image: return QStringLiteral("▣ ");
            case SourceType::Audio: return QStringLiteral("♪ ");
            case SourceType::Isf: return QStringLiteral("◇ ");
            case SourceType::Text: return QStringLiteral("T ");
            case SourceType::Input: return QStringLiteral("◉ ");
            case SourceType::Layer: return QStringLiteral("↳ ");
            default: return QStringLiteral("· ");
            }
        };
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *l = m_engine->layer(i);
            if (!l) continue;
            int depth = 0;
            for (quint64 p = l->parent; p && depth < 8; ++depth) {
                const auto up = byId.find(p);
                p = up == byId.end() ? 0 : up->second->parent;
            }
            const QString indent = QString(depth * 2, QChar(0x2003)); // em spaces: a menu does not trim them
            if (l->isViewport) continue; // in the Viewports tab
            const Entry e{l->id, indent + glyph(*l) + (l->name.isEmpty() ? QStringLiteral("Untitled") : l->name)};
            entries.push_back(e);
            key += QStringLiteral("%1:%2:%3;").arg(l->id).arg(depth).arg(e.text);
        }
    }
    if (key == m_pickerKey) return;
    m_pickerKey = key;
    const QSignalBlocker block(m_picker);
    m_picker->clear();
    int current = -1;
    for (const Entry &e : entries) {
        if (e.id == m_layerId) current = m_picker->count();
        m_picker->addItem(e.text, QVariant::fromValue<qulonglong>(e.id));
    }
    m_picker->setCurrentIndex(current);
    m_pickerPrev->setEnabled(current > 0);
    m_pickerNext->setEnabled(current >= 0 && current + 1 < m_picker->count());
}

std::pair<double, double> LayerInspector::limitsOf(const QString &path, double lo, double hi) const
{
    ParamInfo p;
    if (!m_engine->parameterInfo(m_layerId, path, &p)) return {lo, hi};
    return {p.lo, p.hi};
}

void LayerInspector::showAnimation(const QString &param)
{
    QStringList now;
    for (const Animation &a : m_engine->layerAnims(m_layerId))
        if (!a.tracks.empty()) now << a.tracks.front().param;
    if (now != m_animated) { // just made: shown once the tabs are built again
        m_revealAnim = param;
        return;
    }
    if (m_tabs && m_animTab >= 0) m_tabs->setCurrentIndex(m_animTab);
    if (m_anims) m_anims->reveal(param);
}

void LayerInspector::setLayer(int index)
{
    if (index != m_layer) {
        m_selectedEffect = 0;
        if (m_maskIndex >= 0) {
            m_maskIndex = -1;
            emit maskSelected(-1);
        }
    }
    m_layer = index;
    rebuild();
    m_pickerKey.clear(); // its current one is the layer shown now
    refreshPicker();
}

void LayerInspector::setCoTargets(const QList<quint64> &ids)
{
    m_selection = ids;
    showSelectionNote();
}

// The others are told apart from the layer shown when they are used: the selection may arrive before the inspector
// shows its new layer
QList<quint64> LayerInspector::coTargets() const
{
    QList<quint64> out;
    for (quint64 id : m_selection)
        if (id && id != m_layerId && !out.contains(id)) out << id;
    return out;
}

void LayerInspector::showSelectionNote()
{
    const QList<quint64> others = coTargets();
    m_multiNote->setText(QStringLiteral("%1 selected: the values changed here are set on all of them.").arg(others.size() + 1));
    m_multiNote->setVisible(!others.isEmpty());
    for (ParamPanel *panel : {m_generatorParams.data(), m_effectParams.data()})
        if (panel) panel->setCoTargets(others);
}

// --- Undoable edits ----------------------------------------------------------

void LayerInspector::setProp(int prop, const QVariant &value)
{
    const auto p = cmd::SetLayerProp::Prop(prop);
    const bool always = p == cmd::SetLayerProp::Enabled || p == cmd::SetLayerProp::Locked; // even on a locked layer
    if (!always && m_engine->isLocked(m_layer)) return;
    // Its name and its color mask are its own; its switch, lock and transition go to the whole selection
    QList<quint64> targets{m_layerId};
    if (p != cmd::SetLayerProp::Name && p != cmd::SetLayerProp::ColorMask)
        for (quint64 id : coTargets())
            if (always || !m_engine->isLocked(m_engine->indexOfId(id))) targets << id;
    std::vector<std::pair<quint64, QVariant>> changes;
    for (quint64 id : targets) {
        const QVariant before = cmd::SetLayerProp::read(m_engine, id, p);
        if (before.isValid() && before != value) changes.push_back({id, before});
    }
    if (changes.empty()) return;
    if (changes.size() > 1) m_undo->beginMacro(cmd::SetLayerProp::textOf(p));
    for (const auto &[id, before] : changes) m_undo->push(new cmd::SetLayerProp(m_engine, id, p, before, value));
    if (changes.size() > 1) m_undo->endMacro();
}

void LayerInspector::setValues(const QJsonObject &values, const QString &text)
{
    if (m_engine->isLocked(m_layer)) return;
    std::vector<std::pair<quint64, QJsonObject>> changes{{m_layerId, values}};
    for (quint64 id : coTargets())
        if (!m_engine->isLocked(m_engine->indexOfId(id))) changes.push_back({id, values});
    cmd::setValues(m_undo, m_engine, changes, text);
}

void LayerInspector::setRoi(const QRectF &r)
{
    const QRectF n = r.normalized() & Layer::fullRoi();
    const QRectF roi = n.isEmpty() ? Layer::fullRoi() : n;
    setValues({{"roi/left", roi.left()}, {"roi/top", roi.top()}, {"roi/right", roi.right()}, {"roi/bottom", roi.bottom()}},
              QStringLiteral("Change ROI"));
}

void LayerInspector::editMapping(const QString &text, const std::function<void(Mapping &)> &fn, bool merge)
{
    if (m_engine->isLocked(m_layer)) return;
    const Mapping before = cmd::SetMapping::read(m_engine, m_layer);
    Mapping after = before;
    fn(after);
    // merge: successive changes of the same field (spin box arrows, typing) form one undo step
    m_undo->push(new cmd::SetMapping(m_engine, m_layer, before, after, text, merge));
    emit mappingChanged();
}

void LayerInspector::editWarp(const QString &text, const std::function<void(Mapping &)> &fn)
{
    if (m_engine->isLocked(m_layer)) return;
    const Mapping before = cmd::SetMapping::read(m_engine, m_layer, true);
    Mapping after = before;
    fn(after);
    m_undo->push(new cmd::SetMapping(m_engine, m_layer, before, after, text, false, true));
    emit mappingChanged();
}

void LayerInspector::editEffects(const QString &text, const std::function<void()> &op)
{
    if (m_engine->isLocked(m_layer)) {
        QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection); // undo the click on a checkbox
        return;
    }
    const QJsonArray before = m_engine->effectsJson(m_layer);
    const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(m_layer));
    op();
    m_undo->push(new cmd::SetEffects(m_engine, m_layer, before, text, beforeAnimations));
}

void LayerInspector::editSource(const QString &text, const std::function<void()> &op)
{
    if (m_engine->isLocked(m_layer)) return;
    const QJsonObject before = m_engine->layerJson(m_layer);
    const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(m_layer));
    op();
    m_undo->push(new cmd::ReplaceLayer(m_engine, m_layer, before, text, beforeAnimations));
}

// --- Building ----------------------------------------------------------------

// A Countdown, Stopwatch or Clock in a few words: where it starts, where it goes, which time it tells
static QString clockSummary(const ClockSettings &c)
{
    switch (c.kind) {
    case ClockKind::Countdown:
        return c.target == ClockSettings::Target::TimeOfDay
                   ? QStringLiteral("to %1").arg(c.targetTime.toString(QStringLiteral("HH:mm:ss")))
                   : QStringLiteral("from %1").arg(ClockGenerator::formatDuration(c.duration, QStringLiteral("hh:mm:ss")));
    case ClockKind::Stopwatch: return QStringLiteral("from %1").arg(ClockGenerator::formatDuration(c.offset, QStringLiteral("hh:mm:ss")));
    case ClockKind::Clock: return c.zone.trimmed().isEmpty() ? QStringLiteral("Local time") : c.zone.trimmed();
    }
    return {};
}

// A duration typed: "90", "1:30", "01:00:00", "2:30.5" (a minus before it: below zero)
static std::optional<double> parseClockDuration(QString text)
{
    text = text.trimmed();
    const bool minus = text.startsWith(QLatin1Char('-'));
    if (minus) text.remove(0, 1);
    const QStringList parts = text.split(QLatin1Char(':'));
    if (text.isEmpty() || parts.size() > 3) return std::nullopt;
    double total = 0;
    for (const QString &p : parts) {
        bool ok = false;
        const double x = p.trimmed().toDouble(&ok);
        if (!ok || x < 0 || !std::isfinite(x)) return std::nullopt;
        total = total * 60 + x;
    }
    return minus ? -total : total;
}

static QString layerNameOf(Engine *e, int i)
{
    Engine::Lock lk(&e->mutex());
    const Layer *l = e->layer(i);
    return l ? l->name : QString();
}

static void polishPages(QWidget *root); // the pages' look (below)

// An axis's letter before its field, in that axis's color (X / W red, Y / H green, Z blue), as the 3D views draw them
static QLabel *axisLabel(const QString &axis)
{
    auto *l = new QLabel(axis);
    l->setAlignment(Qt::AlignCenter);
    l->setFixedSize(18, 22);
    const bool x = axis == QLatin1String("X") || axis == QLatin1String("W"), y = axis == QLatin1String("Y") || axis == QLatin1String("H");
    l->setStyleSheet(x   ? QStringLiteral("color:#ff8f82; background:#2e2226; border-radius:4px; font-size:10px; font-weight:600;")
                     : y ? QStringLiteral("color:#62ad80; background:#1f2b24; border-radius:4px; font-size:10px; font-weight:600;")
                         : QStringLiteral("color:#7ba2d8; background:#1f2530; border-radius:4px; font-size:10px; font-weight:600;"));
    return l;
}

void LayerInspector::rebuild()
{
    m_layoutKey = layoutKey();
    m_tcTransport.reset();
    m_clockUi.reset();
    m_sourceColorSpace = nullptr;
    m_sourceColorStatus = nullptr;
    m_streamState = nullptr;
    if (m_content) {
        m_content->hide();
        m_content->deleteLater();
    }
    if (m_head) {
        m_head->hide();
        m_head->deleteLater();
        m_head = nullptr;
    }
    if (m_strip) {
        m_strip->hide();
        m_strip->deleteLater();
        m_strip = nullptr;
    }
    m_stripBlend = m_stripMatte = m_stripRoutes = nullptr; // their widgets go with the old strip (later)
    m_blendButtons = nullptr;
    m_matte = nullptr;
    m_opacity = nullptr;
    m_content = new QWidget;
    m_textColors.clear();
    m_3dFields.clear();
    m_3dColors.clear();
    m_toxFields.clear();
    m_toxColors.clear();
    m_toxStatus = nullptr;
    auto *v = new QVBoxLayout(m_content);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(10);
    m_bodyRow->addWidget(m_content, 1);

    const LayerValues s = LayerValues::take(m_engine, m_layer);
    if (!s.valid) {
        m_tabs = nullptr;
        refreshRail(true);
        emit kindChanged(QStringLiteral("Layer"));
        auto *empty = new QLabel(QStringLiteral("No layer selected.\n\nCreate a layer with the + button,\n"
                                                "then drop a video, image, sound\nor ISF generator onto it."));
        empty->setAlignment(Qt::AlignCenter);
        empty->setStyleSheet("color:#888;");
        v->addWidget(empty);
        v->addStretch();
        return;
    }

    m_layerId = s.id;
    showSelectionNote(); // the layer shown left out of "the others"
    m_locked = s.locked || s.lockedByGroup;
    m_animated.clear();
    for (const Animation &a : m_engine->layerAnims(s.id))
        if (!a.tracks.empty()) m_animated << a.tracks.front().param;
    m_animate = new AnimateMenu(m_engine, m_undo, s.id, [this](const QString &p) { showAnimation(p); }, m_content);
    const QString kind = s.isViewport ? QStringLiteral("Viewport") : s.isGroup ? QStringLiteral("Group") : QStringLiteral("Layer");
    emit kindChanged(kind);
    // Header, pinned above the part that scrolls, as in the mockup: its picture, its name (edited in place) and what it is
    // with its size, then visibility, lock and solo
    m_head = new QWidget;
    m_head->setObjectName(QStringLiteral("layerHeadRow"));
    auto *outer = new QHBoxLayout(m_head);
    outer->setContentsMargins(0, 2, 0, 2);
    outer->setSpacing(10);
    m_headPicture = new QLabel;
    m_headPicture->setObjectName(QStringLiteral("layerHeadPicture"));
    m_headPicture->setFixedSize(64, 38);
    m_headPicture->setAlignment(Qt::AlignCenter);
    outer->addWidget(m_headPicture);
    auto *texts = new QVBoxLayout;
    texts->setSpacing(1);
    auto *head = new QHBoxLayout;
    head->setContentsMargins(0, 0, 0, 0);
    head->setSpacing(4);
    texts->addLayout(head);
    QString subtitle;
    {
        Engine::Lock lk(&m_engine->mutex());
        subtitle = kindAndSize(m_engine->layer(m_layer));
    }
    auto *sub = new QLabel(subtitle);
    sub->setObjectName(QStringLiteral("layerHeadSubtitle"));
    texts->addWidget(sub);
    outer->addLayout(texts, 1);
    auto *name = new QLineEdit(s.name);
    name->setObjectName(QStringLiteral("layerHeadName"));
    name->setToolTip(kind + QStringLiteral(" name"));
    auto *vis = new FlagBox(QStringLiteral("Enable"));
    vis->setChecked(s.enabled);
    vis->setProperty("allowLocked", true);
    auto *lock = new QToolButton;
    lock->setCheckable(true);
    lock->setChecked(s.locked);
    lock->setIcon(padlockIcon(s.locked, s.lockedByGroup));
    lock->setIconSize(QSize(18, 18));
    lock->setToolTip(s.lockedByGroup ? QStringLiteral("Locked by its group") : QStringLiteral("Lock: no edit allowed on this layer (Ctrl+L)"));
    lock->setStyleSheet("QToolButton:checked { background:#c62828; border:1px solid #ff6f60; border-radius:3px; }");
    lock->setProperty("allowLocked", true);
    lock->setEnabled(!s.lockedByGroup);
    // Solo: only the soloed layers are drawn (a setup aid: not undone, not saved)
    auto *solo = new QToolButton(m_head);
    solo->setText(QStringLiteral("S"));
    solo->setCheckable(true);
    solo->setChecked(s.solo);
    solo->setToolTip(QStringLiteral("Solo: draw only this layer (and the other soloed ones)"));
    solo->setStyleSheet("QToolButton { font-weight:bold; min-width:22px; } QToolButton:checked { background:#5a4a1a; color:#ffd65a; }");
    solo->setProperty("allowLocked", true);
    solo->setVisible(!s.isViewport);
    if (PresetEditor *preset = PresetEditor::instance()) {
        preset->track(vis, s.id, {QStringLiteral("enable")});
        if (!s.isViewport) preset->track(solo, s.id, {QStringLiteral("solo")});
    }
    head->addWidget(name, 1);
    head->addWidget(vis);
    head->addWidget(lock);
    head->addWidget(solo);
    showHeadPicture();
    connect(solo, &QToolButton::toggled, this, [this](bool on) {
        {
            Engine::Lock lk(&m_engine->mutex());
            if (Layer *l = m_engine->layer(m_layer)) l->solo = on;
        }
        emit layerChanged();
    });
    m_pinnedLayout->insertWidget(m_pinnedLayout->indexOf(m_searchBox), m_head);
    connect(lock, &QToolButton::toggled, this, [this](bool on) {
        setProp(cmd::SetLayerProp::Locked, on);
        emit layerChanged();
        QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
    });
    if (m_locked) {
        auto *banner = new QLabel(s.lockedByGroup ? QStringLiteral("Locked by its group — unlock the group to edit")
                                                  : QStringLiteral("Locked — unlock (padlock) to edit; the transport stays available"));
        banner->setStyleSheet("background:#3a2422; color:#ffb4a8; padding:4px 8px; border-radius:4px;");
        v->addWidget(banner);
    }
    connect(name, &QLineEdit::textEdited, this, [this](const QString &t) {
        setProp(cmd::SetLayerProp::Name, t);
        emit layerChanged();
    });
    connect(vis, &QCheckBox::toggled, this, [this](bool on) {
        setProp(cmd::SetLayerProp::Enabled, on);
        emit layerChanged();
    });

    // Pinned under the header, always in sight: how it is composited (its opacity, then its blend mode, track matte and
    // viewports, each a click away from the Composite tab). A sound, a 3D object: no picture, nothing to composite
    const bool hasPicture = s.type != SourceType::Audio && s.type != SourceType::Model && s.type != SourceType::Light &&
                            s.type != SourceType::Path && s.type != SourceType::Camera && !s.merge3d;
    if (hasPicture) {
        m_strip = buildStrip(s);
        lockInputs(m_strip, m_locked);
        m_pinnedLayout->insertWidget(m_pinnedLayout->indexOf(m_searchBox), m_strip);
    }

    // Below, in sub-tabs; the current one is kept from one layer to the next
    auto *tabs = new QTabWidget;
    tabs->setObjectName(QStringLiteral("layerCategoryTabs"));
    tabs->setDocumentMode(true);
    tabs->tabBar()->hide(); // the rail picks the page (it keeps the tabs' names)
    // Tabs that read as tabs (as the ones above): the current one lighter, underlined with the accent
    bool scene3d = false, merge3d = false;
    quint64 instanceOf = 0; // an Instance: its original
    {
        Engine::Lock lk(&m_engine->mutex());
        if (const Layer *l = m_engine->layer(m_layer)) scene3d = l->scene3d, merge3d = l->merge3d, instanceOf = l->instanceOf;
    }
    const bool object3d = s.type == SourceType::Model || s.type == SourceType::Light || s.type == SourceType::Path ||
                          s.type == SourceType::Camera || merge3d;
    if (scene3d) {
        auto *both = new QWidget;
        auto *bv = new QVBoxLayout(both);
        bv->setContentsMargins(0, 0, 0, 0);
        bv->addWidget(build3d({QStringLiteral("scene/environment/")}, {}, [this](QFormLayout *form) { addSceneEnvironment(form); })); // its choice and its settings
        bv->addWidget(build3d({QStringLiteral("camera/"), QStringLiteral("scene/")}, {QStringLiteral("scene/environment/")}), 1);
        const int t = tabs->addTab(page(both), QStringLiteral("Scene"));
        tabs->setTabToolTip(t, QStringLiteral("The camera that sees the scene, its ambient light, background and exposure"));
    }
    if (object3d && s.type != SourceType::Model)
    {
        QWidget *place = build3d(merge3d                          ? QStringList{QStringLiteral("merge/")}
                                 : s.type == SourceType::Path   ? QStringList{QStringLiteral("path/")}
                                 : s.type == SourceType::Camera ? QStringList{QStringLiteral("camera3d/")}
                                                                : QStringList{QStringLiteral("light/")});
        if (s.type == SourceType::Light) { // a light travels along a Path of its scene: chosen here, like what it looks at
            auto *both = new QWidget;
            auto *bv = new QVBoxLayout(both);
            bv->setContentsMargins(0, 0, 0, 0);
            bv->addWidget(place);
            bv->addWidget(buildLightPath());
            place = both;
        }
        tabs->addTab(page(place), QStringLiteral("3D"));
        if (s.type != SourceType::Path) { // its 3D FX
            const int t = tabs->addTab(page(build3dFxChain()), QStringLiteral("FX"));
            tabs->setTabToolTip(t, QStringLiteral("3D FX: Follow Path moves it along a Path of its scene"));
        }
    }
    const bool hasSource = !s.isGroup && !s.isViewport && !s.isMappingZone && (!object3d || s.type == SourceType::Model);
    // What it is without a Source tab (a viewport, a group, a 3D object): above the tabs
    QWidget *about = nullptr;
    if (!hasSource) {
        about = buildSource(s);
        lockInputs(about, m_locked);
        v->addWidget(about);
    } else { // the Source tab: the media (drop zone, color space), then how it plays
        auto *source = new QWidget;
        auto *sv = new QVBoxLayout(source);
        sv->setContentsMargins(0, 0, 0, 0);
        sv->setSpacing(10);
        sv->addWidget(buildSource(s));
        sv->addWidget(instanceOf ? buildInstanceSource() : buildSourceTab(s));
        tabs->addTab(page(source), QStringLiteral("Source"));
    }
    if (hasPicture && !s.isViewport && !s.isMappingZone) { // a viewport is drawn onto nothing: its opacity (above) is all
        const int t = tabs->addTab(page(buildCompositing(s)), QStringLiteral("Composite"));
        tabs->setTabToolTip(t, QStringLiteral("How it lands on the layers below: blend mode, track matte, the viewports it appears in"));
    }
    if (s.type == SourceType::Model && instanceOf) { // an Instance: its own place, colours (with Own Material) and 3D FX
        tabs->addTab(page(build3d({QStringLiteral("model/instance/"), QStringLiteral("model/material/")})), QStringLiteral("Material"));
        tabs->addTab(page(build3d({QStringLiteral("model/position/"), QStringLiteral("model/rotation/"), QStringLiteral("model/scale/")})),
                     QStringLiteral("Spatial"));
        tabs->addTab(page(build3dFxChain()), QStringLiteral("FX"));
    } else if (s.type == SourceType::Model) {
        auto *surface = new QWidget;
        auto *layout = new QVBoxLayout(surface);
        layout->addWidget(buildModelLayers());
        auto *surfaceParams = build3d({QStringLiteral("model/material/"), QStringLiteral("model/unlit")});
        layout->addWidget(new MaterialPanel(m_engine, m_undo, [this, id = s.id] { return m_engine->indexOfId(id); },
                                          [this] { emit projectEdited(); }, surface, surfaceParams));
        tabs->addTab(page(surface), QStringLiteral("Material"));
        tabs->addTab(page(build3d({QStringLiteral("model/position/"), QStringLiteral("model/rotation/"), QStringLiteral("model/scale/"),
                                   QStringLiteral("model/fit")})), QStringLiteral("Spatial"));
        tabs->addTab(page(build3dFxChain()), QStringLiteral("FX"));
    }
    tabs->addTab(page(buildColor(s)), QStringLiteral("Color"));
    if (s.type != SourceType::Model) { // where it goes, then the part of its picture it takes (its crop)
        auto *spatial = new QWidget;
        auto *sv = new QVBoxLayout(spatial);
        sv->setContentsMargins(0, 0, 0, 0);
        sv->setSpacing(10);
        sv->addWidget(buildMapping(s));
        sv->addWidget(separator());
        sv->addWidget(buildRoi(s));
        tabs->addTab(page(spatial), QStringLiteral("Spatial"));
    }
    {
        m_maskPanel = new MaskPanel(m_engine, m_undo, s.id, s.isViewport, m_locked);
        int count = 0;
        {
            Engine::Lock lk(&m_engine->mutex());
            if (const Layer *l = m_engine->layer(m_layer)) count = int(l->masks.size());
        }
        if (m_maskIndex >= count) m_maskIndex = -1;
        m_maskPanel->select(m_maskIndex);
        connect(m_maskPanel, &MaskPanel::currentChanged, this, [this](int i) {
            m_maskIndex = i;
            emit maskSelected(i);
        });
        connect(m_maskPanel, &MaskPanel::drawRequested, this, &LayerInspector::maskDrawRequested);
        connect(m_maskPanel, &MaskPanel::edited, this, &LayerInspector::mappingChanged);
        const int t = tabs->addTab(page(m_maskPanel), count ? QStringLiteral("Masks (%1)").arg(count) : QStringLiteral("Masks"));
        tabs->setTabToolTip(t, QStringLiteral("Shapes that keep or cut its picture (drawn and edited in the preview)"));
    }
    if (s.type != SourceType::Model) tabs->addTab(page(buildEffects(s)), QStringLiteral("FX"));
    if (s.hasAudio) { // the sound's own chain, the same mechanism
        const int t = tabs->addTab(page(buildAudioEffects()), QStringLiteral("Audio FX"));
        tabs->setTabToolTip(t, QStringLiteral("Real-time Faust effects on the sound of this layer, before its volume"));
    }
    m_anims = new ParamAnimPanel(m_engine, m_undo, s.id);
    connect(m_anims, &ParamAnimPanel::projectEdited, this, &LayerInspector::projectEdited);
    {
        auto *w = new QWidget; // no stretch below: the cards that are not pinned scroll in the room left
        auto *av = new QVBoxLayout(w);
        av->setContentsMargins(0, 6, 0, 0);
        av->addWidget(m_anims, 1);
        m_animTab = tabs->addTab(w, m_animated.isEmpty() ? QStringLiteral("Anim") : QStringLiteral("Anim (%1)").arg(m_animated.size()));
        tabs->setTabToolTip(m_animTab, QStringLiteral("The animations of this layer's numbers (right-click a parameter › Animate)"));
    }
    m_output = nullptr;
    if (s.isViewport) m_routeFields.clear();
    if (s.isViewport) { // its size, screen and publishing
        m_output = new ViewportOutputPanel(m_engine, s.id, m_undo);
        connect(m_output, &ViewportOutputPanel::edited, this, &LayerInspector::projectEdited);
        connect(m_output, &ViewportOutputPanel::edited, this, &LayerInspector::layerChanged);
        tabs->addTab(page(m_output), QStringLiteral("Output"));
    }
    lockInputs(tabs, m_locked);
    name->setEnabled(!m_locked);
    if (s.type == SourceType::Audio || object3d) { // a sound, a 3D object: no picture of its own (ROI, color, mapping, masks…)
        for (int t = 0; t < tabs->count(); ++t) {
            const QString name = tabs->tabText(t).section(' ', 0, 0);
            if (name == QLatin1String("Source") || name == QLatin1String("Audio") || name == QLatin1String("Anim") ||
                name == QLatin1String("3D") || (s.type == SourceType::Model &&
                (name == QLatin1String("Material") || name == QLatin1String("Spatial") || name == QLatin1String("FX"))))
                continue; // transport, volume, speed, the sound's FX; a 3D object's values
            tabs->setTabEnabled(t, false);
            tabs->setTabVisible(t, false); // not shown at all (kept built: the inspector's fields stay valid)
        }
    }
    m_tabs = tabs;
    // The tab shown last, by its name (the tabs differ from one kind of layer to the next); the tabs that were merged
    // into others: the one that holds them now
    if (m_subTab == QLatin1String("ROI")) m_subTab = QStringLiteral("Spatial");
    if (m_subTab == QLatin1String("Viewports")) m_subTab = QStringLiteral("Composite");
    int current = -1;
    for (int t = 0; t < tabs->count(); ++t)
        if (tabs->tabText(t).section(' ', 0, 0) == m_subTab && tabs->isTabEnabled(t)) current = t;
    if (!m_revealAnim.isEmpty() || current < 0) current = m_animTab;
    if (current == m_animTab && m_revealAnim.isEmpty() && m_subTab != QLatin1String("Anim"))
        for (int t = 0; t < tabs->count(); ++t) // its first tab that can be used
            if (tabs->isTabEnabled(t)) {
                current = t;
                break;
            }
    tabs->setCurrentIndex(current);
    connect(tabs, &QTabWidget::currentChanged, this, [this, tabs](int i) {
        if (tabs->isTabEnabled(i)) m_subTab = tabs->tabText(i).section(' ', 0, 0);
        if (m_rail) m_rail->setCurrentTab(i);
        refreshPageHead();
    });
    if (about) v->addWidget(separator()); // above the tabs
    {
        m_pageHead = new QWidget;
        m_pageHead->setObjectName(QStringLiteral("inspectorPageHead"));
        auto *hv = new QVBoxLayout(m_pageHead);
        hv->setContentsMargins(0, 2, 0, 0);
        hv->setSpacing(6);
        auto *row = new QHBoxLayout;
        row->setSpacing(8);
        m_pageSwitch = new Switch;
        m_pageSwitch->setObjectName(QStringLiteral("inspectorPageSwitch"));
        m_pageSwitch->setProperty("allowLocked", false);
        m_pageTitle = new QLabel;
        m_pageTitle->setObjectName(QStringLiteral("inspectorPageTitle"));
        auto *more = new QToolButton;
        more->setText(QStringLiteral("···"));
        more->setAutoRaise(true);
        more->setToolTip(QStringLiteral("Store or update this category in a preset"));
        more->setProperty("allowLocked", true);
        row->addWidget(m_pageSwitch);
        row->addWidget(m_pageTitle, 1);
        row->addWidget(more);
        hv->addLayout(row);
        m_offBanner = new QWidget;
        m_offBanner->setObjectName(QStringLiteral("inspectorOffBanner"));
        m_offBanner->setAttribute(Qt::WA_StyledBackground);
        m_offBanner->setStyleSheet(QStringLiteral("#inspectorOffBanner { background:#2a2226; border-radius:5px; } QLabel { color:#ffb4a8; }"
                                                  " QToolButton { color:#ffb4a8; border:0; text-decoration:underline; background:transparent; }"));
        auto *bh = new QHBoxLayout(m_offBanner);
        bh->setContentsMargins(8, 5, 8, 5);
        m_offNote = new QLabel;
        m_offNote->setWordWrap(true);
        auto *turnOn = new QToolButton;
        turnOn->setText(QStringLiteral("Turn on"));
        turnOn->setCursor(Qt::PointingHandCursor);
        bh->addWidget(m_offNote, 1);
        bh->addWidget(turnOn);
        m_offBanner->hide();
        hv->addWidget(m_offBanner);
        connect(m_pageSwitch, &QAbstractButton::clicked, this, [this] { if (m_tabs) switchCategory(m_tabs->currentIndex()); });
        connect(turnOn, &QToolButton::clicked, this, [this] { if (m_tabs) switchCategory(m_tabs->currentIndex()); });
        connect(more, &QToolButton::clicked, this, [this, more] {
            if (m_tabs) categoryMenu(m_tabs->currentIndex(), more->mapToGlobal(QPoint(0, more->height())));
        });
        m_pageSwitch->setEnabled(!m_locked);
        turnOn->setEnabled(!m_locked);
        v->addWidget(m_pageHead);
    }
    v->addWidget(tabs, 1);
    refreshRail(true);
    refreshPageHead();
    polishPages(m_content);
    decorateLayerChoices();
    if (!m_revealAnim.isEmpty()) {
        m_anims->reveal(m_revealAnim);
        m_revealAnim.clear();
    }
    refreshDynamic();
    applySearch();
}

// Right-click on a category (its icon in the rail, the ⋯ of its page): its values in a preset, or a 3D category's
void LayerInspector::categoryMenu(int tab, const QPoint &global)
{
    if (!m_tabs || tab < 0 || tab >= m_tabs->count()) return;
    const QString title = m_tabs->tabText(tab);
    QStringList paths;
    for (const ParamInfo &param : m_engine->parameters(m_layerId)) {
        const auto &path = param.path;
        if ((title == QLatin1String("3D") && (path.startsWith("merge/") || path.startsWith("light/"))) ||
            (title == QLatin1String("Scene") && (path.startsWith("camera/") || path.startsWith("scene/"))) ||
            (title == QLatin1String("Source") && (path == QLatin1String("model/detail") || path == QLatin1String("model/shading"))) ||
            (title == QLatin1String("Material") && (path.startsWith("model/material/") || path == QLatin1String("model/unlit"))) ||
            (title == QLatin1String("Spatial") && (path.startsWith("model/position/") || path.startsWith("model/rotation/") ||
                                                    path.startsWith("model/scale/") || path == QLatin1String("model/fit"))) ||
            (title == QLatin1String("FX") && (path.startsWith("model/displace/") || path.startsWith("model/transform_fx/") ||
                                               path == QLatin1String("model/bend"))))
            paths << path;
    }
    if (!paths.isEmpty()) {
        show3dCategoryMenu(m_layerId, paths, global);
        return;
    }
    if (PresetEditor *editor = PresetEditor::instance()) {
        QMenu menu(this);
        const QString category = m_tabs->tabText(tab).section(' ', 0, 0);
        editor->fillCategoryMenu(&menu, m_layerId, category);
        if (!menu.isEmpty()) menu.exec(global);
    }
}

QWidget *LayerInspector::railWidget() const { return m_rail; }

// The menus that pick a layer (track matte, a section's mask, a source): each layer with its small picture, as the
// layer list shows it (none yet: a dark swatch); "None" with an empty dashed one
void LayerInspector::decorateLayerChoices()
{
    if (!m_content) return;
    auto swatch = [](const QPixmap &pm) {
        const qreal dpr = 2;
        QPixmap out(QSize(24, 16) * dpr);
        out.setDevicePixelRatio(dpr);
        out.fill(Qt::transparent);
        QPainter p(&out);
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath clip;
        clip.addRoundedRect(QRectF(0.5, 0.5, 23, 15), 3, 3);
        if (pm.isNull()) {
            p.setPen(QPen(QColor(0x4a, 0x4a, 0x52), 1, Qt::DashLine));
            p.drawPath(clip);
        } else {
            p.setClipPath(clip);
            const QSize fitted = pm.size().scaled(QSize(24, 16), Qt::KeepAspectRatioByExpanding);
            p.drawPixmap(QRect(QPoint((24 - fitted.width()) / 2, (16 - fitted.height()) / 2), fitted), pm);
        }
        return QIcon(out);
    };
    QList<QComboBox *> combos = m_content->findChildren<QComboBox *>();
    if (QComboBox *matte = m_content->findChild<QComboBox *>(QStringLiteral("matteLayer"))) matte->setProperty("layerChoice", true);
    for (QComboBox *c : combos) {
        if (!c->property("layerChoice").toBool()) continue;
        c->setIconSize(QSize(24, 16));
        for (int i = 0; i < c->count(); ++i) {
            const quint64 id = c->itemData(i).toULongLong();
            c->setItemIcon(i, swatch(id ? m_pictures.value(id) : QPixmap()));
        }
    }
}

// A category's on / off parameter: off, its values are kept and not applied
QString LayerInspector::switchOf(const QString &category)
{
    static const QHash<QString, QString> paths{{QStringLiteral("Composite"), QStringLiteral("composite/enable")},
                                               {QStringLiteral("Color"), QStringLiteral("color/enable")},
                                               {QStringLiteral("Spatial"), QStringLiteral("spatial/enable")},
                                               {QStringLiteral("Masks"), QStringLiteral("masks/enable")},
                                               {QStringLiteral("FX"), QStringLiteral("fx/enable")},
                                               {QStringLiteral("Audio FX"), QStringLiteral("audio_fx/enable")},
                                               {QStringLiteral("Anim"), QStringLiteral("anim/enable")}};
    return paths.value(category);
}

bool LayerInspector::categoryOn(const QString &category, bool *has) const
{
    const QString path = switchOf(category);
    ParamInfo info;
    const bool exists = !path.isEmpty() && m_layerId && m_engine->parameterInfo(m_layerId, path, &info);
    if (has) *has = exists;
    return !exists || m_engine->parameterValue(m_layerId, path).toBool(true);
}

static QString categoryOfTab(const QTabWidget *tabs, int tab)
{
    const QString text = tabs->tabText(tab);
    return text.startsWith(QLatin1String("Audio FX")) ? QStringLiteral("Audio FX") : text.section(' ', 0, 0);
}

void LayerInspector::switchCategory(int tab)
{
    if (!m_tabs || tab < 0 || tab >= m_tabs->count() || m_locked) return;
    const QString category = categoryOfTab(m_tabs, tab);
    bool has = false;
    const bool on = categoryOn(category, &has);
    if (!has) return;
    setValue(switchOf(category), !on, on ? QStringLiteral("Switch %1 Off").arg(category) : QStringLiteral("Switch %1 On").arg(category));
    emit layerChanged();
    // The pages follow (a page's own fields may depend on it): made again, the page shown kept
    QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
}

void LayerInspector::refreshRail(bool items)
{
    if (!m_rail) return;
    if (!m_tabs) {
        if (items) m_rail->setItems({});
        return;
    }
    if (items) {
        std::vector<IconRail::Item> list;
        for (int t = 0; t < m_tabs->count(); ++t) {
            if (!m_tabs->isTabVisible(t) || !m_tabs->isTabEnabled(t)) continue;
            IconRail::Item it;
            it.tab = t;
            it.name = categoryOfTab(m_tabs, t);
            const QString text = m_tabs->tabText(t);
            if (const int open = text.indexOf('('); open > 0) it.badge = text.mid(open + 1).section(')', 0, 0).toInt();
            bool has = false;
            it.off = !categoryOn(it.name, &has);
            it.switchable = has;
            list.push_back(it);
        }
        m_rail->setItems(list);
    } else {
        for (int t = 0; t < m_tabs->count(); ++t) m_rail->setOff(t, !categoryOn(categoryOfTab(m_tabs, t)));
    }
    m_rail->setCurrentTab(m_tabs->currentIndex());
}

// Above the page: its name, its switch, its menu; a note when it is off (its fields dimmed, still editable)
void LayerInspector::refreshPageHead()
{
    if (!m_tabs || !m_pageHead) return;
    const int tab = m_tabs->currentIndex();
    if (tab < 0) return;
    const QString category = categoryOfTab(m_tabs, tab);
    bool has = false;
    const bool on = categoryOn(category, &has);
    m_pageTitle->setText(category);
    m_pageTitle->setStyleSheet(on ? QStringLiteral("font-size:15px; font-weight:600; color:#ececf0;")
                                  : QStringLiteral("font-size:15px; font-weight:600; color:#8a8a90;"));
    m_pageSwitch->setVisible(has);
    {
        const QSignalBlocker block(m_pageSwitch);
        m_pageSwitch->setChecked(on);
    }
    // The page's switch is the chain's on / off number: its right-click animates it and puts it in a preset
    if (category == QLatin1String("Audio FX")) m_animate->attach(m_pageSwitch, {switchOf(category)});
    m_pageSwitch->setToolTip(QStringLiteral("%1 on / off — every value is kept\n⌥-click (Alt) its icon in the rail to switch it from any page")
                                 .arg(category));
    static const QHash<QString, QString> notes{
        {QStringLiteral("Composite"), QStringLiteral("Composite off — drawn Normal, without its matte; every value kept")},
        {QStringLiteral("Color"), QStringLiteral("Color off — every value kept, the picture left alone")},
        {QStringLiteral("Spatial"), QStringLiteral("Spatial off — drawn full frame, uncropped; the mapping is kept")},
        {QStringLiteral("Masks"), QStringLiteral("Masks off — the whole picture shows; the shapes are kept")},
        {QStringLiteral("FX"), QStringLiteral("FX off — the chain is bypassed, each FX kept as it is")},
        {QStringLiteral("Audio FX"), QStringLiteral("Audio FX off — the sound goes through untouched")},
        {QStringLiteral("Anim"), QStringLiteral("Animations off — the values hold where they are")}};
    m_offNote->setText(notes.value(category));
    m_offBanner->setVisible(has && !on);
    for (int t = 0; t < m_tabs->count(); ++t) {
        QWidget *page = m_tabs->widget(t);
        const bool dim = t == tab && has && !on;
        auto *effect = qobject_cast<QGraphicsOpacityEffect *>(page->graphicsEffect());
        if (dim && !effect) {
            effect = new QGraphicsOpacityEffect(page);
            effect->setOpacity(0.42);
            page->setGraphicsEffect(effect);
        } else if (!dim && effect) {
            page->setGraphicsEffect(nullptr);
        }
    }
}

void LayerInspector::setLayerPicture(quint64 id, const QImage &picture)
{
    if (!id || picture.isNull()) return;
    m_pictures.insert(id, QPixmap::fromImage(picture.scaled(128, 76, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    if (id == m_layerId) showHeadPicture();
    decorateLayerChoices(); // that layer's picture in the menus that offer it
}

// The inspected layer's picture, the 64 × 38 of the header filled (cropped to it); none yet: its initial on a dark ground
void LayerInspector::showHeadPicture()
{
    if (!m_headPicture) return;
    const QSize box = m_headPicture->size();
    const qreal dpr = m_headPicture->devicePixelRatioF();
    QPixmap out(box * dpr);
    out.setDevicePixelRatio(dpr);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(0.5, 0.5, box.width() - 1, box.height() - 1), 3.5, 3.5);
    p.setClipPath(clip);
    const QPixmap pm = m_pictures.value(m_layerId);
    if (!pm.isNull()) {
        const QSize fitted = pm.size().scaled(box, Qt::KeepAspectRatioByExpanding);
        p.drawPixmap(QRect(QPoint((box.width() - fitted.width()) / 2, (box.height() - fitted.height()) / 2), fitted), pm);
    } else {
        p.fillRect(QRect(QPoint(), box), QColor(0x17, 0x17, 0x1a));
        QString name;
        {
            Engine::Lock lk(&m_engine->mutex());
            if (const Layer *l = m_engine->layer(m_layer)) name = l->name;
        }
        QFont f = p.font();
        f.setBold(true);
        f.setPixelSize(16);
        p.setFont(f);
        p.setPen(QColor(0x6a, 0x6a, 0x74));
        p.drawText(QRect(QPoint(), box), Qt::AlignCenter, name.left(1).toUpper());
    }
    p.end();
    m_headPicture->setPixmap(out);
}

void LayerInspector::setSearch(const QString &text)
{
    m_search->setText(text);
}

namespace {
QString rowName(QWidget *label)
{
    QString t;
    if (auto *l = qobject_cast<QLabel *>(label)) t = l->text();
    else if (auto *b = qobject_cast<QAbstractButton *>(label)) t = b->text();
    t.remove(QLatin1Char('&'));
    t.remove(QRegularExpression(QStringLiteral("<[^>]*>"))); // rich text
    return t.trimmed();
}
} // namespace

void LayerInspector::applySearch()
{
    if (!m_content || !m_search) return;
    const QString f = m_search->text().trimmed();
    const char *const kHidden = "searchHidden";
    const struct Remember {
        QString &into;
        const QString &now;
        ~Remember() { into = now; }
    } remember{m_searched, f};
    // The rows of every form: hidden when their name does not hold the text (or the title of the box they are in)
    for (QFormLayout *form : m_content->findChildren<QFormLayout *>()) {
        QString boxTitle;
        for (QWidget *w = form->parentWidget(); w && w != m_content; w = w->parentWidget())
            if (auto *g = qobject_cast<QGroupBox *>(w)) {
                boxTitle = g->title();
                break;
            }
        const bool boxMatches = !f.isEmpty() && boxTitle.contains(f, Qt::CaseInsensitive);
        for (int r = 0; r < form->rowCount(); ++r) {
            QLayoutItem *labelItem = form->itemAt(r, QFormLayout::LabelRole);
            QWidget *label = labelItem ? labelItem->widget() : nullptr;
            if (!label) continue; // a row without a name (a note, a button across): left as it is
            const bool match = f.isEmpty() || boxMatches || rowName(label).contains(f, Qt::CaseInsensitive);
            if (!match && form->isRowVisible(r)) {
                form->setRowVisible(r, false);
                label->setProperty(kHidden, true);
            } else if (match && label->property(kHidden).toBool()) {
                form->setRowVisible(r, true);
                label->setProperty(kHidden, false);
            }
        }
    }
    // Is a named row of this widget shown by the search?
    auto matches = [&](QWidget *within) {
        for (QFormLayout *form : within->findChildren<QFormLayout *>())
            for (int r = 0; r < form->rowCount(); ++r) {
                QLayoutItem *labelItem = form->itemAt(r, QFormLayout::LabelRole);
                if (labelItem && labelItem->widget() && form->isRowVisible(r)) return true;
            }
        return false;
    };
    auto hasForm = [](QWidget *within) { return !within->findChildren<QFormLayout *>().isEmpty(); };
    // The boxes left with no row
    for (QGroupBox *box : m_content->findChildren<QGroupBox *>()) {
        const bool hide = !f.isEmpty() && hasForm(box) && !matches(box) && !box->title().contains(f, Qt::CaseInsensitive);
        if (hide && box->isVisibleTo(m_content)) {
            box->hide();
            box->setProperty(kHidden, true);
        } else if (!hide && box->property(kHidden).toBool()) {
            box->show();
            box->setProperty(kHidden, false);
        }
    }
    // The tabs left with none: out of the way while searching; the current one, one that has some
    if (m_tabs) {
        for (int t = 0; t < m_tabs->count(); ++t) {
            QWidget *page = m_tabs->widget(t);
            const bool hide = !f.isEmpty() && !matches(page);
            if (hide && m_tabs->isTabVisible(t)) {
                m_tabs->setTabVisible(t, false);
                page->setProperty(kHidden, true);
            } else if (!hide && page->property(kHidden).toBool()) {
                m_tabs->setTabVisible(t, true);
                page->setProperty(kHidden, false);
            }
        }
        if (!m_tabs->isTabVisible(m_tabs->currentIndex()))
            for (int t = 0; t < m_tabs->count(); ++t)
                if (m_tabs->isTabVisible(t) && m_tabs->isTabEnabled(t)) {
                    const QString keep = m_subTab; // the tab chosen by the user is the one to come back to
                    m_tabs->setCurrentIndex(t);
                    m_subTab = keep;
                    break;
                }
        if (f.isEmpty() && !m_searched.isEmpty()) // the search just cleared: the tab the user had
            for (int t = 0; t < m_tabs->count(); ++t)
                if (m_tabs->isTabVisible(t) && m_tabs->tabText(t).section(' ', 0, 0) == m_subTab) {
                    m_tabs->setCurrentIndex(t);
                    break;
                }
    }
}

// The picture of the layer at `row` as this one's source (dropped from the list onto the source)
void LayerInspector::useLayer(int row, const std::vector<std::pair<quint64, QString>> &candidates)
{
    const quint64 id = m_engine->layerId(row);
    if (!id || row == m_layer) return;
    const bool allowed = std::any_of(candidates.begin(), candidates.end(), [id](const auto &c) { return c.first == id; });
    if (!allowed) {
        QMessageBox::warning(this, QStringLiteral("Source"),
                             QStringLiteral("This layer cannot be used here: its picture would feed back on itself."));
        return;
    }
    QString err;
    bool ok = false;
    editSource(QStringLiteral("Use Layer as Source"),
               [this, id, &err, &ok] { ok = m_engine->setLayerSourceLayer(m_layer, id, LayerTap::PostFx, &err); });
    if (!ok && !err.isEmpty()) QMessageBox::warning(this, QStringLiteral("Source"), err);
    emit layerChanged();
    rebuild();
}

QWidget *LayerInspector::buildSource(const LayerValues &s)
{
    auto *g = new QWidget;
    auto *v = new QVBoxLayout(g);
    v->setContentsMargins(0, 0, 0, 0);

    if (s.isViewport) {
        auto *info = new QLabel(QStringLiteral("<b>Viewport</b> %1 × %2<br><span style='font-size:11px; color:#999'>"
                                               "A window onto the composition: it shows the region set in Spatial, "
                                               "at its own size (Output). The layers at the top of the list choose "
                                               "the viewports they appear in (below their opacity).</span>")
                                    .arg(s.vpSize.width())
                                    .arg(s.vpSize.height()));
        info->setWordWrap(true);
        v->addWidget(info);
        // The timecode it sends (ATC, in its NDI and DeckLink pictures): one timecode device at most
        auto *atc = new QComboBox;
        atc->addItem(QStringLiteral("None"), QVariant::fromValue<quint64>(0));
        quint64 current = 0;
        const QString route = tcroute::viewport(s.id);
        for (const TimecodeOutput &t : m_engine->timecodeOutputs()) {
            atc->addItem(t.name, QVariant::fromValue(t.id));
            if (t.routes.contains(route)) current = t.id;
        }
        atc->setCurrentIndex(std::max(0, atc->findData(QVariant::fromValue(current))));
        atc->setToolTip(QStringLiteral("The timecode this viewport stamps into its NDI and DeckLink pictures (ATC)"));
        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel(QStringLiteral("Timecode (ATC)")));
        row->addWidget(atc, 1);
        v->addLayout(row);
        const quint64 viewport = s.id;
        connect(atc, qOverload<int>(&QComboBox::activated), this, [this, atc, viewport](int) {
            const quint64 chosen = atc->currentData().toULongLong();
            const QString route = tcroute::viewport(viewport);
            for (TimecodeOutput t : m_engine->timecodeOutputs()) {
                const bool has = t.routes.contains(route), wanted = t.id == chosen;
                if (has == wanted) continue;
                if (wanted) t.routes << route;
                else t.routes.removeAll(route);
                m_engine->setTimecodeOutput(t);
            }
        });
        return g;
    }
    if (s.isMappingZone) {
        auto *info = new QLabel(QStringLiteral("<b>Mapping Zone</b><br><span style='font-size:11px; color:#999'>"
                                               "A shared geometry: the layers bound to it (Layer › Zones) take its mapping. "
                                               "Turn the fill on to project a flat color through it and line the screen up.</span>"));
        info->setWordWrap(true);
        v->addWidget(info);
        auto *fill = new QCheckBox(QStringLiteral("Fill"));
        fill->setChecked(s.zoneFill);
        fill->setToolTip(QStringLiteral("Projects the color below through this zone's mapping, over the layers under it in the list"));
        auto *name = new QCheckBox(QStringLiteral("Show name"));
        name->setChecked(s.zoneShowName);
        name->setToolTip(QStringLiteral("Writes the zone's name in the middle of its fill, to tell the screens apart"));
        auto *color = new QPushButton(QStringLiteral("Color"));
        auto paint = [color](const QColor &c) {
            color->setStyleSheet(QStringLiteral("QPushButton { background:%1; color:%2; padding:4px 14px; }")
                                     .arg(c.name(), c.lightnessF() > 0.5 ? QStringLiteral("black") : QStringLiteral("white")));
        };
        paint(s.zoneColor);
        auto *row = new QHBoxLayout;
        row->addWidget(fill);
        row->addWidget(name);
        row->addWidget(color);
        row->addStretch();
        v->addLayout(row);
        const auto edit = [this](const QString &text, const std::function<void(Layer &)> &set) {
            editSource(text, [this, set] {
                Engine::Lock lk(&m_engine->mutex());
                if (Layer *l = m_engine->layer(m_layer)) set(*l);
            });
        };
        connect(fill, &QCheckBox::toggled, this, [edit](bool on) { edit(QStringLiteral("Zone Fill"), [on](Layer &l) { l.zoneFill = on; }); });
        connect(name, &QCheckBox::toggled, this, [edit](bool on) { edit(QStringLiteral("Zone Name"), [on](Layer &l) { l.zoneShowName = on; }); });
        connect(color, &QPushButton::clicked, this, [this, edit, paint, was = s.zoneColor] {
            const QColor picked = QColorDialog::getColor(was, this, QStringLiteral("Zone color"));
            if (!picked.isValid()) return;
            edit(QStringLiteral("Zone Color"), [picked](Layer &l) { l.zoneColor = picked; });
            paint(picked);
        });
        return g;
    }
    if (s.isGroup) {
        bool scene = false;
        {
            Engine::Lock lk(&m_engine->mutex());
            if (const Layer *l = m_engine->layer(m_layer)) scene = l->scene3d;
        }
        auto *info = new QLabel(
            s.merge3d ? QStringLiteral("<b>Merge 3D</b> of %1 object(s)<br><span style='font-size:11px; color:#999'>"
                                       "No picture of its own: its scene draws what it holds, moved, turned and scaled by its "
                                       "transform (3D tab) and those above it. Drag 3D objects and other Merge 3Ds onto it.</span>")
                                        .arg(s.members) :
            scene ? QStringLiteral("<b>3D Scene</b> of %1 object(s)<br><span style='font-size:11px; color:#999'>"
                                   "Its picture is its models seen by its camera (Scene tab), under its lights. Drop an "
                                   "FBX, glTF or OBJ onto it to add a model; Layer › Add Light to 3D Scene.</span>")
                                    .arg(s.members)
                  : QStringLiteral("<b>Group</b> of %1 layer(s)<br><span style='font-size:11px; color:#999'>"
                                   "Its picture is the composite of its layers. Drag layers onto it in the "
                                   "layer list to add them.</span>")
                                    .arg(s.members));
        info->setWordWrap(true);
        v->addWidget(info);
        if (scene) { // what it costs, as it goes
            auto *count = new QLabel;
            count->setObjectName(QStringLiteral("sceneTriangles"));
            count->setToolTip(QStringLiteral("Its shown models' triangles; those its last frame computed, shadows and depth included "
                                             "(0: nothing moved, its picture is kept)"));
            const auto show = [this, count] {
                const QLocale here;
                count->setText(QStringLiteral("%1 triangles · %2 computed per frame")
                                   .arg(here.toString(m_engine->sceneTriangles(m_layer)), here.toString(m_engine->sceneTrianglesComputed(m_layer))));
            };
            show();
            auto *poll = new QTimer(count);
            poll->setInterval(250);
            connect(poll, &QTimer::timeout, count, show);
            poll->start();
            v->addWidget(count);
        }
        return g;
    }

    // What feeds it, in the drop zone: its kind, its name and what it is (resolution, rate, length, codec), or that it is
    // empty. A file dropped there (Media Bin, Finder) replaces it; a layer dragged from the list becomes its source.
    QString kind, name, details;
    auto audioText = [](const AudioStream::Info &a) {
        const QString ch = a.channels == 1 ? QStringLiteral("mono") : a.channels == 2 ? QStringLiteral("stereo")
                                                                                        : QStringLiteral("%1 ch").arg(a.channels);
        return QStringLiteral("%1 · %2 kHz · %3").arg(a.codec).arg(a.sampleRate / 1000.0, 0, 'g', 3).arg(ch);
    };
    QStringList d;
    switch (s.type) {
    case SourceType::Video:
        kind = QStringLiteral("Video");
        name = QFileInfo(s.sourcePath).fileName();
        d << QStringLiteral("%1 × %2").arg(s.videoW).arg(s.videoH) << QStringLiteral("%1 fps").arg(s.fps, 0, 'f', 2)
          << fmtTime(s.duration) << s.codec << (QStringLiteral("Color space: ") + s.sourceVideoInfo.colorSpaceSummary())
          << s.sourceVideoInfo.colorDescription()
          << (s.hasAudio ? QStringLiteral("sound: ") + audioText(s.audio) : QStringLiteral("no sound"));
        break;
    case SourceType::Audio:
        kind = AudioGenerator::isRecipe(s.sourcePath) ? QStringLiteral("Audio Generator") : QStringLiteral("Sound");
        name = QFileInfo(s.sourcePath).fileName();
        d << (AudioGenerator::isRecipe(s.sourcePath) ? QStringLiteral("Continuous, real time") : fmtTime(s.duration))
          << audioText(s.audio);
        break;
    case SourceType::Image:
        kind = QStringLiteral("Image");
        name = QFileInfo(s.sourcePath).fileName();
        d << QStringLiteral("%1 × %2").arg(s.srcW).arg(s.srcH)
          << s.imageColorInfo;
        break;
    case SourceType::Isf:
        d << QStringLiteral("Color space: Unknown (shader RGB)");
        kind = isLineGeneratorPath(s.sourcePath) ? QStringLiteral("Generator") : QStringLiteral("ISF Generator");
        name = QFileInfo(s.sourcePath).completeBaseName();
        d << QStringLiteral("%1 × %2").arg(s.genW).arg(s.genH);
        break;
    case SourceType::Input:
        d << QStringLiteral("Color space: Unknown (live input)");
        kind = liveInputKind(s.sourcePath) + QStringLiteral(" Input");
        name = liveInputName(s.sourcePath);
        if (s.srcW > 0) d << QStringLiteral("%1 × %2").arg(s.srcW).arg(s.srcH);
        d << (s.inputStatus.isEmpty() && s.srcW <= 0 ? QStringLiteral("waiting for its first picture") : s.inputStatus);
        break;
    case SourceType::Text:
        d << QStringLiteral("Color space: Unspecified (generated)");
        kind = s.clock ? clockKindName(s.clock->kind) : s.timecode ? QStringLiteral("Timecode") : s.text.cursive ? QStringLiteral("Cursive") : QStringLiteral("Text");
        name = s.clock      ? clockSummary(*s.clock)
               : s.timecode ? TimecodeSettings::sourceName(s.timecode->source)
                            : s.text.content.section('\n', 0, 0).left(40);
        d << QStringLiteral("%1 × %2").arg(s.text.width).arg(s.text.height);
        break;
    case SourceType::Tox:
        kind = QStringLiteral("TouchDesigner");
        name = QFileInfo(s.sourcePath).fileName();
        d << QStringLiteral("%1 × %2").arg(s.srcW).arg(s.srcH) << s.toxStatus;
        break;
    case SourceType::Web:
        d << QStringLiteral("Color space: sRGB (web page)");
        kind = QStringLiteral("Web Page");
        name = s.web.url.isEmpty() ? QStringLiteral("(blank page)") : s.web.url;
        d << QStringLiteral("%1 × %2 · %3 fps").arg(s.web.width).arg(s.web.height).arg(s.web.fps);
        break;
    case SourceType::Model: {
        kind = QStringLiteral("3D Model");
        name = QFileInfo(s.sourcePath).fileName();
        Engine::Lock lk(&m_engine->mutex());
        const Layer *l = m_engine->layer(m_layer);
        if (const Layer *o = l && l->instanceOf ? m_engine->originalOf(*l) : nullptr) {
            kind = QStringLiteral("Instance");
            name = o->name;
            d << QStringLiteral("the meshes and material of \"%1\": edit it and this follows").arg(o->name);
        } else if (l && l->instanceOf) {
            kind = QStringLiteral("Instance");
            d << QStringLiteral("its original is gone");
        }
        if (const auto m = l ? m_engine->modelOf(*l) : nullptr)
            d << QStringLiteral("%1 mesh(es) · %2 triangles").arg(m->meshCount()).arg(m->triangleCount());
        d << QStringLiteral("drawn by its 3D scene");
        break;
    }
    case SourceType::Camera: {
        kind = QStringLiteral("Camera");
        Engine::Lock lk(&m_engine->mutex());
        if (const Layer *l = m_engine->layer(m_layer)) {
            const Layer *scene = m_engine->layer(m_engine->sceneOfObject(m_layer));
            d << (scene && scene->activeCamera == l->id ? QStringLiteral("its scene is seen through it")
                                                        : QStringLiteral("not the one its scene is seen through (Scene tab › Seen Through)"));
        }
        break;
    }
    case SourceType::Path: {
        kind = QStringLiteral("Path");
        Engine::Lock lk(&m_engine->mutex());
        if (const Layer *l = m_engine->layer(m_layer)) {
            name = Path3D::kindNames().value(l->path3d.kind);
            d << QStringLiteral("%1 point(s)").arg(l->path3d.pointCount());
            if (l->path3d.isPath()) d << QStringLiteral("a path: lights and the camera can travel along it");
        }
        d << QStringLiteral("shown in the 3D view, not in the picture");
        break;
    }
    case SourceType::Light: {
        kind = QStringLiteral("Light");
        Engine::Lock lk(&m_engine->mutex());
        if (const Layer *l = m_engine->layer(m_layer)) name = QStringList{"Directional", "Point", "Spot", "Area"}.value(l->light.type);
        d << QStringLiteral("lights the models of its 3D scene");
        break;
    }
    case SourceType::Layer: {
        d << QStringLiteral("Color space: Inherited (not tagged)");
        kind = QStringLiteral("Layer");
        name = QStringLiteral("(gone)");
        for (const auto &c : s.candidates)
            if (c.first == s.sourceLayer) name = c.second;
        d << (s.sourceTap == LayerTap::Source ? QStringLiteral("its source, before ROI, color and FX")
              : s.sourceTap == LayerTap::PreFx ? QStringLiteral("before its FX") : QStringLiteral("after its FX"));
        break;
    }
    default:
        if (!s.sourcePath.isEmpty()) { // its file is missing
            kind = QStringLiteral("Missing");
            name = QFileInfo(s.sourcePath).fileName();
        }
        break;
    }
    d.removeAll(QString());
    details = d.join(QStringLiteral(" · "));
    const bool loaded = !kind.isEmpty();
    auto *zoneRow = new QHBoxLayout;
    auto *zone = new DropZone(loaded ? QStringLiteral("<span style='font-size:11px; letter-spacing:1px'>%1</span><br>"
                                                      "<b style='font-size:14px'>%2</b><br>"
                                                      "<span style='font-size:11px'>%3</span>")
                                           .arg(kind.toUpper().toHtmlEscaped(), name.toHtmlEscaped(), details.toHtmlEscaped())
                                     : QStringLiteral("<b>Empty layer</b><br><span style='font-size:11px'>Drop a video, image, "
                                                      "sound or ISF generator here (Media Bin, Finder), or a layer from the list</span>"));
    zone->setTextFormat(Qt::RichText);
    zone->setLoaded(loaded, s.type == SourceType::None && loaded); // a missing file: in red
    zone->setToolTip(s.sourcePath.isEmpty() ? QStringLiteral("Drop a file, or a layer from the list (its picture becomes this one's)")
                                            : s.sourcePath + QStringLiteral("\nDrop another media or a layer to replace it"));
    zone->onDrop = [this](const QString &f) { QTimer::singleShot(0, this, [this, f] { emit fileDropped(f); }); };
    zone->onLayer = [this, candidates = s.candidates](int row) {
        // After the drag is over (the zone is rebuilt with the inspector)
        QTimer::singleShot(0, this, [this, candidates, row] { useLayer(row, candidates); });
    };
    auto *bClear = toolButton(QStringLiteral("×"), QStringLiteral("Eject the source from the layer"));
    bClear->setEnabled(loaded || s.error.size());
    zoneRow->addWidget(zone, 1);
    zoneRow->addWidget(bClear, 0, Qt::AlignTop);
    v->addLayout(zoneRow);
    connect(bClear, &QToolButton::clicked, this, [this] {
        editSource(QStringLiteral("Eject Media"), [this] { m_engine->clearLayerSource(m_layer); });
        emit layerChanged();
        rebuild();
    });
    if (!s.error.isEmpty()) v->addWidget(errorLabel(s.error));

    if (s.type == SourceType::Image || s.type == SourceType::Video || s.type == SourceType::Input ||
        s.type == SourceType::Isf || s.type == SourceType::Text || s.type == SourceType::Web || s.type == SourceType::Tox) {
        auto *row = new QHBoxLayout;
        auto *pick = new QComboBox;
        pick->setObjectName(QStringLiteral("sourceColorSpace"));
        m_sourceColorSpace = pick;
        const auto keys = sourceColorSpaceKeys(), labels = sourceColorSpaceLabels();
        for (int i = 0; i < keys.size(); ++i) pick->addItem(labels[i], keys[i]);
        pick->setCurrentIndex(std::max(0, pick->findData(s.sourceColorSpace)));
        pick->setEnabled(!m_locked);
        pick->setToolTip(QStringLiteral("Interpret the source RGB in this space, then convert to sRGB before Color, FX and compositing. "
                                       "This changes pixels; it does not edit the file's profile. SDR only."));
        auto *label = new ResetLabel(QStringLiteral("Color space"), [this] {
            setValue("source/color_space", "auto", "Reset Source Color Space");
            rebuild();
        });
        row->addWidget(label);
        row->addWidget(pick, 1);
        v->addLayout(row);
        auto *status = new QLabel(s.sourceColorStatus);
        m_sourceColorStatus = status;
        status->setObjectName(QStringLiteral("sourceColorStatus"));
        status->setWordWrap(true);
        status->setTextFormat(Qt::PlainText);
        status->setStyleSheet(QStringLiteral("color:#8d939b; font-size:11px;"));
        v->addWidget(status);
        connect(pick, &QComboBox::activated, this, [this, pick](int i) {
            setValue("source/color_space", pick->itemData(i).toString(), "Change Source Color Space");
            refreshDynamic();
            emit layerChanged();
        });
    }

    // Transition when a snapshot gives this layer another source (a sound: its levels cross, nothing to choose; a 3D
    // object has no picture of its own)
    if (s.type != SourceType::Audio && s.type != SourceType::Model && s.type != SourceType::Light && s.type != SourceType::Path && s.type != SourceType::Camera) {
        auto *row = new QHBoxLayout;
        auto *label = new ResetLabel(QStringLiteral("Transition"), [this] {
            setProp(cmd::SetLayerProp::Transition, QString());
            rebuild();
        });
        auto *pick = new QComboBox;
        const QString def = m_engine->defaultTransition();
        pick->addItem(QStringLiteral("Default (%1)").arg(def.isEmpty() ? QStringLiteral("Crossfade")
                                                                      : QFileInfo(def).completeBaseName()),
                      QString());
        for (const IsfEntry &t : m_engine->library().transitions()) {
            pick->addItem(t.name, t.path);
            pick->setItemData(pick->count() - 1, t.description, Qt::ToolTipRole);
        }
        int k = pick->findData(s.transition);
        if (k < 0 && !s.transition.isEmpty()) { // not in the library (any more): kept, shown by its name
            pick->addItem(QFileInfo(s.transition).completeBaseName(), s.transition);
            k = pick->count() - 1;
        }
        pick->setCurrentIndex(std::max(0, k));
        pick->setToolTip(QStringLiteral("When a snapshot gives this layer another source, the outgoing one keeps playing and "
                                        "this ISF transition takes it to the new one, over the snapshot's fade "
                                        "(or the time the snapshot gives the source)"));
        row->addWidget(label);
        row->addWidget(pick, 1);
        v->addLayout(row);
        connect(pick, &QComboBox::activated, this,
                [this, pick](int i) { setProp(cmd::SetLayerProp::Transition, pick->itemData(i).toString()); });
    }


    // Its speed: the media's (below 0 backwards), or the pace of the generator's time; a click on its name puts it back
    if ((s.type == SourceType::Video && s.hasVideo) || (s.type == SourceType::Audio && s.hasAudio)) {
        auto *row = new QHBoxLayout;
        m_speed = new SliderField;
        m_speed->setRange(-200, 200);      // the bar: the speeds actually used
        m_speed->setTypedRange(-800, 800); // faster or more backwards: typed
        m_speed->setDecimals(0);
        m_speed->setSuffix(QStringLiteral(" %"));
        m_speed->setSingleStep(5);
        m_speed->setOrigin(0); // the fill grows either side of a standstill
        m_speed->setTicks(8);
        m_speed->setSnaps({-200, -100, 0, 100, 200});
        m_speed->setValue(s.speed * 100);
        m_speed->setToolTip(QStringLiteral("Playback speed — below 0 the media plays backwards, 100 % is its own rate"));
        auto *label = new ResetLabel(QStringLiteral("Speed"), [this] {
            setValue(QStringLiteral("speed"), 1.0, QStringLiteral("Change Speed"));
            m_speed->setValue(100);
        });
        m_animate->attach({label, m_speed}, {QStringLiteral("speed")});
        row->addWidget(label);
        row->addWidget(m_speed, 1);
        v->addLayout(row);
        connect(m_speed, &SliderField::valueEdited, this, [this](double pct) {
            setValue(QStringLiteral("speed"), pct / 100.0, QStringLiteral("Change Speed"));
            emit layerChanged();
        });
        // It follows a Timecode: its first frame is where the clock reads Start; the clock ahead or behind, the media goes with it
        {
            std::vector<std::pair<quint64, QString>> clocks;
            {
                Engine::Lock lk(&m_engine->mutex());
                for (int i = 0; i < m_engine->layerCount(); ++i)
                    if (const Layer *l = m_engine->layer(i); l && l->tcClock) clocks.emplace_back(l->id, l->name);
            }
            const quint64 media = m_engine->layerId(m_layer);
            const auto followed = m_engine->timecodeFollowed(media);
            auto *frow = new QHBoxLayout;
            auto *flabel = new QLabel(QStringLiteral("Timecode"));
            auto *pick = new QComboBox;
            pick->setObjectName(QStringLiteral("followTimecode"));
            pick->addItem(QStringLiteral("None"), QVariant::fromValue<quint64>(0));
            for (const auto &[id, name] : clocks) pick->addItem(name, QVariant::fromValue(id));
            int at = followed ? pick->findData(QVariant::fromValue(followed->timecode)) : 0;
            if (followed && at < 0) { // a clock that is gone: kept in the list until another is chosen
                pick->addItem(QStringLiteral("(gone)"), QVariant::fromValue(followed->timecode));
                at = pick->count() - 1;
            }
            pick->setCurrentIndex(std::max(0, at));
            pick->setEnabled(!m_locked && !clocks.empty());
            auto *start = new QLineEdit;
            start->setObjectName(QStringLiteral("followStart"));
            start->setFixedWidth(100);
            start->setEnabled(!m_locked && followed.has_value());
            const auto rateOf = [this](quint64 clock) {
                Engine::Lock lk(&m_engine->mutex());
                const int i = m_engine->indexOfId(clock);
                const Layer *l = i >= 0 ? m_engine->layer(i) : nullptr;
                return l && l->timecode ? l->timecode->rate : TcRate::Fps25;
            };
            start->setText(Timecode::fromSeconds(followed ? followed->start : 0.0, followed ? rateOf(followed->timecode) : TcRate::Fps25).toString());
            const QString tip = QStringLiteral("The media plays what the Timecode says: at its first frame when the clock reads Start (HH:MM:SS:FF), "
                                               "holding its first and last frame outside. Under it, an interaction from the clock's Time to this layer's "
                                               "Source › Time, which can be edited there");
            flabel->setToolTip(tip);
            pick->setToolTip(tip);
            start->setToolTip(QStringLiteral("The timecode at which this media is at its first frame"));
            frow->addWidget(flabel);
            frow->addWidget(pick, 1);
            frow->addWidget(start);
            v->addLayout(frow);
            auto apply = [this, media, pick, start, rateOf](const QString &text) {
                const quint64 clock = pick->currentData().value<quint64>();
                const auto tc = Timecode::parse(start->text(), rateOf(clock));
                if (clock && !tc) { // not a timecode: put back
                    const auto now = m_engine->timecodeFollowed(media);
                    start->setText(Timecode::fromSeconds(now ? now->start : 0.0, rateOf(clock)).toString());
                    return;
                }
                const std::vector<Interaction> before = m_engine->interactions();
                const std::vector<Interaction> after = m_engine->withTimecodeFollow(before, media, clock, tc ? tc->toSeconds() : 0.0);
                if (after.size() == before.size() && std::equal(after.begin(), after.end(), before.begin(), [](const Interaction &a, const Interaction &b) {
                        return a.toJson() == b.toJson(); }))
                    return;
                m_undo->push(new SetFollowList(m_engine, before, after, text));
                start->setEnabled(!m_locked && clock);
            };
            connect(pick, qOverload<int>(&QComboBox::activated), this, [apply](int) { apply(QStringLiteral("Follow Timecode")); });
            connect(start, &QLineEdit::editingFinished, this, [apply] { apply(QStringLiteral("Change Timecode Start")); });
        }
    } else if (s.type == SourceType::Isf && s.hasGenerator) {
        auto *row = new QHBoxLayout;
        m_genSpeed = new SliderField;
        m_genSpeed->setRange(0, 10);
        m_genSpeed->setDecimals(2);
        m_genSpeed->setSingleStep(0.05);
        m_genSpeed->setTicks(10);
        m_genSpeed->setSnaps({1});
        m_genSpeed->setValue(s.genSpeed);
        m_genSpeed->setToolTip(QStringLiteral("Speed of the shader's time (1 = normal, 0 = stopped)"));
        auto setSpeed = [this](double v) { setValue(QStringLiteral("speed"), v, QStringLiteral("Change Speed")); };
        auto *label = new ResetLabel(QStringLiteral("Speed"), [this, setSpeed] {
            m_genSpeed->setValue(1);
            setSpeed(1);
        });
        m_animate->attach({label, m_genSpeed}, {QStringLiteral("speed")});
        row->addWidget(label);
        row->addWidget(m_genSpeed, 1);
        v->addLayout(row);
        connect(m_genSpeed, &SliderField::valueEdited, this, setSpeed);
    }
    return g;
}

// The Source tab: what the source is made of and how it plays — the media's transport and sound, the generator's
// parameters and resolution, the text and its style, the tap of a layer used as the source
// An Instance's original: any model of the project (a primitive, an FBX, an OBJ, a glTF)
QWidget *LayerInspector::buildInstanceSource()
{
    auto *box = new pxs::FoldBox(QStringLiteral("Instance"));
    auto *form = new QFormLayout(box);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto *pick = new QComboBox;
    pick->setObjectName(QStringLiteral("instanceOf"));
    quint64 current = 0;
    {
        Engine::Lock lk(&m_engine->mutex());
        const Layer *l = m_engine->layer(m_layer);
        if (!l) return box;
        current = l->instanceOf;
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *o = m_engine->layer(i);
            if (o && o != l && o->type == SourceType::Model && o->model && !o->instanceOf) pick->addItem(o->name, QVariant(qulonglong(o->id)));
        }
    }
    if (pick->findData(QVariant(qulonglong(current))) < 0) pick->addItem(QStringLiteral("(gone)"), QVariant(qulonglong(current)));
    pick->setCurrentIndex(std::max(0, pick->findData(QVariant(qulonglong(current)))));
    pick->setEnabled(!m_locked);
    pick->setToolTip(QStringLiteral("The model it shows: its meshes, material, picture and displacement. Edit it, and every instance "
                                    "of it changes; this one keeps its own place and 3D FX"));
    form->addRow(QStringLiteral("Instance of"), pick);
    connect(pick, &QComboBox::activated, this, [this, pick](int i) {
        const quint64 id = pick->itemData(i).toULongLong();
        editSource(QStringLiteral("Instance Of"), [&] { m_engine->setLayerInstance(m_layer, id); });
        emit layerChanged();
    });
    return box;
}

QWidget *LayerInspector::buildSourceTab(const LayerValues &s)
{
    auto *g = new QWidget;
    auto *v = new QVBoxLayout(g);
    v->setContentsMargins(0, 0, 0, 0);

    if (s.type == SourceType::Model) {
        if (Model3D::isPrimitivePath(s.sourcePath)) {
            auto *shape = new QComboBox;
            shape->setObjectName(QStringLiteral("primitive3dShape"));
            for (const QString &name : Model3D::primitives()) shape->addItem(name, Model3D::primitivePath(name));
            shape->setCurrentIndex(shape->findData(s.sourcePath));
            shape->setEnabled(!m_locked);
            auto *form = new QFormLayout;
            form->addRow(QStringLiteral("Primitive 3D"), shape);
            v->addLayout(form);
            connect(shape, &QComboBox::activated, this, [this, shape, id = s.id](int index) {
                const QString path = shape->itemData(index).toString();
                QTimer::singleShot(0, this, [this, path, id] {
                    if (m_engine->layerId(m_layer) != id) return;
                    editSource(QStringLiteral("Change 3D Primitive"), [this, path] { m_engine->setLayerPrimitive(m_layer, path); });
                    emit layerChanged();
                    rebuild();
                });
            });
        } else {
            auto *file = new QLabel(s.sourcePath);
            file->setTextFormat(Qt::PlainText);
            file->setWordWrap(true);
            v->addWidget(file);
        }
        m_modelTriangles = new QLabel;
        m_modelTriangles->setObjectName(QStringLiteral("modelTriangles"));
        v->addWidget(m_modelTriangles);
        std::vector<std::pair<QString, QString>> objects;
        QStringList hidden;
        {
            Engine::Lock lock(&m_engine->mutex());
            if (const auto *l = m_engine->layer(m_layer); l && l->model) {
                objects = l->model->objects();
                hidden = l->model->hiddenObjects();
            }
        }
        if (!objects.empty()) {
            auto *list = new QListWidget;
            list->setObjectName(QStringLiteral("fbxObjects"));
            list->setMaximumHeight(180);
            for (const auto &[key, label] : objects) {
                auto *item = new QListWidgetItem(label.isEmpty() ? QStringLiteral("Object %1").arg(key) : label, list);
                item->setData(Qt::UserRole, key);
                item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                item->setCheckState(hidden.contains(key) ? Qt::Unchecked : Qt::Checked);
            }
            v->addWidget(new QLabel(QStringLiteral("FBX Objects")));
            v->addWidget(list);
            connect(list, &QListWidget::itemChanged, this, [this, list, id = s.id] {
                QStringList off;
                for (int i = 0; i < list->count(); ++i)
                    if (list->item(i)->checkState() == Qt::Unchecked) off << list->item(i)->data(Qt::UserRole).toString();
                QTimer::singleShot(0, list, [this, id, off] {
                    if (m_layerId != id) return;
                    editSource(QStringLiteral("Show FBX Objects"), [this, off] { m_engine->setModelHiddenObjects(m_layer, off); });
                    emit layerChanged();
                    rebuild();
                });
            });
        }
        v->addWidget(build3d({QStringLiteral("model/shading"), QStringLiteral("model/detail")},
                             Model3D::isPrimitivePath(s.sourcePath) ? QStringList{} : QStringList{QStringLiteral("model/detail")}));
        v->addStretch();
        return g;
    }

    // Another layer's picture as this one's source, already made this frame (nothing decoded, generated or computed
    // again): which layer, and where in it — its source as it is, before its FX, after them
    {
        auto *form = new QFormLayout;
        form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        auto *pick = new QComboBox;
        pick->setObjectName(QStringLiteral("sourceLayer"));
        pick->setProperty("layerChoice", true);
        pick->addItem(s.type == SourceType::Layer ? QStringLiteral("(choose a layer)") : QStringLiteral("None (its own source)"),
                      QVariant::fromValue<qulonglong>(0));
        for (const auto &c : s.candidates) pick->addItem(c.second, QVariant::fromValue<qulonglong>(c.first));
        if (s.type == SourceType::Layer && s.sourceLayer && pick->findData(QVariant::fromValue<qulonglong>(s.sourceLayer)) < 0)
            pick->addItem(QStringLiteral("(layer gone)"), QVariant::fromValue<qulonglong>(s.sourceLayer));
        pick->setCurrentIndex(s.type == SourceType::Layer
                                  ? std::max(0, pick->findData(QVariant::fromValue<qulonglong>(s.sourceLayer))) : 0);
        pick->setEnabled(!m_locked && !s.candidates.empty());
        pick->setToolTip(QStringLiteral("Use another layer's picture as this one's source: the texture it already made "
                                        "this frame, without reading its file or running its shader again.\n"
                                        "Layers that use this one are not offered (the picture would feed back on itself)."));
        form->addRow(QStringLiteral("From layer"), pick);
        const LayerTap currentTap = s.type == SourceType::Layer ? s.sourceTap : LayerTap::PostFx;
        connect(pick, &QComboBox::activated, this, [this, pick, currentTap, candidates = s.candidates](int k) {
            const quint64 id = pick->itemData(k).toULongLong();
            if (!id || !std::any_of(candidates.begin(), candidates.end(), [id](const auto &c) { return c.first == id; })) return;
            QString err;
            bool ok = false;
            editSource(QStringLiteral("Use Layer as Source"),
                       [this, id, currentTap, &err, &ok] { ok = m_engine->setLayerSourceLayer(m_layer, id, currentTap, &err); });
            if (!ok && !err.isEmpty()) QMessageBox::warning(this, QStringLiteral("Source"), err);
            emit layerChanged();
            QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
        });
        if (s.type == SourceType::Layer) {
            auto *tap = new QComboBox;
            tap->setObjectName(QStringLiteral("sourceTap"));
            for (LayerTap t : {LayerTap::Source, LayerTap::PreFx, LayerTap::PostFx}) tap->addItem(layerTapName(t), int(t));
            tap->setCurrentIndex(std::max(0, tap->findData(int(s.sourceTap))));
            tap->setEnabled(!m_locked);
            tap->setToolTip(QStringLiteral("Where the picture is taken in that layer:\n"
                                           "Source — its source as decoded or generated, before its ROI, color and FX\n"
                                           "Pre-FX — after its ROI and color, before its FX\n"
                                           "Post-FX — after its FX (its own mapping and opacity are never part of it)"));
            auto setTap = [this](LayerTap t) {
                editSource(QStringLiteral("Change Source Tap"), [this, t] { m_engine->setLayerTap(m_layer, t); });
                emit layerChanged();
                QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
            };
            form->addRow(new ResetLabel(QStringLiteral("Taken"), [setTap] { setTap(LayerTap::PostFx); }), tap);
            connect(tap, &QComboBox::activated, this, [tap, setTap](int i) { setTap(LayerTap(tap->itemData(i).toInt())); });
        }
        v->addLayout(form);
        if (s.type == SourceType::Layer) return g;
    }

    // A Photoshop file: all its layers, or one of them alone at its place on the canvas (groups are not a choice).
    // Listed from the top, as Photoshop lists them.
    if (s.type == SourceType::Image && isPsdFile(s.sourcePath)) {
        QString why;
        const QVector<PsdLayerInfo> layers = cachedPsdLayers(s.sourcePath, &why);
        auto *row = new QHBoxLayout;
        auto *pick = new QComboBox;
        pick->setObjectName(QStringLiteral("psdLayer"));
        pick->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        pick->addItem(QStringLiteral("All layers"), -1);
        for (int k = int(layers.size()) - 1; k >= 0; --k)
            if (!layers[k].group)
                pick->addItem(layers[k].path + (layers[k].visible ? QString() : QStringLiteral(" (hidden)")), k);
        pick->setCurrentIndex(std::max(0, pick->findData(s.psdLayer)));
        pick->setEnabled(!m_locked && pick->count() > 1); // a flat file: nothing else to choose
        pick->setToolTip(!why.isEmpty() ? why
                         : QStringLiteral("All layers: the picture as Photoshop shows it (the file's merged image)\n"
                                          "A layer: that layer alone, at its place on the canvas, transparent elsewhere"));
        auto apply = [this, id = s.id](int chosen) {
            if (m_layerId != id || m_engine->isLocked(m_layer)) return; // rebuilt for another layer meanwhile
            const QJsonObject before = m_engine->layerJson(m_layer);
            const auto beforeAnimations = m_engine->captureAnimationTargets(id);
            QString err;
            if (!m_engine->setLayerPsdLayer(m_layer, chosen, &err)) {
                if (!err.isEmpty()) QMessageBox::warning(this, QStringLiteral("PSD layer"), err);
            } else if (m_engine->layerJson(m_layer) != before) {
                m_undo->push(new cmd::ReplaceLayer(m_engine, m_layer, before, QStringLiteral("Change PSD Layer"), beforeAnimations));
            }
            emit layerChanged();
            QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
        };
        row->addWidget(new ResetLabel(QStringLiteral("PSD layer"), [apply] { apply(-1); }));
        row->addWidget(pick, 1);
        v->addLayout(row);
        // The inspector may be rebuilt while the list is open
        connect(pick, &QComboBox::activated, this, [apply, guard = QPointer<QComboBox>(pick)](int k) {
            if (guard) apply(guard->itemData(k).toInt());
        });
    }

    // A video source opened again with other settings (a sequence's rate, a stream's transport), as one undo step
    auto reopen = [this, id = s.id](const VideoSource &source, const QString &label) {
        if (m_layerId != id || m_engine->isLocked(m_layer)) return; // rebuilt for another layer meanwhile
        const QJsonObject before = m_engine->layerJson(m_layer);
        const auto beforeAnimations = m_engine->captureAnimationTargets(id);
        QString err;
        if (!m_engine->setLayerVideoSource(m_layer, source, &err)) {
            if (!err.isEmpty()) QMessageBox::warning(this, label, err);
        } else if (m_engine->layerJson(m_layer) != before) {
            m_undo->push(new cmd::ReplaceLayer(m_engine, m_layer, before, label, beforeAnimations));
        }
        emit layerChanged();
        QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
    };

    // An image sequence: the rate its pictures are played at (a sequence has none of its own)
    if (s.type == SourceType::Video && s.videoSource.isSequence()) {
        auto *row = new QHBoxLayout;
        auto *rate = new QComboBox;
        rate->setObjectName(QStringLiteral("sequenceFps"));
        rate->setEditable(true);
        rate->setInsertPolicy(QComboBox::NoInsert);
        for (double f : {23.976, 24.0, 25.0, 29.97, 30.0, 48.0, 50.0, 59.94, 60.0})
            rate->addItem(QString::number(f, 'g', 5), f);
        rate->setValidator(new QDoubleValidator(1, 240, 3, rate));
        const int k = rate->findData(s.videoSource.fps);
        if (k >= 0) rate->setCurrentIndex(k);
        else rate->setEditText(QString::number(s.videoSource.fps, 'g', 5));
        rate->setEnabled(!m_locked);
        rate->setToolTip(QStringLiteral("Frames per second of the image sequence %1 (from %2). A gap in the numbering "
                                        "ends the clip.")
                             .arg(s.videoSource.pattern)
                             .arg(s.videoSource.start));
        auto apply = [reopen, source = s.videoSource](double fps) {
            if (fps < 1 || fps > 240) return;
            VideoSource v = source;
            v.fps = fps;
            reopen(v, QStringLiteral("Change Sequence Frame Rate"));
        };
        row->addWidget(new ResetLabel(QStringLiteral("Frame rate"), [apply] { apply(25); }));
        row->addWidget(rate, 1);
        row->addWidget(new QLabel(QStringLiteral("fps")));
        v->addLayout(row);
        connect(rate, &QComboBox::activated, this, [apply, guard = QPointer<QComboBox>(rate)](int i) {
            if (guard) apply(guard->itemData(i).toDouble());
        });
        connect(rate->lineEdit(), &QLineEdit::editingFinished, this, [apply, guard = QPointer<QComboBox>(rate)] {
            bool ok = false;
            const double f = guard ? guard->currentText().toDouble(&ok) : 0;
            if (ok) apply(f);
        });
    }

    // A live stream: its URL, its state, RTSP's transport
    if (s.type == SourceType::Video && s.videoSource.live) {
        auto *form = new QFormLayout;
        form->setContentsMargins(0, 2, 0, 2);
        auto *url = new QLabel(s.sourcePath);
        url->setObjectName(QStringLiteral("streamUrl"));
        url->setTextInteractionFlags(Qt::TextSelectableByMouse);
        url->setWordWrap(true);
        form->addRow(QStringLiteral("Stream"), url);
        m_streamState = new QLabel(QStringLiteral("…"));
        m_streamState->setObjectName(QStringLiteral("streamState"));
        m_streamState->setWordWrap(true);
        m_streamState->setToolTip(QStringLiteral("Played live: no duration, no seeking, the newest picture shown. When "
                                                 "the stream drops or stalls (%1 s without data) it is connected again, "
                                                 "after a pause that grows to 10 s.")
                                      .arg(VideoDecoder::kLiveTimeoutUs / 1000000));
        form->addRow(QStringLiteral("State"), m_streamState);
        v->addLayout(form);
        if (s.sourcePath.startsWith(QLatin1String("rtsp"), Qt::CaseInsensitive)) {
            auto *tcp = new QCheckBox(QStringLiteral("TCP for RTSP"));
            tcp->setObjectName(QStringLiteral("streamTcp"));
            tcp->setChecked(s.videoSource.rtspTcp);
            tcp->setEnabled(!m_locked);
            tcp->setToolTip(QStringLiteral("RTSP over TCP: through firewalls and without lost packets. Off: UDP, lower "
                                           "latency on a clean network. The stream connects again."));
            connect(tcp, &QCheckBox::toggled, this, [reopen, source = s.videoSource](bool on) {
                VideoSource v = source;
                v.rtspTcp = on;
                reopen(v, QStringLiteral("Change RTSP Transport"));
            });
            v->addWidget(tcp);
        }
    }

    if (s.type == SourceType::Tox) {
        auto *box = new pxs::FoldBox(QStringLiteral("TouchDesigner"));
        auto *form = new QFormLayout(box);
        auto *requirements = new QLabel(touchEngineRequirements());
        requirements->setWordWrap(true);
        requirements->setTextFormat(Qt::PlainText);
        form->addRow(requirements);
        m_toxStatus = new QLabel(s.toxStatus);
        m_toxStatus->setWordWrap(true);
        m_toxStatus->setTextFormat(Qt::PlainText);
        form->addRow(QStringLiteral("Status"), m_toxStatus);
        auto *output = new QComboBox;
        output->setObjectName(QStringLiteral("toxOutput"));
        output->addItem(QStringLiteral("First output TOP"), QString());
        for (const auto &top : s.toxOutputs) output->addItem(top.second, top.first);
        if (!s.tox.output.isEmpty() && output->findData(s.tox.output) < 0)
            output->addItem(s.tox.output + QStringLiteral(" (unavailable)"), s.tox.output);
        output->setCurrentIndex(std::max(0, output->findData(s.tox.output)));
        form->addRow(QStringLiteral("Output TOP"), output);
        m_toxFields.push_back({output, QStringLiteral("tox/output")});
        connect(output, &QComboBox::activated, this, [this, output](int i) {
            setValue(QStringLiteral("tox/output"), output->itemData(i).toString(), QStringLiteral("Change Output TOP"));
        });
        auto *fps = new NumberBox;
        fps->setRange(1, 120); fps->setValue(s.tox.fps); fps->setSuffix(QStringLiteral(" fps"));
        form->addRow(QStringLiteral("Frame rate"), fps);
        m_toxFields.push_back({fps, QStringLiteral("tox/fps")});
        connect(fps, &QDoubleSpinBox::editingFinished, this, [this, fps] {
            setValue(QStringLiteral("tox/fps"), fps->value(), QStringLiteral("Change TouchDesigner Frame Rate"));
        });
        auto *play = new QCheckBox(QStringLiteral("Play"));
        play->setChecked(s.tox.playing);
        m_toxFields.push_back({play, QStringLiteral("tox/play")});
        connect(play, &QCheckBox::toggled, this, [this](bool on) { setValue(QStringLiteral("tox/play"), on, QStringLiteral("TouchDesigner Playback")); });
        auto *reload = new QPushButton(QStringLiteral("Reload component"));
        connect(reload, &QPushButton::clicked, this, [this] {
            Engine::Lock lock(&m_engine->mutex());
            if (Layer *l = m_engine->layer(m_engine->indexOfId(m_layerId)); l && l->toxPlayer) l->toxPlayer->reload();
        });
        auto *transport = new QHBoxLayout;
        transport->addWidget(play); transport->addWidget(reload);
        form->addRow(transport);
        for (const auto &top : s.toxInputs) {
            auto *pick = new QComboBox;
            pick->setObjectName(QStringLiteral("toxInput_") + top.first);
            pick->addItem(QStringLiteral("Disconnected"), QVariant::fromValue<qulonglong>(0));
            for (const auto &candidate : s.candidates) pick->addItem(candidate.second, QVariant::fromValue<qulonglong>(candidate.first));
            const quint64 current = s.tox.inputs.value(top.first);
            if (current && pick->findData(QVariant::fromValue<qulonglong>(current)) < 0)
                pick->addItem(QStringLiteral("Unavailable layer (%1)").arg(current), QVariant::fromValue<qulonglong>(current));
            pick->setCurrentIndex(std::max(0, pick->findData(QVariant::fromValue<qulonglong>(s.tox.inputs.value(top.first)))));
            pick->setToolTip(QStringLiteral("The selected layer's picture after Color and FX, before Spatial mapping. Cyclic connections are refused."));
            form->addRow(QStringLiteral("Input TOP · ") + top.second, pick);
            connect(pick, &QComboBox::activated, this, [this, pick, id = top.first](int k) {
                const quint64 source = pick->itemData(k).toULongLong();
                editSource(QStringLiteral("Connect Input TOP"), [this, id, source] {
                    QString error;
                    if (!m_engine->setLayerToxInput(m_engine->indexOfId(m_layerId), id, source, &error))
                        QMessageBox::warning(this, QStringLiteral("Input TOP"), error);
                });
                QTimer::singleShot(0, this, [this] { rebuild(); });
            });
        }
        for (const ToxControl &c : s.toxControls) {
            if (c.color && c.count >= 3 && c.count <= 4) {
                auto *picker = new ColorPicker(c.count == 4);
                picker->setSettingsKey(QStringLiteral("ui/colorPickerMode/layer/%1/tox/%2").arg(m_layerId).arg(c.id)); // its own view
                auto color = [&] { return QColor::fromRgbF(float(c.value(s.tox, 0).toDouble()), float(c.value(s.tox, 1).toDouble()),
                                  float(c.value(s.tox, 2).toDouble()), c.count == 4 ? float(c.value(s.tox, 3).toDouble()) : 1.f); };
                picker->setColor(color());
                auto *label = new QLabel(c.label);
                form->addRow(label, picker);
                QStringList paths;
                for (int k = 0; k < c.count; ++k) paths << c.path(k);
                m_animate->attach({label, picker}, paths);
                connect(picker, &ColorPicker::colorEdited, this, [this, c](const QColor &color) {
                    QJsonObject values{{c.path(0), color.redF()}, {c.path(1), color.greenF()}, {c.path(2), color.blueF()}};
                    if (c.count == 4) values[c.path(3)] = color.alphaF();
                    setValues(values, QStringLiteral("Change ") + c.label);
                });
                m_toxColors.push_back({picker, c});
                continue;
            }
            for (int k = 0; k < c.count; ++k) {
                const QString path = c.path(k);
                auto *label = new QLabel(c.label + (c.count > 1 ? " " + path.section('/', -1).toUpper() : QString()));
                QWidget *field = nullptr;
                if (c.type == ParamInfo::Type::Float || c.type == ParamInfo::Type::Int) {
                    auto *number = new NumberBox;
                    const auto limits = limitsOf(path, -10000, 10000);
                    number->setRange(limits.first, limits.second);
                    number->setDecimals(c.type == ParamInfo::Type::Int ? 0 : 4);
                    number->setSingleStep(c.type == ParamInfo::Type::Int ? 1 : .01);
                    number->setValue(c.value(s.tox, k).toDouble());
                    connect(number, &QDoubleSpinBox::editingFinished, this, [this, number, path] { setValue(path, number->value(), QStringLiteral("Change TouchDesigner Parameter")); });
                    field = number;
                } else if (c.type == ParamInfo::Type::Bool) {
                    auto *flag = new QCheckBox;
                    flag->setChecked(c.value(s.tox, k).toBool());
                    connect(flag, &QCheckBox::toggled, this, [this, path](bool on) { setValue(path, on, QStringLiteral("Change TouchDesigner Parameter")); });
                    field = flag;
                } else if (c.type == ParamInfo::Type::Trigger) {
                    auto *button = new QPushButton(c.label);
                    connect(button, &QPushButton::clicked, this, [this, path] {
                        Engine::Lock lock(&m_engine->mutex());
                        if (Layer *l = m_engine->layer(m_engine->indexOfId(m_layerId)))
                            for (Parameter *p : l->parameters()) if (p->path() == path) { p->setValue(true); break; }
                    });
                    field = button;
                } else {
                    auto *text = new QLineEdit(c.value(s.tox, k).toString());
                    connect(text, &QLineEdit::editingFinished, this, [this, text, path] { setValue(path, text->text(), QStringLiteral("Change TouchDesigner Parameter")); });
                    field = text;
                }
                form->addRow(label, field);
                m_animate->attach({label, field}, {path});
                if (c.type != ParamInfo::Type::Trigger) m_toxFields.push_back({field, path});
            }
        }
        v->addWidget(box);
    }

    // Web Page generator: its address, size, frame rate, zoom and background; each one a parameter (undoable, held by
    // snapshots and presets, reached by OSC)
    if (s.type == SourceType::Web) {
        auto *box = new pxs::FoldBox(QStringLiteral("Web Page"));
        auto *wf = new QFormLayout(box);
        wf->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        const WebSource def;
        auto *url = new QLineEdit(s.web.url);
        url->setObjectName(QStringLiteral("webUrl"));
        url->setPlaceholderText(QStringLiteral("https://… or a local .html file"));
        url->setToolTip(QStringLiteral("The page shown: an address, or the path of a local HTML file. Return loads it."));
        url->setEnabled(!m_locked);
        connect(url, &QLineEdit::editingFinished, this, [this, url] {
            setValue(QStringLiteral("web/url"), url->text().trimmed(), QStringLiteral("Change Web Page URL"));
            emit layerChanged();
        });
        auto *reload = new QPushButton(QStringLiteral("Reload"));
        reload->setToolTip(QStringLiteral("Load the page again (also: the web/reload parameter, by OSC or an interaction)"));
        reload->setEnabled(!m_locked);
        connect(reload, &QPushButton::clicked, this, [this] { m_engine->reloadLayerWeb(m_layer); });
        auto *urlRow = new QHBoxLayout;
        urlRow->addWidget(url, 1);
        urlRow->addWidget(reload);
        wf->addRow(QStringLiteral("URL"), urlRow);
        auto intBox = [this](int value, const QString &suffix) {
            auto *x = new IntBox;
            x->setRange(1, WebSource::kMaxSize);
            x->setValue(value);
            x->setSuffix(suffix);
            x->setEnabled(!m_locked);
            return x;
        };
        auto *w = intBox(s.web.width, QStringLiteral(" px"));
        auto *h = intBox(s.web.height, QStringLiteral(" px"));
        w->setToolTip(QStringLiteral("The size of its picture, in pixels of the page (CSS pixels)"));
        h->setToolTip(w->toolTip());
        auto *sizeRow = new QHBoxLayout;
        sizeRow->addWidget(w);
        sizeRow->addWidget(new QLabel(QStringLiteral("×")));
        sizeRow->addWidget(h);
        sizeRow->addStretch(1);
        wf->addRow(new ResetLabel(QStringLiteral("Size"), [this] {
                       const QSize c = m_engine->compositionSize(); // the composition's, by default
                       setValues({{QStringLiteral("web/width"), c.width()}, {QStringLiteral("web/height"), c.height()}},
                                 QStringLiteral("Reset Web Page Size"));
                       rebuild();
                   }),
                   sizeRow);
        connect(w, &QSpinBox::editingFinished, this, [this, w] {
            setValue(QStringLiteral("web/width"), w->value(), QStringLiteral("Change Web Page Width"));
            emit layerChanged();
        });
        connect(h, &QSpinBox::editingFinished, this, [this, h] {
            setValue(QStringLiteral("web/height"), h->value(), QStringLiteral("Change Web Page Height"));
            emit layerChanged();
        });
        auto number = [this](double value, double lo, double hi, double step, const QString &suffix) {
            auto *x = new NumberBox;
            x->setRange(lo, hi);
            x->setSingleStep(step);
            x->setDecimals(0);
            x->setSuffix(suffix);
            x->setValue(value);
            x->setEnabled(!m_locked);
            return x;
        };
        auto *fps = number(s.web.fps, WebSource::kMinFps, WebSource::kMaxFps, 1, QStringLiteral(" fps"));
        fps->setToolTip(QStringLiteral("The pictures taken of the page per second"));
        wf->addRow(new ResetLabel(QStringLiteral("Frame rate"),
                                  [this, def] {
                                      setValue(QStringLiteral("web/fps"), def.fps, QStringLiteral("Reset Web Page Frame Rate"));
                                      rebuild();
                                  }),
                   fps);
        connect(fps, &QDoubleSpinBox::editingFinished, this, [this, fps] {
            setValue(QStringLiteral("web/fps"), fps->value(), QStringLiteral("Change Web Page Frame Rate"));
        });
        auto *zoom = number(s.web.zoom * 100, WebSource::kMinZoom * 100, WebSource::kMaxZoom * 100, 5, QStringLiteral(" %"));
        zoom->setToolTip(QStringLiteral("The page's zoom: its content larger or smaller, its picture the same size"));
        wf->addRow(new ResetLabel(QStringLiteral("Zoom"),
                                  [this, def] {
                                      setValue(QStringLiteral("web/zoom"), def.zoom, QStringLiteral("Reset Web Page Zoom"));
                                      rebuild();
                                  }),
                   zoom);
        connect(zoom, &QDoubleSpinBox::editingFinished, this, [this, zoom] {
            setValue(QStringLiteral("web/zoom"), zoom->value() / 100.0, QStringLiteral("Change Web Page Zoom"));
        });
        auto *transparent = new FlagBox(QStringLiteral("Transparent background"));
        transparent->setChecked(s.web.transparent);
        transparent->setEnabled(!m_locked);
        transparent->setToolTip(QStringLiteral("Where the page paints no background of its own, the layers below show through"));
        wf->addRow(QString(), transparent);
        connect(transparent, &QCheckBox::toggled, this, [this](bool on) {
            setValue(QStringLiteral("web/transparent"), on, QStringLiteral("Change Web Page Background"));
        });
        auto *status = new QLabel(s.webStatus);
        status->setObjectName(QStringLiteral("webStatus"));
        status->setWordWrap(true);
        status->setTextFormat(Qt::PlainText);
        wf->addRow(QString(), status);
        auto *poll = new QTimer(status); // its loading goes on by itself
        poll->setInterval(500);
        connect(poll, &QTimer::timeout, status, [this, status] { status->setText(m_engine->layerWebStatus(m_layer)); });
        poll->start();
        auto *note = new QLabel(QStringLiteral("Its sound is muted, and it does not take clicks or keys."));
        note->setWordWrap(true);
        wf->addRow(QString(), note);
        v->addWidget(box);
    }

    // Text generator: the text typed here, and how it is set
    if (s.type == SourceType::Text) {
        // Edits apply at once; the undo step is pushed when the editing pauses
        struct Pending { QJsonObject before; Engine::AnimationTargetState animations; QString label; bool has = false; };
        auto pend = std::make_shared<Pending>();
        auto *commit = new QTimer(g);
        commit->setSingleShot(true);
        commit->setInterval(700);
        connect(commit, &QTimer::timeout, this, [this, pend] {
            if (!pend->has) return;
            pend->has = false;
            m_undo->push(new cmd::ReplaceLayer(m_engine, m_layer, pend->before, pend->label, pend->animations));
        });
        auto live = [this, pend, commit](const QString &label, const std::function<void()> &op) {
            if (m_engine->isLocked(m_layer)) return;
            if (!pend->has) {
                pend->has = true;
                pend->before = m_engine->layerJson(m_layer);
                pend->animations = m_engine->captureAnimationTargets(m_engine->layerId(m_layer));
            }
            pend->label = label;
            op();
            commit->start();
        };
        auto style = [this, live](const QString &label, std::function<void(Layer &)> fn) {
            live(label, [this, fn] { m_engine->editLayerText(m_layer, fn); });
        };
        using ColorSet = std::function<void(Layer &, const QColor &)>;
        auto paint = [](QPushButton *b, const QColor &x) {
            b->setProperty("color", x);
            b->setStyleSheet(QStringLiteral("background-color: %1; border: 1px solid #666; border-radius: 2px;").arg(x.name()));
        };
        // A color of the text set from its button (picked, or put back by the name of its row)
        auto applyColor = [style, paint](QPushButton *b, const QColor &x, const QString &label, ColorSet set) {
            paint(b, x);
            style(label, [set, x](Layer &l) { set(l, x); });
        };
        auto colorButton = [this, paint, applyColor](const QColor &c, const QString &label, ColorSet set) {
            auto *b = new QPushButton;
            b->setFixedWidth(48);
            b->setEnabled(!m_locked);
            paint(b, c);
            connect(b, &QPushButton::clicked, this, [this, b, label, set, applyColor] {
                const QPointer<QPushButton> guard(b); // the inspector may be rebuilt while the picker is open
                const QColor picked = ColorPicker::getColor(b->property("color").value<QColor>(), this, label,
                    QStringLiteral("ui/colorPickerMode/layer/%1/text/%2").arg(m_layerId).arg(label));
                if (guard && picked.isValid()) applyColor(b, picked, label, set);
            });
            return b;
        };
        const TextSource def; // what the names of the rows put back
        auto spin = [this](double v, double lo, double hi, double step, int dec, const QString &suffix) {
            auto *x = new NumberBox;
            x->setRange(lo, hi);
            x->setSingleStep(step);
            x->setDecimals(dec);
            x->setSuffix(suffix);
            x->setValue(v);
            x->setEnabled(!m_locked);
            return x;
        };

        auto trackRow = [this](QFormLayout *form, QWidget *field, const QStringList &paths) {
            m_animate->attach(field, paths);
            m_animate->attach(form->labelForField(field), paths);
        };
        auto trackLayoutRow = [this](QFormLayout *form, QLayout *row, const QStringList &paths) {
            m_animate->attach(form->labelForField(row), paths);
        };
        if (s.clock) { // a Countdown, Stopwatch or Clock: its settings and its transport (clock/*) instead of a text typed
            const ClockSettings cs = *s.clock;
            const ClockKind kind = cs.kind;
            auto *box = new pxs::FoldBox(clockKindName(kind));
            auto *cf = new QFormLayout(box);
            cf->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
            // Each setting is a value of the layer: undone, held by snapshots and presets, sent by OSC
            auto set = [this](const QString &path, const QJsonValue &v, const QString &label) {
                if (m_engine->isLocked(m_layer)) return;
                cmd::setValue(m_undo, m_engine, m_layerId, path, v, label);
                refreshClock();
                // Its fields follow its settings (a target, a format, what it does at zero): made again when they change
                QMetaObject::invokeMethod(this, [this] {
                    if (m_layoutKey != layoutKey()) rebuild();
                }, Qt::QueuedConnection);
            };
            auto choose = [this, set](QComboBox *box, const QString &path, const QString &label) {
                connect(box, qOverload<int>(&QComboBox::activated), this,
                        [set, box, path, label](int) { set(path, box->currentData().toString(), label); });
            };
            auto combo = [this](const QList<QPair<QString, QString>> &items, const QString &current) {
                auto *b = new QComboBox;
                for (const auto &[label, key] : items) b->addItem(label, key);
                b->setCurrentIndex(std::max(0, b->findData(current)));
                b->setEnabled(!m_locked);
                return b;
            };
            auto line = [this](const QString &text, const QString &tip) {
                auto *e = new QLineEdit(text);
                e->setToolTip(tip);
                e->setEnabled(!m_locked);
                return e;
            };
            auto durationText = [](double secs) {
                const bool whole = std::abs(secs - std::round(secs)) < 1e-6;
                return ClockGenerator::formatDuration(secs, whole ? QStringLiteral("hh:mm:ss") : QStringLiteral("hh:mm:ss.t"));
            };
            // A duration typed (h:m:s, m:s or seconds): set, or shown again as it is
            auto durationField = [this, set, durationText](QLineEdit *e, const QString &path, double now, const QString &label,
                                                           bool negative) {
                connect(e, &QLineEdit::editingFinished, this, [e, path, now, label, negative, set, durationText] {
                    const std::optional<double> v = parseClockDuration(e->text());
                    if (v && (negative || *v >= 0)) set(path, *v, label);
                    else e->setText(durationText(now));
                    e->clearFocus();
                });
            };
            const bool timeOfDay = kind == ClockKind::Countdown && cs.target == ClockSettings::Target::TimeOfDay;
            if (kind == ClockKind::Countdown) {
                auto *target = combo({{QStringLiteral("A duration"), QStringLiteral("duration")},
                                      {QStringLiteral("A time of day"), QStringLiteral("time_of_day")}},
                                     timeOfDay ? QStringLiteral("time_of_day") : QStringLiteral("duration"));
                target->setToolTip(QStringLiteral("Counts down from a duration, or to a time of day (the next one to come: "
                                                  "after midnight when it is already past today)"));
                cf->addRow(QStringLiteral("Count down"), target);
                trackRow(cf, target, {QStringLiteral("clock/target")});
                choose(target, QStringLiteral("clock/target"), QStringLiteral("Countdown Target"));
                if (timeOfDay) {
                    auto *time = line(cs.targetTime.toString(QStringLiteral("HH:mm:ss")),
                                      QStringLiteral("The time of day it counts down to: 20:30, 20:30:00, 8:30 PM"));
                    cf->addRow(QStringLiteral("To"), time);
                    trackRow(cf, time, {QStringLiteral("clock/target_time")});
                    connect(time, &QLineEdit::editingFinished, this, [time, set, cs] {
                        const QTime t = ClockGenerator::parseTime(time->text());
                        if (t.isValid()) set(QStringLiteral("clock/target_time"), t.toString(QStringLiteral("HH:mm:ss")),
                                             QStringLiteral("Countdown Target Time"));
                        else time->setText(cs.targetTime.toString(QStringLiteral("HH:mm:ss")));
                        time->clearFocus();
                    });
                } else {
                    auto *duration = line(durationText(cs.duration),
                                          QStringLiteral("Where it starts: hours:minutes:seconds (1:30:00), minutes:seconds "
                                                         "(5:00) or seconds (90)"));
                    cf->addRow(QStringLiteral("Duration"), duration);
                    trackRow(cf, duration, {QStringLiteral("clock/duration")});
                    durationField(duration, QStringLiteral("clock/duration"), cs.duration, QStringLiteral("Countdown Duration"), false);
                }
            }
            if (kind == ClockKind::Stopwatch) {
                auto *offset = line(durationText(cs.offset), QStringLiteral("Where it starts counting up from (0: zero)"));
                cf->addRow(QStringLiteral("Start at"), offset);
                trackRow(cf, offset, {QStringLiteral("clock/offset")});
                durationField(offset, QStringLiteral("clock/offset"), cs.offset, QStringLiteral("Chronometer Start"), true);
            }

            // Its format: a preset, or one of its own (tokens; a Qt date-time format for the clock)
            QList<QPair<QString, QString>> formats;
            if (kind == ClockKind::Clock) {
                formats = {{QStringLiteral("24 h"), QStringLiteral("24h")}, {QStringLiteral("12 h (AM / PM)"), QStringLiteral("12h")}};
            } else {
                for (const QString &f : ClockGenerator::durationFormats())
                    if (f != QLatin1String("custom"))
                        formats.append({f.toUpper().replace(QStringLiteral(".T"), QStringLiteral(".t")), f});
            }
            formats.append({QStringLiteral("Custom"), QStringLiteral("custom")});
            auto *format = combo(formats, cs.format);
            format->setToolTip(kind == ClockKind::Clock ? QStringLiteral("How the time is written")
                                                        : QStringLiteral("How the time is written: hours, minutes, seconds, "
                                                                         "tenths (.t), frames (:ff)"));
            cf->addRow(QStringLiteral("Format"), format);
            trackRow(cf, format, {QStringLiteral("clock/format")});
            choose(format, QStringLiteral("clock/format"), QStringLiteral("%1 Format").arg(clockKindName(kind)));
            if (cs.format == QLatin1String("custom")) {
                auto *custom = line(cs.customFormat,
                                    kind == ClockKind::Clock
                                        ? QStringLiteral("A Qt date-time format: HH:mm:ss, h:mm AP, dddd d MMMM yyyy…")
                                        : QStringLiteral("Tokens: h hh (hours), m mm (minutes), s ss (seconds), t tt ttt "
                                                         "(tenths, hundredths, thousandths), ff (frames); 'text' quoted. The "
                                                         "largest unit holds all of the time above it (mm:ss shows 90:00)"));
                custom->setPlaceholderText(kind == ClockKind::Clock ? QStringLiteral("HH:mm:ss") : QStringLiteral("'T-'mm:ss"));
                cf->addRow(QStringLiteral("Custom"), custom);
                trackRow(cf, custom, {QStringLiteral("clock/custom_format")});
                connect(custom, &QLineEdit::editingFinished, this, [custom, set, kind] {
                    set(QStringLiteral("clock/custom_format"), custom->text(), QStringLiteral("%1 Custom Format").arg(clockKindName(kind)));
                    custom->clearFocus();
                });
            }
            const bool frames = kind != ClockKind::Clock &&
                                (cs.format.contains(QLatin1String("ff")) ||
                                 (cs.format == QLatin1String("custom") && cs.customFormat.contains(QLatin1Char('f'), Qt::CaseInsensitive)));
            if (frames) {
                auto *fps = new IntBox;
                fps->setRange(1, 1000);
                fps->setValue(cs.fps);
                fps->setSuffix(QStringLiteral(" fps"));
                fps->setEnabled(!m_locked);
                fps->setToolTip(QStringLiteral("The frames counted in a second (the ff token)"));
                cf->addRow(QStringLiteral("Frames"), fps);
                trackRow(cf, fps, {QStringLiteral("clock/fps")});
                connect(fps, &QSpinBox::editingFinished, this, [fps, set, kind] {
                    set(QStringLiteral("clock/fps"), fps->value(), QStringLiteral("%1 Frame Rate").arg(clockKindName(kind)));
                });
            }

            if (kind == ClockKind::Countdown) { // at zero: holds, a text, or overtime in its own color
                static const char *const kZero[] = {"stop", "text", "overtime"};
                auto *zero = combo({{QStringLiteral("Stop at zero"), QStringLiteral("stop")},
                                    {QStringLiteral("Show a text"), QStringLiteral("text")},
                                    {QStringLiteral("Overtime (counts on, below zero)"), QStringLiteral("overtime")}},
                                   QString::fromLatin1(kZero[int(cs.atZero)]));
                zero->setToolTip(QStringLiteral("What it shows once at zero (its value clock/zero turns on: an interaction "
                                                "can follow it)"));
                cf->addRow(QStringLiteral("At zero"), zero);
                trackRow(cf, zero, {QStringLiteral("clock/at_zero")});
                choose(zero, QStringLiteral("clock/at_zero"), QStringLiteral("Countdown At Zero"));
                if (cs.atZero == ClockSettings::AtZero::Text) {
                    auto *text = line(cs.zeroText, QStringLiteral("Shown once it is at zero"));
                    cf->addRow(QStringLiteral("Text"), text);
                    trackRow(cf, text, {QStringLiteral("clock/zero_text")});
                    connect(text, &QLineEdit::editingFinished, this, [text, set] {
                        set(QStringLiteral("clock/zero_text"), text->text(), QStringLiteral("Countdown Text at Zero"));
                        text->clearFocus();
                    });
                } else if (cs.atZero == ClockSettings::AtZero::Overtime) {
                    auto *color = new QPushButton;
                    color->setFixedWidth(48);
                    color->setEnabled(!m_locked);
                    color->setToolTip(QStringLiteral("The color of the text in overtime"));
                    color->setStyleSheet(QStringLiteral("background-color: %1; border: 1px solid #666; border-radius: 2px;")
                                             .arg(cs.overtimeColor.name()));
                    auto *row = new QHBoxLayout;
                    row->addWidget(color);
                    row->addStretch();
                    cf->addRow(QStringLiteral("Overtime"), row);
                    const QStringList colorPaths{"clock/overtime_color/r", "clock/overtime_color/g", "clock/overtime_color/b", "clock/overtime_color/a"};
                    m_animate->attach(color, colorPaths);
                    trackLayoutRow(cf, row, colorPaths);
                    connect(color, &QPushButton::clicked, this, [this, color, cs] {
                        const QPointer<QPushButton> guard(color);
                        const QColor c = ColorPicker::getColor(cs.overtimeColor, this, QStringLiteral("Overtime Color"),
                            QStringLiteral("ui/colorPickerMode/layer/%1/clock/overtime").arg(m_layerId));
                        if (!guard || !c.isValid() || m_engine->isLocked(m_layer)) return;
                        cmd::setValues(m_undo, m_engine, m_layerId,
                                       QJsonObject{{"clock/overtime_color/r", c.redF()}, {"clock/overtime_color/g", c.greenF()},
                                                   {"clock/overtime_color/b", c.blueF()}, {"clock/overtime_color/a", c.alphaF()}},
                                       QStringLiteral("Countdown Overtime Color"));
                    });
                }
            }
            if (kind == ClockKind::Clock) {
                auto *row = new QHBoxLayout;
                auto *secs = new QCheckBox(QStringLiteral("Seconds"));
                auto *date = new QCheckBox(QStringLiteral("Date"));
                secs->setChecked(cs.seconds);
                date->setChecked(cs.date);
                date->setToolTip(QStringLiteral("The date under the time, as the system writes it"));
                for (QCheckBox *b : {secs, date}) {
                    b->setEnabled(!m_locked && cs.format != QLatin1String("custom"));
                    row->addWidget(b);
                }
                row->addStretch();
                cf->addRow(QStringLiteral("Show"), row);
                m_animate->attach(secs, {QStringLiteral("clock/seconds")});
                m_animate->attach(date, {QStringLiteral("clock/date")});
                trackLayoutRow(cf, row, {QStringLiteral("clock/seconds"), QStringLiteral("clock/date")});
                connect(secs, &QCheckBox::toggled, this,
                        [set](bool on) { set(QStringLiteral("clock/seconds"), on, QStringLiteral("Clock Seconds")); });
                connect(date, &QCheckBox::toggled, this,
                        [set](bool on) { set(QStringLiteral("clock/date"), on, QStringLiteral("Clock Date")); });
            }
            if (kind == ClockKind::Clock || timeOfDay) {
                auto *zone = line(cs.zone, QStringLiteral("Empty: the system's time zone. Or UTC, an offset (+02:00, -5), "
                                                          "a zone name (Europe/Paris, America/New_York)"));
                zone->setPlaceholderText(QStringLiteral("System"));
                cf->addRow(QStringLiteral("Time zone"), zone);
                trackRow(cf, zone, {QStringLiteral("clock/zone")});
                connect(zone, &QLineEdit::editingFinished, this, [zone, set] {
                    set(QStringLiteral("clock/zone"), zone->text().trimmed(), QStringLiteral("Time Zone"));
                    zone->clearFocus();
                });
            }

            m_clockUi = std::make_shared<ClockUi>();
            auto *shown = new QLabel;
            shown->setTextInteractionFlags(Qt::TextSelectableByMouse);
            shown->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            m_clockUi->shown = shown;
            if (kind != ClockKind::Clock) { // Start, Pause, Reset: its values clock/play, clock/reset (OSC, cues…)
                auto button = [](const QIcon &icon, const QString &tip, bool checkable) {
                    auto *b = new QToolButton;
                    b->setIcon(icon);
                    b->setIconSize(QSize(18, 18));
                    b->setToolTip(tip);
                    b->setCheckable(checkable);
                    b->setAutoRaise(true);
                    b->setProperty("allowLocked", true); // the transport stays available on a locked layer, as a media's
                    b->setStyleSheet(QStringLiteral("QToolButton { padding:3px 7px; border-radius:3px; }"
                                                    "QToolButton:checked { background:%1; }"
                                                    "QToolButton:hover { background:#3a3a3f; }")
                                         .arg(theme::css()));
                    return b;
                };
                auto *row = new QHBoxLayout;
                row->setSpacing(2);
                auto *pause = button(transportIcon(TransportIcon::Pause), QStringLiteral("Pause"), true);
                auto *play = button(transportIcon(TransportIcon::PlayForward),
                                    QStringLiteral("Start (at its end: from the start again)"), true);
                auto *reset = button(transportIcon(TransportIcon::ToStart),
                                     QStringLiteral("Reset: back to its start, paused"), false);
                auto *group = new QButtonGroup(box);
                group->setExclusive(true);
                group->addButton(pause, 0);
                group->addButton(play, 1);
                row->addWidget(pause);
                row->addWidget(play);
                row->addWidget(reset);
                row->addSpacing(8);
                row->addWidget(shown, 1);
                cf->addRow(QStringLiteral("Transport"), row);
                m_animate->attach({play, pause}, {QStringLiteral("clock/play")});
                m_animate->attach(reset, {QStringLiteral("clock/elapsed")});
                m_animate->attach(shown, {QStringLiteral("clock/elapsed")});
                trackLayoutRow(cf, row, {QStringLiteral("clock/play"), QStringLiteral("clock/elapsed")});
                m_clockUi->play = play;
                m_clockUi->pause = pause;
                connect(group, &QButtonGroup::idClicked, this, [this, kind](int id) {
                    cmd::setValue(m_undo, m_engine, m_layerId, QStringLiteral("clock/play"), id == 1,
                                  QStringLiteral("%1 %2").arg(id == 1 ? QStringLiteral("Start") : QStringLiteral("Pause"),
                                                              clockKindName(kind)));
                    refreshClock();
                });
                connect(reset, &QToolButton::clicked, this, [this] {
                    m_engine->setParameter(m_layerId, QStringLiteral("clock/reset"), true); // an action, not undone
                    refreshClock();
                });
            } else {
                cf->addRow(QStringLiteral("Now"), shown);
            }
            auto *status = new QLabel;
            status->setWordWrap(true);
            status->setStyleSheet("color:#9ad;");
            cf->addRow(QString(), status);
            m_clockUi->status = status;
            refreshClock();
            v->addWidget(box);
        } else if (s.timecode) { // a Timecode generator: its clock instead of a text typed
            const TimecodeSettings ts = *s.timecode;
            auto *box = new pxs::FoldBox(QStringLiteral("Timecode"), true);
            auto *tf = new QFormLayout(box);
            tf->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
            auto apply = [this](const QString &label, const std::function<void(TimecodeSettings &)> &fn) {
                auto settings = m_engine->layerTimecode(m_layer);
                if (!settings) return;
                const QJsonObject before = settings->toJson();
                fn(*settings);
                QJsonObject changes;
                const QJsonObject after = settings->toJson();
                for (const char *key : {"source", "internal", "rate", "offset", "input", "output"})
                    if (before.value(key) != after.value(key))
                        changes.insert(QStringLiteral("tc/") + key, after.value(key).isUndefined() ? QJsonValue(QString()) : after.value(key));
                setValues(changes, label);
            };
            auto *source = new QComboBox;
            for (int k = 0; k < 5; ++k) source->addItem(TimecodeSettings::sourceName(TimecodeSettings::Source(k)));
            source->setCurrentIndex(int(ts.source));
            source->setToolTip(QStringLiteral("Internal: its own clock · LTC: from an audio input · MTC: from a MIDI input · "
                                              "ATC: carried by the video (an NDI source, a DeckLink SDI input)"));
            tf->addRow(QStringLiteral("Source"), source);
            trackRow(tf, source, {QStringLiteral("tc/source")});
            auto *clockRow = new QHBoxLayout;
            auto *clock = new QComboBox;
            clock->addItems({QStringLiteral("Time of day"), QStringLiteral("Free run")});
            clock->setCurrentIndex(int(ts.internal));
            clock->setToolTip(QStringLiteral("Time of day: the computer's clock · Free run: a transport of its own (played, "
                                             "paused, sought, in / out points), held by snapshots and presets"));
            clockRow->addWidget(clock, 1);
            auto *clockLabel = new QLabel(QStringLiteral("Clock"));
            tf->addRow(clockLabel, clockRow);
            m_animate->attach({clockLabel, clock}, {QStringLiteral("tc/internal")});
            const bool internal = ts.source == TimecodeSettings::Source::Internal;
            clockLabel->setVisible(internal);
            clock->setVisible(internal);
            auto *rate = new QComboBox;
            for (int k = 0; k < 4; ++k) rate->addItem(Timecode::rateName(TcRate(k)));
            rate->setCurrentIndex(int(ts.rate));
            rate->setToolTip(QStringLiteral("Its rate (a timecode received keeps its own)"));
            tf->addRow(QStringLiteral("Rate"), rate);
            trackRow(tf, rate, {QStringLiteral("tc/rate")});
            auto *offset = new QLineEdit;
            {
                const Timecode o = Timecode::fromFrames(std::llabs(ts.offset), ts.rate);
                offset->setText((ts.offset < 0 ? QStringLiteral("-") : QString()) + o.toString());
            }
            offset->setToolTip(QStringLiteral("Added to what is shown and sent: HH:MM:SS:FF, a minus before it to take away"));
            tf->addRow(QStringLiteral("Offset"), offset);
            trackRow(tf, offset, {QStringLiteral("tc/offset")});

            // Where an external timecode comes from: the devices of its kind, the one chosen kept when it is not here
            using Src = TimecodeSettings::Source;
            auto fillDevices = [](QComboBox *box, const QList<QPair<QString, QString>> &items, const QString &current,
                                  const QString &first) {
                box->addItem(first, QString());
                for (const auto &[label, value] : items) box->addItem(label, value);
                int at = box->findData(current);
                if (at < 0 && !current.isEmpty()) {
                    box->addItem(QStringLiteral("%1 (not found)").arg(current), current);
                    at = box->count() - 1;
                }
                box->setCurrentIndex(std::max(0, at));
            };
            auto names = [](const QStringList &l) {
                QList<QPair<QString, QString>> out;
                for (const QString &n : l) out.append({n, n});
                return out;
            };
            QComboBox *input = nullptr;
            if (ts.source != Src::Internal) {
                input = new QComboBox;
                input->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
                input->setMinimumContentsLength(10);
                QList<QPair<QString, QString>> items;
                QString first = QStringLiteral("First one");
                if (ts.source == Src::Ltc) {
                    items = names(AudioOutput::captureDeviceNames());
                    first = QStringLiteral("Default input");
                } else if (ts.source == Src::Mtc) {
                    items = names(pxs::midi::inputNames());
                } else if (ts.source == Src::AtcNdi) {
                    for (const LiveInputInfo &li : listLiveInputs())
                        if (li.kind == QLatin1String("NDI")) items.append({li.name, li.uri.section(':', 2, -1)});
                    first = QStringLiteral("(choose a source)");
                } else {
                    for (const decklink::Port &p : decklink::inputPorts()) items.append({p.name, p.id});
                }
                fillDevices(input, items, ts.input, first);
                auto *row = new QHBoxLayout;
                row->addWidget(input, 1);
                auto *rescan = new QPushButton(QStringLiteral("↻"));
                rescan->setFixedWidth(28);
                rescan->setToolTip(QStringLiteral("Look for the devices again (an NDI source takes a moment to be found)"));
                row->addWidget(rescan);
                tf->addRow(QStringLiteral("Input"), row);
                m_animate->attach(input, {QStringLiteral("tc/input")});
                trackLayoutRow(tf, row, {QStringLiteral("tc/input")});
                input->setEnabled(!m_locked);
                connect(rescan, &QPushButton::clicked, this, [this] {
                    QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
                });
                connect(input, qOverload<int>(&QComboBox::activated), this, [apply, input](int) {
                    const QString v = input->currentData().toString();
                    apply(QStringLiteral("Timecode Input"), [v](TimecodeSettings &t) { t.input = v; });
                });
            }
            // Sent: to one of the composition's timecode outputs, whose patch (Composition tab) says where and so how
            auto *output = new QComboBox;
            output->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            output->setMinimumContentsLength(10);
            output->setToolTip(QStringLiteral("The timecode output this layer drives (one layer per output). Where it goes, "
                                              "and so in which protocol, is patched in the Composition tab: a MIDI output "
                                              "(MTC), an audio channel (LTC), a viewport (ATC in its NDI and DeckLink outputs)"));
            output->addItem(QStringLiteral("None"), QVariant::fromValue<quint64>(0));
            for (const TimecodeOutput &o : m_engine->timecodeOutputs()) {
                const int user = m_engine->timecodeOutputUser(o.id);
                const bool other = user >= 0 && user != m_layer;
                output->addItem(other ? QStringLiteral("%1 (from %2)").arg(o.name, layerNameOf(m_engine, user)) : o.name,
                                QVariant::fromValue<quint64>(o.id));
                if (other) // taken by another layer: not chosen here
                    if (auto *model = qobject_cast<QStandardItemModel *>(output->model()))
                        model->item(output->count() - 1)->setEnabled(false);
            }
            output->addItem(QStringLiteral("New Output…"), QVariant::fromValue<quint64>(~quint64(0)));
            output->setCurrentIndex(std::max(0, output->findData(QVariant::fromValue<quint64>(ts.output))));
            output->setEnabled(!m_locked);
            tf->addRow(QStringLiteral("Output"), output);
            trackRow(tf, output, {QStringLiteral("tc/output")});
            connect(output, qOverload<int>(&QComboBox::activated), this, [this, apply, output](int) {
                quint64 id = output->currentData().value<quint64>();
                if (id == ~quint64(0)) id = m_engine->addTimecodeOutput(layerNameOf(m_engine, m_layer));
                apply(QStringLiteral("Timecode Output"), [id](TimecodeSettings &t) { t.output = id; });
                QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
            });

            // The free run's transport: its values (tc/*), held by snapshots and presets, undone as any value. Times are
            // shown as the timecode they give (offset included)
            if (internal && ts.internal == TimecodeSettings::Internal::FreeRun) {
                auto tcButton = [](const QIcon &icon, const QString &tip, bool checkable) {
                    auto *b = new QToolButton;
                    b->setIcon(icon);
                    b->setIconSize(QSize(18, 18));
                    b->setToolTip(tip);
                    b->setCheckable(checkable);
                    b->setAutoRaise(true);
                    b->setProperty("allowLocked", true); // the transport stays available on a locked layer, as a media's
                    b->setStyleSheet(QStringLiteral("QToolButton { padding:3px 7px; border-radius:3px; }"
                                                    "QToolButton:checked { background:%1; }"
                                                    "QToolButton:hover { background:#3a3a3f; }")
                                         .arg(theme::css()));
                    return b;
                };
                auto *playRow = new QHBoxLayout;
                playRow->setSpacing(2);
                auto *pause = tcButton(transportIcon(TransportIcon::Pause), QStringLiteral("Pause"), true);
                auto *play = tcButton(transportIcon(TransportIcon::PlayForward), QStringLiteral("Play"), true);
                auto *rewind = tcButton(transportIcon(TransportIcon::ToStart), QStringLiteral("Back to the in point"), false);
                auto *group = new QButtonGroup(box);
                group->setExclusive(true);
                group->addButton(pause, 0);
                group->addButton(play, 1);
                playRow->addWidget(pause);
                playRow->addWidget(play);
                playRow->addWidget(rewind);
                playRow->addSpacing(8);
                auto *position = new QLineEdit;
                position->setToolTip(QStringLiteral("Where it is: type a timecode to go there"));
                position->setProperty("allowLocked", true);
                playRow->addWidget(position, 1);
                tf->addRow(QStringLiteral("Transport"), playRow);
                m_animate->attach({pause, play}, {QStringLiteral("tc/play")});
                m_animate->attach({rewind, position}, {QStringLiteral("tc/position")});
                trackLayoutRow(tf, playRow, {QStringLiteral("tc/play"), QStringLiteral("tc/position")});

                auto *modeRow = new QHBoxLayout;
                modeRow->setSpacing(2);
                auto *modes = new QButtonGroup(box);
                modes->setExclusive(true);
                const struct { TcPlayMode mode; int icon; const char *tip; } kModes[] = {
                    {TcPlayMode::Loop, int(PlayMode::Loop), "Loop: from the in point again at the out point"},
                    {TcPlayMode::OneShot, int(PlayMode::OneShot), "One-shot: holds at the out point"},
                    {TcPlayMode::PingPong, int(PlayMode::PingPong), "Ping-pong: forwards, then backwards, and so on"},
                    {TcPlayMode::Stop, int(PlayMode::Stop), "Stop: plays once, then nothing is shown or sent"},
                };
                for (const auto &m : kModes) {
                    auto *b = tcButton(playModeIcon(m.icon), QString::fromUtf8(m.tip), true);
                    b->setProperty("allowLocked", false);
                    b->setEnabled(!m_locked);
                    modes->addButton(b, int(m.mode));
                    m_animate->attach(b, {QStringLiteral("tc/play_mode")});
                    modeRow->addWidget(b);
                }
                modeRow->addSpacing(8);
                auto *in = new QLineEdit, *out = new QLineEdit;
                in->setToolTip(QStringLiteral("In point: where it starts (and loops back to)"));
                out->setToolTip(QStringLiteral("Out point: where it ends, loops or turns back (empty: the end of the day)"));
                out->setPlaceholderText(QStringLiteral("End"));
                in->setEnabled(!m_locked);
                out->setEnabled(!m_locked);
                modeRow->addWidget(new QLabel(QStringLiteral("In")));
                modeRow->addWidget(in, 1);
                modeRow->addWidget(new QLabel(QStringLiteral("Out")));
                modeRow->addWidget(out, 1);
                tf->addRow(QStringLiteral("Mode"), modeRow);
                m_animate->attach(in, {QStringLiteral("tc/in")});
                m_animate->attach(out, {QStringLiteral("tc/out")});
                trackLayoutRow(tf, modeRow, {QStringLiteral("tc/play_mode"), QStringLiteral("tc/in"), QStringLiteral("tc/out")});

                // Seconds of transport ↔ the timecode shown (the offset is added)
                auto shown = [this](double secs) {
                    const std::optional<TimecodeSettings> cur = m_engine->layerTimecode(m_layer);
                    if (!cur) return QString();
                    const int64_t f = int64_t(std::floor(secs * Timecode::realFps(cur->rate) + 1e-6)) + cur->offset;
                    return Timecode::fromFrames(f, cur->rate).toString();
                };
                auto typed = [this](const QString &text) -> std::optional<double> {
                    const std::optional<TimecodeSettings> cur = m_engine->layerTimecode(m_layer);
                    if (!cur) return std::nullopt;
                    const std::optional<Timecode> t = Timecode::parse(text.trimmed(), cur->rate);
                    if (!t) return std::nullopt;
                    const int64_t day = Timecode::framesPerDay(cur->rate);
                    const int64_t f = ((t->toFrames() - cur->offset) % day + day) % day;
                    return double(f) / Timecode::realFps(cur->rate);
                };
                m_tcTransport = std::make_shared<TcTransport>();
                m_tcTransport->play = play;
                m_tcTransport->pause = pause;
                m_tcTransport->position = position;
                m_tcTransport->in = in;
                m_tcTransport->out = out;
                m_tcTransport->modes = modes;
                m_tcTransport->shown = shown;
                connect(group, &QButtonGroup::idClicked, this, [this](int id) {
                    cmd::setValue(m_undo, m_engine, m_layerId, QStringLiteral("tc/play"), id == 1,
                                  id == 1 ? QStringLiteral("Play Timecode") : QStringLiteral("Pause Timecode"));
                    refreshDynamic();
                });
                connect(rewind, &QToolButton::clicked, this, [this] {
                    if (std::shared_ptr<TimecodeClock> c = m_engine->layerTimecodeClock(m_layer))
                        cmd::setValue(m_undo, m_engine, m_layerId, QStringLiteral("tc/position"), c->inPoint(),
                                      QStringLiteral("Rewind Timecode"));
                    refreshDynamic();
                });
                connect(position, &QLineEdit::editingFinished, this, [this, position, typed] {
                    if (const std::optional<double> v = typed(position->text()))
                        cmd::setValue(m_undo, m_engine, m_layerId, QStringLiteral("tc/position"), *v,
                                      QStringLiteral("Seek Timecode"));
                    position->clearFocus();
                    refreshDynamic();
                });
                connect(modes, &QButtonGroup::idClicked, this, [this](int id) {
                    cmd::setValue(m_undo, m_engine, m_layerId, QStringLiteral("tc/play_mode"), tcPlayModeKey(TcPlayMode(id)),
                                  QStringLiteral("Change Timecode Play Mode"));
                });
                connect(in, &QLineEdit::editingFinished, this, [this, in, typed] {
                    if (const std::optional<double> v = typed(in->text()))
                        cmd::setValue(m_undo, m_engine, m_layerId, QStringLiteral("tc/in"), *v, QStringLiteral("Set Timecode In"));
                    in->clearFocus();
                    refreshDynamic();
                });
                connect(out, &QLineEdit::editingFinished, this, [this, out, typed] {
                    const QString text = out->text().trimmed();
                    const std::optional<double> v = text.isEmpty() ? std::optional<double>(-1.0) : typed(text);
                    if (v) cmd::setValue(m_undo, m_engine, m_layerId, QStringLiteral("tc/out"), *v, QStringLiteral("Set Timecode Out"));
                    out->clearFocus();
                    refreshDynamic();
                });
                refreshTimecodeTransport();
            }

            auto *status = new QLabel;
            status->setWordWrap(true);
            status->setStyleSheet("color:#9ad;");
            status->setText(m_engine->layerTimecodeStatus(m_layer));
            tf->addRow(QString(), status);
            m_timecodeStatus = status;
            for (QWidget *w : {static_cast<QWidget *>(source), static_cast<QWidget *>(clock), static_cast<QWidget *>(rate),
                               static_cast<QWidget *>(offset)})
                w->setEnabled(!m_locked);
            v->addWidget(box);
            connect(source, qOverload<int>(&QComboBox::activated), this, [this, apply](int k) {
                apply(QStringLiteral("Timecode Source"), [k](TimecodeSettings &t) { t.source = TimecodeSettings::Source(k); });
                QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection); // its fields change
            });
            connect(clock, qOverload<int>(&QComboBox::activated), this, [this, apply](int k) {
                apply(QStringLiteral("Timecode Clock"), [k](TimecodeSettings &t) { t.internal = TimecodeSettings::Internal(k); });
                QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection); // its transport, or none
            });
            connect(rate, qOverload<int>(&QComboBox::activated), this, [apply](int k) {
                apply(QStringLiteral("Timecode Rate"), [k](TimecodeSettings &t) { t.rate = TcRate(k); });
            });
            connect(offset, &QLineEdit::editingFinished, this, [this, apply, offset] {
                QString text = offset->text().trimmed();
                const bool minus = text.startsWith('-');
                if (minus) text.remove(0, 1);
                const std::optional<TimecodeSettings> cur = m_engine->layerTimecode(m_layer);
                if (!cur) return;
                const std::optional<Timecode> t = Timecode::parse(text, cur->rate);
                if (!t) { // shown again as it is
                    const Timecode o = Timecode::fromFrames(std::llabs(cur->offset), cur->rate);
                    offset->setText((cur->offset < 0 ? QStringLiteral("-") : QString()) + o.toString());
                    return;
                }
                const int64_t frames = minus ? -t->toFrames() : t->toFrames();
                apply(QStringLiteral("Timecode Offset"), [frames](TimecodeSettings &s) { s.offset = frames; });
            });
        } else {
            auto *editor = new QPlainTextEdit;
            editor->setPlainText(s.text.content);
            editor->setMinimumHeight(90);
            editor->setPlaceholderText(QStringLiteral("Type the text here"));
            editor->setToolTip(QStringLiteral("The text of this layer. A snapshot that holds another text types it (typewriter) over its fade."));
            editor->setReadOnly(m_locked);
            v->addWidget(editor);
            connect(editor, &QPlainTextEdit::textChanged, this, [this, editor, live] {
                live(QStringLiteral("Edit Text"), [this, editor] { m_engine->setLayerTextContent(m_layer, editor->toPlainText()); });
            });
        }

        if (!s.clock && !s.timecode) { // written as by a pen: over a time, or driven like any value
            auto *box = new pxs::FoldBox(QStringLiteral("Writing"));
            box->setObjectName(QStringLiteral("textWriting"));
            auto *form = new QFormLayout(box);
            form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
            auto *progress = new SliderField;
            progress->setObjectName(QStringLiteral("textWriteProgress"));
            progress->setRange(0, 100);
            progress->setDecimals(0);
            progress->setSuffix(QStringLiteral(" %"));
            progress->setValue(s.text.writeProgress * 100);
            form->addRow(QStringLiteral("Written"), progress);
            trackRow(form, progress, {QStringLiteral("text/write/progress")});
            connect(progress, &SliderField::valueEdited, this, [this](double v) {
                m_engine->setParameter(m_layerId, QStringLiteral("text/write/pause"), true);
                m_engine->setParameter(m_layerId, QStringLiteral("text/write/progress"), v / 100);
            });
            auto *time = new NumberBox;
            time->setObjectName(QStringLiteral("textWriteDuration"));
            time->setRange(0.05, 3600);
            time->setDecimals(2);
            time->setSingleStep(0.5);
            time->setSuffix(QStringLiteral(" s"));
            time->setValue(s.text.writeDuration);
            form->addRow(new ResetLabel(QStringLiteral("Time"), [time, def] { time->setValue(def.writeDuration); }), time);
            trackRow(form, time, {QStringLiteral("text/write/duration")});
            connect(time, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [style](double v) {
                style(QStringLiteral("Writing Time"), [v](Layer &l) { l.text.writeDuration = float(v); });
            });
            auto *row = new QHBoxLayout;
            auto *write = new QPushButton(QStringLiteral("▶ Write"));
            write->setObjectName(QStringLiteral("textWriteStart"));
            write->setToolTip(QStringLiteral("Write it from the start, over its time"));
            auto *pause = new QPushButton(QStringLiteral("❚❚"));
            pause->setObjectName(QStringLiteral("textWritePause"));
            pause->setToolTip(QStringLiteral("Hold the pen where it is, or go on"));
            auto *reset = new QPushButton(QStringLiteral("Clear"));
            reset->setObjectName(QStringLiteral("textWriteReset"));
            reset->setToolTip(QStringLiteral("Nothing written, ready to start"));
            auto *whole = new QPushButton(QStringLiteral("All"));
            whole->setToolTip(QStringLiteral("All of it written: as any text"));
            for (QPushButton *b : {write, pause, reset, whole}) row->addWidget(b);
            form->addRow(QString(), row);
            // An action, not undone, as a clock's transport
            connect(write, &QPushButton::clicked, this, [this] { m_engine->setParameter(m_layerId, QStringLiteral("text/write/start"), true); });
            connect(pause, &QPushButton::clicked, this, [this] {
                bool playing = false;
                {
                    Engine::Lock lk(&m_engine->mutex());
                    if (const Layer *l = m_engine->layer(m_layer)) playing = l->text.writePlaying;
                }
                m_engine->setParameter(m_layerId, playing ? QStringLiteral("text/write/pause") : QStringLiteral("text/write/resume"), true);
            });
            connect(reset, &QPushButton::clicked, this, [this] { m_engine->setParameter(m_layerId, QStringLiteral("text/write/reset"), true); });
            connect(whole, &QPushButton::clicked, this, [this] {
                m_engine->setParameter(m_layerId, QStringLiteral("text/write/pause"), true);
                m_engine->setParameter(m_layerId, QStringLiteral("text/write/progress"), 1.0);
            });
            auto *follow = new QTimer(box); // the pen going by
            follow->setInterval(50);
            connect(follow, &QTimer::timeout, progress, [this, progress] {
                if (progress->underMouse() && QApplication::mouseButtons()) return;
                double now = 1;
                {
                    Engine::Lock lk(&m_engine->mutex());
                    if (const Layer *l = m_engine->layer(m_layer)) now = l->text.writeProgress;
                }
                if (std::abs(progress->value() - now * 100) > 0.4) {
                    const QSignalBlocker blocker(progress);
                    progress->setValue(now * 100);
                }
            });
            follow->start();
            v->addWidget(box);
        }

        auto *fmt = new QFormLayout;
        fmt->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

        auto *fontBox = new QFontComboBox;
        fontBox->setCurrentFont(QFont(s.text.font));
        fontBox->setEnabled(!m_locked);
        fmt->addRow(new ResetLabel(QStringLiteral("Font"), [fontBox, def] { fontBox->setCurrentFont(QFont(def.font)); }), fontBox);
        trackRow(fmt, fontBox, {QStringLiteral("text/font")});
        connect(fontBox, &QFontComboBox::currentFontChanged, this, [style](const QFont &f) {
            const QString family = f.family();
            style(QStringLiteral("Text Font"), [family](Layer &l) { l.text.font = family; });
        });

        auto *size = new IntBox;
        {
            const auto [lo, hi] = limitsOf(QStringLiteral("text/size"), 1, 1000);
            size->setRange(int(lo), int(hi));
        }
        size->setSuffix(QStringLiteral(" px"));
        size->setValue(s.text.size);
        size->setEnabled(!m_locked);
        auto *colorRow = new QHBoxLayout;
        colorRow->addWidget(size);
        const ColorSet setTextColor = [](Layer &l, const QColor &c) { l.text.color = c; };
        QPushButton *textColor = colorButton(s.text.color, QStringLiteral("Text Color"), setTextColor);
        colorRow->addWidget(textColor);
        colorRow->addStretch();
        fmt->addRow(new ResetLabel(QStringLiteral("Size / color"), [size, textColor, def, applyColor, setTextColor] {
                        size->setValue(def.size);
                        applyColor(textColor, def.color, QStringLiteral("Text Color"), setTextColor);
                    }),
                    colorRow);
        connect(size, QOverload<int>::of(&QSpinBox::valueChanged), this, [style](int px) {
            style(QStringLiteral("Text Size"), [px](Layer &l) { l.text.size = px; });
        });

        // Bold, italic, underline, strikethrough
        auto *styleRow = new QHBoxLayout;
        QList<ToggleButton *> styleButtons;
        struct Toggle { const char *label, *tip; bool on; bool TextSource::*field; };
        const Toggle toggles[] = {{"B", "Bold", s.text.bold, &TextSource::bold},
                                  {"I", "Italic", s.text.italic, &TextSource::italic},
                                  {"U", "Underline", s.text.underline, &TextSource::underline},
                                  {"S", "Strikethrough", s.text.strike, &TextSource::strike}};
        for (const Toggle &t : toggles) {
            auto *b = new ToggleButton(QString::fromLatin1(t.label));
            b->setToolTip(QString::fromLatin1(t.tip));
            b->setChecked(t.on);
            b->setEnabled(!m_locked);
            QFont f = b->font();
            f.setBold(t.label[0] == 'B');
            f.setItalic(t.label[0] == 'I');
            f.setUnderline(t.label[0] == 'U');
            f.setStrikeOut(t.label[0] == 'S');
            b->setFont(f);
            styleRow->addWidget(b);
            styleButtons << b;
            m_animate->attach(b, {QStringLiteral("text/") + (t.field == &TextSource::strike ? QStringLiteral("strike") : QString::fromLatin1(t.tip).toLower())});
            auto field = t.field;
            connect(b, &QToolButton::toggled, this, [style, field, tip = QString::fromLatin1(t.tip)](bool on) {
                style(tip, [field, on](Layer &l) { l.text.*field = on; });
            });
        }
        styleRow->addStretch();
        fmt->addRow(new ResetLabel(QStringLiteral("Style"), [styleButtons] { // plain
                        for (ToggleButton *b : styleButtons) b->setChecked(false);
                    }),
                    styleRow);

        // Alignment: left, center, right, justified; top, middle, bottom
        auto *hAlign = new QComboBox;
        hAlign->addItem(QStringLiteral("Left"), int(Qt::AlignLeft));
        hAlign->addItem(QStringLiteral("Center"), int(Qt::AlignHCenter));
        hAlign->addItem(QStringLiteral("Right"), int(Qt::AlignRight));
        hAlign->addItem(QStringLiteral("Justified"), int(Qt::AlignJustify));
        auto *vAlign = new QComboBox;
        vAlign->addItem(QStringLiteral("Top"), int(Qt::AlignTop));
        vAlign->addItem(QStringLiteral("Middle"), int(Qt::AlignVCenter));
        vAlign->addItem(QStringLiteral("Bottom"), int(Qt::AlignBottom));
        const int h0 = hAlign->findData(int(s.text.align & Qt::AlignHorizontal_Mask));
        const int v0 = vAlign->findData(int(s.text.align & Qt::AlignVertical_Mask));
        hAlign->setCurrentIndex(h0 >= 0 ? h0 : 0);
        vAlign->setCurrentIndex(v0 >= 0 ? v0 : 0);
        hAlign->setEnabled(!m_locked);
        vAlign->setEnabled(!m_locked);
        auto *alignRow = new QHBoxLayout;
        alignRow->addWidget(hAlign);
        alignRow->addWidget(vAlign);
        auto setAlign = [style, hAlign, vAlign] {
            const int a = hAlign->currentData().toInt() | vAlign->currentData().toInt();
            style(QStringLiteral("Text Alignment"), [a](Layer &l) { l.text.align = Qt::Alignment(a); });
        };
        fmt->addRow(new ResetLabel(QStringLiteral("Align"), [hAlign, vAlign, def, setAlign] {
                        hAlign->setCurrentIndex(std::max(0, hAlign->findData(int(def.align & Qt::AlignHorizontal_Mask))));
                        vAlign->setCurrentIndex(std::max(0, vAlign->findData(int(def.align & Qt::AlignVertical_Mask))));
                        setAlign();
                    }),
                    alignRow);
        m_animate->attach(hAlign, {QStringLiteral("text/align")});
        m_animate->attach(vAlign, {QStringLiteral("text/v_align")});
        trackLayoutRow(fmt, alignRow, {QStringLiteral("text/align"), QStringLiteral("text/v_align")});
        connect(hAlign, QOverload<int>::of(&QComboBox::activated), this, setAlign);
        connect(vAlign, QOverload<int>::of(&QComboBox::activated), this, setAlign);

        const auto lh = limitsOf(QStringLiteral("text/line_height"), 0.1, 10);
        auto *lineSp = spin(s.text.lineHeight, lh.first, lh.second, 0.05, 2, QStringLiteral(" ×"));
        lineSp->setToolTip(QStringLiteral("Space between the lines (1 = the font's own)"));
        fmt->addRow(new ResetLabel(QStringLiteral("Line spacing"), [lineSp, def] { lineSp->setValue(def.lineHeight); }), lineSp);
        connect(lineSp, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [style](double x) {
            style(QStringLiteral("Line Spacing"), [x](Layer &l) { l.text.lineHeight = float(x); });
        });
        const auto ls = limitsOf(QStringLiteral("text/letter_spacing"), -200, 500);
        auto *letterSp = spin(s.text.letterSpacing, ls.first, ls.second, 0.5, 1, QStringLiteral(" px"));
        letterSp->setToolTip(QStringLiteral("Space added between the letters"));
        fmt->addRow(new ResetLabel(QStringLiteral("Letter spacing"), [letterSp, def] { letterSp->setValue(def.letterSpacing); }),
                    letterSp);
        connect(letterSp, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [style](double x) {
            style(QStringLiteral("Letter Spacing"), [x](Layer &l) { l.text.letterSpacing = float(x); });
        });

        // Outline
        const auto ol = limitsOf(QStringLiteral("text/outline/width"), 0, 200);
        auto *outline = spin(s.text.outline, ol.first, ol.second, 0.5, 1, QStringLiteral(" px"));
        auto *outlineRow = new QHBoxLayout;
        outlineRow->addWidget(outline);
        const ColorSet setOutlineColor = [](Layer &l, const QColor &c) { l.text.outlineColor = c; };
        QPushButton *outlineColor = colorButton(s.text.outlineColor, QStringLiteral("Outline Color"), setOutlineColor);
        outlineRow->addWidget(outlineColor);
        outlineRow->addStretch();
        fmt->addRow(new ResetLabel(QStringLiteral("Outline"), [outline, outlineColor, def, applyColor, setOutlineColor] {
                        outline->setValue(def.outline);
                        applyColor(outlineColor, def.outlineColor, QStringLiteral("Outline Color"), setOutlineColor);
                    }),
                    outlineRow);
        connect(outline, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [style](double x) {
            style(QStringLiteral("Text Outline"), [x](Layer &l) { l.text.outline = float(x); });
        });

        for (auto [field, path] : std::initializer_list<std::pair<QWidget *, const char *>>{
                 {size, "text/size"}, {lineSp, "text/line_height"},
                 {letterSp, "text/letter_spacing"}, {outline, "text/outline/width"}})
            m_animate->attach(field, {QString::fromLatin1(path)});
        m_animate->attach(textColor, {"text/color/r", "text/color/g", "text/color/b", "text/color/a"});
        m_animate->attach(outlineColor, {"text/outline/color/r", "text/outline/color/g", "text/outline/color/b", "text/outline/color/a"});
        m_textColors.push_back({textColor, QStringLiteral("text/color")});
        m_textColors.push_back({outlineColor, QStringLiteral("text/outline/color")});
        m_animate->attach(fmt->labelForField(colorRow), {"text/size", "text/color/r", "text/color/g", "text/color/b", "text/color/a"});
        m_animate->attach(fmt->labelForField(lineSp), {QStringLiteral("text/line_height")});
        m_animate->attach(fmt->labelForField(letterSp), {QStringLiteral("text/letter_spacing")});
        m_animate->attach(fmt->labelForField(outlineRow), {"text/outline/width", "text/outline/color/r", "text/outline/color/g", "text/outline/color/b", "text/outline/color/a"});

        // Shadow
        auto *shadow = new FlagBox(QStringLiteral("Enable"));
        shadow->setChecked(s.text.shadow);
        shadow->setEnabled(!m_locked);
        auto *shadowRow = new QHBoxLayout;
        shadowRow->addWidget(shadow);
        const ColorSet setShadowColor = [](Layer &l, const QColor &c) { l.text.shadowColor = c; };
        QPushButton *shadowColor = colorButton(s.text.shadowColor, QStringLiteral("Shadow Color"), setShadowColor);
        shadowRow->addWidget(shadowColor);
        const auto sxl = limitsOf(QStringLiteral("text/shadow/x"), -2000, 2000);
        const auto syl = limitsOf(QStringLiteral("text/shadow/y"), -2000, 2000);
        auto *sx = spin(s.text.shadowX, sxl.first, sxl.second, 1, 0, QStringLiteral(" x"));
        auto *sy = spin(s.text.shadowY, syl.first, syl.second, 1, 0, QStringLiteral(" y"));
        shadowRow->addWidget(sx);
        shadowRow->addWidget(sy);
        fmt->addRow(new ResetLabel(QStringLiteral("Shadow"), [shadow, shadowColor, sx, sy, def, applyColor, setShadowColor] {
                        shadow->setChecked(def.shadow);
                        applyColor(shadowColor, def.shadowColor, QStringLiteral("Shadow Color"), setShadowColor);
                        sx->setValue(def.shadowX);
                        sy->setValue(def.shadowY);
                    }),
                    shadowRow);
        m_animate->attach(shadow, {QStringLiteral("text/shadow/enable")});
        m_animate->attach(sx, {QStringLiteral("text/shadow/x")});
        m_animate->attach(sy, {QStringLiteral("text/shadow/y")});
        m_animate->attach(shadowColor, {"text/shadow/color/r", "text/shadow/color/g", "text/shadow/color/b", "text/shadow/color/a"});
        m_textColors.push_back({shadowColor, QStringLiteral("text/shadow/color")});
        m_animate->attach(fmt->labelForField(shadowRow), {"text/shadow/x", "text/shadow/y", "text/shadow/color/r", "text/shadow/color/g", "text/shadow/color/b", "text/shadow/color/a"});
        connect(shadow, &QCheckBox::toggled, this, [style](bool on) {
            style(QStringLiteral("Text Shadow"), [on](Layer &l) { l.text.shadow = on; });
        });
        connect(sx, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [style](double x) {
            style(QStringLiteral("Text Shadow"), [x](Layer &l) { l.text.shadowX = float(x); });
        });
        connect(sy, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [style](double x) {
            style(QStringLiteral("Text Shadow"), [x](Layer &l) { l.text.shadowY = float(x); });
        });

        v->addLayout(fmt);
        v->addStretch();
        return g;
    }

    const bool media = (s.type == SourceType::Video && s.hasVideo) || (s.type == SourceType::Audio && s.hasAudio);
    if (media) {
        if (s.type == SourceType::Video) { // how the decoded frames reach the GPU: known once they come
            auto *facts = new QFormLayout;
            facts->setContentsMargins(0, 2, 0, 2);
            facts->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
            auto *k = new QLabel(QStringLiteral("Picture"));
            k->setStyleSheet("color:#8a8a8e;");
            m_pictureFact = new QLabel(QStringLiteral("…"));
            m_pictureFact->setTextInteractionFlags(Qt::TextSelectableByMouse);
            m_pictureFact->setToolTip(QStringLiteral("How the decoded frames reach the GPU. A pixel layout (yuv420p, nv12, "
                                                     "p010…) or HAP textures are converted by the GPU; \"converted on "
                                                     "the CPU\" or \"decoded on the CPU\" costs processor time."));
            facts->addRow(k, m_pictureFact);
            v->addLayout(facts);
        }
        auto *grid = new QGridLayout;
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(4);
        grid->setColumnStretch(1, 1);
        auto rowLabel = [&](int row, const QString &text, std::function<void()> reset = {}) {
            QLabel *l = reset ? static_cast<QLabel *>(new ResetLabel(text, std::move(reset))) : new QLabel(text);
            l->setStyleSheet("color:#8a8a8e;");
            l->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            grid->addWidget(l, row, 0);
            return l;
        };
        auto iconButton = [&](const QIcon &icon, const QString &tip, bool checkable) {
            auto *b = new QToolButton;
            b->setIcon(icon);
            b->setIconSize(QSize(18, 18));
            b->setToolTip(tip);
            b->setCheckable(checkable);
            b->setAutoRaise(true);
            b->setStyleSheet(QStringLiteral("QToolButton { padding:3px 7px; border-radius:3px; }"
                                            "QToolButton:checked { background:%1; }"
                                            "QToolButton:hover { background:#3a3a3f; }")
                                 .arg(theme::css()));
            return b;
        };

        // Play: direction and pause, then go to start and step one frame. Its label: the play state and "rewind" in presets (right-click), as any value
        QLabel *playLabel = rowLabel(0, QStringLiteral("Play"));
        m_animate->attach(playLabel, {QStringLiteral("play"), QStringLiteral("rewind")});
        auto *playRow = new QHBoxLayout;
        playRow->setSpacing(2);
        m_playButtons = new QButtonGroup(g);
        const struct { TransportIcon icon; const char *tip; } kPlay[] = {
            {TransportIcon::PlayBack, "Play backwards"},
            {TransportIcon::Pause, "Pause"},
            {TransportIcon::PlayForward, "Play"},
        };
        for (int i = 0; i < 3; ++i) {
            auto *b = iconButton(transportIcon(kPlay[i].icon), QString::fromUtf8(kPlay[i].tip), true);
            b->setProperty("allowLocked", true); // the transport stays available on a locked layer
            m_playButtons->addButton(b, i);
            playRow->addWidget(b);
        }
        m_playButtons->setExclusive(true);
        playRow->addSpacing(10);
        const double frame = 1.0 / std::max(1.0, s.fps > 0 ? s.fps : 25.0);
        const struct { TransportIcon icon; const char *tip; double step; } kStep[] = {
            {TransportIcon::ToStart, "Back to the in point", 0},
            {TransportIcon::StepBack, "One frame back", -1},
            {TransportIcon::StepForward, "One frame on", +1},
        };
        for (const auto &k : kStep) {
            auto *b = iconButton(transportIcon(k.icon), QString::fromUtf8(k.tip), false);
            b->setProperty("allowLocked", true);
            playRow->addWidget(b);
            const double step = k.step;
            if (step == 0) m_animate->attach(b, {QStringLiteral("rewind")}); // an action a preset can hold (Alt-click)
            connect(b, &QToolButton::clicked, this, [this, step, frame] {
                double to = 0;
                {
                    Engine::Lock lk(&m_engine->mutex());
                    Layer *l = m_engine->layer(m_layer);
                    if (!l) return;
                    to = step == 0 ? l->inPoint : l->position() + step * frame;
                }
                m_engine->seekLayer(m_layer, to);
                refreshDynamic();
            });
        }
        playRow->addStretch();
        grid->addLayout(playRow, 0, 1);

        // Mode: what happens at the end, then the in / out points at the playhead
        auto *modes = new QButtonGroup(g);
        QLabel *modeLabel = rowLabel(1, QStringLiteral("Mode"), [this, modes] { // the one new media get (Settings)
            const int def = int(m_engine->defaultPlayMode());
            if (QAbstractButton *b = modes->button(def)) b->setChecked(true);
            setValue(QStringLiteral("play_mode"), playModeKey(PlayMode(def)), QStringLiteral("Change Play Mode"));
            emit layerChanged();
        });
        m_animate->attach(modeLabel, {QStringLiteral("play_mode")});
        auto *modeRow = new QHBoxLayout;
        modeRow->setSpacing(2);
        modes->setExclusive(true);
        const struct { PlayMode mode; const char *tip; } kModes[] = {
            {PlayMode::Loop, "Loop: starts again from the beginning"},
            {PlayMode::OneShot, "One-shot: plays once and freezes on the last frame"},
            {PlayMode::PingPong, "Ping-pong: forwards, then backwards, and so on"},
            {PlayMode::Stop, "Stop: plays once, then goes black (and silent)"},
        };
        for (const auto &m : kModes) {
            auto *b = iconButton(playModeIcon(int(m.mode)), QString::fromUtf8(m.tip), true);
            b->setChecked(s.mode == m.mode);
            modes->addButton(b, int(m.mode));
            modeRow->addWidget(b);
        }
        modeRow->addSpacing(10);
        auto *markIn = iconButton(transportIcon(TransportIcon::MarkIn),
                                  QStringLiteral("In point at the playhead (I)"), false);
        auto *markOut = iconButton(transportIcon(TransportIcon::MarkOut),
                                   QStringLiteral("Out point at the playhead (O)"), false);
        modeRow->addWidget(markIn);
        modeRow->addWidget(markOut);
        modeRow->addStretch();
        grid->addLayout(modeRow, 1, 1);
        connect(modes, &QButtonGroup::idClicked, this, [this](int id) {
            setValue(QStringLiteral("play_mode"), playModeKey(PlayMode(id)), QStringLiteral("Change Play Mode"));
            emit layerChanged();
        });
        connect(markIn, &QToolButton::clicked, this, [this] { emit setInOutRequested(true); });
        connect(markOut, &QToolButton::clicked, this, [this] { emit setInOutRequested(false); });
        v->addLayout(grid);
        v->addWidget(separator());

        // Position and played range: one bar each, dragged or typed
        auto *bars = new QGridLayout;
        bars->setHorizontalSpacing(8);
        bars->setVerticalSpacing(4);
        bars->setColumnStretch(1, 1);
        auto barLabel = [&](int row, const QString &text, std::function<void()> reset) {
            auto *l = new ResetLabel(text, std::move(reset));
            l->setStyleSheet("color:#8a8a8e;");
            l->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            bars->addWidget(l, row, 0);
            return l;
        };
        m_position = new SliderField;
        m_position->setRange(0, std::max(0.01, s.duration));
        m_position->setDecimals(2);
        m_position->setSuffix(QStringLiteral(" s"));
        m_position->setSingleStep(frame);
        m_position->setTicks(10);
        m_position->setSnaps({0});
        m_position->setProperty("allowLocked", true); // seeking is not an edit
        m_position->setToolTip(QStringLiteral("Playhead — drag the bar, type the time, or use the wheel"));
        barLabel(0, QStringLiteral("Position"), [this] { m_engine->seekLayer(m_layer, 0); });
        bars->addWidget(m_position, 0, 1);

        m_loop = new RangeField;
        m_loop->setRange(0, std::max(0.01, s.duration));
        m_loop->setDecimals(2);
        m_loop->setSuffix(QStringLiteral(" s"));
        m_loop->setValues(s.inPoint, s.outPoint < 0 ? s.duration : s.outPoint);
        m_loop->setToolTip(QStringLiteral("Played range: playback, loops and ping-pong stay between these two points"));
        const double duration0 = s.duration;
        QLabel *loopLabel = barLabel(1, QStringLiteral("Loop"), [this] {
            setValues({{"in", 0.0}, {"out", -1.0}}, QStringLiteral("Clear In / Out Points"));
            rebuild();
        });
        bars->addWidget(m_loop, 1, 1);
        // The in / out points in presets (right-click the bar or its name), as any value
        m_animate->attach({loopLabel, m_loop}, {QStringLiteral("in"), QStringLiteral("out")});
        v->addLayout(bars);

        // Playback is not a project edit: no undo on play, pause or seek.
        connect(m_playButtons, &QButtonGroup::idClicked, this, [this](int id) {
            double speed = 1;
            {
                Engine::Lock lk(&m_engine->mutex());
                Layer *l = m_engine->layer(m_layer);
                if (!l) return;
                speed = std::abs(l->speed) < 1e-6 ? 1.0 : std::abs(l->speed);
            }
            if (id == 1) {
                m_engine->setLayerPlaying(m_layer, false);
            } else {
                m_engine->setLayerSpeed(m_layer, id == 0 ? -speed : speed);
                m_engine->setLayerPlaying(m_layer, true);
            }
            refreshDynamic();
            emit layerChanged();
        });
        connect(m_position, &SliderField::valueEdited, this, [this](double t) { m_engine->seekLayer(m_layer, t); });
        connect(m_loop, &RangeField::edited, this, [this, duration0](bool low, double t) {
            if (low) setValue(QStringLiteral("in"), t, QStringLiteral("Set In Point"));
            else setValue(QStringLiteral("out"), t >= duration0 - 1e-6 ? -1.0 : t, QStringLiteral("Set Out Point"));
        });
    }

    m_synthFields.clear();
    m_adsrCurve = nullptr;
    {
        Engine::Lock lock(&m_engine->mutex());
        const Layer *layer = m_engine->layer(m_layer);
        if (layer && layer->audio && layer->audio->generator()) {
            auto *synth = layer->audio->generator();
            for (int i = 0; i < synth->parameterCount(); ++i) {
                if (!synth->external() && synth->noise() && i < AudioGenerator::Attack && i != AudioGenerator::Gain)
                    continue;
                if (!synth->external() &&
                    (synth->granular() ? (i == AudioGenerator::Ratio || i == AudioGenerator::Index)
                                       : (i >= AudioGenerator::GrainMs && i <= AudioGenerator::Position)))
                    continue;
                const auto &p = synth->parameter(i);
                const QString key = QStringLiteral("synth/") + p.key;
                if (!synth->external() && i >= AudioGenerator::Envelope) { // above, with the curve; those of this envelope only
                    const int kind = int(synth->value(AudioGenerator::Envelope));
                    const bool wanted = (i == AudioGenerator::Hold && AudioGenerator::envelopeHasHold(kind)) ||
                                        (i == AudioGenerator::FinalLevel && AudioGenerator::envelopeHasFinal(kind)) ||
                                        (i >= AudioGenerator::BiasAttack && AudioGenerator::envelopeHasBias(kind));
                    if (!wanted) continue;
                }
                if (!synth->external() && i == AudioGenerator::Attack) { // its envelope, in the hand; its values are kept below
                    const int kind = int(synth->value(AudioGenerator::Envelope));
                    auto *pickRow = new QHBoxLayout;
                    auto *pickLabel = new QLabel(QStringLiteral("Envelope"));
                    auto *pick = new QComboBox;
                    pick->setObjectName(QStringLiteral("synthEnvelope"));
                    pick->addItems(AudioGenerator::envelopeNames());
                    pick->setCurrentIndex(kind);
                    pick->setEnabled(!m_locked);
                    pick->setToolTip(QStringLiteral("Which of Faust's envelopes: straight (adsr), exponential (adsre, ahdsre), with a bend on each slope (*_bias), a hold (ahdsr…), a final level (*f_bias)"));
                    connect(pick, &QComboBox::activated, this, [this, pick] {
                        setValue(QStringLiteral("synth/envelope"), pick->currentText(), QStringLiteral("Change Envelope"));
                        QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection); // its own values, its own curve
                    });
                    m_animate->attach({pickLabel, pick}, {QStringLiteral("synth/envelope")});
                    pickRow->addWidget(pickLabel);
                    pickRow->addWidget(pick, 1);
                    v->addLayout(pickRow);
                    auto *curve = new AdsrCurve;
                    curve->shape = kind == 1 || kind == 4 ? AdsrCurve::Shape::Exponential : AudioGenerator::envelopeHasBias(kind) ? AdsrCurve::Shape::Biased : AdsrCurve::Shape::Straight;
                    curve->hasHold = AudioGenerator::envelopeHasHold(kind);
                    curve->hasFinal = AudioGenerator::envelopeHasFinal(kind);
                    AdsrCurve::Values shape;
                    shape.attack = synth->value(AudioGenerator::Attack);
                    shape.decay = synth->value(AudioGenerator::Decay);
                    shape.sustain = synth->value(AudioGenerator::Sustain);
                    shape.release = synth->value(AudioGenerator::Release);
                    shape.hold = synth->value(AudioGenerator::Hold);
                    shape.finalLevel = synth->value(AudioGenerator::FinalLevel);
                    shape.biasAttack = synth->value(AudioGenerator::BiasAttack);
                    shape.biasDecay = synth->value(AudioGenerator::BiasDecay);
                    shape.biasRelease = synth->value(AudioGenerator::BiasRelease);
                    curve->setValues(shape);
                    curve->setEnabled(!m_locked);
                    curve->edited = [this](const AdsrCurve::Values &v) {
                        QJsonObject values;
                        values[QStringLiteral("synth/attack")] = v.attack;
                        values[QStringLiteral("synth/decay")] = v.decay;
                        values[QStringLiteral("synth/sustain")] = v.sustain;
                        values[QStringLiteral("synth/release")] = v.release;
                        values[QStringLiteral("synth/hold")] = v.hold;
                        values[QStringLiteral("synth/final")] = v.finalLevel;
                        values[QStringLiteral("synth/biasAttack")] = v.biasAttack;
                        values[QStringLiteral("synth/biasDecay")] = v.biasDecay;
                        values[QStringLiteral("synth/biasRelease")] = v.biasRelease;
                        setValues(values, QStringLiteral("Change Envelope"));
                    };
                    m_animate->attach({curve}, {QStringLiteral("synth/attack"), QStringLiteral("synth/decay"), QStringLiteral("synth/sustain"), QStringLiteral("synth/release")});
                    v->addWidget(curve);
                    m_adsrCurve = curve;
                    auto *play = new QPushButton(QStringLiteral("Trigger"));
                    play->setObjectName(QStringLiteral("adsrTrigger"));
                    play->setToolTip(QStringLiteral("Its gate, as long as it is held: its envelope heard, and seen on the curve"));
                    connect(play, &QPushButton::pressed, this, [this, curve] {
                        m_engine->setParameter(m_layerId, QStringLiteral("synth/gate"), 1.0);
                        curve->setPlaying(true);
                    });
                    connect(play, &QPushButton::released, this, [this, curve] {
                        m_engine->setParameter(m_layerId, QStringLiteral("synth/gate"), 0.0);
                        curve->setPlaying(false);
                    });
                    v->addWidget(play);
                }
                auto *row = new QHBoxLayout;
                auto *label = new QLabel(QString::fromUtf8(p.label));
                auto *field = new SliderField;
                field->setRange(p.low, p.high);
                field->setDecimals(3);
                field->setValue(synth->value(i));
                row->addWidget(label);
                row->addWidget(field, 1);
                v->addLayout(row);
                m_synthFields.push_back({field, key});
                m_animate->attach({label, field}, {key});
                connect(field, &SliderField::valueEdited, this, [this, key](double value) {
                    setValue(key, value, QStringLiteral("Change synthesis parameter"));
                    emit layerChanged();
                });
            }
            if (synth->sonification()) { // it listens to a picture: which viewport's, and the color it sees
                std::vector<std::pair<quint64, QString>> viewports;
                for (int vi : m_engine->viewports())
                    if (const Layer *vl = m_engine->layer(vi)) viewports.push_back({vl->id, vl->name});
                auto *row = new QHBoxLayout;
                auto *label = new QLabel(QStringLiteral("Watches"));
                auto *pick = new QComboBox;
                pick->setObjectName(QStringLiteral("sonificationViewport"));
                pick->addItem(viewports.empty() ? QStringLiteral("The composition (no viewport)")
                                                : QStringLiteral("First viewport (%1)").arg(viewports.front().second),
                              QVariant::fromValue<qulonglong>(0));
                for (const auto &[id, name] : viewports) pick->addItem(name, QVariant::fromValue<qulonglong>(id));
                if (layer->sonificationViewport && pick->findData(QVariant::fromValue<qulonglong>(layer->sonificationViewport)) < 0)
                    pick->addItem(QStringLiteral("(viewport gone: the first one)"), QVariant::fromValue<qulonglong>(layer->sonificationViewport));
                pick->setCurrentIndex(std::max(0, pick->findData(QVariant::fromValue<qulonglong>(layer->sonificationViewport))));
                pick->setEnabled(!m_locked);
                pick->setToolTip(QStringLiteral("The viewport whose picture this instrument listens to: its average color, as the "
                                                "viewport outputs it (its own size, opacity and color space)."));
                auto *swatch = new QLabel;
                swatch->setObjectName(QStringLiteral("sonificationColor"));
                swatch->setFixedSize(28, 18);
                swatch->setToolTip(QStringLiteral("The average color of that viewport, as the instrument hears it"));
                m_sonificationSwatch = swatch;
                row->addWidget(label);
                row->addWidget(pick, 1);
                row->addWidget(swatch);
                v->addLayout(row);
                connect(pick, &QComboBox::activated, this, [this, pick](int k) {
                    const quint64 id = pick->itemData(k).toULongLong();
                    editSource(QStringLiteral("Change Sonification Viewport"),
                               [this, id] { m_engine->setLayerSonificationViewport(m_layer, id); });
                    emit layerChanged();
                });
            }
        }
    }

    if (media && s.hasAudio) {
        // Sound: layer volume (undoable), mute, level
        auto *row = new QHBoxLayout;
        row->setSpacing(8);
        auto *vol = new SliderField;
        vol->setRange(0, 200);
        vol->setDecimals(0);
        vol->setSuffix(QStringLiteral(" %"));
        vol->setSingleStep(5);
        vol->setTicks(8);
        vol->setSnaps({100});
        vol->setValue(s.volume * 100);
        m_volume = vol;
        vol->setToolTip(QStringLiteral("Layer volume (100% = original level). Hiding the layer also silences it."));
        auto *icon = new ResetLabel(QStringLiteral("Volume"), [vol] { vol->setValue(100); emit vol->valueEdited(100); });
        icon->setStyleSheet("color:#8a8a8e;");
        icon->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        auto *mute = new FlagBox(QStringLiteral("Mute"));
        m_animate->attach(mute, {QStringLiteral("mute")});
        mute->setChecked(s.muted);
        row->addWidget(icon);
        row->addWidget(vol, 1);
        row->addWidget(mute);
        m_animate->attach({icon, vol}, {QStringLiteral("volume")});
        v->addLayout(row);
        m_meter = new LevelMeter(QStringLiteral("Layer output"));
        v->addWidget(m_meter);
        connect(vol, &SliderField::valueEdited, this, [this](double pct) {
            setValue(QStringLiteral("volume"), pct / 100.0, QStringLiteral("Change Volume"));
            emit layerChanged();
        });
        connect(mute, &QCheckBox::toggled, this, [this](bool on) {
            setValue(QStringLiteral("mute"), on, QStringLiteral("Toggle Mute"));
            emit layerChanged();
        });
    }

    if (s.type == SourceType::Isf && s.hasGenerator) {
        // Its inputs back to their defaults, at the top
        auto *reset = new QPushButton(QStringLiteral("Reset to Defaults"));
        reset->setToolTip(QStringLiteral("Every parameter of the shader back to its default value (one undo step)"));
        auto *resetRow = new QHBoxLayout;
        resetRow->addWidget(reset);
        // Restart: from its first frame (TIME and FRAMEINDEX at 0, its buffers emptied); an action a preset can hold
        auto *rewind = new QPushButton(QStringLiteral("Rewind"));
        rewind->setObjectName(QStringLiteral("isfRewind"));
        rewind->setToolTip(QStringLiteral("Play the shader from its first frame: TIME and FRAMEINDEX back to 0, its persistent buffers "
                                           "emptied. In a preset (Alt-click in Edit mode), it rewinds the shader when the preset is recalled."));
        rewind->setProperty("allowLocked", true);
        m_animate->attach(rewind, {QStringLiteral("rewind")});
        connect(rewind, &QPushButton::clicked, this, [this] { m_engine->setParameter(m_layerId, QStringLiteral("rewind"), true); });
        resetRow->addWidget(rewind);
        resetRow->addStretch();
        v->addLayout(resetRow);
        auto *res = new QHBoxLayout;
        auto *w = new IntBox, *h = new IntBox;
        for (auto *sb : {w, h}) {
            sb->setRange(1, 16384);
            sb->setKeyboardTracking(false);
        }
        w->setValue(s.genW);
        h->setValue(s.genH);
        auto *fit = new QPushButton(QStringLiteral("= composition"));
        auto *reload = toolButton(QStringLiteral("⟳"), QStringLiteral("Reload shader from disk"));
        res->addWidget(new ResetLabel(QStringLiteral("Resolution"), [fit] { fit->click(); }));
        res->addWidget(w);
        res->addWidget(new QLabel(QStringLiteral("×")));
        res->addWidget(h);
        res->addWidget(fit);
        res->addWidget(reload);
        v->addLayout(res);
        reload->setVisible(builtInIsfSource(s.sourcePath).isEmpty()); // a shader of the application has no file
        auto apply = [this, w, h] { m_engine->setGeneratorSize(m_layer, w->value(), h->value()); };
        connect(w, qOverload<int>(&QSpinBox::valueChanged), this, apply);
        connect(h, qOverload<int>(&QSpinBox::valueChanged), this, apply);
        connect(fit, &QPushButton::clicked, this, [this, w, h] {
            const QSize c = m_engine->compositionSize();
            w->setValue(c.width());
            h->setValue(c.height());
        });
        connect(reload, &QToolButton::clicked, this, [this] {
            IsfInstance *gen;
            {
                Engine::Lock lk(&m_engine->mutex());
                Layer *ly = m_engine->layer(m_layer);
                gen = ly ? ly->generator.get() : nullptr;
            }
            m_engine->reloadIsf(gen);
            rebuild();
        });
        if (isLineGeneratorPath(s.sourcePath)) { // its lines: drawn in the preview, removed, given LED strips
            auto *lines = new pxs::FoldBox(QStringLiteral("Lines"));
            auto *lv = new QVBoxLayout(lines);
            auto *count = new QLabel;
            const quint64 id = m_layerId;
            auto showCount = [this, count, id] {
                const auto ls = m_engine->layerLines(id);
                int segments = 0;
                for (const LinePath &l : ls) segments += l.segmentCount();
                count->setText(ls.empty() ? QStringLiteral("No line: draw one in the preview")
                                          : QStringLiteral("%1 line%2, %3 segment%4").arg(ls.size()).arg(ls.size() == 1 ? "" : "s")
                                                .arg(segments).arg(segments == 1 ? "" : "s"));
            };
            showCount();
            connect(m_engine, &Engine::layerLinesChanged, count, [showCount, id](quint64 layer) {
                if (layer == id) showCount();
            });
            auto *row = new QHBoxLayout;
            auto *draw = new QPushButton(QStringLiteral("Draw Line"));
            draw->setToolTip(QStringLiteral("Draw a line in the preview: click its points; a double-click, Enter or its first "
                                            "point again ends it; Backspace takes a point back; Esc cancels.\n"
                                            "Then drag its points, drag a segment to move the line, double-click a segment "
                                            "to add a point, Delete removes the selected point or line."));
            auto *clear = new QPushButton(QStringLiteral("Delete All"));
            row->addWidget(draw);
            row->addWidget(clear);
            row->addStretch();
            lv->addWidget(count);
            lv->addLayout(row);
            connect(draw, &QPushButton::clicked, this, &LayerInspector::lineDrawRequested);
            connect(clear, &QPushButton::clicked, this, [this, id] {
                const auto before = m_engine->layerLines(id);
                if (before.empty()) return;
                m_undo->push(new cmd::SetLines(m_engine, id, before, {}, QStringLiteral("Delete All Lines")));
            });
            // Pixel mapping: a strip on each line
            auto *strip = new QHBoxLayout;
            auto *type = new QComboBox;
            for (const FixtureType &t : builtInFixtureTypes())
                if (takesFixtureGrid(t)) type->addItem(t.name, t.id);
            type->setCurrentIndex(std::max(0, type->findData(QStringLiteral("rgb"))));
            auto *pixels = new IntBox;
            pixels->setRange(1, 4096);
            pixels->setValue(30);
            pixels->setSuffix(QStringLiteral(" px"));
            pixels->setToolTip(QStringLiteral("Pixels of each strip, spread along its line"));
            auto *add = new QPushButton(QStringLiteral("Fixtures on Lines"));
            add->setToolTip(QStringLiteral("A pixel mapping fixture on each line, its pixels along it, in DMX order from the "
                                           "line's first point. It follows the line when the line or the layer moves."));
            strip->addWidget(type);
            strip->addWidget(pixels);
            strip->addWidget(add, 1);
            lv->addLayout(strip);
            connect(add, &QPushButton::clicked, this, [this, type, pixels] {
                emit lineFixturesRequested(type->currentData().toString(), pixels->value());
            });
            v->addWidget(lines);
        }
        auto *params = new ParamPanel(m_engine, m_undo, m_layer, -1, ParamPanel::NoSpeed | ParamPanel::NoReset);
        params->setCoTargets(coTargets());
        connect(reset, &QPushButton::clicked, params, &ParamPanel::resetToDefaults);
        m_generatorParams = params;
        params->attachAnimate(m_animate);
        connect(params, &ParamPanel::rebuildRequested, this, &LayerInspector::rebuild, Qt::QueuedConnection);
        v->addWidget(params);
    }
    if (s.type == SourceType::None) {
        auto *hint = new QLabel(QStringLiteral("Nothing to set: the layer is empty."));
        hint->setStyleSheet("color:#888;");
        v->addWidget(hint);
    }
    return g;
}

// Part of the source picture used: preview with a rectangle whose sides are dragged, numeric fields in %
QWidget *LayerInspector::buildRoi(const LayerValues &s)
{
    auto *box = new QGroupBox;
    auto *v = new QVBoxLayout(box);
    auto *head = new QHBoxLayout;
    auto *title = new ResetLabel(QStringLiteral("<b>ROI</b>"), [this] {
        setValues({{"roi/mode", "rectangle"}, {"roi/left", 0}, {"roi/top", 0}, {"roi/right", 1}, {"roi/bottom", 1}},
                  QStringLiteral("Reset ROI"));
        rebuild();
    });
    title->setToolTip(QStringLiteral("Part of the source picture used by the layer — click to use the whole picture"));
    head->addWidget(title);
    auto *mode = new QComboBox;
    mode->setObjectName(QStringLiteral("roiMode"));
    for (const auto &name : {QStringLiteral("Rectangle"), QStringLiteral("Triangle"), QStringLiteral("Quad")})
        mode->addItem(name, name.toLower());
    mode->setCurrentIndex(s.roiMode);
    mode->setToolTip(QStringLiteral("Rectangle crops by four sides. Triangle cuts out three source points. Quad straightens four source corners."));
    head->addWidget(mode);
    m_roiMode = mode;
    auto *keep = new QCheckBox(QStringLiteral("Keep proportions"), box);
    keep->setObjectName(QStringLiteral("roiKeepProportions"));
    keep->setToolTip(QStringLiteral("Rectangle: resizing a side scales the other axis too, so the cropped picture keeps its shape"));
    keep->setChecked(QSettings().value(QStringLiteral("roi/keepProportions"), false).toBool());
    keep->setVisible(s.roiMode == 0);
    m_roiKeep = keep;
    head->addWidget(keep);
    head->addStretch();
    v->addLayout(head);
    m_roi = new RoiEditor;
    m_roi->setAspect(s.aspect);
    m_roi->setRoi(s.roi);
    m_roi->setPolygon(s.roiMode, s.roiPoints);
    m_roi->setKeepProportions(keep->isChecked());
    connect(keep, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("roi/keepProportions"), on);
        if (m_roi) m_roi->setKeepProportions(on);
    });
    v->addWidget(m_roi);
    m_animate->attach({title, m_roi.data()}, {"roi/left", "roi/top", "roi/right", "roi/bottom"});
    auto *ranges = new QWidget(box);
    m_roiRanges = ranges;
    ranges->setVisible(s.roiMode == 0);
    connect(mode, qOverload<int>(&QComboBox::activated), this, [this, mode](int index) {
        QJsonObject values{{"roi/mode", mode->itemData(index).toString()}};
        if (index > 0) {
            Engine::Lock lock(&m_engine->mutex());
            const auto *layer = m_engine->layer(m_layer);
            const std::array<QPointF, 4> full{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
            if (layer && (!validRoiPolygon(layer->roiPoints.data(), index == 1 ? 3 : 4) ||
                          (layer->roiMode == 0 && layer->roiPoints == full && layer->roi != Layer::fullRoi()))) {
                const auto &r = layer->roi;
                const QPointF corners[] = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
                for (int i = 0; i < 4; ++i) {
                    const QString base = QStringLiteral("roi/point/%1/").arg(i + 1);
                    values[base + "x"] = corners[i].x();
                    values[base + "y"] = corners[i].y();
                }
            }
        }
        setValues(values, QStringLiteral("Change ROI Shape"));
        if (m_roiKeep) m_roiKeep->setVisible(index == 0);
        refreshDynamic();
    });
    connect(m_roi, &RoiEditor::roiPointEdited, this, [this](int point, QPointF p) {
        const QString base = QStringLiteral("roi/point/%1/").arg(point + 1);
        setValues({{base + "x", p.x()}, {base + "y", p.y()}}, QStringLiteral("Move ROI Point"));
    });
    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(4);
    grid->setColumnStretch(1, 1);
    // Left / right and top / bottom are two ranges: one bar each, the bounds typed at either end
    RangeField *bars[2];
    const double bounds[2][2] = {{s.roi.left(), s.roi.right()}, {s.roi.top(), s.roi.bottom()}};
    static const char *kRows[] = {"Left · Right", "Top · Bottom"};
    for (int k = 0; k < 2; ++k) {
        auto *bar = new RangeField;
        bar->setRange(0, 100);
        bar->setDecimals(1);
        bar->setSuffix(QStringLiteral(" %"));
        bar->setValues(bounds[k][0] * 100, bounds[k][1] * 100);
        bars[k] = bar;
        auto *name = new ResetLabel(QString::fromUtf8(kRows[k]), [bar] {
            bar->setValues(0, 100);
            emit bar->editingFinished();
        });
        name->setStyleSheet("color:#8a8a8e;");
        name->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(name, k, 0);
        grid->addWidget(bar, k, 1);
        m_animate->attach({name, bar}, k == 0 ? QStringList{"roi/left", "roi/right"} : QStringList{"roi/top", "roi/bottom"});
    }
    ranges->setLayout(grid);
    v->addWidget(ranges);
    auto apply = [this](const QRectF &r) {
        setRoi(r);
        emit layerChanged();
    };
    QPointer<RoiEditor> editor = m_roi;
    connect(m_roi, &RoiEditor::roiEdited, this, [apply, bars](const QRectF &r) {
        QSignalBlocker b0(bars[0]), b1(bars[1]);
        bars[0]->setValues(r.left() * 100, r.right() * 100);
        bars[1]->setValues(r.top() * 100, r.bottom() * 100);
        apply(r);
    });
    QPointer<QCheckBox> keepBox = keep;
    auto fromBars = [apply, bars, editor, keepBox] {
        const double l = bars[0]->low() / 100, r = std::max(bars[0]->high() / 100, bars[0]->low() / 100 + 0.001);
        const double t = bars[1]->low() / 100, b = std::max(bars[1]->high() / 100, bars[1]->low() / 100 + 0.001);
        QRectF rect(QPointF(l, t), QPointF(std::min(r, 1.0), std::min(b, 1.0)));
        if (keepBox && keepBox->isChecked() && editor) {
            // The axis that moved leads; the other follows around its center, so the shape of the crop stays
            const QRectF before = editor->roi();
            if (before.height() > 0 && before.width() > 0) {
                const bool horizontal = std::abs(rect.width() - before.width()) >= std::abs(rect.height() - before.height());
                const QPointF center = before.center();
                rect = RoiEditor::keepRatio(rect, before.width() / before.height(), horizontal ? 0 : 1);
                if (horizontal) rect.moveCenter(QPointF(rect.center().x(), center.y()));
                else rect.moveCenter(QPointF(center.x(), rect.center().y()));
                rect.translate(rect.left() < 0 ? -rect.left() : rect.right() > 1 ? 1 - rect.right() : 0,
                               rect.top() < 0 ? -rect.top() : rect.bottom() > 1 ? 1 - rect.bottom() : 0);
                QSignalBlocker b0(bars[0]), b1(bars[1]);
                bars[0]->setValues(rect.left() * 100, rect.right() * 100);
                bars[1]->setValues(rect.top() * 100, rect.bottom() * 100);
            }
        }
        if (editor) editor->setRoi(rect);
        apply(rect);
    };
    for (RangeField *bar : bars) {
        connect(bar, &RangeField::edited, this, [fromBars] { fromBars(); });
        connect(bar, &RangeField::editingFinished, this, [fromBars] { fromBars(); });
    }
    return box;
}

QWidget *LayerInspector::buildColor(const LayerValues &s)
{
    auto *g = new QWidget;
    auto *outer = new QVBoxLayout(g);
    outer->setContentsMargins(0, 0, 0, 0);
    // Switch of the whole section: the values are kept, they are simply not applied
    auto *colorOn = new FlagBox(QStringLiteral("Color"));
    m_animate->attach(colorOn, {QStringLiteral("color/enable")});
    colorOn->setChecked(s.color.enabled);
    colorOn->setStyleSheet("font-weight:bold;");
    colorOn->hide(); // switched by the page's title (and ⌥-click on its icon)
    colorOn->setToolTip(QStringLiteral("Apply the color of this layer.\nOff: every value is kept, the picture is left alone."));
    outer->addWidget(colorOn);
    auto *body = new QWidget; // everything the switch above turns off
    auto *v = new QVBoxLayout(body);
    v->setContentsMargins(0, 0, 0, 0);
    body->setEnabled(s.color.enabled);
    outer->addWidget(body);
    connect(colorOn, &QCheckBox::toggled, this, [this, body](bool on) {
        body->setEnabled(on);
        setValue(QStringLiteral("color/enable"), on, QStringLiteral("Switch Color"));
    });

    // Mask: where the whole section applies, from another layer's picture stretched over this one
    {
        std::vector<std::pair<quint64, QString>> masks; // layers that can mask it (no viewport, no feedback)
        {
            Engine::Lock lk(&m_engine->mutex());
            const Layer *self = m_engine->layer(m_layer);
            for (int k = 0; self && k < m_engine->layerCount(); ++k) {
                const Layer *o = m_engine->layer(k);
                if (!o || o->isViewport || o->id == self->id || m_engine->layerDependsOn(o->id, self->id)) continue;
                masks.push_back({o->id, o->isGroup ? o->name + QStringLiteral(" (group)") : o->name});
            }
        }
        auto *row = new QHBoxLayout;
        auto *label = new ResetLabel(QStringLiteral("Mask"), [this] { setProp(cmd::SetLayerProp::ColorMask, QVariant(qulonglong(0))); });
        auto *pick = new QComboBox;
        pick->setProperty("layerChoice", true); // its layers shown with their picture
        pick->addItem(QStringLiteral("None — everywhere"), QVariant(qulonglong(0)));
        int current = 0;
        for (const auto &[id, n] : masks) {
            pick->addItem(n, QVariant(qulonglong(id)));
            if (id == s.color.maskLayer) current = pick->count() - 1;
        }
        if (s.color.maskLayer && current == 0) { // a mask that cannot be chosen any more (gone): shown, not chosen
            pick->addItem(QStringLiteral("(gone)"), QVariant(qulonglong(s.color.maskLayer)));
            current = pick->count() - 1;
        }
        pick->setCurrentIndex(current);
        pick->setToolTip(QStringLiteral("Where the color applies: fully where the chosen layer's picture is white, not at "
                                        "all where it is black or transparent, in proportion in between. That picture is "
                                        "stretched over this layer's, after its ROI. The layer can stay hidden."));
        auto *inv = new FlagBox(QStringLiteral("Invert"));
        m_animate->attach(inv, {QStringLiteral("mask/invert")});
        inv->setChecked(s.color.maskInvert);
        inv->setEnabled(s.color.maskLayer != 0);
        row->addWidget(label);
        row->addWidget(pick, 1);
        row->addWidget(inv);
        v->addLayout(row);
        connect(pick, &QComboBox::activated, this, [this, pick, inv](int i) {
            const quint64 id = pick->itemData(i).toULongLong();
            QString err;
            const QVariant before = cmd::SetLayerProp::read(m_engine, m_layerId, cmd::SetLayerProp::ColorMask);
            if (!m_engine->setColorMask(m_layer, id, inv->isChecked(), &err)) { // refused: feedback
                if (!err.isEmpty()) QMessageBox::warning(this, QStringLiteral("Mask"), err);
            } else if (before.toULongLong() != id) {
                m_undo->push(new cmd::SetLayerProp(m_engine, m_layerId, cmd::SetLayerProp::ColorMask, before, QVariant(qulonglong(id))));
            }
            QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
        });
        connect(inv, &QCheckBox::toggled, this, [this](bool on) { setValue(QStringLiteral("mask/invert"), on, QStringLiteral("Invert Color Mask")); });
    }

    // Balance first, as in DaVinci Resolve: temperature (blue / yellow) and tint (green / magenta)
    {
        auto *box = new QGroupBox;
        auto *grid = new QGridLayout(box);
        grid->addWidget(new QLabel(QStringLiteral("<b>Balance</b>")), 0, 0, 1, 4);
        struct Def {
            const char *name, *path;
            double range, value;
            QGradientStops gradient;
            QPointer<SliderField> *field;
            bool on;
        } defs[] = {{"Temp", "temp", ColorAdjust::kTempRange, s.color.temp,
                     {{0.0, QColor("#3a7bff")}, {0.5, QColor("#888888")}, {1.0, QColor("#ffd23a")}},
                     &m_temp, s.color.tempOn},
                    {"Tint", "tint", ColorAdjust::kTintRange, s.color.tint,
                     {{0.0, QColor("#2fd04a")}, {0.5, QColor("#888888")}, {1.0, QColor("#e03ce0")}},
                     &m_tint, s.color.tintOn}};
        int row = 1;
        for (const Def &d : defs) {
            auto *bar = new SliderField;
            bar->setRange(-d.range, d.range);
            bar->setDecimals(d.range >= 1000 ? 0 : 1);
            bar->setSingleStep(d.range / 100);
            bar->setSnaps({0});
            bar->setGradient(d.gradient);
            bar->setValue(d.value);
            *d.field = bar;
            const QString path = QString::fromLatin1(d.path), title = QString::fromUtf8(d.name);
            auto *on = new FlagBox;
            on->setChecked(d.on);
            m_animate->attach(on, {QString::fromLatin1(d.path) + QStringLiteral("/enable")});
            on->setToolTip(QStringLiteral("Apply %1 (the value is kept either way)").arg(QString::fromUtf8(d.name)));
            connect(on, &QCheckBox::toggled, this,
                    [this, path, title](bool v) { setValue(path + "/enable", v, QStringLiteral("Switch ") + title); });
            grid->addWidget(on, row, 0);
            auto *name = new ResetLabel(QString::fromUtf8(d.name), [bar] {
                bar->setValue(0);
                emit bar->valueEdited(0);
            });
            grid->addWidget(name, row, 1);
            grid->addWidget(bar, row, 2, 1, 2);
            m_animate->attach({name, bar}, {QString::fromLatin1(d.path)});
            connect(bar, &SliderField::valueEdited, this,
                    [this, path, title](double x) { setValue(path, x, QStringLiteral("Change ") + title); });
            ++row;
        }
        grid->setColumnStretch(2, 1);
        v->addWidget(box);
    }

    auto toColor = [](const float c[3]) { return QColor::fromRgbF(c[0], c[1], c[2]); };
    m_colorAdd = new ColorEditor(QStringLiteral("Add"), Qt::black);
    m_colorAdd->setSettingsKey(QStringLiteral("ui/colorPickerMode/layer/%1/add").arg(m_layerId));
    m_colorAdd->setColor(toColor(s.color.add));
    m_colorAdd->setToolTip(QStringLiteral("Color added to the picture, as light (black: nothing added)"));
    m_colorRemove = new ColorEditor(QStringLiteral("Remove"), Qt::black);
    m_colorRemove->setSettingsKey(QStringLiteral("ui/colorPickerMode/layer/%1/remove").arg(m_layerId));
    m_colorRemove->setColor(toColor(s.color.remove));
    m_colorRemove->setToolTip(QStringLiteral("Color removed from the picture, as a filter (black: nothing removed)"));
    { // a row each (switch, name, swatch, hexadecimal); a click on the swatch opens its picker
        auto *frame = new QGroupBox(QStringLiteral("Filter && Light"));
        frame->setToolTip(QStringLiteral("out = in × (1 − remove) + add"));
        auto *fv = new QVBoxLayout(frame);
        fv->setSpacing(6);
        for (ColorEditor *ed : {m_colorRemove.data(), m_colorAdd.data()}) {
            ed->setCollapsible(true);
            fv->addWidget(ed);
        }
        v->addWidget(frame);
    }
    m_animate->attach(m_colorAdd, {"add/r", "add/g", "add/b"});
    m_animate->attach(m_colorRemove, {"remove/r", "remove/g", "remove/b"});
    m_colorAdd->setSwitch(true, s.color.addOn, QStringLiteral("Apply the added color (it is kept either way)"));
    m_colorRemove->setSwitch(true, s.color.removeOn, QStringLiteral("Apply the removed color (it is kept either way)"));
    auto rgb = [](const QString &key, const QColor &c) {
        return QJsonObject{{key + "/r", c.redF()}, {key + "/g", c.greenF()}, {key + "/b", c.blueF()}};
    };
    connect(m_colorAdd, &ColorEditor::colorEdited, this,
            [this, rgb](const QColor &c) { setValues(rgb("add", c), QStringLiteral("Change Added Color")); });
    connect(m_colorRemove, &ColorEditor::colorEdited, this,
            [this, rgb](const QColor &c) { setValues(rgb("remove", c), QStringLiteral("Change Removed Color")); });
    connect(m_colorAdd, &ColorEditor::switchToggled, this,
            [this](bool on) { setValue(QStringLiteral("add/enable"), on, QStringLiteral("Switch Added Color")); });
    connect(m_colorRemove, &ColorEditor::switchToggled, this,
            [this](bool on) { setValue(QStringLiteral("remove/enable"), on, QStringLiteral("Switch Removed Color")); });
    return g;
}

// The pages' look: flat sections (a rule and a title, no frame), names in the secondary color, one aligned column of
// names in every form. Applied to the pages each time they are made (a panel's own style, set after, still wins)
static void polishPages(QWidget *root)
{
    root->setStyleSheet(QStringLiteral(
        "QGroupBox { font-weight:600; border:0; border-top:1px solid #2a2a31; border-radius:0; margin-top:26px; padding-top:4px; }"
        "QGroupBox::title { subcontrol-origin:margin; subcontrol-position:top left; left:0px; top:7px; padding:0; color:#ececf0; }"
        "QGroupBox[title=\"\"] { margin-top:4px; border-top:0; padding-top:0; }"
        "QTabWidget::pane { border:0; top:0; }"
        "QLabel[resetLabel=\"true\"] { color:#a4a4ae; }"));
    for (QFormLayout *form : root->findChildren<QFormLayout *>()) {
        form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setHorizontalSpacing(10);
        form->setVerticalSpacing(5);
        for (int r = 0; r < form->rowCount(); ++r)
            if (QLayoutItem *item = form->itemAt(r, QFormLayout::LabelRole); item && item->widget())
                item->widget()->setMinimumWidth(88);
    }
}

// A blend mode's icon: a warm disc under a cool one, their overlap as that mode makes it (the layer, cool, on the one below)
static QIcon blendIcon(BlendMode mode)
{
    const qreal dpr = 2;
    QPixmap pm(QSize(30, 18) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor below(224, 138, 60), layer(60, 179, 196);
    QPainterPath a, b;
    a.addEllipse(QRectF(1, 1, 16, 16));
    b.addEllipse(QRectF(13, 1, 16, 16));
    auto mix = [&](auto f) {
        return QColor(f(below.red(), layer.red()), f(below.green(), layer.green()), f(below.blue(), layer.blue()));
    };
    QColor both;
    switch (mode) {
    case BlendMode::Normal: both = layer; break;
    case BlendMode::Add: both = mix([](int x, int y) { return std::min(255, x + y); }); break;
    case BlendMode::Screen: both = mix([](int x, int y) { return 255 - (255 - x) * (255 - y) / 255; }); break;
    case BlendMode::Multiply: both = mix([](int x, int y) { return x * y / 255; }); break;
    case BlendMode::Subtract: both = mix([](int x, int y) { return std::max(0, x - y); }); break;
    case BlendMode::Difference: both = mix([](int x, int y) { return std::abs(x - y); }); break;
    }
    p.fillPath(a.subtracted(b), below);
    p.fillPath(b.subtracted(a), layer);
    p.fillPath(a.intersected(b), both);
    p.end();
    return QIcon(pm);
}

// A pill of the Composite strip: what it says, a click opens the Composite tab
static QToolButton *stripChip(const QString &objectName, const QString &tip)
{
    auto *chip = new QToolButton;
    chip->setObjectName(objectName);
    chip->setToolTip(tip);
    chip->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    chip->setIconSize(QSize(20, 12));
    chip->setCursor(Qt::PointingHandCursor);
    chip->setProperty("allowLocked", true); // it only opens a tab
    chip->setStyleSheet(QStringLiteral("QToolButton { border:1px solid #3a3d42; border-radius:10px; padding:1px 8px; "
                                       "background:#26282c; color:#d6dade; font-size:11px; }"
                                       "QToolButton:hover { border-color:#2fa8b6; }"
                                       "QToolButton[active=\"true\"] { border-color:#2fa8b6; color:#bfeef3; }"));
    return chip;
}

// The Composite strip, pinned under the header: its opacity (a viewport: that alone), then what blends it, each a click
// away from the Composite tab
QWidget *LayerInspector::buildStrip(const LayerValues &s)
{
    auto *strip = new QFrame;
    strip->setObjectName(QStringLiteral("compositeStrip"));
    strip->setStyleSheet(QStringLiteral("#compositeStrip { background:#16161b; border:1px solid #2a2a31; border-radius:6px; }"));
    auto *v = new QVBoxLayout(strip);
    v->setContentsMargins(8, 6, 8, 6);
    v->setSpacing(5);

    auto *opacity = new SliderField;
    opacity->setObjectName(QStringLiteral("inspectorOpacity"));
    opacity->setRange(0, 100);
    opacity->setDecimals(0);
    opacity->setSuffix(QStringLiteral(" %"));
    opacity->setSingleStep(1);
    opacity->setTicks(10);
    opacity->setSnaps({100});
    opacity->setValue(s.opacity * 100);
    m_opacity = opacity;
    auto *opacityLabel = new ResetLabel(QStringLiteral("Opacity"), [this, opacity] {
        opacity->setValue(100);
        setValue(QStringLiteral("opacity"), 1.0, QStringLiteral("Change Opacity"));
    });
    opacityLabel->setMinimumWidth(56);
    auto *row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->addWidget(opacityLabel);
    row->addWidget(opacity, 1);
    v->addLayout(row);
    m_animate->attach({opacityLabel, opacity}, {QStringLiteral("opacity")});
    connect(opacity, &SliderField::valueEdited, this, [this](double x) { setValue(QStringLiteral("opacity"), x / 100.0, QStringLiteral("Change Opacity")); });
    if (s.isViewport) return strip; // drawn onto nothing: no blend, no matte, no routing

    auto *chips = new QHBoxLayout;
    chips->setContentsMargins(0, 0, 0, 0);
    chips->setSpacing(5);
    m_stripBlend = stripChip(QStringLiteral("stripBlend"), QStringLiteral("Blend mode — click to change it (Composite tab)"));
    m_stripMatte = stripChip(QStringLiteral("stripMatte"), QStringLiteral("Track matte: another layer that sets where this one shows (Composite tab)"));
    m_stripRoutes = stripChip(QStringLiteral("stripRoutes"), QStringLiteral("The viewports it appears in (Composite tab)"));
    for (QToolButton *chip : {m_stripBlend.data(), m_stripMatte.data(), m_stripRoutes.data()}) {
        chip->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed); // a narrow inspector clips them: never wider than it
        chip->setMinimumWidth(24);
        chips->addWidget(chip, chip == m_stripMatte ? 3 : 2);
        connect(chip, &QToolButton::clicked, this, &LayerInspector::showComposite);
    }
    v->addLayout(chips);
    refreshStrip();
    return strip;
}

void LayerInspector::showComposite()
{
    if (!m_tabs) return;
    for (int t = 0; t < m_tabs->count(); ++t)
        if (m_tabs->tabText(t) == QLatin1String("Composite")) m_tabs->setCurrentIndex(t);
}

// The strip's chips and the blend buttons follow the layer (edited here, undone, recalled, driven)
void LayerInspector::refreshStrip()
{
    if (!m_stripBlend && !m_blendButtons) return;
    BlendMode blend = BlendMode::Normal;
    LayerMatte matte;
    QString matteName;
    int shown = 0, viewports = 0;
    {
        Engine::Lock lk(&m_engine->mutex());
        const Layer *l = m_engine->layer(m_layer);
        if (!l) return;
        blend = l->blend;
        matte = l->matte;
        if (const Layer *m = matte.layer ? m_engine->layer(m_engine->indexOfId(matte.layer)) : nullptr) matteName = m->name;
        const Layer *top = l; // a layer in a group appears where its group does
        while (top->parent) {
            const Layer *g = m_engine->layer(m_engine->indexOfId(top->parent));
            if (!g) break;
            top = g;
        }
        for (int k : m_engine->viewports())
            if (const Layer *vp = m_engine->layer(k)) {
                ++viewports;
                if (top->opacityIn(vp->id) > 0) ++shown;
            }
    }
    if (m_blendButtons)
        if (QAbstractButton *b = m_blendButtons->button(int(blend)); b && !b->isChecked()) b->setChecked(true);
    if (!m_stripBlend) return;
    m_stripBlend->setIcon(blendIcon(blend));
    m_stripBlend->setText(blendModeName(blend));
    const bool hasMatte = matte.layer && !matteName.isEmpty();
    QString m = QStringLiteral("No matte");
    if (hasMatte) {
        const QString shortName = matteName.size() > 14 ? matteName.left(13) + QChar(0x2026) : matteName;
        m = QStringLiteral("Matte: %1 · %2").arg(shortName, matte.channel == LayerMatte::Channel::Luma ? QStringLiteral("Luma")
                                                                                                    : QStringLiteral("Alpha"));
        if (matte.invert) m += QStringLiteral(" · inv");
    }
    m_stripMatte->setText(m);
    m_stripRoutes->setText(viewports ? QStringLiteral("%1 / %2 viewports").arg(shown).arg(viewports) : QStringLiteral("No viewport"));
    // Lit when it says something worth seeing: a matte, a viewport that does not show it
    for (auto [chip, on] : {std::pair{m_stripMatte.data(), hasMatte}, std::pair{m_stripRoutes.data(), viewports && shown < viewports}}) {
        if (chip->property("active").toBool() == on) continue;
        chip->setProperty("active", on);
        chip->style()->unpolish(chip);
        chip->style()->polish(chip);
    }
}

// The Composite tab: everything that decides how it lands on the layers below — its blend mode, its track matte (another
// layer's picture), the viewports it appears in. Its opacity is in the strip above the tabs, always in sight
QWidget *LayerInspector::buildCompositing(const LayerValues &s)
{
    auto *g = new QWidget;
    auto *v = new QVBoxLayout(g);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(10);

    auto *mix = new QGroupBox(QStringLiteral("Blend Mode"));
    auto *mixForm = new QFormLayout(mix);
    auto *grid = new QWidget;
    grid->setObjectName(QStringLiteral("blendModes"));
    auto *gl = new QGridLayout(grid);
    gl->setContentsMargins(0, 0, 0, 0);
    gl->setSpacing(4);
    m_blendButtons = new QButtonGroup(grid);
    m_blendButtons->setExclusive(true);
    int k = 0;
    for (BlendMode m : kBlendModes) {
        auto *b = new QToolButton;
        b->setText(blendModeName(m));
        b->setIcon(blendIcon(m));
        b->setIconSize(QSize(30, 18));
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setCheckable(true);
        b->setChecked(m == s.blend);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setStyleSheet(QStringLiteral("QToolButton { border:1px solid #34373c; border-radius:5px; padding:3px 6px; background:#222428; "
                                        "color:#c9ced4; text-align:left; }"
                                        "QToolButton:checked { background:#0b5c69; border-color:#2fa8b6; color:white; }"));
        m_blendButtons->addButton(b, int(m));
        gl->addWidget(b, k / 3, k % 3);
        ++k;
    }
    auto *blendLabel = new ResetLabel(QStringLiteral("Mode"), [this] {
        if (QAbstractButton *b = m_blendButtons ? m_blendButtons->button(int(BlendMode::Normal)) : nullptr) b->click();
    });
    mixForm->addRow(blendLabel, grid);
    m_animate->attach({blendLabel, grid}, {QStringLiteral("blend_mode")});
    // Toggled, not clicked: a keyboard or accessibility press sets it too. The layer's own mode (a refresh) is no edit
    connect(m_blendButtons, &QButtonGroup::idToggled, this, [this](int id, bool on) {
        if (!on) return;
        {
            Engine::Lock lk(&m_engine->mutex());
            const Layer *l = m_engine->layer(m_layer);
            if (!l || int(l->blend) == id) return;
        }
        setValue(QStringLiteral("blend_mode"), blendModeKey(BlendMode(id)), QStringLiteral("Change Blend Mode"));
        refreshStrip();
    });
    v->addWidget(mix);

    auto *matteBox = new QGroupBox(QStringLiteral("Track Matte"));
    auto *mv = new QVBoxLayout(matteBox);
    m_matte = new MattePanel(m_engine, m_undo, s.id, m_locked);
    connect(m_matte, &MattePanel::edited, this, [this] {
        refreshStrip();
        emit mappingChanged(); // the preview redraws
    });
    mv->addWidget(m_matte);
    v->addWidget(matteBox);

    auto *routes = new QGroupBox(QStringLiteral("Appears In"));
    auto *rv = new QVBoxLayout(routes);
    rv->addWidget(buildViewports(s));
    v->addWidget(routes);
    return g;
}

// The viewports it appears in: chosen at the top of the list (a group for everything inside it)
QWidget *LayerInspector::buildViewports(const LayerValues &s)
{
    // Viewports it appears in: chosen at the top of the list (a group for everything inside it)
    auto *routes = new QWidget;
    auto *rv = new QVBoxLayout(routes);
    rv->setContentsMargins(0, 0, 0, 0);
    rv->setSpacing(4);
    auto *intro = new QLabel(QStringLiteral("How much of it each viewport shows (0 hides it). A click on a name shows it fully."));
    intro->setWordWrap(true);
    intro->setStyleSheet("color:#888; font-size:11px;");
    rv->addWidget(intro);
    if (!s.routedBy.isEmpty()) {
        auto *note = new QLabel(QStringLiteral("Routed by its group “%1”.").arg(s.routedBy.toHtmlEscaped()));
        note->setStyleSheet("color:#999;");
        note->setWordWrap(true);
        rv->addWidget(note);
    }
    m_routeFields.clear();
    for (const auto &r : s.routes) {
        auto *row = new QWidget;
        auto *rl = new QHBoxLayout(row);
        rl->setContentsMargins(0, 0, 0, 0);
        auto *sl = new SliderField;
        auto *name = new ResetLabel(r.name, [sl] { // fully shown
            sl->setValue(100);
            emit sl->valueEdited(100);
        });
        name->setMinimumWidth(70);
        sl->setRange(0, 100);
        sl->setDecimals(0);
        sl->setSuffix(QStringLiteral(" %"));
        sl->setSingleStep(1);
        sl->setTicks(10);
        sl->setSnaps({0, 100});
        sl->setValue(r.opacity * 100);
        sl->setEnabled(s.routedBy.isEmpty());
        sl->setToolTip(QStringLiteral("How much of it the viewport “%1” shows (0 hides it)").arg(r.name));
        rl->addWidget(name);
        rl->addWidget(sl, 1);
        rv->addWidget(row);
        const quint64 vp = r.id;
        auto current = std::make_shared<float>(r.opacity);
        m_routeFields.push_back({r.id, sl, current});
        connect(sl, &SliderField::valueEdited, this, [this, vp, current, vname = r.name](double v) {
            if (m_engine->isLocked(m_layer)) return;
            const float after = float(v / 100.0);
            m_undo->push(new cmd::SetOpacityIn(m_engine, m_layerId, vp, *current, after,
                                               QStringLiteral("Opacity in %1").arg(vname)));
            *current = after;
            refreshStrip();
        });
    }
    return routes;
}


QWidget *LayerInspector::buildMapping(const LayerValues &s)
{
    auto *g = new QWidget; // titled by its sub-tab
    auto *v = new QVBoxLayout(g);

    {
        Engine::Lock lock(&m_engine->mutex());
        if (const auto *layer = m_engine->layer(m_engine->indexOfId(s.id))) {
            if (const auto *zone = m_engine->mappingZoneFor(*layer)) {
                auto *label = new QLabel(QStringLiteral("◈ Zone · %1").arg(zone->name));
                label->setTextFormat(Qt::PlainText);
                v->addWidget(label);
                auto *help = new QLabel(QStringLiteral("Edit the shared mapping from Layer › Zones › Edit Zone."));
                help->setWordWrap(true);
                v->addWidget(help);
                v->addStretch();
                return g;
            }
        }
    }

    // Position (its center, from the composition's) and size of the whole mapped layer, in composition pixels
    {
        const QSize comp = m_engine->compositionSize();
        auto *grid = new QGridLayout;
        grid->setHorizontalSpacing(6);
        auto spin = [](double lo, double hi, const QString &suffix, int decimals) {
            auto *b = new NumberBox;
            b->setRange(lo, hi);
            b->setDecimals(decimals);
            b->setSuffix(suffix);
            b->setKeyboardTracking(false);
            b->setAccelerated(true);
            return b;
        };
        // Their limits are the parameters' (Parameter.h)
        auto spinOf = [this, spin](const QString &path, const QString &suffix, int decimals) {
            const auto [lo, hi] = limitsOf(path, -100000, 100000);
            return spin(lo, hi, suffix, decimals);
        };
        m_posX = spinOf(QStringLiteral("position/x"), QStringLiteral(" px"), 1);
        m_posY = spinOf(QStringLiteral("position/y"), QStringLiteral(" px"), 1);
        const QString sx = s.isViewport ? QStringLiteral("width") : QStringLiteral("size/x");
        const QString sy = s.isViewport ? QStringLiteral("height") : QStringLiteral("size/y");
        m_scaleX = spinOf(sx, QStringLiteral(" px"), 1);
        m_scaleY = spinOf(sy, QStringLiteral(" px"), 1);
        m_rotation = spin(-360, 360, QStringLiteral("°"), 1);
        m_posX->setToolTip(QStringLiteral("Horizontal position of the layer's center, in pixels from the composition's center"));
        m_posY->setToolTip(QStringLiteral("Vertical position of the layer's center, in pixels from the composition's center (downwards)"));
        m_scaleX->setToolTip(s.isViewport ? QStringLiteral("Width of the region this viewport shows, in composition pixels")
                                          : QStringLiteral("Width of the layer, in composition pixels"));
        m_scaleY->setToolTip(s.isViewport ? QStringLiteral("Height of the region this viewport shows, in composition pixels")
                                          : QStringLiteral("Height of the layer, in composition pixels"));
        m_rotation->setToolTip(QStringLiteral("Rotation of the layer, in degrees"));
        auto *link = new QToolButton;
        link->setCheckable(true);
        link->setChecked(m_scaleLinked);
        link->setText(QStringLiteral("⛓"));
        link->setToolTip(QStringLiteral("Linked: width and height keep the aspect ratio. Click to unlink them."));
        link->setStyleSheet(QStringLiteral("QToolButton:checked { background:%1; color:%2; }")
                                .arg(theme::css(), theme::onAccent().name()));
        auto *posLabel = new ResetLabel(QStringLiteral("Position"), [this] {
            m_posX->setValue(0); // centered
            m_posY->setValue(0);
        });
        auto *scaleLabel = new ResetLabel(QStringLiteral("Size"), [this] {
            const QSize comp = m_engine->compositionSize();
            const bool linked = m_scaleLinked;
            m_scaleLinked = false;
            m_scaleX->setValue(comp.width()); // the whole composition
            m_scaleY->setValue(comp.height());
            m_scaleLinked = linked;
        });
        grid->addWidget(posLabel, 0, 0);
        grid->addWidget(axisLabel(QStringLiteral("X")), 0, 1);
        grid->addWidget(m_posX, 0, 2);
        grid->addWidget(axisLabel(QStringLiteral("Y")), 0, 4);
        grid->addWidget(m_posY, 0, 5);
        grid->addWidget(scaleLabel, 1, 0);
        grid->addWidget(axisLabel(QStringLiteral("W")), 1, 1);
        grid->addWidget(m_scaleX, 1, 2);
        grid->addWidget(link, 1, 3);
        grid->addWidget(axisLabel(QStringLiteral("H")), 1, 4);
        grid->addWidget(m_scaleY, 1, 5);
        {
            m_rotation->setWrapping(true);
            m_rotation->setRange(-180, 180);
            auto *rotLabel = new ResetLabel(QStringLiteral("Rotation"), [this] { m_rotation->setValue(0); });
            m_animate->attach(rotLabel, {"rotation"});
            grid->addWidget(rotLabel, 2, 0);
            grid->addWidget(m_rotation, 2, 2);
        }
        m_pivotX = spinOf(QStringLiteral("pivot/x"), QStringLiteral(" %"), 1);
        m_pivotY = spinOf(QStringLiteral("pivot/y"), QStringLiteral(" %"), 1);
        m_pivotX->setToolTip(QStringLiteral("Horizontal center of the rotation, in % of the layer (50: its middle)"));
        m_pivotY->setToolTip(QStringLiteral("Vertical center of the rotation, in % of the layer (50: its middle)"));
        auto *pivotLabel = new ResetLabel(QStringLiteral("Pivot"), [this] {
            editMapping(QStringLiteral("Pivot"), [](Mapping &m) {
                m.pivot = QPointF(0.5, 0.5); // the middle of the picture
                ++m.revision;
            });
            refreshSpatial();
        });
        grid->addWidget(pivotLabel, 3, 0);
        grid->addWidget(axisLabel(QStringLiteral("X")), 3, 1);
        grid->addWidget(m_pivotX, 3, 2);
        grid->addWidget(axisLabel(QStringLiteral("Y")), 3, 4);
        grid->addWidget(m_pivotY, 3, 5);
        {
            m_animate->attach(posLabel, {"position/x", "position/y"});
            m_animate->attach(m_posX, {"position/x"});
            m_animate->attach(m_posY, {"position/y"});
            m_animate->attach(scaleLabel, {sx, sy});
            m_animate->attach(m_scaleX, {sx});
            m_animate->attach(m_scaleY, {sy});
            m_animate->attach(m_rotation, {"rotation"});
            m_animate->attach(pivotLabel, {"pivot/x", "pivot/y"});
            m_animate->attach(m_pivotX, {"pivot/x"});
            m_animate->attach(m_pivotY, {"pivot/y"});
        }
        grid->setColumnStretch(2, 1);
        grid->setColumnStretch(5, 1);
        v->addLayout(grid);
        refreshSpatial();
        // The fields are the mapping's own values (as its parameters show them: position and pivot in composition
        // pixels, the size in % of the composition, or in pixels for a viewport, the rotation in degrees)
        if (m_rotation) {
            connect(m_rotation, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double deg) {
                editMapping(QStringLiteral("Rotation"), [&](Mapping &m) {
                    m.rotation = deg;
                    ++m.revision;
                }, true);
                refreshSpatial();
            });
        }

        connect(link, &QToolButton::toggled, this, [this](bool on) { m_scaleLinked = on; });
        auto setPivot = [this](bool x, double v) {
            editMapping(QStringLiteral("Pivot"), [&](Mapping &m) {
                (x ? m.pivot.rx() : m.pivot.ry()) = v / 100.0;
                ++m.revision;
            }, true);
        };
        connect(m_pivotX, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [setPivot](double v) { setPivot(true, v); });
        connect(m_pivotY, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [setPivot](double v) { setPivot(false, v); });
        auto setPosition = [this](bool x, double v) {
            const QSize comp = m_engine->compositionSize();
            editMapping(QStringLiteral("Position"), [&](Mapping &m) {
                (x ? m.position.rx() : m.position.ry()) = 0.5 + v / (x ? comp.width() : comp.height());
                ++m.revision;
            }, true);
        };
        connect(m_posX, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [setPosition](double v) { setPosition(true, v); });
        connect(m_posY, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [setPosition](double v) { setPosition(false, v); });
        auto scale = [this](double sx, double sy, bool fromX) {
            const QSize comp = m_engine->compositionSize(); // the mapping holds fractions of it
            editMapping(QStringLiteral("Size"), [&](Mapping &m) {
                double w = sx / comp.width(), h = sy / comp.height();
                const QSizeF was = m.size;
                if (m_scaleLinked) { // the other side follows, keeping the aspect ratio
                    if (fromX && std::abs(was.width()) > 1e-12) h = was.height() * w / was.width();
                    if (!fromX && std::abs(was.height()) > 1e-12) w = was.width() * h / was.height();
                } else if (fromX) {
                    h = was.height();
                } else {
                    w = was.width();
                }
                const double least = 1.0 / std::max(1, std::min(comp.width(), comp.height()));
                m.size = QSizeF(std::max(least, w), std::max(least, h));
                ++m.revision;
            }, true);
            refreshSpatial();
        };
        connect(m_scaleX, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [scale, this](double x) { scale(x, m_scaleY->value(), true); });
        connect(m_scaleY, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                [scale, this](double y) { scale(m_scaleX->value(), y, false); });
    }

    if (s.isViewport) {
        // A viewport is a rectangle of the composition: no corners, no mesh (the projector's warp comes later)
        auto *actions = new QHBoxLayout;
        auto *pixels = new QPushButton(QStringLiteral("Pixel for Pixel"));
        pixels->setToolTip(QStringLiteral("One viewport pixel for one composition pixel: the region takes the "
                                          "viewport's size, around its center"));
        auto *whole = new QPushButton(QStringLiteral("Whole Composition"));
        actions->addWidget(pixels);
        actions->addWidget(whole);
        actions->addStretch();
        v->addLayout(actions);
        auto *hint = new QLabel(QStringLiteral("The region of the composition this viewport shows. "
                                               "In the preview, drag its frame to move it."));
        hint->setWordWrap(true);
        hint->setStyleSheet("color:#888; font-size:11px;");
        v->addWidget(hint);
        const QSize vs = s.vpSize;
        connect(pixels, &QPushButton::clicked, this, [this, vs] {
            const QSize c = m_engine->compositionSize();
            editMapping(QStringLiteral("Pixel for Pixel"), [&](Mapping &m) {
                Mapping::Rect r = m.rect(c);
                r.w = vs.width();
                r.h = vs.height();
                m.setRect(r, c);
            });
            refreshSpatial();
        });
        connect(whole, &QPushButton::clicked, this, [this] {
            editMapping(QStringLiteral("Whole Composition"), [](Mapping &m) { m.resetCorners(); });
            refreshSpatial();
        });

        // What the projector shows: flipped across (flip) or upside down (flop)
        auto *flips = new QHBoxLayout;
        flips->addWidget(new QLabel(QStringLiteral("Output")));
        auto flipButton = [&](const QString &text, const QString &tip, const QString &path, bool on) {
            auto *b = new QToolButton;
            b->setText(text);
            b->setToolTip(tip);
            b->setCheckable(true);
            b->setChecked(on);
            b->setStyleSheet(QStringLiteral("QToolButton:checked { background:%1; color:%2; }")
                                 .arg(theme::css(), theme::onAccent().name()));
            m_animate->attach(b, {path});
            connect(b, &QToolButton::toggled, this, [this, path, text](bool checked) {
                cmd::setValue(m_undo, m_engine, m_layerId, path, checked, text);
            });
            flips->addWidget(b);
            return b;
        };
        {
            Engine::Lock lock(&m_engine->mutex());
            const Layer *l = m_engine->layer(m_layer);
            m_flipX = flipButton(QStringLiteral("Flip ↔"), QStringLiteral("Mirror the output left to right (a projector seen from behind)"),
                                 QStringLiteral("flip/x"), l && l->flipX);
            m_flipY = flipButton(QStringLiteral("Flop ↕"), QStringLiteral("Turn the output upside down (a projector hung from the ceiling)"),
                                 QStringLiteral("flip/y"), l && l->flipY);
        }
        flips->addStretch();
        v->addLayout(flips);

        // Warp: the output's picture pulled by its corners or by a mesh of points, dragged in a view of the viewport
        auto *warp = new pxs::FoldBox(QStringLiteral("Warp"), true);
        auto *wl = new QVBoxLayout(warp);
        auto *wmode = new QHBoxLayout;
        auto *off = new QRadioButton(QStringLiteral("Off"));
        auto *wcorners = new QRadioButton(QStringLiteral("Corners"));
        auto *wmesh = new QRadioButton(QStringLiteral("Mesh"));
        auto *wgroup = new QButtonGroup(warp);
        wgroup->addButton(off, 0);
        wgroup->addButton(wcorners, 1);
        wgroup->addButton(wmesh, 2);
        int editing = 0, wc = 4, wr = 4;
        {
            Engine::Lock lock(&m_engine->mutex());
            if (const Layer *l = m_engine->layer(m_layer)) {
                editing = l->warpEdit;
                wc = l->warp.cols;
                wr = l->warp.rows;
            }
        }
        (editing == 2 ? wmesh : editing == 1 ? wcorners : off)->setChecked(true);
        auto warpSummary = [warp](int mode, int cols, int rows) {
            setFoldSummary(warp, mode == 2 ? QStringLiteral("Mesh %1 × %2").arg(cols).arg(rows)
                                 : mode == 1 ? QStringLiteral("Corner pin") : QStringLiteral("Not edited"));
        };
        warpSummary(editing, wc, wr);
        off->setToolTip(QStringLiteral("The warp is applied but not draggable in the views"));
        wcorners->setToolTip(QStringLiteral("Drag the four corners of the output in a view of this viewport"));
        wmesh->setToolTip(QStringLiteral("Drag the points of a mesh over the output in a view of this viewport"));
        wmode->addWidget(off);
        wmode->addWidget(wcorners);
        wmode->addWidget(wmesh);
        wmode->addStretch();
        auto *wcols = new IntBox, *wrows = new IntBox;
        wcols->setRange(2, 32);
        wrows->setRange(2, 32);
        wcols->setValue(wc);
        wrows->setValue(wr);
        wcols->setToolTip(QStringLiteral("Point columns"));
        wrows->setToolTip(QStringLiteral("Point rows"));
        auto *wapply = new QPushButton(QStringLiteral("Apply"));
        wapply->setToolTip(QStringLiteral("Change the mesh density (clears the mesh)"));
        auto *wflat = new QPushButton(QStringLiteral("Flatten"));
        wflat->setToolTip(QStringLiteral("Corners and mesh back to the whole, upright frame"));
        wmode->addWidget(wcols);
        wmode->addWidget(new QLabel(QStringLiteral("×")));
        wmode->addWidget(wrows);
        wmode->addWidget(wapply);
        wmode->addWidget(wflat);
        wl->addLayout(wmode);
        auto *whint = new QLabel(QStringLiteral("In a view of this viewport: drag a point. The ✛ Cross over the views shows on the "
                                                "output where the pointer is."));
        whint->setWordWrap(true);
        whint->setStyleSheet("color:#888; font-size:11px;");
        wl->addWidget(whint);
        v->addWidget(warp);
        connect(wgroup, &QButtonGroup::idClicked, this, [this, warpSummary, wcols, wrows](int id) {
            {
                Engine::Lock lock(&m_engine->mutex());
                if (Layer *l = m_engine->layer(m_layer)) l->warpEdit = id;
            }
            warpSummary(id, wcols->value(), wrows->value());
            emit mappingChanged();
        });
        connect(wapply, &QPushButton::clicked, this, [this, wcols, wrows] {
            const int c = wcols->value(), r = wrows->value();
            editWarp(QStringLiteral("Warp Mesh Density"), [c, r](Mapping &m) { m.resetMesh(c, r); });
        });
        connect(wflat, &QPushButton::clicked, this, [this] {
            editWarp(QStringLiteral("Flatten Warp"), [](Mapping &m) {
                m.resetCorners();
                m.resetMesh(m.cols, m.rows);
            });
        });

        // Soft edge: the ramp that blends this output into its neighbour's, in pixels of this output, and its curve
        auto *soft = new pxs::FoldBox(QStringLiteral("Soft Edge"), true);
        auto *sg = new QGridLayout(soft);
        sg->setHorizontalSpacing(6);
        sg->addWidget(new QLabel(QStringLiteral("Width")), 0, 1);
        sg->addWidget(new QLabel(QStringLiteral("Curve")), 0, 2);
        static const char *const kSides[] = {"left", "right", "top", "bottom"};
        static const char *const kNames[] = {"Left", "Right", "Top", "Bottom"};
        auto numberOf = [&](const QString &path, const QString &suffix, int decimals, double step, const QString &tip) {
            auto *b = new NumberBox;
            const auto [lo, hi] = limitsOf(path, 0, 100000);
            b->setRange(path.endsWith("width") ? 0 : lo, path.endsWith("width") ? 100000 : hi);
            b->setDecimals(decimals);
            b->setSingleStep(step);
            b->setSuffix(suffix);
            b->setKeyboardTracking(false);
            b->setAccelerated(true);
            b->setToolTip(tip);
            b->setValue(m_engine->parameterValue(m_layerId, path).toDouble());
            m_animate->attach(b, {path});
            connect(b, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, path](double value) {
                cmd::setValue(m_undo, m_engine, m_layerId, path, value, QStringLiteral("Soft Edge"));
            });
            return b;
        };
        for (int k = 0; k < 4; ++k) {
            const QString base = QStringLiteral("soft_edge/%1/").arg(QLatin1String(kSides[k]));
            sg->addWidget(new QLabel(QLatin1String(kNames[k])), k + 1, 0);
            m_softWidth[k] = numberOf(base + QStringLiteral("width"), QStringLiteral(" px"), 0, 1,
                                      QStringLiteral("Length of the ramp from this side, in pixels of the output (0: none). "
                                                     "Set it to the overlap with the next projector."));
            m_softCurve[k] = numberOf(base + QStringLiteral("curve"), QString(), 2, 0.05,
                                      QStringLiteral("How the ramp bends, in linear light: 2 is Bourke's (two overlapping ramps "
                                                     "with the same curve add up to one); lower is lighter, higher darker."));
            sg->addWidget(m_softWidth[k], k + 1, 1);
            sg->addWidget(m_softCurve[k], k + 1, 2);
        }
        sg->addWidget(new QLabel(QStringLiteral("Gamma")), 5, 0);
        m_softGamma = numberOf(QStringLiteral("soft_edge/gamma"), QString(), 2, 0.05,
                               QStringLiteral("The projectors' gamma (2.2 for most): the ramp is made in linear light, then encoded with it."));
        sg->addWidget(m_softGamma, 5, 1);
        sg->addWidget(new QLabel(QStringLiteral("Black")), 6, 0);
        m_softBlack = numberOf(QStringLiteral("soft_edge/black"), QStringLiteral(" %"), 1, 0.1,
                               QStringLiteral("Black level: the overlap, lit by two projectors, has a brighter black. The black outside it "
                                              "is lifted by this much (in % of white) to match. Set it with the Black guide."));
        sg->addWidget(m_softBlack, 6, 1);
        // Its summary: the sides that have a ramp
        auto softSummary = [this, soft] {
            static const char *const kShort[] = {"left", "right", "top", "bottom"};
            QStringList sides;
            for (int k = 0; k < 4; ++k)
                if (m_softWidth[k] && m_softWidth[k]->value() > 0) sides << QLatin1String(kShort[k]);
            setFoldSummary(soft, sides.isEmpty() ? QStringLiteral("none") : sides.size() == 4 ? QStringLiteral("all sides") : sides.join(QStringLiteral(", ")));
        };
        softSummary();
        for (int k = 0; k < 4; ++k) connect(m_softWidth[k], qOverload<double>(&QDoubleSpinBox::valueChanged), soft, softSummary);
        // The blend guide: what the output shows to line the projectors up (never saved)
        sg->addWidget(new QLabel(QStringLiteral("Guide")), 7, 0);
        m_guideMode = new QComboBox;
        m_guideMode->addItems({QStringLiteral("Off"), QStringLiteral("Pattern"), QStringLiteral("White"), QStringLiteral("Grey"),
                               QStringLiteral("Black")});
        m_guideMode->setToolTip(QStringLiteral("Replaces the output with a guide to line up this projector with its neighbours (not saved).\n"
                                               "Pattern: the overlap in this viewport's color, a grid, the ends of the ramps, the diagonals: where two "
                                               "projectors line up their colors make one white band and the grid runs through both.\n"
                                               "White, Grey, Black: uniform fields to judge the curve, the gamma and the black level."));
        auto *guideColor = new QPushButton(QStringLiteral("Color"));
        guideColor->setToolTip(QStringLiteral("This viewport's color in the Pattern: give neighbours colors that complete each other (red and cyan)"));
        auto paintColor = [guideColor](double r, double g, double b) {
            const QColor c = QColor::fromRgbF(r, g, b);
            guideColor->setStyleSheet(QStringLiteral("QPushButton { background:%1; color:%2; }")
                                          .arg(c.name(), c.lightnessF() > 0.55 ? QStringLiteral("#000") : QStringLiteral("#fff")));
        };
        m_guideOnly = new QCheckBox(QStringLiteral("Overlap only"));
        m_guideOnly->setToolTip(QStringLiteral("Black everywhere but the overlap: set one projector at a time"));
        m_guideRamp = new QCheckBox(QStringLiteral("Ramp"));
        m_guideRamp->setToolTip(QStringLiteral("The guide through the soft edge's ramp, as the projector throws it. Off: the guide whole"));
        {
            Engine::Lock lock(&m_engine->mutex());
            if (const Layer *l = m_engine->layer(m_layer)) {
                m_guideMode->setCurrentIndex(l->guideMode);
                m_guideOnly->setChecked(l->guideOnly);
                m_guideRamp->setChecked(l->guideRamp);
                paintColor(l->guideColor[0], l->guideColor[1], l->guideColor[2]);
            }
        }
        sg->addWidget(m_guideMode, 7, 1);
        sg->addWidget(guideColor, 7, 2);
        sg->addWidget(m_guideOnly, 8, 1);
        sg->addWidget(m_guideRamp, 8, 2);
        auto applyGuide = [this] {
            m_engine->setBlendGuide(m_layerId, m_guideMode->currentIndex(), m_guideOnly->isChecked(), m_guideRamp->isChecked());
            emit mappingChanged();
        };
        connect(m_guideMode, qOverload<int>(&QComboBox::activated), this, [applyGuide](int) { applyGuide(); });
        connect(m_guideOnly, &QCheckBox::toggled, this, [applyGuide](bool) { applyGuide(); });
        connect(m_guideRamp, &QCheckBox::toggled, this, [applyGuide](bool) { applyGuide(); });
        connect(guideColor, &QPushButton::clicked, this, [this, paintColor] {
            QColor was;
            {
                Engine::Lock lock(&m_engine->mutex());
                const Layer *l = m_engine->layer(m_layer);
                if (!l) return;
                was = QColor::fromRgbF(l->guideColor[0], l->guideColor[1], l->guideColor[2]);
            }
            const QColor picked = QColorDialog::getColor(was, this, QStringLiteral("Guide color"));
            if (!picked.isValid()) return;
            cmd::setValues(m_undo, m_engine, m_layerId,
                           {{"soft_edge/guide/r", picked.redF()}, {"soft_edge/guide/g", picked.greenF()}, {"soft_edge/guide/b", picked.blueF()}},
                           QStringLiteral("Guide Color"));
            paintColor(picked.redF(), picked.greenF(), picked.blueF());
        });
        sg->setColumnStretch(1, 1);
        sg->setColumnStretch(2, 1);
        v->addWidget(soft);
        v->addStretch();
        return g;
    }

    auto *modeRow = new QHBoxLayout;
    auto *corners = new QRadioButton(QStringLiteral("Corners"));
    auto *mesh = new QRadioButton(QStringLiteral("Mesh"));
    (s.meshMode ? mesh : corners)->setChecked(true);
    auto *modes = new QButtonGroup(g);
    modes->addButton(corners, 0);
    modes->addButton(mesh, 1);
    auto *cols = new IntBox, *rows = new IntBox;
    cols->setRange(2, 32);
    rows->setRange(2, 32);
    cols->setValue(s.cols);
    rows->setValue(s.rows);
    cols->setToolTip(QStringLiteral("Point columns"));
    rows->setToolTip(QStringLiteral("Point rows"));
    auto *apply = new QPushButton(QStringLiteral("Apply"));
    apply->setToolTip(QStringLiteral("Change the mesh density (resets the warp)"));
    modeRow->addWidget(corners);
    modeRow->addWidget(mesh);
    modeRow->addStretch();
    modeRow->addWidget(cols);
    modeRow->addWidget(new QLabel(QStringLiteral("×")));
    modeRow->addWidget(rows);
    modeRow->addWidget(apply);
    v->addLayout(modeRow);

    auto *actions = new QHBoxLayout;
    auto *full = new QPushButton(QStringLiteral("Full Frame"));
    auto *ratio = new QPushButton(QStringLiteral("Source Aspect"));
    auto *resetMesh = new QPushButton(QStringLiteral("Flatten Mesh"));
    actions->addWidget(full);
    actions->addWidget(ratio);
    actions->addWidget(resetMesh);
    v->addLayout(actions);

    // The view's keys: behind a "?" (its tip), no longer a paragraph always shown
    auto *hint = new QLabel(QStringLiteral("?"));
    hint->setObjectName(QStringLiteral("spatialHelp"));
    hint->setAlignment(Qt::AlignCenter);
    hint->setFixedSize(18, 18);
    hint->setCursor(Qt::WhatsThisCursor);
    hint->setStyleSheet("color:#a4a4ae; border:1px solid #4a4a52; border-radius:9px; font-size:10px;");
    hint->setToolTip(QStringLiteral("Drag: move · Shift: fine · Arrows: 1 px (Shift: 10 px) · Tab: next handle · Esc: deselect\n"
                                    "Several points: Ctrl/⌘+click to add, Ctrl/⌘+drag a rectangle, Ctrl/⌘+A for all; "
                                    "they move together.\n"
                                    "Preview: mouse wheel or pinch to zoom (finer moves), middle button or Alt/⌥ + drag to pan, "
                                    "Fit to see everything."));
    actions->addStretch();
    actions->addWidget(hint);

    connect(modes, &QButtonGroup::idClicked, this, [this](int id) {
        editMapping(id == 1 ? QStringLiteral("Mesh Mode") : QStringLiteral("Corners Mode"),
                    [id](Mapping &m) { m.meshMode = id == 1; });
    });
    connect(apply, &QPushButton::clicked, this, [this, cols, rows] {
        const int c = cols->value(), r = rows->value(); // read before the question: rebuilt meanwhile, they are gone
        const quint64 layer = m_layerId;
        bool deformed = false;
        for (const QPointF &o : cmd::SetMapping::read(m_engine, m_layer).offsets) deformed |= !o.isNull();
        if (deformed && QMessageBox::question(this, QStringLiteral("Mesh"),
                                              QStringLiteral("Changing the density clears the current warp "
                                                             "(undoable with Ctrl+Z). Continue?"))
                            != QMessageBox::Yes)
            return;
        if (m_layerId != layer) return; // another layer shown meanwhile
        editMapping(QStringLiteral("Mesh Density"), [c, r](Mapping &m) {
            m.resetMesh(c, r);
            m.meshMode = true;
        });
        rebuild();
    });
    connect(full, &QPushButton::clicked, this,
            [this] { editMapping(QStringLiteral("Full Frame"), [](Mapping &m) { m.resetCorners(); }); });
    connect(ratio, &QPushButton::clicked, this, [this] {
        int sw, sh;
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *ly = m_engine->layer(m_layer);
            if (!ly) return;
            sw = ly->sourceWidth();
            sh = ly->sourceHeight();
        }
        if (sh <= 0) return;
        const QSize c = m_engine->compositionSize();
        editMapping(QStringLiteral("Source Aspect"),
                    [=](Mapping &m) { m.fitAspect(double(sw) / sh, double(c.width()) / c.height()); });
    });
    connect(resetMesh, &QPushButton::clicked, this, [this] {
        editMapping(QStringLiteral("Flatten Mesh"), [](Mapping &m) { m.resetMesh(m.cols, m.rows); });
    });

    return g;
}

QWidget *LayerInspector::buildEffects(const LayerValues &s)
{
    auto *panel = new FxChainPanel(QStringLiteral("FX")); // titled by its sub-tab

    // General switch of the chain
    auto *all = panel->masterSwitch();
    all->hide(); // switched by the page's title (and ⌥-click on its icon)
    m_animate->attach(all, {QStringLiteral("fx/enable")});
    all->setChecked(s.effectsEnabled);
    connect(all, &QCheckBox::toggled, this, [this](bool on) {
        setValue(QStringLiteral("fx/enable"), on, QStringLiteral("Enable / Disable FX"));
        emit layerChanged();
    });

    panel->addButton()->setToolTip(QStringLiteral("Search the ISF library and add an FX to the chain"));
    connect(panel, &FxChainPanel::addRequested, this, [this](QWidget *anchor) {
        QList<SearchPicker::Item> items;
        for (const IsfEntry &e : m_engine->library().filters())
            items.append({e.name, e.categories.value(0), e.description, e.path});
        auto *picker = new SearchPicker(items, this);
        connect(picker, &SearchPicker::picked, this, [this](const QString &p) {
            if (m_engine->isLocked(m_layer)) return;
            const QJsonArray before = m_engine->effectsJson(m_layer);
            const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(m_layer));
            QString err;
            const int fx = m_engine->addEffect(m_layer, p, &err);
            if (fx < 0) { // refused: the chain is unchanged, nothing to undo
                QMessageBox::warning(this, QStringLiteral("Effect"),
                                     QFileInfo(p).fileName() + QStringLiteral(": ") + err.section('\n', 0, 0));
                return;
            }
            m_selectedEffect = fx;
            m_undo->push(new cmd::SetEffects(m_engine, m_layer, before,
                                             QStringLiteral("Add FX %1").arg(QFileInfo(p).completeBaseName()), beforeAnimations));
            QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
        });
        picker->popup(anchor->mapToGlobal(QPoint(0, anchor->height())));
    });
    auto *rescan = toolButton(QStringLiteral("↻"), QStringLiteral("Rescan ISF Library (shaders added in the Finder)"));
    connect(rescan, &QToolButton::clicked, this, &LayerInspector::rescanLibraryRequested);
    panel->addLeading(rescan);
    auto *reload = toolButton(QStringLiteral("⟳"), QStringLiteral("Reload shader from disk"));
    panel->addTrailing(reload);

    std::vector<FxChainPanel::Row> rows;
    for (const auto &fx : s.effects) {
        FxChainPanel::Row row;
        row.label = fx.name;
        row.enabled = fx.enabled;
        row.warning = !fx.valid;
        row.maskOnly = fx.maskOnly;
        rows.push_back(row);
    }
    const int count = int(rows.size());
    m_selectedEffect = count ? std::clamp(m_selectedEffect, 0, count - 1) : 0;
    panel->setRows(rows, m_selectedEffect, s.effectsEnabled);
    reload->setEnabled(count > 0);
    if (!count) return panel;

    connect(panel, &FxChainPanel::toggled, this, [this](int r, bool on) {
        editEffects(on ? QStringLiteral("Enable FX") : QStringLiteral("Disable FX"), [this, r, on] {
            Engine::Lock lk(&m_engine->mutex());
            Layer *ly = m_engine->layer(m_layer);
            if (ly && r >= 0 && r < int(ly->effects.size())) ly->effects[size_t(r)]->enabled = on;
        });
    });
    connect(panel, &FxChainPanel::currentChanged, this, [this](int r) {
        if (r != m_selectedEffect) {
            m_selectedEffect = r;
            showEffectParams();
        }
    });
    connect(panel, &FxChainPanel::removeRequested, this, [this](int) {
        editEffects(QStringLiteral("Remove FX"), [this] { m_engine->removeEffect(m_layer, m_selectedEffect); });
        rebuild();
    });
    connect(panel, &FxChainPanel::moveRequested, this, [this](int from, int to) {
        editEffects(QStringLiteral("Reorder FX"), [this, from, to] { m_engine->moveEffect(m_layer, from, to); });
        m_selectedEffect = to;
        rebuild();
    });
    connect(reload, &QToolButton::clicked, this, [this] {
        IsfInstance *fx;
        {
            Engine::Lock lk(&m_engine->mutex());
            fx = cmd::resolveIsf(m_engine, m_layer, m_selectedEffect);
        }
        m_engine->reloadIsf(fx);
        rebuild();
    });

    // Each FX's speed, mask and channels on its row
    m_fxSpeeds.clear();
    for (int k = 0; k < count; ++k) panel->setRowWidget(k, effectRowControls(k, panel));
    lockInputs(panel->list(), m_locked);

    // Parameters of the selected effect: their own container, refilled in place
    m_fxDetail = panel->detail();
    showEffectParams();
    return panel;
}

void LayerInspector::showEffectParams()
{
    if (!m_fxDetail) return;
    auto *lay = static_cast<QVBoxLayout *>(m_fxDetail->layout());
    clearLayout(lay);
    QString error;
    bool valid = false;
    {
        Engine::Lock lk(&m_engine->mutex());
        Layer *l = m_engine->layer(m_layer);
        if (!l || l->effects.empty()) return;
        m_selectedEffect = std::clamp(m_selectedEffect, 0, int(l->effects.size()) - 1);
        const IsfInstance *fx = l->effects[size_t(m_selectedEffect)].get();
        error = fx->error();
        valid = fx->isValid();
    }
    // Its name, speed, mask and channels are on its row of the list: here, its own parameters only
    if (!error.isEmpty()) lay->addWidget(errorLabel(error));
    if (valid) {
        auto *params = new ParamPanel(m_engine, m_undo, m_layer, m_selectedEffect, ParamPanel::NoSpeed);
        params->setCoTargets(coTargets());
        m_effectParams = params;
        params->attachAnimate(m_animate);
        connect(params, &ParamPanel::rebuildRequested, this, &LayerInspector::rebuild, Qt::QueuedConnection);
        lay->addWidget(params);
    }
    lockInputs(m_fxDetail, m_locked);
}

// An FX's row controls: its speed (dragged sideways), its mask (a chip that opens its settings) and its channels
QWidget *LayerInspector::effectRowControls(int k, FxChainPanel *panel)
{
    bool valid = false, usesTime = false, invert = false, maskOnly = false;
    quint64 maskId = 0, selfId = 0;
    int maskStage = -1;
    QString maskName;
    std::vector<std::pair<quint64, QString>> masks; // layers that can mask it (no viewport, no feedback)
    QHash<quint64, QStringList> stagesOf;           // each one's effects, by name (its stages after them)
    QStringList ownEffects;                         // this layer's effects above this one
    {
        Engine::Lock lk(&m_engine->mutex());
        Layer *l = m_engine->layer(m_layer);
        if (!l || k >= int(l->effects.size())) return new QWidget;
        const IsfInstance *fx = l->effects[size_t(k)].get();
        valid = fx->isValid();
        usesTime = fx->usesTime();
        maskId = fx->maskLayer;
        invert = fx->maskInvert;
        maskStage = fx->maskStage;
        maskOnly = fx->maskOnly;
        selfId = l->id;
        for (int e = 0; e < k; ++e) ownEffects << l->effects[size_t(e)]->name();
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *o = m_engine->layer(i);
            if (!o || o->isViewport || o->id == selfId || m_engine->layerDependsOn(o->id, selfId)) continue;
            masks.push_back({o->id, o->isGroup ? o->name + QStringLiteral(" (group)") : o->name});
            for (const auto &e : o->effects) stagesOf[o->id] << e->name();
            if (o->id == maskId) maskName = o->name;
        }
        if (maskId == selfId) maskName = QStringLiteral("Self");
        else if (maskId && maskName.isEmpty()) maskName = QStringLiteral("(gone)");
    }
    auto *box = new QWidget;
    auto *h = new QHBoxLayout(box);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(6);
    const QString prefix = m_engine->shaderPrefix(m_layerId, k);

    // ∿ when one of its numbers is animated: a click opens that animation (the layer's own, or the timeline). Its speed
    // is that animation's, not the FX's
    QString localPath;
    quint64 timeline = 0;
    QStringList driven;
    for (const Animation &a : m_engine->layerAnims(m_layerId))
        for (const AnimTrack &t : a.tracks)
            if (t.param.startsWith(prefix)) {
                if (localPath.isEmpty()) localPath = t.param;
                driven << paramanim::label(m_engine, m_layerId, t.param);
            }
    for (int i = 0; i < m_engine->animationCount(); ++i) {
        const Animation a = m_engine->animation(i);
        for (const AnimTrack &t : a.tracks)
            if (t.layer == m_layerId && t.param.startsWith(prefix)) {
                if (!timeline) timeline = a.id;
                driven << QStringLiteral("%1 (%2)").arg(paramanim::label(m_engine, m_layerId, t.param), a.name);
            }
    }
    auto *animated = new QToolButton;
    animated->setObjectName(QStringLiteral("fxAnimated"));
    animated->setText(QStringLiteral("∿"));
    animated->setAutoRaise(true);
    // The amber of the animations (their current-value badge), readable on a selected row as on the others
    animated->setStyleSheet(QStringLiteral("QToolButton { color:#e0a030; font-size:15px; font-weight:bold; padding:0 2px; border:none; }"));
    animated->setToolTip(QStringLiteral("Animated: %1\nClick to open its animation (its speed is set there)")
                             .arg(driven.join(QStringLiteral(", "))));
    connect(animated, &QToolButton::clicked, this, [this, localPath, timeline] {
        if (!localPath.isEmpty()) showAnimation(localPath);
        else if (timeline) emit timelineRequested(timeline);
    });
    QSizePolicy keep = animated->sizePolicy();
    keep.setRetainSizeWhenHidden(true); // the rows' controls stay in columns
    animated->setSizePolicy(keep);
    h->addWidget(animated);
    animated->setVisible(!driven.isEmpty()); // once in the row (shown alone, it would be a window)

    // Speed: the pace of its TIME, a number dragged sideways. Only for a shader that reads TIME (a place kept otherwise)
    if (valid) {
        const QString path = prefix + QStringLiteral("speed");
        auto *speed = new NumberBox;
        speed->setObjectName(QStringLiteral("fxSpeed"));
        speed->setRange(0, 10);
        speed->setDecimals(2);
        speed->setSingleStep(0.05);
        speed->setPrefix(QStringLiteral("×"));
        speed->setValue(m_engine->parameterValue(m_layerId, path).toDouble(1.0));
        speed->setToolTip(QStringLiteral("Speed of the FX's time (1 = normal, 0 = stopped): drag sideways"));
        auto tint = [speed] {
            speed->setStyleSheet(std::abs(speed->value() - 1) > 1e-6 ? QStringLiteral("color:#ffd27a;") : QString());
        };
        tint();
        connect(speed, &QDoubleSpinBox::valueChanged, this, [this, path, tint](double x) {
            setValue(path, x, QStringLiteral("Change Speed"));
            tint();
        });
        h->addWidget(speed);
        if (usesTime) {
            m_animate->attach(speed, {path});
            m_fxSpeeds.push_back({speed, path});
        } else {
            QSizePolicy hold = speed->sizePolicy();
            hold.setRetainSizeWhenHidden(true);
            speed->setSizePolicy(hold);
            speed->setVisible(false);
        }
    }

    // Mix: how much of the effect goes on (1: all of it, 0: the picture it was given), dragged sideways
    if (valid) {
        const QString path = prefix + QStringLiteral("mix");
        auto *mix = new NumberBox;
        mix->setObjectName(QStringLiteral("fxMix"));
        mix->setRange(0, 1);
        mix->setDecimals(2);
        mix->setSingleStep(0.01);
        mix->setPrefix(QStringLiteral("Mix "));
        mix->setValue(m_engine->parameterValue(m_layerId, path).toDouble(1.0));
        mix->setToolTip(QStringLiteral("How much of the FX goes on: 1 = all of it, 0 = the picture it was given (drag sideways)"));
        auto tint = [mix] { mix->setStyleSheet(mix->value() < 1 - 1e-6 ? QStringLiteral("color:#ffd27a;") : QString()); };
        tint();
        connect(mix, &QDoubleSpinBox::valueChanged, this, [this, path, tint](double x) {
            setValue(path, x, QStringLiteral("Change FX Mix"));
            tint();
        });
        m_animate->attach(mix, {path});
        h->addWidget(mix);
    }

    // Mask thumbnail and source name, with reversed luminance when inverted.
    auto *mask = new QToolButton;
    mask->setObjectName(QStringLiteral("fxMask"));
    mask->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    mask->setIconSize(QSize(20, 20));
    mask->setMaximumWidth(110);
    auto label = [mask](const QString &name, bool inverted) {
        const bool assigned = !name.isEmpty();
        mask->setIcon(fxMaskIcon(assigned, assigned && inverted));
        mask->setText(assigned ? name : QStringLiteral("Mask"));
        const QString status = !assigned ? QStringLiteral("FX Mask · None")
            : inverted ? QStringLiteral("FX Mask · %1 (inverted)").arg(name)
                       : QStringLiteral("FX Mask · %1").arg(name);
        mask->setAccessibleName(status);
        mask->setToolTip(status + QStringLiteral("\nChoose where this effect applies. White reveals the effect."));
        mask->setStyleSheet(QStringLiteral(
            "QToolButton { color:#f4f4f6; background:#25252a; border:1px solid %1; border-radius:4px; padding:0 5px; }"
            "QToolButton:hover, QToolButton:focus { background:#38383f; border-color:#d2d2da; }"
            "QToolButton:pressed { background:#18181d; }"
            "QToolButton:disabled { color:#81818b; border-color:#4c4c55; }")
            .arg(assigned ? theme::accent().name() : QStringLiteral("#62626e")));
    };
    label(maskName, invert);
    h->addWidget(mask);
    connect(mask, &QToolButton::clicked, this, [this, mask, label, masks, stagesOf, ownEffects, selfId, maskId, maskStage,
                                                 invert, maskOnly, valid, prefix, panel, k] {
        auto *pop = new QFrame(mask, Qt::Popup);
        pop->setAttribute(Qt::WA_DeleteOnClose);
        pop->setObjectName(QStringLiteral("fxMaskPopup"));
        pop->setFrameShape(QFrame::StyledPanel);
        auto *f = new QFormLayout(pop);
        auto *pick = new QComboBox;
        pick->setObjectName(QStringLiteral("fxMaskLayer"));
        pick->setProperty("layerChoice", true); // its layers shown with their picture
        pick->addItem(QStringLiteral("None — everywhere"), QVariant(qulonglong(0)));
        pick->addItem(QStringLiteral("This layer"), QVariant(qulonglong(selfId)));
        int current = maskId == selfId ? 1 : 0;
        for (const auto &[id, n] : masks) {
            pick->addItem(n, QVariant(qulonglong(id)));
            if (id == maskId) current = pick->count() - 1;
        }
        if (maskId && current == 0) { // a mask that cannot be chosen any more (gone): shown, not chosen
            pick->addItem(QStringLiteral("(gone)"), QVariant(qulonglong(maskId)));
            current = pick->count() - 1;
        }
        pick->setCurrentIndex(current);
        f->addRow(QStringLiteral("Mask"), pick);
        // Its stage: the mask layer's source, its picture after one of its FX, or its final picture (this layer: above
        // this FX only)
        auto *stage = new QComboBox;
        stage->setObjectName(QStringLiteral("fxMaskStage"));
        stage->addItem(QStringLiteral("Source (before its FX)"), 0);
        const QStringList effects = maskId == selfId ? ownEffects : stagesOf.value(maskId);
        for (int e = 0; e < effects.size(); ++e)
            stage->addItem(QStringLiteral("After %1 · %2").arg(e + 1).arg(effects[e]), e + 1);
        if (maskId != selfId) stage->addItem(QStringLiteral("Final"), -1);
        stage->setCurrentIndex(std::max(0, stage->findData(maskStage)));
        stage->setEnabled(maskId != 0);
        stage->setToolTip(QStringLiteral("The mask layer's picture taken: its source, after one of its FX, or its final "
                                         "picture. This layer: its source or an FX above this one"));
        f->addRow(QStringLiteral("Taken at"), stage);
        auto *inv = new FlagBox(QStringLiteral("Invert"));
        inv->setChecked(invert);
        inv->setEnabled(maskId != 0);
        f->addRow(QString(), inv);
        auto *only = new FlagBox(QStringLiteral("Mask only — not in the picture"));
        only->setObjectName(QStringLiteral("fxMaskOnly"));
        only->setChecked(maskOnly);
        only->setEnabled(valid);
        only->setToolTip(QStringLiteral("This FX is computed, and a mask can take its picture (an FX below it, another "
                                        "layer's), but the layer's picture goes on as if it were not there"));
        f->addRow(QString(), only);
        lockInputs(pop, m_locked);
        connect(pick, &QComboBox::activated, this, [this, pick, inv, pop, k](int i) {
            const quint64 id = pick->itemData(i).toULongLong();
            QString err;
            bool ok = true;
            editEffects(id ? QStringLiteral("Set FX Mask") : QStringLiteral("Remove FX Mask"),
                        [&] { ok = m_engine->setEffectMask(m_layer, k, id, inv->isChecked(), &err); });
            pop->close();
            if (!ok && !err.isEmpty()) QMessageBox::warning(this, QStringLiteral("Mask"), err);
            QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection); // its stages, the chip
        });
        connect(stage, &QComboBox::activated, this, [this, stage, k](int i) {
            const int at = stage->itemData(i).toInt();
            editEffects(QStringLiteral("Set FX Mask Stage"), [&] { m_engine->setEffectMaskStage(m_layer, k, at); });
        });
        connect(inv, &QCheckBox::toggled, this, [this, pick, label, k](bool on) {
            const quint64 id = pick->currentData().toULongLong();
            editEffects(QStringLiteral("Invert FX Mask"), [&] { m_engine->setEffectMask(m_layer, k, id, on); });
            label(pick->currentIndex() == 1 ? QStringLiteral("Self") : pick->currentText(), on);
        });
        connect(only, &QCheckBox::toggled, this, [this, prefix, panel, k](bool on) {
            setValue(prefix + QStringLiteral("mask_only"), on, QStringLiteral("FX Mask Only"));
            panel->setRowMaskOnly(k, on); // its outline in the list
        });
        m_animate->attach(only, {prefix + QStringLiteral("mask_only")});
        pop->adjustSize();
        pop->move(mask->mapToGlobal(QPoint(mask->width() - pop->width(), mask->height())));
        pop->show();
    });

    // Channels: the ones it changes (all by default); a channel off keeps the picture the effect was given
    if (valid) {
        static const QColor kTints[] = {QColor(230, 70, 70), QColor(80, 200, 90), QColor(80, 140, 240), QColor(200, 200, 205)};
        auto *channels = new QHBoxLayout;
        channels->setSpacing(2);
        for (int c = 0; c < 4; ++c) {
            const QString path = prefix + QStringLiteral("channel/") + QChar("rgba"[c]);
            auto *b = new QToolButton;
            b->setObjectName(QStringLiteral("fxChannel") + QChar("RGBA"[c]));
            b->setText(QString(QChar("RGBA"[c])));
            b->setCheckable(true);
            b->setChecked(m_engine->parameterValue(m_layerId, path).toBool(true));
            b->setFixedSize(18, 20);
            b->setToolTip(QStringLiteral("%1: changed by this FX (off: it keeps the picture the FX was given)")
                              .arg(QStringLiteral("Red,Green,Blue,Alpha").split(',')[c]));
            b->setStyleSheet(QStringLiteral("QToolButton { font-size:10px; font-weight:bold; color:#666; padding:0; } "
                                            "QToolButton:checked { background:%1; color:%2; border-radius:2px; }")
                                 .arg(kTints[c].name(), c == 3 ? QStringLiteral("#222") : QStringLiteral("white")));
            connect(b, &QToolButton::toggled, this, [this, path](bool on) { setValue(path, on, QStringLiteral("FX Channel")); });
            m_animate->attach(b, {path});
            channels->addWidget(b);
        }
        h->addLayout(channels);
    }
    return box;
}

void LayerInspector::refreshSpatial()
{
    if (!m_posX) return;
    Mapping m;
    const QSize comp = m_engine->compositionSize();
    {
        Engine::Lock lk(&m_engine->mutex());
        Layer *l = m_engine->layer(m_layer);
        if (!l) return;
        m = l->mapping;
        if (l->isViewport) {
            for (int k = 0; k < 4; ++k) {
                if (m_softWidth[k] && !m_softWidth[k]->hasFocus() && m_softWidth[k]->value() != l->softWidth[k]) {
                    QSignalBlocker blk(m_softWidth[k]);
                    m_softWidth[k]->setValue(l->softWidth[k]);
                }
                if (m_softCurve[k] && !m_softCurve[k]->hasFocus() && m_softCurve[k]->value() != l->softCurve[k]) {
                    QSignalBlocker blk(m_softCurve[k]);
                    m_softCurve[k]->setValue(l->softCurve[k]);
                }
            }
            if (m_guideMode && m_guideMode->currentIndex() != l->guideMode) {
                QSignalBlocker blk(m_guideMode);
                m_guideMode->setCurrentIndex(l->guideMode);
            }
            if (m_softBlack && !m_softBlack->hasFocus() && m_softBlack->value() != l->softBlack) {
                QSignalBlocker blk(m_softBlack);
                m_softBlack->setValue(l->softBlack);
            }
            if (m_softGamma && !m_softGamma->hasFocus() && m_softGamma->value() != l->softGamma) {
                QSignalBlocker blk(m_softGamma);
                m_softGamma->setValue(l->softGamma);
            }
            if (m_flipX && m_flipX->isChecked() != l->flipX) {
                QSignalBlocker blk(m_flipX);
                m_flipX->setChecked(l->flipX);
            }
            if (m_flipY && m_flipY->isChecked() != l->flipY) {
                QSignalBlocker blk(m_flipY);
                m_flipY->setChecked(l->flipY);
            }
        }
    }
    QDoubleSpinBox *boxes[7] = {m_posX, m_posY, m_scaleX, m_scaleY, m_pivotX, m_pivotY, m_rotation};
    const double all[7] = {(m.position.x() - 0.5) * comp.width(), (m.position.y() - 0.5) * comp.height(),
                           m.size.width() * comp.width(), m.size.height() * comp.height(), m.pivot.x() * 100.0, m.pivot.y() * 100.0, std::remainder(m.rotation, 360.0)};
    for (int k = 0; k < 7; ++k) {
        if (!boxes[k] || boxes[k]->hasFocus()) continue; // being edited
        if (std::abs(boxes[k]->value() - all[k]) < 1e-6) continue;
        QSignalBlocker blk(boxes[k]);
        boxes[k]->setValue(all[k]);
    }
}

void LayerInspector::refreshMasks()
{
    if (m_maskPanel) m_maskPanel->refresh();
    if (m_matte) m_matte->refresh();
    decorateLayerChoices(); // the matte's menu, made again
    refreshStrip();
}

void LayerInspector::selectMask(int index)
{
    m_maskIndex = index;
    if (m_maskPanel) m_maskPanel->select(index);
}

void LayerInspector::refreshTimecodeTransport()
{
    const std::shared_ptr<TcTransport> t = m_tcTransport;
    if (!t || !t->play) return;
    const std::shared_ptr<TimecodeClock> c = m_engine->layerTimecodeClock(m_layer);
    if (!c) return;
    const bool playing = c->playing();
    if (t->play->isChecked() != playing) t->play->setChecked(playing);
    if (t->pause->isChecked() == playing) t->pause->setChecked(!playing);
    if (!t->position->hasFocus()) t->position->setText(c->display());
    if (!t->in->hasFocus()) t->in->setText(t->shown(c->inPoint()));
    if (!t->out->hasFocus()) t->out->setText(c->outPoint() < 0 ? QString() : t->shown(c->outPoint()));
    if (QAbstractButton *b = t->modes->button(int(c->playMode())); b && !b->isChecked()) b->setChecked(true);
}

void LayerInspector::refreshClock()
{
    const std::shared_ptr<ClockUi> u = m_clockUi;
    if (!u) return;
    const std::shared_ptr<ClockGenerator> c = m_engine->layerClock(m_layer);
    if (!c) return;
    if (u->play && u->pause) {
        const bool running = c->running();
        if (u->play->isChecked() != running) u->play->setChecked(running);
        if (u->pause->isChecked() == running) u->pause->setChecked(!running);
    }
    if (u->shown) {
        const QString shown = c->display();
        if (u->shown->text() != shown) u->shown->setText(shown);
        const QString css = c->overtime() ? QStringLiteral("color:%1;").arg(c->settings().overtimeColor.name()) : QString();
        if (u->shown->property("css").toString() != css) {
            u->shown->setProperty("css", css);
            u->shown->setStyleSheet(QStringLiteral("font-family:monospace; font-size:16px; font-weight:bold; ") + css);
        }
    }
    if (u->status) u->status->setText(c->status());
}

// A layer chosen for this one's 3D use (a model's picture or displacement, a scene's environment), and the stage its
// picture is taken at (its final picture, its source before its FX, after one of its FX). Any layer, group or scene
// but the one this layer is in (and what is made from it): no loop
void LayerInspector::addLayerChoice(QFormLayout *form, const QString &name, const QString &none, quint64 current, int stage,
                                    const QString &objectName, const QString &tip, const QString &undoText,
                                    const std::function<bool(quint64, int, QString *)> &set, bool hdr)
{
    QSet<quint64> hdrFiles; // HDR images (.hdr, .exr): their file as read, unclipped, offered (and chosen at first)
    std::vector<quint64> ancestors;
    std::vector<std::pair<quint64, QString>> candidates;
    QHash<quint64, QStringList> effectsOf; // each candidate's FX, by name: the stages its picture can be taken at
    {
        Engine::Lock lk(&m_engine->mutex());
        const Layer *l = m_engine->layer(m_layer);
        if (!l) return;
        for (quint64 up = l->scene3d ? l->id : l->parent; up;) {
            ancestors.push_back(up);
            const Layer *g = m_engine->layer(m_engine->indexOfId(up));
            up = g ? g->parent : 0;
        }
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *o = m_engine->layer(i);
            if (!o || o->isViewport || o->is3dObject() || std::count(ancestors.begin(), ancestors.end(), o->id)) continue;
            if (std::any_of(ancestors.begin(), ancestors.end(), [&](quint64 a) { return m_engine->layerDependsOn(o->id, a); })) continue;
            candidates.push_back({o->id, o->scene3d ? o->name + QStringLiteral(" (3D scene)") : o->isGroup ? o->name + QStringLiteral(" (group)") : o->name});
            for (const auto &e : o->effects) effectsOf[o->id] << e->name();
            if (hdr && o->type == SourceType::Image && isHdrImageFile(o->sourcePath)) hdrFiles.insert(o->id);
        }
    }
    auto *pick = new QComboBox;
    pick->setObjectName(objectName + QStringLiteral("Layer"));
    pick->addItem(none, QVariant(qulonglong(0)));
    for (const auto &[id, n] : candidates) pick->addItem(n, QVariant(qulonglong(id)));
    if (current && pick->findData(QVariant(qulonglong(current))) < 0) pick->addItem(QStringLiteral("(gone)"), QVariant(qulonglong(current)));
    pick->setCurrentIndex(std::max(0, pick->findData(QVariant(qulonglong(current)))));
    pick->setToolTip(tip);
    form->addRow(name, pick);
    auto *at = new QComboBox;
    at->setObjectName(objectName + QStringLiteral("Stage"));
    if (hdrFiles.contains(current)) at->addItem(QStringLiteral("HDR file (linear, unclipped)"), Engine::kStageHdrFile);
    at->addItem(QStringLiteral("Final (after its FX)"), -1);
    at->addItem(QStringLiteral("Source (before its FX)"), 0);
    const QStringList effects = effectsOf.value(current);
    for (int e = 0; e < effects.size(); ++e) at->addItem(QStringLiteral("After %1 · %2").arg(e + 1).arg(effects[e]), e + 1);
    at->setCurrentIndex(std::max(0, at->findData(stage)));
    at->setEnabled(current != 0);
    at->setToolTip(QStringLiteral("Where the layer's picture is taken: its final picture, its source before its FX, or after "
                                  "one of its FX"));
    form->addRow(QStringLiteral("Taken at"), at);
    const auto apply = [this, set, undoText, objectName](quint64 id, int stage, QString *err) {
        if (m_engine->isLocked(m_layer)) return false;
        if (objectName != QLatin1String("modelPicture")) {
            bool ok = false;
            editSource(undoText, [&] { ok = set(id, stage, err); });
            return ok;
        }
        quint64 previous = 0;
        int previousStage = -1;
        const quint64 object = m_layerId;
        {
            Engine::Lock lock(&m_engine->mutex());
            if (const auto *l = m_engine->layer(m_layer)) {
                previous = l->modelPicture;
                previousStage = l->modelPictureStage;
            }
        }
        if (!set(id, stage, err)) return false;
        // The picture belongs to the shared material, not to the layer snapshot.
        class PictureEdit : public QUndoCommand {
        public:
            PictureEdit(Engine *e, quint64 object, quint64 before, int beforeStage,
                        quint64 after, int afterStage, const QString &text)
                : QUndoCommand(text), e(e), object(object), before(before), after(after),
                  beforeStage(beforeStage), afterStage(afterStage) {}
            void undo() override { e->setModelLayer(e->indexOfId(object), before, nullptr, beforeStage); }
            void redo() override {
                if (first) { first = false; return; }
                e->setModelLayer(e->indexOfId(object), after, nullptr, afterStage);
            }
        private:
            Engine *e; quint64 object, before, after; int beforeStage, afterStage; bool first = true;
        };
        if (m_undo) m_undo->push(new PictureEdit(m_engine, object, previous, previousStage, id, stage, undoText));
        return true;
    };
    connect(pick, &QComboBox::activated, this, [this, pick, apply, hdrFiles](int i) {
        const quint64 id = pick->itemData(i).toULongLong();
        QString err;
        if (!apply(id, hdrFiles.contains(id) ? Engine::kStageHdrFile : -1, &err) && !err.isEmpty())
            QMessageBox::warning(this, QStringLiteral("3D"), err);
        emit layerChanged();
        QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
    });
    connect(at, &QComboBox::activated, this, [this, at, pick, apply](int i) {
        QString err;
        if (!apply(pick->currentData().toULongLong(), at->itemData(i).toInt(), &err) && !err.isEmpty())
            QMessageBox::warning(this, QStringLiteral("3D"), err);
        emit layerChanged();
    });
}

// The Path a light travels along: one of the Paths of its scene (a circle, a rectangle, a line, a spiral), chosen here as
// what it looks at is; it is the first Follow Path FX of the light (its FX tab), added or taken out by this choice
QWidget *LayerInspector::buildLightPath()
{
    auto *box = new pxs::FoldBox(QStringLiteral("Path"), true);
    box->setObjectName(QStringLiteral("lightPathBox"));
    auto *v = new QVBoxLayout(box);
    auto *form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    v->addLayout(form);
    auto *pick = new QComboBox;
    pick->setObjectName(QStringLiteral("lightPath"));
    pick->addItem(QStringLiteral("None"), QVariant(qulonglong(0)));
    quint64 current = 0, fx = 0;
    {
        Engine::Lock lk(&m_engine->mutex());
        const Layer *l = m_engine->layer(m_layer);
        if (!l) return box;
        if (const Fx3dEntry *e = l->fx3dFirst(Fx3d::FollowPath)) {
            current = e->s.layer;
            fx = e->id;
        } else {
            for (const Fx3dEntry &e : l->fx3d)
                if (e.kind == Fx3d::FollowPath) { current = e.s.layer; fx = e.id; break; }
        }
        const auto sceneOf = [this](const Layer *o) {
            while (o && !o->scene3d) o = o->parent ? m_engine->layer(m_engine->indexOfId(o->parent)) : nullptr;
            return o;
        };
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *o = m_engine->layer(i);
            if (o && o != l && o->type == SourceType::Path && o->path3d.isPath() && sceneOf(o) == sceneOf(l))
                pick->addItem(o->name, QVariant(qulonglong(o->id)));
        }
    }
    pick->setCurrentIndex(std::max(0, pick->findData(QVariant(qulonglong(current)))));
    pick->setEnabled(!m_locked);
    pick->setToolTip(QStringLiteral("A Path of the scene (circle, rectangle, line, spiral) the light travels along: it is its Follow Path FX. "
                                    "Make one with Layer › 3D › New Path"));
    form->addRow(QStringLiteral("Object"), pick);
    setFoldSummary(box, pick->currentText());
    connect(pick, &QComboBox::activated, this, [this, pick, box](int i) {
        setFoldSummary(box, pick->itemText(i));
        chooseLightPath(pick->itemData(i).toULongLong());
    });
    if (current && fx) // where it is on that Path, and how fast it goes
        v->addWidget(build3d({QStringLiteral("fx3d/%1/position").arg(fx), QStringLiteral("fx3d/%1/speed").arg(fx)}));
    return box;
}

void LayerInspector::chooseLightPath(quint64 path)
{
    if (m_engine->isLocked(m_layer)) return;
    const quint64 layerId = m_layerId;
    const cmd::SetFx3d::State before = cmd::SetFx3d::read(m_engine, layerId);
    cmd::SetFx3d::State after = before;
    auto it = std::find_if(after.list.begin(), after.list.end(), [](const Fx3dEntry &e) { return e.kind == Fx3d::FollowPath; });
    if (!path) {
        if (it != after.list.end()) after.list.erase(it); // no Path: no Follow Path
    } else {
        if (it == after.list.end()) {
            Fx3dEntry e;
            e.id = after.next++;
            e.kind = Fx3d::FollowPath;
            e.s = Fx3dSettings::defaults(Fx3d::FollowPath);
            after.list.push_back(e);
            it = after.list.end() - 1;
        }
        it->s.layer = path;
        it->enabled = true;
    }
    if (!(after != before) && path == 0) return;
    m_undo->push(new cmd::SetFx3d(m_engine, layerId, before, after, path ? QStringLiteral("Light Follows Path") : QStringLiteral("Light Leaves Path")));
    emit layerChanged();
    QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
}

// What a light looks at: the other 3D objects of its scene (it follows them), or the point below
void LayerInspector::addLightLookAt(QFormLayout *form)
{
    auto *pick = new QComboBox;
    pick->setObjectName(QStringLiteral("lightLookAtObject"));
    pick->addItem(QStringLiteral("The point below"), QVariant(qulonglong(0)));
    quint64 current = 0;
    bool camera = false;
    {
        Engine::Lock lk(&m_engine->mutex());
        const Layer *l = m_engine->layer(m_layer);
        if (!l) return;
        camera = l->type == SourceType::Camera;
        current = camera ? l->lookAtObject : l->lightLookAt;
        const auto sceneOf = [this](const Layer *o) {
            while (o && !o->scene3d) o = o->parent ? m_engine->layer(m_engine->indexOfId(o->parent)) : nullptr;
            return o;
        };
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *o = m_engine->layer(i);
            if (o && o != l && o->is3dObject() && sceneOf(o) == sceneOf(l)) pick->addItem(o->name, QVariant(qulonglong(o->id)));
        }
    }
    pick->setCurrentIndex(std::max(0, pick->findData(QVariant(qulonglong(current)))));
    pick->setToolTip(QStringLiteral("A 3D object of its scene (an Empty, a primitive, an FBX or OBJ model, a light…): it keeps "
                                    "pointing at it wherever it goes"));
    form->addRow(QStringLiteral("Object"), pick);
    connect(pick, &QComboBox::activated, this, [this, pick, camera](int i) {
        const quint64 id = pick->itemData(i).toULongLong();
        editSource(camera ? QStringLiteral("Camera Looks At") : QStringLiteral("Light Looks At"),
                   [&] { camera ? m_engine->setCameraLookAt(m_layer, id) : m_engine->setLightLookAt(m_layer, id); });
        emit layerChanged();
    });
}

// The Displace FX of a model: the picture whose luminance pushes its points, then its amount and neutral level
QWidget *LayerInspector::buildDisplaceFx(quint64 fxId)
{
    auto *v = new QWidget;
    auto *layout = new QVBoxLayout(v);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *displace = new pxs::FoldBox(QStringLiteral("Displace Source"));
    auto *form = new QFormLayout(displace);
    quint64 source = 0;
    int stage = -1;
    {
        Engine::Lock lock(&m_engine->mutex());
        if (const auto *l = m_engine->layer(m_layer))
            if (const Fx3dEntry *e = l->fx3dById(fxId)) { source = e->s.layer; stage = e->s.stage; }
    }
    addLayerChoice(form, QStringLiteral("Picture"), QStringLiteral("None"), source, stage, QStringLiteral("modelDisplace"),
                   QStringLiteral("A layer whose luminance pushes the mesh along its normals."), QStringLiteral("Displace Model"),
                   [this, fxId](quint64 id, int st, QString *err) { return m_engine->setFx3dLayer(m_layer, fxId, id, err, st); });
    layout->addWidget(displace);
    return v;
}

// The Path a Duplicate FX puts its copies on, or a Follow Path FX travels along: one of the Paths of the object's scene
QWidget *LayerInspector::buildPathFx(Fx3d kind, quint64 fxId)
{
    const bool follow = kind == Fx3d::FollowPath;
    auto *box = new pxs::FoldBox(follow ? QStringLiteral("Follow Path") : QStringLiteral("Duplicate"));
    box->setObjectName(follow ? QStringLiteral("followPathFx") : QStringLiteral("duplicateFx"));
    auto *form = new QFormLayout(box);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto *pick = new QComboBox;
    pick->setObjectName(follow ? QStringLiteral("followPath") : QStringLiteral("duplicatePath"));
    pick->addItem(QStringLiteral("None"), QVariant(qulonglong(0)));
    quint64 current = 0;
    {
        Engine::Lock lk(&m_engine->mutex());
        const Layer *l = m_engine->layer(m_layer);
        if (!l) return box;
        if (const Fx3dEntry *e = l->fx3dById(fxId)) current = e->s.layer;
        const auto sceneOf = [this](const Layer *o) {
            while (o && !o->scene3d) o = o->parent ? m_engine->layer(m_engine->indexOfId(o->parent)) : nullptr;
            return o;
        };
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *o = m_engine->layer(i);
            if (!o || o == l || o->type != SourceType::Path || sceneOf(o) != sceneOf(l)) continue;
            if (follow && !o->path3d.isPath()) continue;
            pick->addItem(follow ? o->name : QStringLiteral("%1 (%2 points)").arg(o->name).arg(o->path3d.pointCount()), QVariant(qulonglong(o->id)));
        }
    }
    pick->setCurrentIndex(std::max(0, pick->findData(QVariant(qulonglong(current)))));
    pick->setToolTip(follow ? QStringLiteral("A Path of the scene (circle, rectangle, line, spiral) to travel along: Position and Speed "
                                             "place it on it")
                            : QStringLiteral("A Path of the scene: a copy on each of its points. Its point count is the number of copies; "
                                             "the copies share this model's meshes"));
    form->addRow(follow ? QStringLiteral("Path") : QStringLiteral("On the Points of"), pick);
    connect(pick, &QComboBox::activated, this, [this, pick, follow, fxId](int i) {
        const quint64 id = pick->itemData(i).toULongLong();
        editSource(follow ? QStringLiteral("Follow Path") : QStringLiteral("Duplicate On"), [&] { m_engine->setFx3dLayer(m_layer, fxId, id); });
        emit layerChanged();
    });
    return box;
}

// The settings of one 3D FX (its switch is its row's in the list)
QWidget *LayerInspector::build3dFxSettings(Fx3d kind, quint64 fxId)
{
    const QString at = QStringLiteral("fx3d/%1/").arg(fxId);
    auto *v = new QWidget;
    auto *layout = new QVBoxLayout(v);
    layout->setContentsMargins(0, 0, 0, 0);
    if (kind == Fx3d::Displace) layout->addWidget(buildDisplaceFx(fxId));
    if (kind == Fx3d::Duplicate || kind == Fx3d::FollowPath) layout->addWidget(buildPathFx(kind, fxId));
    layout->addWidget(build3d({at}, {at + QStringLiteral("enabled")}));
    return v;
}

// The 3D FX of the selected 3D object, as a list like the FX of a video layer: none by default; "Add 3D FX…" lists one of
// those this object can have (any number of the same kind: they stay in the menu), − takes the selected one out, ▲ ▼ set
// the order they apply in, a row's box switches it; below, the settings of the selected one. Shape FX move the points of
// a model's mesh, in list order; the placement FX (Follow Path, Duplicate, Transform 3D) then place it, in list order
QWidget *LayerInspector::build3dFxChain()
{
    auto *panel = new FxChainPanel(QStringLiteral("3D FX"));
    panel->masterSwitch()->hide();
    panel->addButton()->setText(QStringLiteral("Add 3D FX…"));
    panel->addButton()->setToolTip(QStringLiteral("Add a 3D FX to this object"));
    panel->setEmptyText(QStringLiteral("No 3D FX. They apply in list order."));
    const quint64 layerId = m_layerId;

    std::vector<Fx3d> available;
    {
        Engine::Lock lk(&m_engine->mutex());
        if (const Layer *l = m_engine->layer(m_layer))
            for (int k = 0; k < kFx3dCount; ++k)
                if (l->canHaveFx3d(Fx3d(k))) available.push_back(Fx3d(k));
    }
    const cmd::SetFx3d::State state = cmd::SetFx3d::read(m_engine, layerId);
    panel->addButton()->setEnabled(!available.empty());

    // One edit of the list: an undo step; the list is built again after it
    const auto edit = [this, layerId](const QString &text, const std::function<void(cmd::SetFx3d::State &)> &change) {
        if (m_engine->isLocked(m_layer)) return;
        const cmd::SetFx3d::State before = cmd::SetFx3d::read(m_engine, layerId);
        cmd::SetFx3d::State after = before;
        change(after);
        if (after == before) return;
        m_undo->push(new cmd::SetFx3d(m_engine, layerId, before, after, text)); // the list follows it (indexChanged, below)
        emit layerChanged();
    };
    // An edit, its undo or its redo: the list is built again when it is no longer what it shows
    connect(m_undo, &QUndoStack::indexChanged, panel, [this, built = state, layerId] {
        if (cmd::SetFx3d::read(m_engine, layerId) != built) QMetaObject::invokeMethod(this, &LayerInspector::rebuild, Qt::QueuedConnection);
    });

    connect(panel, &FxChainPanel::addRequested, this, [this, available, edit](QWidget *anchor) {
        QMenu menu(this);
        bool placement = false, shape = false;
        for (Fx3d k : available) { // all of them, whatever the list holds
            if (isShapeFx3d(k) && !shape) {
                menu.addSection(QStringLiteral("Shape: move the points of the mesh"));
                shape = true;
            } else if (!isShapeFx3d(k) && !placement) {
                menu.addSection(QStringLiteral("Placement: where it is, and its copies"));
                placement = true;
            }
            menu.addAction(fx3dName(k), this, [this, k, edit] {
                m_selected3dFx = 1 << 20; // the one just added: the last row
                edit(QStringLiteral("Add %1").arg(fx3dName(k)), [k](cmd::SetFx3d::State &st) {
                    Fx3dEntry e;
                    e.id = st.next++;
                    e.kind = k;
                    e.s = Fx3dSettings::defaults(k);
                    st.list.push_back(e);
                });
            });
        }
        menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
    });

    std::vector<FxChainPanel::Row> rows;
    std::array<int, kFx3dCount> seen{};
    bool displaceSeen = false;
    for (const Fx3dEntry &e : state.list) {
        FxChainPanel::Row row;
        const int ordinal = ++seen[size_t(e.kind)];
        row.label = ordinal > 1 ? QStringLiteral("%1 %2").arg(fx3dName(e.kind)).arg(ordinal) : fx3dName(e.kind);
        row.enabled = e.enabled;
        row.tooltip = isShapeFx3d(e.kind) ? QStringLiteral("Shape FX: moves the points of the mesh") : QStringLiteral("Placement FX: where the object is");
        if (e.kind == Fx3d::Displace) { // one picture pushes the points at a time
            if (displaceSeen) {
                row.warning = true;
                row.tooltip = QStringLiteral("Only the first Displace acts: one picture pushes the points at a time");
            }
            displaceSeen = true;
        }
        rows.push_back(row);
    }
    const int count = int(rows.size());
    m_selected3dFx = count ? std::clamp(m_selected3dFx, 0, count - 1) : 0;
    panel->setRows(rows, m_selected3dFx, true);
    {
        auto *note = new QLabel(QStringLiteral("Shape FX (Displace, Bend, Twist, Taper, Wave, Noise) move the points of the mesh in list "
                                               "order; then Follow Path, Duplicate and Transform 3D place it, in list order."));
        note->setWordWrap(true);
        note->setStyleSheet(QStringLiteral("color:#888;"));
        panel->footerLayout()->addWidget(note);
    }
    if (!count) return panel;

    std::vector<quint64> ids;
    for (const Fx3dEntry &e : state.list) ids.push_back(e.id);
    const auto nameOf = [state](quint64 id) {
        for (const Fx3dEntry &e : state.list)
            if (e.id == id) return fx3dName(e.kind);
        return QString();
    };
    connect(panel, &FxChainPanel::toggled, this, [ids, edit, nameOf](int row, bool on) {
        if (row < 0 || row >= int(ids.size())) return;
        const quint64 id = ids[size_t(row)];
        edit(on ? QStringLiteral("Enable %1").arg(nameOf(id)) : QStringLiteral("Disable %1").arg(nameOf(id)), [id, on](cmd::SetFx3d::State &st) {
            for (Fx3dEntry &e : st.list)
                if (e.id == id) e.enabled = on;
        });
    });
    connect(panel, &FxChainPanel::currentChanged, this, [this](int row) {
        if (row != m_selected3dFx) {
            m_selected3dFx = row;
            show3dFxParams();
        }
    });
    connect(panel, &FxChainPanel::removeRequested, this, [ids, edit, nameOf](int row) {
        if (row < 0 || row >= int(ids.size())) return;
        const quint64 id = ids[size_t(row)];
        edit(QStringLiteral("Remove %1").arg(nameOf(id)), [id](cmd::SetFx3d::State &st) {
            st.list.erase(std::remove_if(st.list.begin(), st.list.end(), [id](const Fx3dEntry &e) { return e.id == id; }), st.list.end());
        });
    });
    connect(panel, &FxChainPanel::moveRequested, this, [this, ids, edit](int from, int to) {
        if (from < 0 || to < 0 || from >= int(ids.size()) || to >= int(ids.size())) return;
        const quint64 a = ids[size_t(from)], b = ids[size_t(to)];
        m_selected3dFx = to;
        edit(QStringLiteral("Reorder 3D FX"), [a, b](cmd::SetFx3d::State &st) {
            const auto ia = std::find_if(st.list.begin(), st.list.end(), [a](const Fx3dEntry &e) { return e.id == a; });
            const auto ib = std::find_if(st.list.begin(), st.list.end(), [b](const Fx3dEntry &e) { return e.id == b; });
            if (ia != st.list.end() && ib != st.list.end()) std::iter_swap(ia, ib);
        });
    });
    lockInputs(panel->list(), m_locked);
    m_fx3dDetail = panel->detail();
    show3dFxParams();
    return panel;
}

void LayerInspector::show3dFxParams()
{
    if (!m_fx3dDetail) return;
    auto *lay = static_cast<QVBoxLayout *>(m_fx3dDetail->layout());
    clearLayout(lay);
    const cmd::SetFx3d::State state = cmd::SetFx3d::read(m_engine, m_layerId);
    if (state.list.empty()) return;
    m_selected3dFx = std::clamp(m_selected3dFx, 0, int(state.list.size()) - 1);
    const Fx3dEntry &e = state.list[size_t(m_selected3dFx)];
    lay->addWidget(build3dFxSettings(e.kind, e.id));
    lockInputs(m_fx3dDetail, m_locked);
}

// The Camera object a scene is seen through, or its own orbit camera (the settings above)
void LayerInspector::addActiveCameraPicker(QFormLayout *form)
{
    auto *pick = new QComboBox;
    pick->setObjectName(QStringLiteral("activeCamera"));
    pick->addItem(QStringLiteral("Its own (the orbit camera above)"), QVariant(qulonglong(0)));
    quint64 current = 0;
    {
        Engine::Lock lk(&m_engine->mutex());
        const Layer *l = m_engine->layer(m_layer);
        if (!l) return;
        current = l->activeCamera;
        const auto sceneOf = [this](const Layer *o) {
            while (o && !o->scene3d) o = o->parent ? m_engine->layer(m_engine->indexOfId(o->parent)) : nullptr;
            return o;
        };
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            const Layer *o = m_engine->layer(i);
            if (o && o->type == SourceType::Camera && sceneOf(o) == l) pick->addItem(o->name, QVariant(qulonglong(o->id)));
        }
    }
    pick->setCurrentIndex(std::max(0, pick->findData(QVariant(qulonglong(current)))));
    pick->setToolTip(QStringLiteral("The camera the scene's picture is seen through: one of its Camera objects, or its own"));
    form->addRow(QStringLiteral("Seen Through"), pick);
    connect(pick, &QComboBox::activated, this, [this, pick](int i) {
        const quint64 id = pick->itemData(i).toULongLong();
        editSource(QStringLiteral("Active Camera"), [&] { m_engine->setActiveCamera(m_layer, id); });
        emit layerChanged();
    });
}

// A model's layers: the picture laid on it (over its UVs) and the one whose luminance pushes its points along their
// normals, each taken at a stage of its own
QWidget *LayerInspector::buildModelLayers()
{
    auto *box = new pxs::FoldBox(QStringLiteral("Surface"), true);
    auto *form = new QFormLayout(box);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    quint64 picture = 0;
    int pictureStage = -1;
    {
        Engine::Lock lk(&m_engine->mutex());
        const Layer *l = m_engine->layer(m_layer);
        if (!l) return box;
        picture = l->modelPicture;
        pictureStage = l->modelPictureStage;
    }
    auto *materials = new QComboBox;
    materials->setObjectName(QStringLiteral("modelMaterial"));
    const int scene = m_engine->sceneOfObject(m_layer);
    if (scene >= 0) {
        Engine::Lock lock(&m_engine->mutex());
        const auto *object = m_engine->layer(m_layer);
        if (object->model && !object->model->isPrimitive())
            materials->addItem(QStringLiteral("Materials from model"), QStringLiteral("0"));
        for (const auto &[id, material] : m_engine->materials())
            materials->addItem(material->name, QString::number(id));
        materials->setCurrentIndex(materials->findData(QString::number(object->modelMaterial)));
    }
    connect(m_engine, &Engine::layersChanged, materials, [this, materials, objectId = m_layerId] {
        Engine::Lock lock(&m_engine->mutex());
        if (m_layerId == objectId && m_layoutKey != layoutKey()) {
            QMetaObject::invokeMethod(this, [this, objectId] {
                if (m_layerId == objectId && m_layoutKey != layoutKey()) rebuild();
            }, Qt::QueuedConnection);
        }
        for (const auto &[id, material] : m_engine->materials()) {
            const int row = materials->findData(QString::number(id));
            if (row >= 0 && materials->itemText(row) != material->name) materials->setItemText(row, material->name);
        }
    });
    materials->addItem(QStringLiteral("+ New Material…"), QStringLiteral("new"));
    materials->addItem(QStringLiteral("Duplicate Material…"), QStringLiteral("duplicate"));
    materials->setEnabled(scene >= 0);
    form->addRow(QStringLiteral("Material"), materials);
    connect(materials, qOverload<int>(&QComboBox::activated), this, [this, materials, objectId = m_layerId](int row) {
        const auto value = materials->itemData(row).toString();
        const int object = m_engine->indexOfId(objectId), scene = m_engine->sceneOfObject(object);
        if (scene < 0) return;
        quint64 previous = 0;
        { Engine::Lock lock(&m_engine->mutex()); previous = m_engine->layer(object)->modelMaterial; }
        quint64 id = value.toULongLong();
        const bool duplicate = value == QLatin1String("duplicate");
        bool created = value == QLatin1String("new") || duplicate;
        if (created) {
            bool accepted = false;
            const auto name = QInputDialog::getText(this, QStringLiteral("New Material"), QStringLiteral("Name"),
                QLineEdit::Normal, QStringLiteral("Material"), &accepted).trimmed();
            if (!accepted || name.isEmpty()) {
                QSignalBlocker block(materials);
                materials->setCurrentIndex(materials->findData(QString::number(previous)));
                return;
            }
            Material3D copy;
            if (duplicate) {
                Engine::Lock lock(&m_engine->mutex());
                const auto found = m_engine->materials().find(previous);
                if (found == m_engine->materials().end()) return;
                copy = *found->second;
            }
            id = m_engine->addMaterial(name);
            if (duplicate) {
                Engine::Lock lock(&m_engine->mutex());
                copy.id = id;
                copy.name = name;
                *m_engine->materials().at(id) = copy;
            }
        }
        if (id == previous) return;
        class AssignMaterial : public QUndoCommand {
        public:
            AssignMaterial(Engine *e, quint64 object, quint64 before, quint64 after, bool created)
                : QUndoCommand(QStringLiteral("Assign 3D Material")), e(e), object(object), before(before), after(after), created(created) {
                if (created) { Engine::Lock lock(&e->mutex()); stored = *e->materials().at(after); }
            }
            void undo() override {
                e->setModelMaterial(e->indexOfId(object), before);
                if (created) {
                    e->removeUnusedMaterial(after);
                }
            }
            void redo() override {
                if (created) {
                    e->restoreMaterial(stored);
                }
                e->setModelMaterial(e->indexOfId(object), after);
            }
        private:
            Engine *e; quint64 object, before, after; bool created; Material3D stored;
        };
        auto *command = new AssignMaterial(m_engine, objectId, previous, id, created);
        if (m_undo) m_undo->push(command); else { command->redo(); delete command; }
        emit layerChanged();
    });
    addLayerChoice(form, QStringLiteral("Picture"), QStringLiteral("None — its materials"), picture, pictureStage,
                   QStringLiteral("modelPicture"),
                   QStringLiteral("A layer's picture laid on the model, over its UVs: a video on a screen, a dome. The layer "
                                  "can stay hidden. Unlit (below): shown as it is."),
                   QStringLiteral("Show Layer on Model"),
                   [this](quint64 id, int stage, QString *err) { return m_engine->setModelLayer(m_layer, id, err, stage); });
    return box;
}

// A scene's environment: a layer's picture (an HDRI loaded in an image layer, a video…), equirectangular, that surrounds
// the models and lights them (diffuse and reflections); Environment › Intensity, Rotation, Shown Behind, Blur
void LayerInspector::addSceneEnvironment(QFormLayout *form)
{
    quint64 env = 0;
    int stage = -1;
    {
        Engine::Lock lk(&m_engine->mutex());
        const Layer *l = m_engine->layer(m_layer);
        if (!l) return;
        env = l->sceneEnvironment;
        stage = l->sceneEnvironmentStage;
    }
    addLayerChoice(form, QStringLiteral("Layer"), QStringLiteral("None — its lights only"), env, stage, QStringLiteral("sceneEnvironment"),
                   QStringLiteral("An equirectangular picture (an HDRI: .hdr, .exr, loaded in a layer that can stay hidden; "
                                  "a video, a generator) around the scene: it lights the models, its reflections in them as "
                                  "sharp as they are smooth. Shown behind them if asked."),
                   QStringLiteral("Scene Environment"),
                   [this](quint64 id, int st, QString *err) { return m_engine->setSceneEnvironment(m_layer, id, err, st); }, true);
}

// The parameters of a scene, a model or a light (by their address prefixes), section by section: numbers as bars, colors
// as pickers, switches, choices; each one undoable, animatable (right-click) and refreshed while it moves
void LayerInspector::show3dCategoryMenu(quint64 layer, const QStringList &paths, const QPoint &global)
{
    QMenu menu(this);
    QJsonObject defaults;
    QStringList presetPaths;
    for (const ParamInfo &param : m_engine->parameters(layer)) {
        if (!paths.contains(param.path)) continue;
        if (param.presettable) presetPaths << param.path;
        if ((param.access & ParamInfo::Write) && param.defaultValue.isValid() && param.type != ParamInfo::Type::Trigger)
            defaults[param.path] = QJsonValue::fromVariant(param.defaultValue);
    }
    if (auto *editor = PresetEditor::instance()) editor->fillMenu(&menu, layer, presetPaths);
    if (!defaults.isEmpty()) {
        menu.addAction(QStringLiteral("Reset to Defaults"), this, [this, layer, defaults] {
            cmd::setValues(m_undo, m_engine, layer, defaults, QStringLiteral("Reset 3D Category"));
            refreshDynamic();
        });
    }
    if (!menu.isEmpty()) menu.exec(global);
}

QWidget *LayerInspector::build3d(const QStringList &prefixes, const QStringList &except, const std::function<void(QFormLayout *)> &first)
{
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(0, 6, 0, 0);
    std::vector<ParamInfo> params;
    for (const ParamInfo &p : m_engine->parameters(m_layerId))
        if (std::any_of(prefixes.begin(), prefixes.end(), [&](const QString &x) { return p.path.startsWith(x); }) &&
            std::none_of(except.begin(), except.end(), [&](const QString &x) { return p.path.startsWith(x); })) params.push_back(p);
    QString section;
    QFormLayout *form = nullptr;
    QSet<QString> colorsDone;
    for (const ParamInfo &p : params) {
        const QString category = p.label.section(QStringLiteral(" › "), 0, 0), name = p.label.section(QStringLiteral(" › "), 1);
        if (!form || category != section) {
            section = category;
            auto *box = new QGroupBox;
            QStringList paths;
            for (const auto &param : params)
                if (param.label.section(QStringLiteral(" › "), 0, 0) == category) paths << param.path;
            auto *heading = new QToolButton(box);
            heading->setText(category);
            heading->setAutoRaise(true);
            heading->setArrowType(Qt::DownArrow);
            heading->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            heading->setToolTip(QStringLiteral("Preset and reset options for this category"));
            connect(heading, &QToolButton::clicked, this, [this, heading, paths, layer = m_layerId] {
                show3dCategoryMenu(layer, paths, heading->mapToGlobal(heading->rect().bottomLeft()));
            });
            form = new QFormLayout(box);
            form->addRow(heading);
            form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
            v->addWidget(box);
            if (first) first(form);
        }
        if (p.colorComponent >= 0) { // its members together: one picker
            const QString base = p.path.section('/', 0, -2);
            if (colorsDone.contains(base)) continue;
            colorsDone.insert(base);
            QStringList paths;
            QJsonObject defaults; // a click on its name puts them back
            for (const ParamInfo &q : params)
                if (q.colorComponent >= 0 && q.path.section('/', 0, -2) == base) {
                    paths << q.path;
                    defaults[q.path] = QJsonValue::fromVariant(q.defaultValue);
                }
            auto *picker = new ColorPicker(paths.size() == 4);
            picker->setSettingsKey(QStringLiteral("ui/colorPickerMode/layer/%1/%2").arg(m_layerId).arg(base));
            auto *label = new ResetLabel(name.section(' ', 0, 0), [this, defaults, name] {
                setValues(defaults, QStringLiteral("Reset ") + name.section(' ', 0, 0));
                refreshDynamic();
            });
            form->addRow(label, picker);
            m_animate->attach({label, picker}, paths);
            connect(picker, &ColorPicker::colorEdited, this, [this, paths, name](const QColor &c) {
                QJsonObject values;
                const double comps[4] = {c.redF(), c.greenF(), c.blueF(), c.alphaF()};
                for (int k = 0; k < paths.size(); ++k) values[paths[k]] = comps[k];
                setValues(values, QStringLiteral("Change ") + name.section(' ', 0, 0));
            });
            m_3dColors.push_back({picker, paths});
            continue;
        }
        const QString path = p.path, text = QStringLiteral("Change ") + name;
        // A click on its name: its default back (one undo step)
        auto *label = new ResetLabel(name, [this, path, name, def = QJsonValue::fromVariant(p.defaultValue)] {
            setValue(path, def, QStringLiteral("Reset ") + name);
            refreshDynamic();
            emit layerChanged(); // a light's kind in the list
        });
        QWidget *field = nullptr;
        const QJsonValue value = m_engine->parameterValue(m_layerId, p.path);
        if (p.type == ParamInfo::Type::Bool) {
            auto *flag = new FlagBox;
            flag->setChecked(value.toBool());
            connect(flag, &QCheckBox::toggled, this, [this, path, text](bool on) { setValue(path, on, text); });
            field = flag;
        } else if (p.type == ParamInfo::Type::Choice) {
            auto *pick = new QComboBox;
            for (const QString &c : p.choices) pick->addItem(c, c);
            pick->setCurrentIndex(std::max(0, pick->findData(value.toString())));
            connect(pick, &QComboBox::activated, this, [this, pick, path, text](int i) {
                setValue(path, pick->itemData(i).toString(), text);
                emit layerChanged(); // the list says its kind
            });
            field = pick;
        } else {
            auto *bar = new SliderField;
            bar->setRange(p.min, p.max);
            bar->setTypedRange(p.lo, p.hi);
            bar->setDecimals(p.step >= 1 ? 0 : p.step >= 0.1 ? 1 : 2);
            bar->setSingleStep(p.step);
            bar->setValue(value.toDouble());
            connect(bar, &SliderField::valueEdited, this, [this, path, text](double x) { setValue(path, x, text); });
            field = bar;
        }
        field->setObjectName(QStringLiteral("param3d:") + path);
        form->addRow(label, field);
        m_animate->attach({label, field}, {path});
        m_3dFields.push_back({field, path});
        if (path == QLatin1String("light/lookat")) addLightLookAt(form);
        if (path == QLatin1String("camera3d/lookat")) addLightLookAt(form); // a camera's: the same choice
        if (path == QLatin1String("camera/target/z")) addActiveCameraPicker(form);
    }
    v->addStretch();
    return w;
}

void LayerInspector::refreshDynamic()
{
    if (m_modelTriangles) {
        int triangles = 0;
        {
            Engine::Lock lock(&m_engine->mutex());
            if (const auto *l = m_engine->layer(m_layer); l && l->model) triangles = l->model->triangleCount();
        }
        m_modelTriangles->setText(QStringLiteral("%L1 triangles").arg(triangles));
    }
    refreshPicker(); // a layer renamed or moved by something else
    refreshStrip();  // its blend, matte and viewports changed by a recall, an undo, OSC
    refreshRail(false); // a category switched by a recall, an undo, OSC
    refreshPageHead();
    for (const auto &[field, path] : m_3dFields) { // animated, recalled, driven
        if (!field || field->hasFocus() || field->isAncestorOf(QApplication::focusWidget())) continue;
        const QJsonValue value = m_engine->parameterValue(m_layerId, path);
        const QSignalBlocker block(field);
        if (auto *bar = qobject_cast<SliderField *>(field.data())) {
            if (!bar->isDragging() && std::abs(bar->value() - value.toDouble()) > 1e-6) bar->setValue(value.toDouble());
        } else if (auto *flag = qobject_cast<QCheckBox *>(field.data())) {
            flag->setChecked(value.toBool());
        } else if (auto *pick = qobject_cast<QComboBox *>(field.data()); pick && !pick->view()->isVisible()) {
            pick->setCurrentIndex(std::max(0, pick->findData(value.toString())));
        }
    }
    for (const auto &[field, paths] : m_3dColors) {
        auto *picker = qobject_cast<ColorPicker *>(field.data());
        if (!picker || picker->isAncestorOf(QApplication::focusWidget())) continue;
        float c[4] = {0, 0, 0, 1};
        for (int k = 0; k < paths.size() && k < 4; ++k) c[k] = float(std::clamp(m_engine->parameterValue(m_layerId, paths[k]).toDouble(), 0.0, 1.0));
        const QColor now = QColor::fromRgbF(c[0], c[1], c[2], c[3]);
        if (picker->property("shown").value<QColor>() != now) {
            picker->setProperty("shown", now);
            picker->setColor(now);
        }
    }
    if (m_adsrCurve) {
        AdsrCurve::Values shape;
        shape.attack = m_engine->parameterValue(m_layerId, QStringLiteral("synth/attack")).toDouble();
        shape.decay = m_engine->parameterValue(m_layerId, QStringLiteral("synth/decay")).toDouble();
        shape.sustain = m_engine->parameterValue(m_layerId, QStringLiteral("synth/sustain")).toDouble();
        shape.release = m_engine->parameterValue(m_layerId, QStringLiteral("synth/release")).toDouble();
        shape.hold = m_engine->parameterValue(m_layerId, QStringLiteral("synth/hold")).toDouble();
        shape.finalLevel = m_engine->parameterValue(m_layerId, QStringLiteral("synth/final")).toDouble();
        shape.biasAttack = m_engine->parameterValue(m_layerId, QStringLiteral("synth/biasAttack")).toDouble();
        shape.biasDecay = m_engine->parameterValue(m_layerId, QStringLiteral("synth/biasDecay")).toDouble();
        shape.biasRelease = m_engine->parameterValue(m_layerId, QStringLiteral("synth/biasRelease")).toDouble();
        m_adsrCurve->setValues(shape);
    }
    for (const auto &[field, key] : m_synthFields) {
        if (field && !field->isDragging() && !field->hasFocus()) {
            const QSignalBlocker block(field);
            field->setValue(m_engine->parameterValue(m_layerId, key).toDouble());
        }
    }
    if (m_audioView)
        m_audioView->refresh(); // the numbers as they are now (animated, recalled, undone), the cards made again if the chain changed
    refreshAudioMeters();
    if (m_toxStatus) {
        {
            Engine::Lock lock(&m_engine->mutex());
            const Layer *l = m_engine->layer(m_engine->indexOfId(m_layerId));
            if (l && l->toxPlayer) m_toxStatus->setText(l->toxPlayer->status());
        }
        if (m_layoutKey != layoutKey() && !m_toxRebuildQueued) {
            m_toxRebuildQueued = true;
            QTimer::singleShot(0, this, [this] { m_toxRebuildQueued = false; rebuild(); });
            return;
        }
        for (const auto &[field, path] : m_toxFields) {
            if (!field || field->hasFocus() || field->isAncestorOf(QApplication::focusWidget())) continue;
            const QJsonValue value = m_engine->parameterValue(m_layerId, path);
            const QSignalBlocker block(field);
            if (auto *n = qobject_cast<QDoubleSpinBox *>(field.data())) n->setValue(value.toDouble());
            else if (auto *b = qobject_cast<QCheckBox *>(field.data())) b->setChecked(value.toBool());
            else if (auto *t = qobject_cast<QLineEdit *>(field.data())) t->setText(value.toString());
            else if (auto *c = qobject_cast<QComboBox *>(field.data()); c && !c->view()->isVisible()) c->setCurrentIndex(c->findData(value.toString()));
        }
        for (const auto &[field, control] : m_toxColors) {
            if (!field || field->isAncestorOf(QApplication::focusWidget())) continue;
            auto value = [this, c = control](int k) { return std::clamp(m_engine->parameterValue(m_layerId, c.path(k)).toDouble(), 0.0, 1.0); };
            if (auto *picker = qobject_cast<ColorPicker *>(field.data()))
                picker->setColor(QColor::fromRgbF(float(value(0)), float(value(1)), float(value(2)), control.count == 4 ? float(value(3)) : 1.f));
        }
    }

    if (m_sourceColorSpace || m_sourceColorStatus) {
        QString space, status;
        {
            Engine::Lock lock(&m_engine->mutex());
            if (const Layer *l = m_engine->layer(m_engine->indexOfId(m_layerId))) {
                space = l->sourceColorSpace;
                status = sourceColorStatus(*l);
            }
        }
        if (m_sourceColorSpace && !m_sourceColorSpace->view()->isVisible()) {
            const QSignalBlocker blocker(m_sourceColorSpace);
            m_sourceColorSpace->setCurrentIndex(m_sourceColorSpace->findData(space));
        }
        if (m_sourceColorStatus) m_sourceColorStatus->setText(status);
    }
    // The fields show the values as they move (a snapshot's fade), unless Settings keeps them still until it is over
    const bool follow = SettingsPanel::followFades() || !m_engine->isFading();
    if (follow) for (const auto &[button, path] : m_textColors) {
        if (!button) continue;
        std::array<double, 3> rgb;
        if (!m_engine->animColorValue(m_layerId, path, &rgb)) continue;
        const QColor color = QColor::fromRgbF(rgb[0], rgb[1], rgb[2], m_engine->parameterValue(m_layerId, path + "/a").toDouble(1));
        if (button->property("color").value<QColor>() == color) continue;
        button->setProperty("color", color);
        button->setStyleSheet(QStringLiteral("background-color: %1; border: 1px solid #666; border-radius: 2px;").arg(color.name()));
    }
    if (follow) refreshSpatial();
    if (m_streamState) { // a live stream's state, as its decoder reports it
        QString text;
        {
            Engine::Lock lock(&m_engine->mutex());
            const Layer *l = m_engine->layer(m_engine->indexOfId(m_layerId));
            if (l && l->video && l->video->isLive()) {
                const VideoDecoder::LiveStatus st = l->video->liveStatus();
                switch (st.state) {
                case VideoDecoder::LiveState::Connecting: text = QStringLiteral("Connecting…"); break;
                case VideoDecoder::LiveState::Live: {
                    const QString codec = l->video->codecName();
                    text = QStringLiteral("Live") + (l->srcWidth > 0 ? QStringLiteral(" · %1×%2").arg(l->srcWidth).arg(l->srcHeight) : QString()) +
                           (codec.isEmpty() ? QString() : QStringLiteral(" · ") + codec);
                    break;
                }
                case VideoDecoder::LiveState::Reconnecting:
                    text = QStringLiteral("Reconnecting (attempt %1)").arg(st.attempts + 1) +
                           (st.reason.isEmpty() ? QString() : QStringLiteral(": ") + st.reason);
                    break;
                }
            }
        }
        if (m_streamState->text() != text) m_streamState->setText(text);
    }
    if (m_output) m_output->refreshStatus(); // mode set by ⌘F or a closed window, publishing states
    if (m_timecodeStatus) m_timecodeStatus->setText(m_engine->layerTimecodeStatus(m_layer));
    refreshTimecodeTransport();
    refreshClock();
    // ROI preview: the source picture, read back by the render thread while the editor is shown
    const bool wantPreview = m_roi && m_roi->isVisible();
    if (wantPreview) {
        m_engine->requestSourcePreview(m_layerId, 480);
        quint64 id = 0;
        const QImage img = m_engine->sourcePreview(&id);
        if (id == m_layerId && !img.isNull()) m_roi->setImage(img);
    } else if (m_previewing) {
        m_engine->requestSourcePreview(0);
    }
    m_previewing = wantPreview;
    // Values changed elsewhere (OSC, undo, a snapshot) follow in the fields
    if (follow) {
        QRectF roi;
        int roiMode = 0;
        std::array<QPointF, 4> roiPoints{};
        QColor add, remove;
        double temp = 0, tint = 0;
        unsigned masksRev = 0;
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(m_layer);
            if (!l) return;
            roi = l->roi;
            roiMode = l->roiMode;
            roiPoints = l->roiPoints;
            masksRev = l->masksRevision;
            add = QColor::fromRgbF(l->color.add[0], l->color.add[1], l->color.add[2]);
            remove = QColor::fromRgbF(l->color.remove[0], l->color.remove[1], l->color.remove[2]);
            temp = l->color.temp;
            tint = l->color.tint;
        }
        for (auto [field, value] : {std::pair{m_temp.data(), temp}, std::pair{m_tint.data(), tint}})
            if (field && !field->isDragging() && std::abs(field->value() - value) > 1e-3) field->setValue(value);
        if (m_roi) {
            m_roi->setRoi(roi);
            m_roi->setPolygon(roiMode, roiPoints);
        }
        if (m_roiMode) m_roiMode->setCurrentIndex(roiMode);
        if (m_roiRanges) m_roiRanges->setVisible(roiMode == 0);
        if (m_roiKeep) m_roiKeep->setVisible(roiMode == 0);
        if (m_colorAdd) m_colorAdd->setColor(add);
        if (m_colorRemove) m_colorRemove->setColor(remove);
        if (masksRev != m_masksRev) { // a snapshot (or OSC) changed them: the list and the fields follow
            m_masksRev = masksRev;
            refreshMasks();
        }
    }
    if (follow) {
        float opacity = 1, volume = 1;
        std::vector<float> routes;
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(m_layer);
            if (!l) return;
            opacity = l->opacity;
            volume = l->volume;
            for (const RouteField &r : m_routeFields) routes.push_back(l->opacityIn(r.viewport));
        }
        auto show = [](SliderField *f, double value) {
            if (f && !f->isDragging() && std::abs(f->value() - value) > 1e-3) f->setValue(value);
        };
        show(m_opacity, opacity * 100.0);
        show(m_volume, volume * 100.0);
        if (m_generatorParams) m_generatorParams->refresh();
        if (m_genSpeed) {
            double gs = 1;
            {
                Engine::Lock lk(&m_engine->mutex());
                Layer *l = m_engine->layer(m_layer);
                if (l && l->generator) gs = l->generator->speed;
            }
            show(m_genSpeed, gs);
        }
        if (m_effectParams) m_effectParams->refresh();
        for (const auto &[box, path] : m_fxSpeeds) {
            const double v = m_engine->parameterValue(m_layerId, path).toDouble(1.0);
            if (box && !box->hasFocus() && std::abs(box->value() - v) > 1e-3) {
                QSignalBlocker block(box);
                box->setValue(v);
            }
        }
        for (size_t k = 0; k < m_routeFields.size(); ++k) {
            const RouteField &r = m_routeFields[k];
            if (!r.field || r.field->isDragging()) continue;
            *r.current = routes[k];
            show(r.field, routes[k] * 100.0);
        }
    }
    bool playing;
    double d, p, in, out, speed;
    {
        Engine::Lock lk(&m_engine->mutex());
        Layer *l = m_engine->layer(m_layer);
        if (!l || (l->type != SourceType::Video && l->type != SourceType::Audio)) return;
        in = l->inPoint;
        out = l->outPoint;
        playing = l->playing;
        speed = l->speed;
        d = l->duration();
        p = l->position();
        if (l->video && m_pictureFact && l->frame.layout && m_pictureFact->text() != l->frame.layout->description)
            m_pictureFact->setText(l->frame.layout->description);
    }
    // The transport follows what the engine does (play from a key, OSC, the end of a one-shot)
    if (m_playButtons) {
        const int on = !playing ? 1 : (speed < 0 ? 0 : 2);
        if (QAbstractButton *b = m_playButtons->button(on); b && !b->isChecked()) b->setChecked(true);
    }
    if (m_position && !m_position->isDragging()) {
        m_position->setRange(0, std::max(0.01, d));
        m_position->setValue(p);
    }
    if (!follow) return;
    if (m_speed && !m_speed->isDragging() && std::abs(m_speed->value() - speed * 100) > 0.5)
        m_speed->setValue(speed * 100);
    if (m_loop && !m_loop->isDragging()) {
        m_loop->setRange(0, std::max(0.01, d));
        m_loop->setValues(in, out < 0 ? d : out);
    }
}


QString LayerInspector::layoutKey() const
{
    Engine::Lock lock(&m_engine->mutex());
    const Layer *layer = m_engine->layer(m_layer);
    if (!layer) return {};
    QStringList key{QString::number(layer->id), QString::number(int(layer->type)), layer->sourcePath,
        QString::number(layer->isGroup), QString::number(layer->isViewport), QString::number(m_engine->isLocked(m_layer)),
        QString::number(bool(m_engine->mappingZoneFor(*layer))), QString::number(layer->mappingZone),
        QString::number(bool(layer->timecode)), QString::number(layer->sourceLayer), QString::number(int(layer->sourceTap)), QString::number(layer->psdLayer),
        layer->videoSource.pattern, QString::number(layer->videoSource.fps), QString::number(layer->videoSource.live),
        QString::number(layer->videoSource.rtspTcp)};
    if (layer->type == SourceType::Model) key << QString::number(layer->modelMaterial);
    if (layer->timecode) key << QString::fromUtf8(QJsonDocument(layer->timecode->toJson()).toJson(QJsonDocument::Compact));
    if (layer->toxPlayer) key << QString::number(layer->toxPlayer->revision());
    if (layer->audioEffects)
        key << QString::number(layer->audioEffects->revision());
    for (const auto &effect : layer->effects) key << effect->path();
    if (layer->clockGen) { // a Countdown, Stopwatch or Clock: its fields show its settings (changed by a recall: made again)
        const ClockSettings c = layer->clockGen->settings();
        key << clockKindKey(c.kind) << QString::number(int(c.target)) << QString::number(c.duration, 'g', 12)
            << c.targetTime.toString() << QString::number(c.offset, 'g', 12) << c.format << c.customFormat
            << QString::number(c.fps) << QString::number(int(c.atZero)) << c.zeroText << c.overtimeColor.name(QColor::HexArgb)
            << QString::number(c.seconds) << QString::number(c.date) << c.zone;
    }
    return key.join(QChar(0x1f));
}

// The levels of the sound, where it is watched: the Source tab (the layer's output), the Audio FX tab (the source, the
// selected FX, the output). Read from the audio thread's atomics, a few times a second.
void LayerInspector::refreshAudioMeters()
{
    if (!m_meter && !m_audioSourceMeter && !m_audioOutputMeter && !m_sonificationSwatch)
        return;
    std::shared_ptr<AudioStream> stream;
    {
        Engine::Lock lock(&m_engine->mutex());
        const Layer *l = m_engine->layer(m_engine->indexOfId(m_layerId));
        if (l) stream = l->audio;
    }
    auto show = [](LevelMeter *meter, const AudioMeter *level) {
        if (meter) meter->setLevels(level ? level->peak(0) : 0.f, level ? level->peak(1) : 0.f);
    };
    show(m_meter, stream ? &stream->outputMeter() : nullptr);
    show(m_audioSourceMeter, stream ? &stream->sourceMeter() : nullptr);
    show(m_audioOutputMeter, stream ? &stream->outputMeter() : nullptr);
    if (m_sonificationSwatch && stream && stream->generator()) {
        const auto rgb = stream->generator()->color();
        const QColor c = QColor::fromRgbF(std::clamp(rgb[0], 0.f, 1.f), std::clamp(rgb[1], 0.f, 1.f), std::clamp(rgb[2], 0.f, 1.f));
        m_sonificationSwatch->setStyleSheet(QStringLiteral("background:%1; border:1px solid #555;").arg(c.name()));
    }
}

void LayerInspector::refreshAfterRecall()
{
    if (m_layoutKey != layoutKey()) rebuild();
    else refreshDynamic();
}

namespace {
class SetAudioEffectsCommand final : public QUndoCommand {
    Engine *engine;
    quint64 layer;
    QJsonArray before, after;
    bool first = true;
    void apply(const QJsonArray &state)
    {
        const int index = engine->indexOfId(layer);
        QString error;
        if (index >= 0 && !engine->setAudioEffectsJson(index, state, &error, true))
            qWarning("Audio FX undo: %s", qPrintable(error));
    }

public:
    SetAudioEffectsCommand(Engine *e, quint64 id, QJsonArray old, QJsonArray next, const QString &text)
        : QUndoCommand(text), engine(e), layer(id), before(std::move(old)), after(std::move(next))
    {
    }
    void undo() override { apply(before); }
    void redo() override
    {
        if (first) {
            first = false;
            return;
        }
        apply(after);
    }
};
} // namespace
bool LayerInspector::replaceAudioEffects(const QJsonArray &after, const QString &text)
{
    const int index = m_engine->indexOfId(m_layerId);
    if (index < 0)
        return false;
    const auto before = m_engine->audioEffectsJson(index);
    QString error;
    if (!m_engine->setAudioEffectsJson(index, after, &error)) {
        QMessageBox::warning(this, QStringLiteral("Audio FX"), error);
        return false;
    }
    m_undo->push(new SetAudioEffectsCommand(m_engine, m_layerId, before, m_engine->audioEffectsJson(index), text));
    emit layerChanged();
    return true;
}

namespace {
// What the shared effects view hands over for each number (its label and its field, with the layer's address of it): the layer's own right-click
// on a number, which animates it and puts it in a preset
class LayerFieldBinder final : public pxs::FieldBinder {
    AnimateMenu *menu;

public:
    explicit LayerFieldBinder(AnimateMenu *m) : menu(m) {}
    void attach(QWidget *label, QWidget *field, const QString &address) override
    {
        menu->attach({label, field}, {address});
    }
};

struct AudioFxKeeper final : QObject {
    using QObject::QObject;
    std::unique_ptr<AudioEffectsHost> host;
    std::unique_ptr<LayerFieldBinder> binder;
};
} // namespace

// The Audio FX tab: the chain shared with the other applications (pxs::EffectsView: the cards, their numbers, the response of the filters),
// with the level of the sound where it is worth watching: what comes in (the source) above it, what leaves the layer (after the chain and
// its fader) below it, and the level of each effect in its card.
QWidget *LayerInspector::buildAudioEffects()
{
    auto *panel = new QWidget;
    panel->setObjectName(QStringLiteral("audioFXPanel"));
    auto *column = new QVBoxLayout(panel);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(6);

    auto addMeter = [column](const QString &name, QPointer<LevelMeter> *keep) {
        auto *row = new QHBoxLayout;
        auto *label = new QLabel(name);
        label->setStyleSheet("color:#8a8a8e;");
        label->setMinimumWidth(40);
        auto *meter = new LevelMeter(name);
        *keep = meter;
        row->addWidget(label);
        row->addWidget(meter, 1);
        column->addLayout(row);
    };
    addMeter(QStringLiteral("Source"), &m_audioSourceMeter);

    AudioEffectsHost::Edits edits;
    edits.locked = [this] { return m_engine->isLocked(m_layer); };
    edits.state = [this] { return m_engine->audioEffectsJson(m_engine->indexOfId(m_layerId)); };
    edits.replace = [this](const QJsonArray &after, const QString &text) { return replaceAudioEffects(after, text); };
    edits.setValue = [this](const QString &address, const QJsonValue &value, const QString &text) {
        setValue(address, value, text);
        emit layerChanged();
    };
    auto host = std::make_unique<AudioEffectsHost>(m_engine, m_layerId, std::move(edits), this);
    auto binder = std::make_unique<LayerFieldBinder>(m_animate);
    auto *view = new pxs::EffectsView(*host);
    view->setChainSwitchVisible(false); // the page's title switches the chain; its own switch stays the one animated and kept in presets
    view->setFieldBinder(binder.get());
    // They are the view's to keep: they go with it
    auto *keeper = new AudioFxKeeper(view);
    keeper->host = std::move(host);
    keeper->binder = std::move(binder);
    m_audioView = view;
    column->addWidget(view, 1);
    addMeter(QStringLiteral("Output"), &m_audioOutputMeter);
    return panel;
}
