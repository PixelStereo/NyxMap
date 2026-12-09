#include "MainWindow.h"
#include "ConsolePanel.h"
#include "StatusLine.h"
#include "AdaptiveSplitter.h"
#include "NyxMapVersion.h"
#include "PresetEditor.h"
#include "Commands.h"
#include "Model3D.h"
#ifdef Q_OS_MACOS
#include "MacPresentation.h"
#endif
#include <QElapsedTimer>
#include <QRadioButton>
#include <QFormLayout>
#include <QDialogButtonBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QCheckBox>
#include <memory>
#include "Engine.h"
#include "ProcessMemory.h"
#include "LayerInspector.h"
#include "LayerTable.h"
#include "ControlsPanel.h"
#include "ControlsWeb.h"
#include "RemoteServer.h"
#include "InteractionPanel.h"
#include "MappingView.h"
#include "PreviewWorkspace.h"
#include "CompositionPanel.h" // CompositionPanel
#include "MediaBin.h"
#include "LogPanel.h"
#include "SnapshotPanel.h"
#include "StepInspector.h"
#include "LibraryRail.h"
#include "SequencePanel.h"
#include "SequenceFeedback.h"
#include "TimelinePanel.h"
#include "OutputWindow.h"
#include "Osc.h"
#include "SettingsPanel.h"
#include "FixturePanel.h"
#include "FixtureInspector.h"
#include <pxs/devicemanager/Context.h>
#include <pxs/devicemanager/DmxPage.h>
#include <pxs/devicemanager/Manager.h>
#include <pxs/devicemanager/Pages.h>
#include <pxs/devicemanager/TimecodeOutputsPage.h>
#include <pxs/devicemanager/RailIcons.h>
#include <pxs/DeviceManagerWindow.h>
#include "Widgets.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDockWidget>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QGuiApplication>
#include <QHostAddress>
#include <QFrame>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QAbstractSpinBox>
#include <QAbstractItemView>
#include <QHeaderView>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QStatusTipEvent>
#include <QTextDocument>
#include <QLabel>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QLocale>
#include <QShortcut>
#include <QShowEvent>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QListWidget>
#include <QStackedWidget>
#include <QComboBox>
#include <QThread>
#include <QUndoStack>
#include <QVBoxLayout>
#include <QUrl>
#include <algorithm>
#include <cmath>

static const QStringList kIsfExt = {"fs", "frag"};

namespace {
// A panel in a window of its own, kept across runs (its geometry): the Window menu and its shortcut show or hide it
class FloatingPanelWindow final : public QWidget
{
public:
    FloatingPanelWindow(const QString &title, const char *geometryKey, QWidget *content, QWidget *parent)
        : QWidget(parent, Qt::Window | Qt::Tool), m_geometryKey(geometryKey)
    {
        setWindowTitle(title);
        setObjectName(title);
        resize(520, 760);
        auto *column = new QVBoxLayout(this);
        column->setContentsMargins(10, 10, 10, 10);
        column->addWidget(content);
        QSettings settings;
        restoreGeometry(settings.value(QLatin1String(m_geometryKey)).toByteArray());
    }

protected:
    void hideEvent(QHideEvent *event) override
    {
        QSettings settings;
        settings.setValue(QLatin1String(m_geometryKey), saveGeometry());
        QWidget::hideEvent(event);
    }

private:
    const char *m_geometryKey;
};

class CueWorkspaceTabs final : public QTabBar
{
public:
    CueWorkspaceTabs()
    {
        // Keep the shared tab fills and hide their border and underline.
        setStyleSheet(QStringLiteral("QTabBar::tab { padding-left: 16px; }") +
                      QStringLiteral("QTabBar::tab, QTabBar::tab:selected, QTabBar::tab:hover:!selected {"
                                     " border-color: transparent; border-bottom-color: transparent; }"));
        addCueTab(QStringLiteral("Sequences"), theme::CueKind::Sequence); // with the library (snapshots, presets) in its rail
        addCueTab(QStringLiteral("Timelines"), theme::CueKind::Timeline);
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QTabBar::paintEvent(event);
        QPainter painter(this);
        for (int i = 0; i < count(); ++i) {
            const QRect tab = tabRect(i);
            painter.fillRect(QRect(tab.left() + 6, tab.top() + 6, 3, tab.height() - 12),
                             theme::cueColor(theme::CueKind(tabData(i).toInt())));
        }
    }

private:
    void addCueTab(const QString &label, theme::CueKind kind)
    {
        setTabData(addTab(label), int(kind));
    }
};
}

// STOP ALL: Ctrl+Esc, Cmd+Esc on macOS (Qt's Control is Cmd there), as the platform writes it ("Ctrl+Esc", "⌘Esc")
static QString emergencyStopKeyText()
{
    return QKeySequence(Qt::CTRL | Qt::Key_Escape).toString(QKeySequence::NativeText);
}

static QScrollArea *scrolled(QWidget *w)
{
    auto *s = new QScrollArea;
    s->setWidget(w);
    s->setWidgetResizable(true);
    s->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    s->setFrameShape(QFrame::NoFrame);
    return s;
}

// A pane may need more room than a tiled window can give it. Keep its controls
// reachable through scrollbars instead of propagating their minimum to the window.
namespace {
// Qt counts the horizontal bar in a scroll area's minimum height even when that bar is never shown: without it, a pane
// whose horizontal bar is off asks no more height than its vertical bar needs
class WorkspaceScrollArea final : public QScrollArea
{
public:
    QSize minimumSizeHint() const override
    {
        QSize s = QScrollArea::minimumSizeHint();
        if (horizontalScrollBarPolicy() == Qt::ScrollBarAlwaysOff) s.rheight() -= horizontalScrollBar()->sizeHint().height();
        return s;
    }
};

// Each inspector page scrolls its own body. The splitter must reserve enough
// height for the layer controls without inheriting the other pages' minima.
class InspectorTabs final : public QTabWidget
{
public:
    explicit InspectorTabs(QWidget *layerHeader) : m_layerHeader(layerHeader)
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }

    QSize minimumSizeHint() const override
    {
        return {0, tabBar()->minimumSizeHint().height() + m_layerHeader->minimumSizeHint().height()};
    }

private:
    QWidget *m_layerHeader;
};
} // namespace

// The bottom workspace and the timing inspector on its right: where the window is too narrow for both, the inspector folds away
// (a drag on the handle brings it back), as the other columns stack or shrink so that the window keeps its compact sizes
class InspectorSplitter : public QSplitter
{
public:
    explicit InspectorSplitter(int minWidth) : QSplitter(Qt::Horizontal), m_minWidth(minWidth) {}

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        const bool narrow = event->size().width() < m_minWidth;
        if (narrow != m_narrow && count() == 2) {
            m_narrow = narrow;
            if (narrow) {
                m_kept = sizes();
                setSizes({event->size().width(), 0});
            } else if (m_kept.size() == 2 && m_kept[1] > 0) {
                setSizes(m_kept);
            }
        }
        QSplitter::resizeEvent(event);
    }

private:
    int m_minWidth;
    bool m_narrow = false;
    QList<int> m_kept;
};

static QScrollArea *workspacePane(QWidget *w, const QString &name)
{
    auto *area = new WorkspaceScrollArea;
    area->setWidget(w);
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    area->setFrameShape(QFrame::NoFrame);
    area->setObjectName(name);
    area->setSizeAdjustPolicy(QAbstractScrollArea::AdjustIgnored);
    return area;
}

static QLayout *inspectorBody(LayerInspector *inspector, const QString &name)
{
    auto *body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);

    // Keep the categories separate from the parameters, with their own scroll
    // only when the sequencer leaves too little room for all their buttons.
    QWidget *rail = inspector->railWidget();
    auto *railScroll = workspacePane(rail, QStringLiteral("inspectorRailScroll"));
    railScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    railScroll->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Ignored);
    const int railWidth = rail->width();
    railScroll->setFixedWidth(railWidth);
    QObject::connect(railScroll->verticalScrollBar(), &QScrollBar::rangeChanged, railScroll,
            [railScroll, railWidth](int minimum, int maximum) {
        const int scrollWidth = maximum > minimum ? railScroll->verticalScrollBar()->sizeHint().width() : 0;
        railScroll->setFixedWidth(railWidth + scrollWidth);
    });
    body->addWidget(railScroll);

    auto *scroll = workspacePane(inspector, name);
    scroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    body->addWidget(scroll, 1);
    return body;
}

MainWindow::MainWindow(Engine *engine, QWidget *parent) : QMainWindow(parent), m_engine(engine)
{
    m_status = new StatusLine(this);
    setStatusBar(m_status);
    setAcceptDrops(true);
    resize(1600, 980);
    m_undo = new QUndoStack(this);
    new PresetEditor(m_engine, m_undo, this); // presets: the selected one, Edit mode (PresetEditor::instance())
    m_undo->setUndoLimit(500);

    QSettings s;
    m_engine->library().setUserFolders(s.value("isf/folders").toStringList());
    m_engine->library().setSystemVisibility({s.value("isf/showSystemGenerators", true).toBool(),
                                           s.value("isf/showSystemFX", true).toBool(),
                                           s.value("isf/showSystemTransitions", true).toBool()});
    m_engine->library().scan();

    // --- Top: media bin | preview and mapping | Layer / Composition tabs
    m_bin = new MediaBin(m_engine);
    m_bin->setMinimumWidth(260);
    m_view = new MappingView(m_engine);
    m_view->setUndoStack(m_undo);
    m_inspector = new LayerInspector(m_engine, m_undo);
    m_composition = new CompositionPanel(m_engine);
    m_composition->setUndoStack(m_undo);
    m_tabs = new InspectorTabs(m_inspector->pinnedHeader());
    m_tabs->setObjectName(QStringLiteral("mainInspectorTabs"));
    // The layer's tab: its header pinned at the top (picker, Enable / lock / Solo / name), the rest scrolling under it
    auto *layerPage = new QWidget;
    auto *layerColumn = new QVBoxLayout(layerPage);
    layerColumn->setContentsMargins(0, 0, 0, 0);
    layerColumn->setSpacing(0);
    layerColumn->addWidget(m_inspector->pinnedHeader());
    layerColumn->addLayout(inspectorBody(m_inspector, QStringLiteral("layerInspectorBodyScroll")), 1);
    // One inspector: the menu at the top picks a viewport (they come first), a layer or a group; under it, the panel of what is
    // picked. A fixture picked in the list or in the view has its own panel here, with its own menu.
    m_inspectorStack = new QStackedWidget;
    m_inspectorStack->setObjectName(QStringLiteral("inspectorStack"));
    m_inspectorStack->addWidget(layerPage); // 0: a layer or a group
    m_tabs->addTab(m_inspectorStack, QStringLiteral("Inspector"));
    // The Viewports tab, between Inspector and Composition: the list of every viewport (+ and − to add and delete; several can be
    // selected to edit or paste onto at once), and under it the parameters of the one picked
    auto *viewportPage = m_viewportsTab = new QWidget;
    auto *viewportLayout = new QVBoxLayout(viewportPage);
    viewportLayout->setContentsMargins(0, 0, 0, 0);
    viewportLayout->setSpacing(4);
    auto *viewportHeader = new QHBoxLayout; // no title: the tab says Viewports
    viewportHeader->setContentsMargins(0, 0, 0, 0);
    auto *newViewport = new QPushButton(QStringLiteral("+"));
    newViewport->setObjectName(QStringLiteral("addViewport"));
    newViewport->setFixedWidth(30);
    newViewport->setToolTip(QStringLiteral("New viewport: another window onto the composition, with its own size, screen and publishing"));
    connect(newViewport, &QPushButton::clicked, this, &MainWindow::addViewport);
    auto *removeViewport = new QPushButton(QStringLiteral("−"));
    removeViewport->setObjectName(QStringLiteral("removeViewport"));
    removeViewport->setFixedWidth(30);
    removeViewport->setToolTip(QStringLiteral("Delete the selected viewports"));
    connect(removeViewport, &QPushButton::clicked, this, [this] {
        showInspectorPage(1);
        removeCurrentLayer();
    });
    viewportHeader->addWidget(newViewport);
    viewportHeader->addWidget(removeViewport);
    viewportHeader->addStretch(1);
    viewportLayout->addLayout(viewportHeader);
    m_viewportList = new QListWidget;
    m_viewportList->setObjectName(QStringLiteral("viewportList"));
    m_viewportList->setFixedHeight(86);
    m_viewportList->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_viewportList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    viewportLayout->addWidget(m_viewportList);
    connect(m_viewportList, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        const quint64 id = item->data(Qt::UserRole).toULongLong();
        const QString name = item->text();
        const auto before = cmd::SetLayerProp::read(m_engine, id, cmd::SetLayerProp::Name);
        if (before.isValid() && before.toString() != name)
            m_undo->push(new cmd::SetLayerProp(m_engine, id, cmd::SetLayerProp::Name, before, name));
    });
    // As on the layers: copy one viewport's attributes, paste some or all of them onto the viewports selected
    m_viewportList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_viewportList, &QListWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QListWidgetItem *item = m_viewportList->itemAt(pos);
        if (item && !item->isSelected()) m_viewportList->setCurrentItem(item);
        const int row = item ? m_engine->indexOfId(item->data(Qt::UserRole).toULongLong()) : -1;
        QMenu menu(this);
        if (row >= 0) menu.addAction(QStringLiteral("Copy Attributes"), this, [this, row] { copyLayerParams(row); });
        addPasteMenu(&menu, row >= 0, true);
        menu.exec(m_viewportList->viewport()->mapToGlobal(pos));
    });
    m_viewportInspector = new LayerInspector(m_engine, m_undo);
    m_viewportInspector->setObjectName(QStringLiteral("viewportInspector"));
    m_viewportInspector->hidePicker(); // the list above picks the viewport
    viewportLayout->addWidget(m_viewportInspector->pinnedHeader());
    viewportLayout->addLayout(inspectorBody(m_viewportInspector, QStringLiteral("viewportInspectorBodyScroll")), 1);
    m_tabs->addTab(viewportPage, QStringLiteral("Viewports"));
    m_compositionTab = scrolled(m_composition);
    m_tabs->addTab(m_compositionTab, QStringLiteral("Composition"));
    connect(m_viewportList, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        m_selectedViewport = item ? item->data(Qt::UserRole).toULongLong() : 0;
        const int index = m_engine->indexOfId(m_selectedViewport);
        m_viewportInspector->setLayer(index);
        updateCoTargets();
        if (viewportMode()) {
            m_view->setLayer(index);
            if (m_timelineWindow) m_timelineWindow->setCurrentLayer(m_selectedViewport);
        }
    });
    connect(m_viewportList, &QListWidget::itemSelectionChanged, this, &MainWindow::updateCoTargets);
    auto onPage = [this](bool viewports, bool layerPage) {
        if (viewports) {
            m_view->setLayer(m_engine->indexOfId(m_selectedViewport));
            if (m_timelineWindow) m_timelineWindow->setCurrentLayer(m_selectedViewport);
        } else if (layerPage && m_layerTable) {
            const int row = m_layerTable->currentRow();
            m_view->setLayer(row);
            if (m_timelineWindow) m_timelineWindow->setCurrentLayer(m_engine->layerId(row));
        }
    };
    // What the mapping view and the timelines follow: the viewport of the Viewports tab, or the layer of the Inspector's layer page
    connect(m_tabs, &QTabWidget::currentChanged, this, [this, onPage](int) {
        onPage(viewportMode(), m_tabs->currentWidget() == m_inspectorStack && m_inspectorStack->currentIndex() == 0);
    });
    connect(m_inspectorStack, &QStackedWidget::currentChanged, this, [this, onPage](int page) {
        if (m_tabs->currentWidget() == m_inspectorStack) onPage(false, page == 0);
    });
    connect(m_viewportInspector, &LayerInspector::layerChanged, this, [this] { refreshLayerList(); markDirty(); });
    connect(m_viewportInspector, &LayerInspector::mappingChanged, m_view, qOverload<>(&QWidget::update));
    connect(m_viewportInspector, &LayerInspector::projectEdited, this, &MainWindow::markDirty);
    // Pixel mapping: the selected fixture's settings here (its list is on the left), the DMX outputs in Composition
    m_fixtureInspector = new FixtureInspector(m_engine, m_undo);
    m_fixtureInspector->setObjectName(QStringLiteral("fixtureInspector"));
    m_fixtureTab = new QWidget;
    auto *fixtureColumn = new QVBoxLayout(m_fixtureTab);
    fixtureColumn->setContentsMargins(0, 0, 0, 0);
    fixtureColumn->setSpacing(4);
    auto *fixtureRow = new QHBoxLayout; // the menu of the fixtures, as the layers have theirs
    fixtureRow->setContentsMargins(0, 0, 0, 0);
    fixtureRow->setSpacing(4);
    auto *fixturePrev = new QToolButton, *fixtureNext = new QToolButton;
    fixturePrev->setText(QStringLiteral("◀"));
    fixtureNext->setText(QStringLiteral("▶"));
    fixturePrev->setToolTip(QStringLiteral("The fixture before"));
    fixtureNext->setToolTip(QStringLiteral("The fixture after"));
    m_fixturePicker = new QComboBox;
    m_fixturePicker->setObjectName(QStringLiteral("fixturePicker"));
    m_fixturePicker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_fixturePicker->setMinimumContentsLength(12);
    m_fixturePicker->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_fixturePicker->setMaxVisibleItems(24);
    m_fixturePicker->setToolTip(QStringLiteral("The fixture inspected: pick another (the Fixtures list follows)"));
    fixtureRow->addWidget(fixturePrev);
    fixtureRow->addWidget(m_fixturePicker, 1);
    fixtureRow->addWidget(fixtureNext);
    fixtureColumn->addLayout(fixtureRow);
    fixtureColumn->addWidget(scrolled(m_fixtureInspector), 1);
    m_inspectorStack->addWidget(m_fixtureTab); // 1: a fixture
    connect(fixturePrev, &QToolButton::clicked, this, [this] { stepFixturePicker(-1); });
    connect(fixtureNext, &QToolButton::clicked, this, [this] { stepFixturePicker(1); });
    connect(m_engine, &Engine::fixturesChanged, this, [this] { refreshFixturePicker(); });
    connect(m_fixtureInspector, &FixtureInspector::projectEdited, this, &MainWindow::markDirty);
    // The Device Manager: the manager of every PixelStereo application, in a window of its own (Window > Device Manager). The history of the
    // manager is the application's: one undo for everything the user does. Its pages: the addresses (OSC, OSCQuery, MIDI) and the DMX
    // outputs the devices keep (the engine sends its own DMX, so there is no grid to send by hand). The clocks stay the engine's own
    // (the Timecode outputs of the Timeline), as the DMX fixtures are the Fixtures tab's
    m_deviceContext = std::make_unique<pxs::devicemanager::Context>(m_engine->devices(), QStringLiteral("NyxMap"));
    m_deviceContext->history.setStack(m_undo);
    auto *deviceManager = new pxs::devicemanager::Manager(*m_deviceContext);
    {
        using pxs::devicemanager::Kind;
        namespace icons = pxs::devicemanager::railicons;
        auto &devices = m_engine->devices();
        const auto count = [&devices](Kind kind) {
            return [&devices, kind] {
                int n = 0;
                for (const auto *d : devices.all()) n += d->kind == kind;
                return n;
            };
        };
        const auto online = [&devices](Kind kind) {
            return [&devices, kind] {
                for (const auto *d : devices.all()) {
                    if (d->kind != kind) continue;
                    if (devices.online(d->id)) return true;
                    for (const auto &p : d->patches)
                        if (devices.patchOnline(p)) return true;
                }
                return false;
            };
        };
        deviceManager->addPage({tr("OSC"), tr("Receivers to send messages to"), icons::osc, new pxs::devicemanager::OscPage(*m_deviceContext), Kind::Osc,
                                tr("Nothing is sent to an OSC device."), count(Kind::Osc), online(Kind::Osc)});
        deviceManager->addPage({tr("OSCQuery"), tr("Servers found on the network, their values and controls"), icons::oscquery,
                                new pxs::devicemanager::OscQueryPage(*m_deviceContext), Kind::OscQuery,
                                tr("The trees of the servers are not shown, and nothing is written to them."), count(Kind::OscQuery), online(Kind::OscQuery)});
        deviceManager->addPage({tr("MIDI"), tr("Devices, the ports they are on, and what comes in"), icons::midi,
                                new pxs::devicemanager::MidiPage(*m_deviceContext), Kind::Midi,
                                tr("Nothing is sent to MIDI and no input is heard. The ports stay declared."), count(Kind::Midi), online(Kind::Midi)});
        // The DMX page without a sender: the engine sends its own DMX, so the outputs are the devices' and the grid only shows the network. The two
        // inputs (Art-Net, sACN) are the machine's, not the project's: kept in the settings, and off until they are switched on
        auto *dmxPage = new pxs::devicemanager::DmxPage(*m_deviceContext);
        {
            QList<pxs::devicemanager::DmxInput> inputs{pxs::devicemanager::DmxInput::fromJson({}, false), pxs::devicemanager::DmxInput::fromJson({}, true)};
            for (auto &in : inputs) in.enabled = false;
            const QJsonDocument saved = QJsonDocument::fromJson(QSettings().value(QStringLiteral("deviceManager/dmxInputs")).toByteArray());
            if (saved.isArray() && saved.array().size() == 2)
                inputs = {pxs::devicemanager::DmxInput::fromJson(saved.array().at(0).toObject(), false),
                          pxs::devicemanager::DmxInput::fromJson(saved.array().at(1).toObject(), true)};
            dmxPage->setInputs(inputs);
            connect(dmxPage, &pxs::devicemanager::DmxPage::inputsEdited, this, [dmxPage] {
                QJsonArray list;
                for (const auto &in : dmxPage->inputs()) list.append(in.toJson());
                QSettings().setValue(QStringLiteral("deviceManager/dmxInputs"), QJsonDocument(list).toJson(QJsonDocument::Compact));
            });
        }
        deviceManager->addPage({tr("DMX"), tr("Art-Net and sACN outputs and inputs, and the network monitor"), icons::dmx, dmxPage, std::nullopt,
                                QString(), // the engine sends its own DMX: the rail cannot mute it
                                [&devices] { return int(devices.dmxOutputs().size()); },
                                [&devices] {
                                    for (const auto &o : devices.dmxOutputs())
                                        if (o.enabled) return true;
                                    return false;
                                }});
        // The Timecode page without a clock: the clocks are the Timecode generators' (layers), the page patches where each one is sent (MTC on
        // MIDI ports, LTC on audio channels) and says which layer drives it
        auto *timecodePage = new pxs::devicemanager::TimecodeOutputsPage(*m_deviceContext,
            tr("No timecode output yet.\nPress + to make one, then choose it in the Output of a Timecode generator."));
        timecodePage->drivenBy = [this](quint64 output) {
            const int user = m_engine->timecodeOutputUser(output);
            if (user < 0) return QString();
            Engine::Lock lk(&m_engine->mutex());
            const Layer *l = m_engine->layer(user);
            return l ? tr("Layer %1").arg(l->name) : QString();
        };
        deviceManager->addPage({tr("Timecode"), tr("Where the Timecode generators are sent: MTC on MIDI ports, LTC on audio channels"), icons::timecode,
                                timecodePage, std::nullopt, QString(), // the engine sends its own timecode: the rail cannot mute it
                                count(Kind::Timecode), [this] { return !m_engine->timecodeOutputs().empty(); }});
        deviceManager->showPage(0);
    }
    deviceManager->setObjectName(QStringLiteral("showDevices"));
    m_deviceWindow = new pxs::devices::DeviceManagerWindow(this, deviceManager);
    connect(m_engine, &Engine::deviceConfigurationChanged, this, &MainWindow::markDirty);
    m_settings = new SettingsPanel(m_engine);
    m_settingsTab = scrolled(m_settings);
    m_tabs->addTab(m_settingsTab, QStringLiteral("Settings"));
    connect(m_settings, &SettingsPanel::playModeChanged, this,
            [this] { m_engine->setDefaultPlayMode(SettingsPanel::defaultPlayMode()); });
    VideoDecoder::setHardwareDecoding(SettingsPanel::hardwareDecoding());
    connect(m_settings, &SettingsPanel::hardwareDecodingChanged, this,
            [] { VideoDecoder::setHardwareDecoding(SettingsPanel::hardwareDecoding()); });
    // Rendering: the machine's defaults, and the main screen's refresh rate (the pace without an output shown)
    m_engine->setRenderDefaults(SettingsPanel::renderDefaults());
    auto screenRate = [this] {
        if (QScreen *sc = QGuiApplication::primaryScreen()) m_engine->setScreenRefreshRate(sc->refreshRate());
    };
    screenRate();
    connect(qApp, &QGuiApplication::primaryScreenChanged, this, screenRate);
    connect(m_settings, &SettingsPanel::oscChanged, this, &MainWindow::startOsc);
    connect(m_settings, &SettingsPanel::remoteChanged, this, &MainWindow::startRemote);
    connect(m_settings, &SettingsPanel::oscChanged, this, &MainWindow::startRemote); // it listens where OSC does
    // The sequence's state sent by OSC to a remote interface (Companion, TouchOSC…)
    m_feedback = new SequenceFeedback(m_engine, this);
    auto applyFeedback = [this] {
        const auto targets = SettingsPanel::feedbackEnabledTargets();
        m_feedback->setTargets(targets);
        m_feedback->setEnabled(!targets.isEmpty());
    };
    applyFeedback();
    connect(m_settings, &SettingsPanel::feedbackChanged, this, applyFeedback);
    // Default transition of the sources changed by a snapshot
    m_engine->setDefaultTransition(SettingsPanel::defaultTransition(m_engine->library()));
    m_settings->setTransitions(m_engine->library().transitions(), m_engine->defaultTransition());
    connect(m_settings, &SettingsPanel::transitionChanged, this, [this](const QString &p) { m_engine->setDefaultTransition(p); });
    connect(m_settings, &SettingsPanel::isfLibraryChanged, this, [this](bool rescan) {
        if (rescan) rescanLibrary();
        else refreshLibrary();
    });
    m_tabs->setMinimumWidth(390);

    // Left: Media Bin and Layers, two tabs (Shift+1 / Shift+2). Dragging a media over the Layers tab opens it.
    m_layerTable = new LayerTable;
    m_leftTabs = new QTabWidget;
    m_leftTabs->setObjectName(QStringLiteral("workspaceLeftTabs"));
    m_leftTabs->addTab(m_bin, QStringLiteral("Media Bin"));
    m_leftTabs->addTab(m_layerTable, QStringLiteral("Layers"));
    // The fixtures (DMX lights) have a tab of their own, after the layers
    m_fixtures = new FixturePanel(m_engine, m_undo);
    m_fixtures->setObjectName(QStringLiteral("fixturePanel"));
    m_leftTabs->addTab(m_fixtures, QStringLiteral("Fixtures"));
    // A fixture picked in the list or in the view: selected in both, its settings shown
    auto showFixture = [this](quint64 id) {
        m_view->setFixture(id);
        m_fixtureInspector->setFixture(id);
        refreshFixturePicker();
        if (id) showInspectorPage(2); // 2: a fixture (showInspectorPage)
    };
    connect(m_fixturePicker, qOverload<int>(&QComboBox::activated), this, [this, showFixture](int k) {
        const quint64 id = m_fixturePicker->itemData(k).toULongLong();
        if (!id) return;
        m_fixtures->selectFixture(id);
        showFixture(id);
    });
    connect(m_fixtures, &FixturePanel::fixtureSelected, this, showFixture);
    connect(m_view, &MappingView::fixturePicked, this, [this, showFixture](quint64 id) {
        m_fixtures->selectFixture(id);
        showFixture(id);
    });
    connect(m_fixtures, &FixturePanel::projectEdited, this, &MainWindow::markDirty);
    m_interactions = new InteractionPanel(m_engine, m_undo);
    m_leftTabs->addTab(m_interactions, QStringLiteral("Interactions"));
    // Controls: a window of its own (⌘M, Window menu), not a tab of the left column
    m_controls = new ControlsPanel(m_engine, m_undo);
    m_controlsWindow = new FloatingPanelWindow(QStringLiteral("Controls"), "controlsWindowGeometry", m_controls, this);
    connect(m_controls, &ControlsPanel::edited, this, &MainWindow::markDirty);
    // The menu at the top of the inspector: the layer, group or viewport picked there is selected, as a click in the list does
    for (LayerInspector *inspector : {m_inspector, m_viewportInspector})
        connect(inspector, &LayerInspector::layerPickRequested, this, [this](quint64 id) {
            const int index = m_engine->indexOfId(id);
            if (index >= 0) selectLayer(index);
        });
    m_seqWindow = new SequenceWindow(m_engine, this, m_undo);
    m_seqWindow->setWindowFlags(Qt::Widget);
    // Sequences live in the bottom workspace, full width (see below)
    auto *sequencePage = workspacePane(m_seqWindow, QStringLiteral("sequenceEditorScroll"));
    m_logs = new LogPanel;
    m_leftTabs->addTab(m_logs, QStringLiteral("Logs"));
    // The Logs panel reads the events' ring (EventLog) a few times a second: no signal per message
    m_leftTabs->setTabToolTip(0, QStringLiteral("Media Bin (Shift+1)"));
    m_leftTabs->setTabToolTip(1, QStringLiteral("Layers (Shift+2)"));
    m_leftTabs->setTabToolTip(m_leftTabs->indexOf(m_fixtures), QStringLiteral("Fixtures: the DMX lights of the pixel mapping (Shift+3)"));
    m_leftTabs->setTabToolTip(m_leftTabs->indexOf(m_interactions), QStringLiteral("Interactions: keys, MIDI, OSC and values of the show driving others (Shift+4)"));
    m_leftTabs->setTabToolTip(m_leftTabs->indexOf(m_logs), QStringLiteral("Event log: OSC, MIDI and keyboard"));
    connect(m_interactions, &InteractionPanel::edited, this, &MainWindow::markDirty);
    connect(m_interactions, &InteractionPanel::showRequested, this, [this] { m_leftTabs->setCurrentWidget(m_interactions); });
    m_leftTabs->tabBar()->setChangeCurrentOnDrag(true);
    m_leftTabs->tabBar()->setAcceptDrops(true);
    m_leftTabs->setCurrentIndex(1);

    auto *top = new QSplitter(Qt::Horizontal);
    auto *left = workspacePane(m_leftTabs, QStringLiteral("mainLibraryScroll"));
    auto *center = new QWidget;
    auto *cv = new QVBoxLayout(center);
    cv->setContentsMargins(0, 0, 0, 0);
    cv->setSpacing(0);
    auto *previews = m_previews = new PreviewWorkspace(m_engine, m_view);
    previews->setShowFps(SettingsPanel::showPreviewFps());
    connect(m_settings, &SettingsPanel::previewFpsChanged, previews, &PreviewWorkspace::setShowFps);
    // The views travel with the project, and with the presets (and the snapshots, as the settings say) that hold them
    m_engine->setViewProvider([this] { return viewsState(); });
    connect(m_engine, &Engine::viewsRecalled, this, &MainWindow::applyViews);
    cv->addWidget(previews, 1);
    previews->setUndoStack(m_undo);
    connect(previews, &PreviewWorkspace::softEdgeEdited, this, [this] {
        m_inspector->refreshSpatial();
        m_viewportInspector->refreshSpatial();
    });
    connect(previews, &PreviewWorkspace::layerPicked, this, [this](int index) { selectLayer(index); });
    top->addWidget(workspacePane(center, QStringLiteral("mainPreviewScroll")));
    top->addWidget(m_tabs);
    top->setStretchFactor(0, 1);
    top->setStretchFactor(1, 0);
    top->setSizes({610, 430});

    // --- The bottom workspace, across the whole window under both columns: Sequences, Snapshots, Presets and
    // Timelines. Sequences take the full width; the others show their list on the left and their editor beside it.
    m_snapshots = new SnapshotPanel(m_engine, m_undo);
    m_timelineWindow = new TimelineWindow(m_engine, m_undo, this);
    m_timelineWindow->setWindowFlags(Qt::Widget);
    auto *workspace = new QWidget;
    workspace->setObjectName(QStringLiteral("showWorkspace"));
    // The bottom workspace's finish: thin splitter handles, quiet column headers, field-like search boxes, a calm list ground
    workspace->setStyleSheet(QStringLiteral(
        "#showWorkspace QSplitter::handle { background: #2c2c2c; }"
        "#showWorkspace QSplitter::handle:horizontal { width: 1px; }"
        "#showWorkspace QSplitter::handle:vertical { height: 1px; }"
        "#showWorkspace QHeaderView::section { background: #161616; color: #8f8f8f; border: 0; border-bottom: 1px solid #2c2c2c;"
        " padding: 5px 8px; font-size: 10.5px; font-weight: 600; }"
        "#showWorkspace QLineEdit { background: #141414; border: 1px solid #363636; border-radius: 6px; padding: 4px 8px; }"
        "#showWorkspace QLineEdit:focus { border-color: #3d6670; }"
        "#showWorkspace QTreeView, #showWorkspace QTableView { background: #1a1a1a; alternate-background-color: #1e1e1e; border: 0; }"
        "#showWorkspace QTableView { gridline-color: #242424; }"
        "#showWorkspace QTreeView, #showWorkspace QTableView { selection-background-color: #1f3235; selection-color: #ececec; }"
        "#showWorkspace QTreeView::item { min-height: 26px; }"
        "#showLibraryRail QPushButton, #libraryRail QPushButton { border: 1px solid #363636; border-radius: 6px; background: #222222; padding: 4px 9px; }"
        "#libraryRail QPushButton:hover { background: #2a2a2a; border-color: #4a4a4a; }"
        "#libraryRail QPushButton:disabled { color: #6e6e6e; background: #1e1e1e; }"));
    auto *workspaceLayout = new QVBoxLayout(workspace);
    workspaceLayout->setContentsMargins(0, 0, 0, 0);
    workspaceLayout->setSpacing(0);
    m_workspaceTabs = new CueWorkspaceTabs;
    m_workspaceTabs->setObjectName(QStringLiteral("showWorkspaceTabs"));
    workspaceLayout->addWidget(m_workspaceTabs);
    m_workspaceTabs->setExpanding(true);
    m_workspaceTabs->setUsesScrollButtons(false);
    m_workspaceTabs->setElideMode(Qt::ElideRight);
    // The library (snapshots and presets) lives in the rail, on the left of the steps: its panel is only the controller of the list
    // and of what a row holds, which the inspector shows. The Timelines tab keeps its list and its editor
    m_snapshots->setParent(this);
    m_snapshots->hide();
    m_seqWindow->rail()->setLibrary(m_snapshots->listPanel());
    auto *timelineList = workspacePane(m_timelineWindow->listPanel(), QStringLiteral("showLibraryScroll"));
    auto *timelineEditor = workspacePane(m_timelineWindow->workspace(), QStringLiteral("showEditorScroll"));
    m_timelineWindow->hide(); // retains the library/editor controller connections
    auto *librarySplit = new AdaptiveSplitter(730);
    librarySplit->setObjectName(QStringLiteral("showLibrarySplit"));
    librarySplit->setChildrenCollapsible(false);
    for (auto *pane : {sequencePage, timelineList, timelineEditor})
        pane->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    timelineList->setMinimumWidth(316);
    librarySplit->addWidget(timelineList);
    librarySplit->addWidget(timelineEditor);
    librarySplit->setStretchFactor(0, 0);
    librarySplit->setStretchFactor(1, 1);
    librarySplit->setSizes({316, 825});
    // Tab 0 (Sequences) is the page alone, with the library in its rail; the other is the timelines and their editor
    auto *bottomPages = new QStackedWidget;
    bottomPages->setObjectName(QStringLiteral("showBottomPages"));
    bottomPages->addWidget(sequencePage);
    bottomPages->addWidget(librarySplit);
    // The inspector, on the right of every tab: the step the list is on, or the snapshot / preset chosen in the rail
    auto *inspector = new StepInspector(m_engine, m_seqWindow);
    auto *inspectorPane = workspacePane(inspector, QStringLiteral("showInspectorScroll")); // its minimum does not widen the window
    inspectorPane->setMinimumWidth(0);
    auto *bottomRow = new InspectorSplitter(1000);
    bottomRow->setObjectName(QStringLiteral("showInspectorSplit"));
    bottomRow->setChildrenCollapsible(true);
    bottomRow->addWidget(bottomPages);
    bottomRow->addWidget(inspectorPane);
    bottomRow->setCollapsible(0, false);
    bottomRow->setStretchFactor(0, 1);
    bottomRow->setStretchFactor(1, 0);
    bottomRow->setSizes({1000, 520});
    // The value chosen in the library is edited in the inspector, in its Content tab: the content, its timing and its value, one place
    inspector->setValuePanels(m_snapshots->valuesPanel());
    connect(m_snapshots, &SnapshotPanel::valueSelected, inspector, &StepInspector::showValue);
    connect(inspector, &StepInspector::valuesRequested, m_snapshots, &SnapshotPanel::revealValue); // a line of the timing: its values
    connect(inspector, &StepInspector::contentRequested, this, [this](bool preset, quint64 id) { // a step: to the values of what it recalls
        m_seqWindow->rail()->setKind(LibraryRail::Snapshots); // the library, in the rail
        m_snapshots->selectContent(preset, id);
    });
    connect(inspector, &StepInspector::contentEditRequested, m_snapshots, &SnapshotPanel::selectContent); // a step's Edit view: its content, in the sheet
    connect(m_snapshots, &SnapshotPanel::contentSelected, inspector, &StepInspector::showContent);
    connect(inspector, &StepInspector::playRequested, m_snapshots, &SnapshotPanel::playContent);
    connect(inspector, &StepInspector::updateRequested, m_snapshots, &SnapshotPanel::updateContent);
    // A row of the library double-clicked: a step with it, after the one the list is on
    connect(m_snapshots, &SnapshotPanel::contentActivated, this, [this](bool preset, quint64 id) {
        emit m_seqWindow->rail()->addStepRequested(preset ? int(LibraryRail::Presets) : int(LibraryRail::Snapshots), id);
    });
    connect(m_seqWindow->rail(), &LibraryRail::profilePicked, inspector, &StepInspector::showProfile);
    workspaceLayout->addWidget(bottomRow, 1);
    enum { kSequencesTab, kTimelinesTab };
    // Each tab keeps the proportions of its list and its inspector
    struct SplitMemory {
        QList<int> byTab[2];
        int tab = 0; // the sequences' tab
    };
    auto memory = std::make_shared<SplitMemory>();
    connect(m_workspaceTabs, &QTabBar::currentChanged, this, [bottomPages, bottomRow, memory](int tab) {
        const QList<int> now = bottomRow->sizes();
        if (now.size() == 2 && now[1] > 0) memory->byTab[memory->tab] = now; // what the tab left had
        memory->tab = tab;
        const int total = now.size() == 2 ? now[0] + now[1] : 0;
        if (total > 0 && now[1] > 0) { // (a folded inspector stays folded)
            const QList<int> want = memory->byTab[tab];
            if (want.size() == 2 && want[0] + want[1] > 0) {
                const int sum = want[0] + want[1];
                bottomRow->setSizes({want[0] * total / sum, total - want[0] * total / sum});
            }
        }
        bottomPages->setCurrentIndex(tab);
    });
    // Left column | preview and inspector, all above the bottom workspace, which spans the whole width. The bottom's
    // height is its own: its split with the columns above does not follow the left column's width.
    top->setObjectName("topSplit3");
    auto *columns = new AdaptiveSplitter(620);
    columns->setObjectName("mainColumns");
    columns->setChildrenCollapsible(false);
    columns->addWidget(left);
    columns->addWidget(top);
    columns->setStretchFactor(0, 0);
    columns->setStretchFactor(1, 1);
    columns->setSizes({560, 1040});
    auto *split = new QSplitter(Qt::Vertical);
    split->setObjectName("mainSplit4");
    split->setChildrenCollapsible(false);
    split->addWidget(columns);
    split->addWidget(workspace);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 0);
    split->setSizes({560, 440});
    connect(m_snapshots, &SnapshotPanel::edited, this, &MainWindow::markDirty);
    connect(m_snapshots, &SnapshotPanel::recalled, this, &MainWindow::scheduleRecallRefresh);
    qApp->installEventFilter(this); // Shift+1 / Shift+2: left tabs
    setCentralWidget(split);

    m_contextHelp = m_status->line(); // the one line: a message, else what the pointer is over
    // The Console, below the panels: hidden until the alert button (or Help › Console) opens it
    m_consoleDock = new QDockWidget(QStringLiteral("Console"), this);
    m_consoleDock->setObjectName(QStringLiteral("consoleDock"));
    m_consoleDock->setWidget(new ConsolePanel(nullptr, m_consoleDock));
    m_consoleDock->setFeatures(QDockWidget::DockWidgetClosable);
    addDockWidget(Qt::BottomDockWidgetArea, m_consoleDock);
    m_consoleDock->hide();
    connect(m_status, &StatusLine::alertsClicked, this, &MainWindow::toggleConsole);

    // STOP ALL, always at hand: every wait, timeline and play stopped (as Cmd / Ctrl + Esc)
    auto *stopAll = new QToolButton(statusBar());
    stopAll->setObjectName(QStringLiteral("stopAllButton"));
    stopAll->setText(QStringLiteral("■ STOP ALL"));
    stopAll->setToolTip(QStringLiteral("Stop every sequence's waits, every timeline and every play, the fades where they are (%1)")
                            .arg(emergencyStopKeyText()));
    stopAll->setCursor(Qt::PointingHandCursor);
    stopAll->setStyleSheet(QStringLiteral("QToolButton { background:#7a1f1f; color:#fff; border:1px solid #a33; border-radius:4px; "
                                          "padding:1px 10px; font-weight:700; }"
                                          "QToolButton:hover { background:#9b2727; } QToolButton:pressed { background:#c33; }"));
    connect(stopAll, &QToolButton::clicked, this, &MainWindow::emergencyStop);
    statusBar()->addPermanentWidget(stopAll);
    // The machine: CPU, GPU, RAM and dedicated video memory as the system reports them (VRAM left out where it does
    // not: Apple Silicon shares the RAM)
    auto *usageLabel = new QLabel(statusBar());
    usageLabel->setObjectName(QStringLiteral("systemUsageStatus"));
    usageLabel->setToolTip(tr("System CPU and RAM usage, GPU activity and dedicated video memory when the driver reports them. "
                              "A dash means the measurement is unavailable. With several GPUs, system readings show the highest usage."));
    statusBar()->addPermanentWidget(usageLabel);
    // NyxMap's own: the graphics memory it allocated and the video frames waiting to be shown against their budget,
    // amber when a budget is exceeded; hovered, the detail in the help line, kept current
    auto *memoryRule = new QFrame(statusBar()); // set apart from the machine's readings
    memoryRule->setFixedSize(1, 14);
    memoryRule->setStyleSheet(QStringLiteral("background:#6a6a72;"));
    statusBar()->addPermanentWidget(memoryRule);
    auto *memoryLabel = new QLabel(statusBar());
    memoryLabel->setObjectName(QStringLiteral("showMemoryStatus"));
    memoryLabel->setMinimumWidth(1); // its whole text when there is room, never a wider window
    statusBar()->addPermanentWidget(memoryLabel);
    auto *usageTimer = new QTimer(usageLabel);
    auto refreshUsage = [this, usageLabel, memoryLabel, sampler = processMemory::SystemUsageSampler{}]() mutable {
        auto usage = sampler.sample();
        const QJsonObject r = m_engine->resourcesJson();
        auto num = [&r](const char *key) { return r.value(QLatin1String(key)).toDouble(); };
        if (usage.vram < 0) {
            const double total = num("graphics_memory_total_mb");
            const double free = r.value(QStringLiteral("graphics_memory_free_mb")).toDouble(-1);
            if (total > 0 && free >= 0) usage.vram = 100.0 * (1.0 - std::min(free, total) / total);
        }
        const auto percent = [](double value) {
            return value < 0 ? QStringLiteral("—") : QString::number(qRound(std::min(100.0, value))) + QLatin1Char('%');
        };
        QString system = QStringLiteral("CPU %1  ·  GPU %2  ·  RAM %3").arg(percent(usage.cpu), percent(usage.gpu), percent(usage.ram));
        if (usage.vram >= 0) system += QStringLiteral("  ·  VRAM %1").arg(percent(usage.vram));
        usageLabel->setText(system);

        memoryLabel->setText(showMemoryText(r));
        const bool over = !r.value(QStringLiteral("warnings")).toArray().isEmpty();
        memoryLabel->setStyleSheet(over ? QStringLiteral("color:#f2b84b; padding-right:6px;") : QStringLiteral("padding-right:6px;"));
        const QString help = showMemoryHelp(r);
        memoryLabel->setToolTip(help);
        if (m_helpWidget == memoryLabel) showContextHelp(memoryLabel, help); // hovered: the detail stays current
    };
    refreshUsage();
    connect(usageTimer, &QTimer::timeout, usageLabel, refreshUsage);
    usageTimer->start(1000);

    buildMenus();
    m_engine->setDefaultPlayMode(SettingsPanel::defaultPlayMode());

    // --- Layers
    connect(m_layerTable, &LayerTable::currentRowChanged, this, [this](int row) {
        syncLayerSelection(row, true);
    });
    connect(m_layerTable, &LayerTable::rowClicked, this, [this](int row) {
        if (m_tabs->currentWidget() != m_inspectorStack || m_inspectorStack->currentIndex() != 0) syncLayerSelection(row, true);
    });
    connect(m_layerTable, &LayerTable::selectionChanged, this, &MainWindow::updateCoTargets);
    connect(m_layerTable, &LayerTable::visibilityToggled, this, [this](int row, bool on) {
        const quint64 id = m_engine->layerId(row);
        const QVariant before = cmd::SetLayerProp::read(m_engine, id, cmd::SetLayerProp::Enabled);
        if (before.isValid() && before.toBool() != on)
            m_undo->push(new cmd::SetLayerProp(m_engine, id, cmd::SetLayerProp::Enabled, before, on));
        if (row == m_inspector->layerIndex()) m_inspectorTimer.start();
    });
    connect(m_layerTable, &LayerTable::opacityEdited, this, [this](int row, double v) {
        if (refuseLocked(row)) return refreshLayerList();
        // A row of a multiple selection: the whole selection takes the value (one undo step), as in the inspector
        QList<int> rows = m_layerTable->selectedRows();
        if (!rows.contains(row)) rows = {row};
        std::vector<std::pair<quint64, QJsonObject>> changes;
        for (int r : rows)
            if (r == row || !m_engine->isLocked(r)) changes.push_back({m_engine->layerId(r), {{QStringLiteral("opacity"), v}}});
        cmd::setValues(m_undo, m_engine, changes, QStringLiteral("Change Opacity"));
        if (rows.contains(m_inspector->layerIndex())) m_inspectorTimer.start(); // inspector resynced after the gesture
        if (rows.size() > 1) refreshLayerList(); // the other rows' bars follow
    });
    connect(m_layerTable, &LayerTable::blendEdited, this, [this](int row, int mode) {
        if (refuseLocked(row)) return refreshLayerList();
        QList<int> rows = m_layerTable->selectedRows();
        if (!rows.contains(row)) rows = {row};
        std::vector<std::pair<quint64, QJsonObject>> changes;
        for (int r : rows)
            if (r == row || !m_engine->isLocked(r))
                changes.push_back({m_engine->layerId(r), {{QStringLiteral("blend_mode"), blendModeKey(BlendMode(mode))}}});
        cmd::setValues(m_undo, m_engine, changes, QStringLiteral("Change Blend Mode"));
        if (rows.contains(m_inspector->layerIndex())) m_inspectorTimer.start();
        refreshLayerList();
    });
    connect(m_layerTable, &LayerTable::removeClicked, this, &MainWindow::removeCurrentLayer);
    connect(m_layerTable, &LayerTable::groupClicked, this, &MainWindow::createGroup);
    connect(m_layerTable, &LayerTable::scene3dClicked, this, [this](QWidget *anchor) {
        QMenu menu(this);
        fill3dMenu(&menu);
        menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
    });
    connect(m_layerTable, &LayerTable::lockToggled, this, [this](int row) {
        if (m_engine->groupIndexOf(row) >= 0 && m_engine->isLocked(m_engine->groupIndexOf(row))) { // any group above
            statusBar()->showMessage(QStringLiteral("Locked by its group: unlock the group first."), 4000);
            return;
        }
        const quint64 id = m_engine->layerId(row);
        const QVariant before = cmd::SetLayerProp::read(m_engine, id, cmd::SetLayerProp::Locked);
        if (!before.isValid()) return;
        m_undo->push(new cmd::SetLayerProp(m_engine, id, cmd::SetLayerProp::Locked, before, !before.toBool()));
        m_inspector->rebuild();
    });
    connect(m_layerTable, &LayerTable::soloToggled, this, &MainWindow::toggleSolo);
    connect(m_layerTable, &LayerTable::collapseToggled, this, [this](int row) {
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(row);
            if (!l || !l->isGroup) return;
            l->collapsed = !l->collapsed;
        }
        markDirty(); // saved in the project, not an undoable edit
        // The selection does not stay on a hidden row
        bool inside = false;
        for (int g = m_engine->groupIndexOf(currentLayer()); g >= 0 && !inside; g = m_engine->groupIndexOf(g)) inside = g == row;
        refreshLayerList();
        if (inside && m_layerTable->currentRow() < 0) selectLayer(row);
    });
    connect(m_layerTable, &LayerTable::renamed, this, [this](int row, const QString &name) {
        if (refuseLocked(row)) return;
        const quint64 id = m_engine->layerId(row);
        const QVariant before = cmd::SetLayerProp::read(m_engine, id, cmd::SetLayerProp::Name);
        if (before.isValid() && before.toString() != name)
            m_undo->push(new cmd::SetLayerProp(m_engine, id, cmd::SetLayerProp::Name, before, name));
        refreshLayerList();
        if (row == m_inspector->layerIndex()) m_inspector->rebuild();
    });
    connect(m_layerTable, &LayerTable::moveRequested, this, &MainWindow::moveRows);
    connect(m_layerTable, &LayerTable::duplicateClicked, this, &MainWindow::duplicateCurrentLayer);
    connect(m_layerTable, &LayerTable::contextMenuRequested, this, &MainWindow::layerContextMenu);
    auto *del = new QShortcut(QKeySequence::Delete, m_layerTable->table(), nullptr, nullptr, Qt::WidgetShortcut);
    connect(del, &QShortcut::activated, this, &MainWindow::removeCurrentLayer);
    auto *backspace = new QShortcut(QKeySequence(Qt::Key_Backspace), m_layerTable->table(), nullptr, nullptr, Qt::WidgetShortcut);
    connect(backspace, &QShortcut::activated, this, &MainWindow::removeCurrentLayer);

    // --- Media bin
    connect(m_bin, &MediaBin::relinkRequested, this, &MainWindow::relinkMedia);
    connect(m_bin, &MediaBin::rebuildRequested, this, &MainWindow::rescanLibrary);
    connect(m_bin, &MediaBin::useAsSourceRequested, this, [this](const QString &p) { loadIntoLayer(m_layerTable->currentRow(), p); });
    connect(m_bin, &MediaBin::loadIntoNewLayerRequested, this, &MainWindow::loadIntoNewLayer);
    connect(m_bin, &MediaBin::loadIntoLayerRequested, this, [this](int i, const QString &p) { loadIntoLayer(i, p); });
    connect(m_layerTable, &LayerTable::addClicked, this, &MainWindow::addEmptyLayer);
    connect(m_layerTable, &LayerTable::filesDropped, this, &MainWindow::dropOnLayerTable);
    connect(m_bin, &MediaBin::reloadIsfRequested, this, [this](const QString &path) {
        QString error;
        const int count = m_engine->reloadIsfFile(path, &error);
        rescanLibrary();
        statusBar()->showMessage(error.isEmpty() ? QStringLiteral("ISF reloaded: %1 live instance(s)").arg(count) : error, 6000);
    });
    connect(m_bin, &MediaBin::binEdited, this, &MainWindow::markDirty);
    m_binTimer.setSingleShot(true);
    m_binTimer.setInterval(150);
    connect(&m_binTimer, &QTimer::timeout, m_bin, &MediaBin::refresh);
    m_inspectorTimer.setSingleShot(true);
    m_inspectorTimer.setInterval(250);
    connect(&m_inspectorTimer, &QTimer::timeout, m_inspector, &LayerInspector::rebuild);
    connect(&m_inspectorTimer, &QTimer::timeout, m_viewportInspector, &LayerInspector::rebuild);

    // --- Composition
    connect(m_composition, &CompositionPanel::blackoutChanged, this, [this](bool on) {
        QSignalBlocker b(m_blackoutAction);
        m_blackoutAction->setChecked(on);
    });
    connect(m_composition, &CompositionPanel::compositionEdited, this, &MainWindow::markDirty);
    connect(m_settings, &SettingsPanel::renderDefaultsChanged, this, [this] {
        m_engine->setRenderDefaults(SettingsPanel::renderDefaults());
    });
    connect(m_composition, &CompositionPanel::audioEdited, this, &MainWindow::markDirty);

    // --- General sync
    connect(m_view, &MappingView::layerPicked, this, &MainWindow::selectLayer);
    // Masks: the one selected in the inspector is edited in the preview, the one drawn there is selected
    connect(m_inspector, &LayerInspector::maskSelected, this, [this](int index) {
        if (!viewportMode()) m_view->setMaskIndex(index);
    });
    connect(m_inspector, &LayerInspector::maskDrawRequested, this, [this] {
        // in the view in Mask mode that shows the layer, else the composition's
        if (!m_previews->startMaskDrawing(m_inspector->layerId())) m_view->startMaskDrawing();
        statusBar()->showMessage(QStringLiteral("Draw the mask in the preview: click its points (drag to curve); the first "
                                                "point, a double-click or Enter closes it; Esc cancels"),
                                 10000);
    });
    // A Line generator's lines: drawn in the preview, given LED strips (pixel mapping)
    connect(m_inspector, &LayerInspector::lineDrawRequested, this, [this] {
        m_view->startLineDrawing();
        statusBar()->showMessage(QStringLiteral("Draw the line in the preview: click its points; a double-click, Enter or its "
                                                "first point again ends it; Backspace takes a point back; Esc cancels"),
                                 10000);
    });
    connect(m_inspector, &LayerInspector::lineFixturesRequested, this, [this](const QString &type, int pixels) {
        const int made = m_fixtures->addLineFixtures(m_engine->layerId(currentLayer()), type, pixels);
        statusBar()->showMessage(made ? QStringLiteral("%1 fixture%2 on the lines (the Fixtures tab)").arg(made).arg(made == 1 ? "" : "s")
                                      : QStringLiteral("No line to put a fixture on: draw one first"),
                                 6000);
        if (made) markDirty();
    });
    connect(m_view, &MappingView::linesEdited, this, &MainWindow::markDirty);
    connect(m_view, &MappingView::masksEdited, m_inspector, &LayerInspector::refreshMasks);
    connect(m_view, &MappingView::maskPicked, this, [this](int index) {
        (viewportMode() ? m_viewportInspector : m_inspector)->selectMask(index);
    });
    connect(m_view, &MappingView::masksEdited, m_viewportInspector, &LayerInspector::refreshMasks);
    // The masks edited in the views of a layer or a viewport: the inspectors follow
    connect(m_previews, &PreviewWorkspace::masksEdited, this, [this] {
        m_inspector->refreshMasks();
        m_viewportInspector->refreshMasks();
        markDirty();
    });
    connect(m_previews, &PreviewWorkspace::maskPicked, this, [this](int index) {
        (viewportMode() ? m_viewportInspector : m_inspector)->selectMask(index);
    });
    connect(m_viewportInspector, &LayerInspector::maskSelected, this, [this](int index) {
        if (viewportMode()) m_view->setMaskIndex(index);
        m_previews->selectMask(m_viewportInspector->layerId(), index);
    });
    connect(m_inspector, &LayerInspector::maskSelected, this, [this](int index) { m_previews->selectMask(m_inspector->layerId(), index); });
    connect(m_viewportInspector, &LayerInspector::maskDrawRequested, this, [this] {
        showInspectorPage(1);
        if (!m_previews->startMaskDrawing(m_viewportInspector->layerId())) m_view->startMaskDrawing();
    });
    connect(m_viewportInspector, &LayerInspector::rescanLibraryRequested, this, &MainWindow::rescanLibrary, Qt::QueuedConnection);
    connect(m_inspector, &LayerInspector::layerChanged, this, &MainWindow::refreshLayerList);
    connect(m_inspector, &LayerInspector::projectEdited, this, &MainWindow::markDirty);
    connect(m_inspector, &LayerInspector::timelineRequested, this, [this](quint64 id) {
        openTimelines();
        m_timelineWindow->selectTimeline(id);
    });
    connect(m_inspector, &LayerInspector::rescanLibraryRequested, this, &MainWindow::rescanLibrary,
            Qt::QueuedConnection); // the rebuild destroys the button that emitted it
    connect(m_inspector, &LayerInspector::mappingChanged, m_view, qOverload<>(&QWidget::update));
    connect(m_inspector, &LayerInspector::fileDropped, this, [this](const QString &p) { loadIntoLayer(m_inspector->layerIndex(), p); });
    // The accent color is a machine preference: applied at once, everywhere
    connect(theme::notifier(), &theme::Notifier::changed, this, [this] {
        if (auto *app = qobject_cast<QApplication *>(QCoreApplication::instance())) theme::applyToApplication(*app);
        refreshAll();
        update();
    });
    connect(m_engine, &Engine::layersChanged, this, &MainWindow::refreshLayerList);
    connect(m_engine, &Engine::layersChanged, this, &MainWindow::syncOutputs); // windows follow the viewports
    connect(m_engine, &Engine::compositionSizeChanged, this, [this] { m_view->update(); });
    // Coalesce fast engine frames into editor updates. Keep the engine's notification
    // pending until the update so uncapped rendering cannot fill the Qt event queue.
    m_previewTimer.setSingleShot(true);
    m_previewTimer.setTimerType(Qt::PreciseTimer);
    const auto refreshPreview = [this] {
        m_previewClock.start();
        if (!isMinimized()) {
            if (m_view->isVisible()) m_view->update();
            if (m_previews->isVisible()) m_previews->refreshFrames();
        }
        m_engine->acknowledgeFrame();
    };
    connect(&m_previewTimer, &QTimer::timeout, this, refreshPreview);
    connect(m_engine, &Engine::frameRendered, this, [this, refreshPreview] {
        if (m_previewTimer.isActive()) return;
        const qint64 periodNs = !isVisible() || isMinimized() ? 100'000'000 : 16'666'667;
        const qint64 delayNs = m_previewClock.isValid() ? periodNs - m_previewClock.nsecsElapsed() : 0;
        if (delayNs > 0) m_previewTimer.start(int((delayNs + 999'999) / 1'000'000));
        else refreshPreview();
    });
    // Rendering may have started before this connection: unblock the notification.
    m_engine->acknowledgeFrame();
    connect(m_undo, &QUndoStack::cleanChanged, this, [this] { updateTitle(); });
    connect(m_undo, &QUndoStack::indexChanged, this, [this] {
        ++m_undoChanges;      // any move, undo then a new command too (5 → 4 → 5): autosave again
        refreshLayerList();   // in-place update (opacity, visibility, name…)
        m_binTimer.start();   // the media bin follows sources and shader images
        m_inspector->refreshMasks();
        m_view->update();
    });

    // I / O: in / out point of the selected video or sound at its current position
    auto *keyIn = new QShortcut(QKeySequence(Qt::Key_I), this);
    connect(keyIn, &QShortcut::activated, this, [this] { setInOutAtPosition(true); });
    auto *keyOut = new QShortcut(QKeySequence(Qt::Key_O), this);
    connect(keyOut, &QShortcut::activated, this, [this] { setInOutAtPosition(false); });
    connect(m_inspector, &LayerInspector::setInOutRequested, this, &MainWindow::setInOutAtPosition);
    // Space: GO, the next step of the sequence (also from the sequences' window and the outputs)
    auto *space = new QShortcut(QKeySequence(Qt::Key_Space), this, nullptr, nullptr, Qt::ApplicationShortcut);
    connect(space, &QShortcut::activated, this, &MainWindow::sequenceGo);
    // Alt+Space: GO BACK. Shift+Space: the next step, Alt+Shift+Space: the previous one, each without its timing
    auto *spaceBack = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Space), this, nullptr, nullptr, Qt::ApplicationShortcut);
    connect(spaceBack, &QShortcut::activated, this, &MainWindow::sequenceBack);
    auto *spaceNext = new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Space), this, nullptr, nullptr, Qt::ApplicationShortcut);
    connect(spaceNext, &QShortcut::activated, this, &MainWindow::sequenceGoWithoutTiming);
    auto *spaceBackNow = new QShortcut(QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_Space), this, nullptr, nullptr, Qt::ApplicationShortcut);
    connect(spaceBackNow, &QShortcut::activated, this, &MainWindow::sequenceBackWithoutTiming);
    connect(m_seqWindow, &SequenceWindow::goRequested, this, &MainWindow::sequenceGo);
    connect(m_seqWindow, &SequenceWindow::backRequested, this, &MainWindow::sequenceBack);
    connect(m_seqWindow, &SequenceWindow::goToRequested, this, &MainWindow::sequenceGoTo);
    connect(m_seqWindow, &SequenceWindow::edited, this, &MainWindow::markDirty);
    connect(m_seqWindow, &SequenceWindow::stopRequested, &m_engine->sequencer(), &Sequencer::stop);
    connect(m_seqWindow, &SequenceWindow::stopAllRequested, &m_engine->sequencer(), &Sequencer::stopAll);
    m_timelineWindow->addActions({m_undoAction, m_redoAction}); // undo / redo from the Timelines window too
    connect(m_timelineWindow, &TimelineWindow::edited, this, &MainWindow::markDirty);
    connect(m_timelineWindow, &TimelineWindow::showRequested, this, &MainWindow::openTimelines);
    // A step's snapshot, when its pre-wait is over (GO, Space, OSC, or a step that follows): undoable; the panel
    // then shows the step unchanged
    m_engine->sequencer().setTimedRecaller([this](int snapshot, const StepFade &fade) {
        m_snapshots->recall(snapshot, fade);
        m_cueUndoIndex = m_undo->index();
        m_seqWindow->setModified(false);
        m_feedback->setModified(false);
    });
    m_engine->sequencer().setTimedPresetRecaller([this](int preset, const StepFade &fade) {
        if (preset >= 0 && preset < m_engine->presetCount())
            m_undo->push(new cmd::RecallPreset(m_engine, m_engine->preset(preset).id, fade));
    });
    // A step the cue clock fired (its pre-wait, a follow): already recalled on time, recorded here for undo
    m_engine->sequencer().setRecallRecorder([this](int snapshot, const Sequencer::RecallBefore &before) {
        if (snapshot < 0 || snapshot >= m_engine->snapshotCount()) return;
        m_undo->push(new cmd::RecallSnapshot(m_engine, snapshot, before.value("layers").toArray(), before.value("composition").toObject(),
                                                 before.value("interactions").toArray(), before.value("fixtures").toArray(),
                                                 before.value("timelines")));
        scheduleRecallRefresh();
        m_cueUndoIndex = m_undo->index();
        m_seqWindow->setModified(false);
        m_feedback->setModified(false);
    });
    // Played elsewhere (OSC) or another sequence: nothing changed since; any edit afterwards: the panel says so
    connect(&m_engine->sequencer(), &Sequencer::positionChanged, this, [this] {
        m_cueUndoIndex = m_undo->index();
        m_seqWindow->setModified(false);
        m_feedback->setModified(false);
    });
    connect(m_undo, &QUndoStack::indexChanged, this, [this](int i) {
        if (m_engine->sequencer().position() >= 0 && i != m_cueUndoIndex) {
            m_seqWindow->setModified(true);
            m_feedback->setModified(true);
        }
    });

    // A screen plugged in or out: the outputs go back to their screens (or to another one meanwhile),
    // and the Output tab lists the screens again
    auto screensChanged = [this] {
        syncOutputs();
        m_inspectorTimer.start();
    };
    connect(qApp, &QGuiApplication::screenAdded, this, screensChanged);
    connect(qApp, &QGuiApplication::screenRemoved, this, [this, screensChanged] {
        QTimer::singleShot(0, this, screensChanged); // once the screen is gone from the list
    });

    // UI: status and transport. Rendering itself does not depend on the UI.
    m_recallRefreshTimer.setSingleShot(true);
    m_recallRefreshTimer.setInterval(0);
    connect(&m_recallRefreshTimer, &QTimer::timeout, this, [this] {
        refreshLayerList();
        m_inspector->refreshAfterRecall();
        m_viewportInspector->refreshAfterRecall();
        m_binTimer.start();
        m_view->update();
    });
    m_statusTimer.setInterval(200);
    connect(&m_statusTimer, &QTimer::timeout, this, &MainWindow::statusTick);
    m_statusTimer.start();
    m_layerStatusTimer.setInterval(100);
    connect(&m_layerStatusTimer, &QTimer::timeout, this, [this] {
        if (m_layerTable->isVisible() && !isMinimized())
            refreshLayerListFromEngine(false); // retry next tick if the renderer owns the lock
    });
    m_layerStatusTimer.start();
    m_layerThumbTimer.setInterval(1200);
    connect(&m_layerThumbTimer, &QTimer::timeout, this, [this] {
        const int n = m_engine->layerCount();
        if (n <= 0 || isMinimized()) return;
        // Every other tick, the inspected layer's picture for the inspector's header (it may not be in the list's view)
        m_layerThumbInspected = !m_layerThumbInspected;
        if (m_layerThumbInspected && m_inspector && m_inspector->isVisible()) {
            const int i = m_inspector->layerIndex();
            const Layer *l = m_engine->layer(i);
            if (l && l->hasPicture() && !l->is3dObject()) {
                const quint64 id = l->id;
                const QImage img = m_engine->grabLayerSource(i);
                if (!img.isNull()) {
                    const QImage small = img.scaled(112, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    m_inspector->setLayerPicture(id, small);
                    m_layerTable->setThumbnail(id, small);
                }
                return;
            }
        }
        if (!m_layerTable->isVisible()) return;
        for (int tries = 0; tries < n; ++tries) { // the next layer that has a picture
            const int i = m_layerThumbNext++ % n;
            const Layer *l = m_engine->layer(i);
            if (!l || l->isViewport || !l->hasPicture()) continue;
            const quint64 id = l->id;
            const QImage img = m_engine->grabLayerSource(i);
            if (!img.isNull()) {
                const QImage small = img.scaled(112, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                m_layerTable->setThumbnail(id, small);
                m_inspector->setLayerPicture(id, small);
            }
            break;
        }
    });
    m_layerThumbTimer.start();
    // The pointer over the preview is the show's mouse/x and mouse/y (interactions read it as any value)
    m_mouseTimer.setInterval(33);
    connect(&m_mouseTimer, &QTimer::timeout, this, [this] {
        QPointF n;
        if (m_view->isVisible() && m_view->pointerNorm(&n)) m_engine->setMousePosition(n.x(), n.y());
    });
    m_mouseTimer.start();
    m_settings->startAudio(); // sound card saved in the settings (system default otherwise)
    if (!m_engine->isThreaded()) {
        // Platform without rendering on a separate thread: rendering is clocked by the UI.
        m_renderTimer.setTimerType(Qt::PreciseTimer);
        m_renderTimer.setInterval(16);
        // A zero-interval timer renders whenever the event loop is ready.
        auto *pace = new QTimer(this);
        connect(pace, &QTimer::timeout, this, [this] {
            const double r = m_engine->effectiveRender().frameRate;
            const int ms = r == Engine::RenderSettings::UncappedFrameRate ? 0
                : int(1000.0 / std::clamp(r > 0 ? r : m_engine->screenRefreshRate(), 1.0, 1000.0));
            if (m_renderTimer.interval() != ms) m_renderTimer.setInterval(ms);
        });
        pace->start(500);
        connect(&m_renderTimer, &QTimer::timeout, m_engine, &Engine::renderFrame);
        m_renderTimer.start();
    }
    m_autosaveTimer.setInterval(10000);
    connect(&m_autosaveTimer, &QTimer::timeout, this, &MainWindow::autosave);
    m_autosaveTimer.start();

    refreshLayerList();
    syncOutputs();
    updateTitle();
    startOsc();
    startRemote();
    restoreGeometry(s.value("ui/geometry").toByteArray());
    columns->restoreState(s.value("ui/mainColumns").toByteArray());
    split->restoreState(s.value("ui/mainSplit4").toByteArray());
    top->restoreState(s.value("ui/topSplit3").toByteArray());
    fitToAvailableScreen();
}

void MainWindow::fitToAvailableScreen()
{
    if (!screen() || isMaximized() || isFullScreen()) return;
    const QRect available = screen()->availableGeometry();
    if (available.isEmpty()) return;
    const QSize frameExtra = (frameGeometry().size() - size()).expandedTo(QSize(0, 0));
    const QSize bounded = size().boundedTo((available.size() - frameExtra).expandedTo(QSize(1, 1)));
    if (bounded != size()) resize(bounded);
    const QRect frame = frameGeometry();
    const QPoint position(std::clamp(frame.left(), available.left(), std::max(available.left(), available.right() - frame.width() + 1)),
                          std::clamp(frame.top(), available.top(), std::max(available.top(), available.bottom() - frame.height() + 1)));
    if (position != frame.topLeft()) move(position);
}

void MainWindow::showEvent(QShowEvent *e)
{
    QMainWindow::showEvent(e);
    // Native title-bar/frame margins are known after the window has been shown.
    // Do not enforce a preferred size during later user resizing or macOS tiling.
    QTimer::singleShot(0, this, &MainWindow::fitToAvailableScreen);
}

MainWindow::~MainWindow()
{
    qApp->removeEventFilter(this);
    delete m_deviceWindow; // its pages use the context of the device manager
    m_deviceWindow = nullptr;
    m_deviceContext.reset();
    // The undo stack is a child, deleted after this window's members: it clears itself (indexChanged) when
    // deleted, which must not reach this window's slots (they use members already destroyed, m_binTimer…)
    m_undo->disconnect(this);
    m_engine->sequencer().setRecaller(nullptr);
    m_engine->sequencer().setPresetRecaller(nullptr);
    m_engine->sequencer().setRecallRecorder(nullptr);
    if (m_remoteThread) {
        QMetaObject::invokeMethod(m_remote, [this] { m_remote->stop(); }, Qt::BlockingQueuedConnection);
        m_remoteThread->quit();
        m_remoteThread->wait();
    }
    if (m_oscThread) {
        QMetaObject::invokeMethod(m_osc, [this] { m_osc->stop(); }, Qt::BlockingQueuedConnection);
        m_oscThread->quit();
        m_oscThread->wait();
    }
    m_statusTimer.stop();
    m_layerStatusTimer.stop();
    m_previewTimer.stop();
    m_renderTimer.stop();
    m_autosaveTimer.stop();
    for (auto &[id, o] : m_outputs) delete o.window;
}

// ---------------------------------------------------------------------------
// Show-control shortcuts
// ---------------------------------------------------------------------------

static QString helpAt(QWidget *widget, const QPoint &global)
{
    for (auto *part = widget; part; part = part->isWindow() ? nullptr : part->parentWidget()) {
        QString tip;
        if (auto *header = qobject_cast<QHeaderView *>(part)) {
            const int section = header->logicalIndexAt(header->mapFromGlobal(global));
            if (section >= 0 && header->model())
                tip = header->model()->headerData(section, header->orientation(), Qt::ToolTipRole).toString();
        } else if (auto *view = qobject_cast<QAbstractItemView *>(part)) {
            const QPoint pos = view->viewport()->mapFromGlobal(global);
            if (view->viewport()->rect().contains(pos))
                tip = view->indexAt(pos).data(Qt::ToolTipRole).toString();
        } else if (auto *tabs = qobject_cast<QTabBar *>(part)) {
            const int index = tabs->tabAt(tabs->mapFromGlobal(global));
            if (index >= 0) tip = tabs->tabToolTip(index);
        } else if (auto *menu = qobject_cast<QMenu *>(part)) {
            if (auto *action = menu->actionAt(menu->mapFromGlobal(global)))
                tip = action->statusTip().isEmpty() ? action->toolTip() : action->statusTip();
        } else if (auto *bar = qobject_cast<QMenuBar *>(part)) {
            if (auto *action = bar->actionAt(bar->mapFromGlobal(global)))
                tip = action->statusTip().isEmpty() ? action->toolTip() : action->statusTip();
        }
        if (tip.isEmpty()) tip = part->toolTip();
        if (!tip.isEmpty()) return tip;
    }
    return {};
}

// Megabytes as people read them: "820 MB", "1.4 GB"
static QString memorySize(double mb)
{
    if (mb < 1024) return QStringLiteral("%1 MB").arg(qRound(mb));
    return QStringLiteral("%1 GB").arg(mb / 1024.0, 0, 'f', 1);
}

// The status bar's NyxMap memory: the graphics memory it allocated, the video frames waiting against their budget
QString MainWindow::showMemoryText(const QJsonObject &r)
{
    auto num = [&r](const char *key) { return r.value(QLatin1String(key)).toDouble(); };
    const bool over = !r.value(QStringLiteral("warnings")).toArray().isEmpty();
    return QStringLiteral("%1GPU mem %2  ·  Video %3 / %4")
        .arg(over ? QStringLiteral("⚠ ") : QString(), memorySize(num("graphics_memory_allocated_mb")),
             memorySize(num("video_memory_mb")), memorySize(num("video_memory_budget_mb")));
}

QString MainWindow::showMemoryHelp(const QJsonObject &r)
{
    auto num = [&r](const char *key) { return r.value(QLatin1String(key)).toDouble(); };
    auto mb = [&](const char *key) { return memorySize(num(key)); };
    QString help = tr("NyxMap's memory. GPU %1, what it allocated (estimated): render targets %2, images %3, video planes %4, "
                      "hardware video surfaces %5.")
                       .arg(mb("graphics_memory_allocated_mb"), mb("graphics_memory_render_targets_mb"), mb("graphics_memory_images_mb"),
                            mb("graphics_memory_video_planes_mb"), mb("graphics_memory_video_surfaces_mb"));
    if (r.contains(QStringLiteral("graphics_memory_free_mb")))
        help += tr(" Graphics card: %1 free.").arg(mb("graphics_memory_free_mb"));
    help += tr(" Video %1 of %2, the frames waiting to be shown: decoded %3 of %4.")
                .arg(mb("video_memory_mb"), mb("video_memory_budget_mb"), mb("decoded_frames_mb"), mb("decoded_frames_budget_mb"));
    help += tr(" Decode threads %1 of %2.").arg(int(num("software_decode_threads"))).arg(int(num("software_decode_thread_budget")));
    QStringList over;
    for (const QJsonValue &w : r.value(QStringLiteral("warnings")).toArray()) {
        const QString k = w.toString();
        if (k == QLatin1String("decoded_frames")) over << tr("decoded frames (videos keep fewer frames ahead)");
        else if (k == QLatin1String("decode_threads")) over << tr("decode threads (new videos share them)");
        else if (k == QLatin1String("graphics_memory")) over << tr("graphics card nearly full");
    }
    if (!over.isEmpty()) help += tr(" Over budget: %1.").arg(over.join(QStringLiteral(", ")));
    return help;
}

void MainWindow::showContextHelp(QWidget *widget, QString text)
{
    if (Qt::mightBeRichText(text)) {
        QTextDocument document;
        document.setHtml(text);
        text = document.toPlainText();
    }
    text = text.simplified();
    m_helpWidget = text.isEmpty() ? nullptr : widget;
    m_status->setHelp(text); // shown while no message is up
}

bool MainWindow::eventFilter(QObject *o, QEvent *e)
{
    if (o == m_controlsWindow && (e->type() == QEvent::Show || e->type() == QEvent::Hide))
        m_controlsAction->setChecked(e->type() == QEvent::Show);
    if (m_contextHelp) {
        if (auto *widget = qobject_cast<QWidget *>(o)) {
            switch (e->type()) {
            case QEvent::ToolTip:
                showContextHelp(widget, helpAt(widget, static_cast<QHelpEvent *>(e)->globalPos()));
                return true;
            case QEvent::StatusTip:
                showContextHelp(widget, static_cast<QStatusTipEvent *>(e)->tip());
                return true;
            case QEvent::Enter:
                showContextHelp(widget, helpAt(widget, static_cast<QEnterEvent *>(e)->globalPosition().toPoint()));
                break;
            case QEvent::MouseMove: {
                const auto *mouse = static_cast<QMouseEvent *>(e);
                if (mouse->buttons() == Qt::NoButton) {
                    const QPoint global = mouse->globalPosition().toPoint();
                    auto *hovered = widget->childAt(widget->mapFromGlobal(global));
                    if (!hovered) hovered = widget;
                    showContextHelp(hovered, helpAt(hovered, global));
                }
                break;
            }
            case QEvent::Leave:
            case QEvent::Hide:
                if (widget == m_helpWidget) showContextHelp(nullptr, {});
                break;
            default:
                break;
            }
        }
    }

    // A project opened from the Finder (a double-click on a .nyxmap, a file dropped on the app's icon): macOS sends it
    // to the application, also when it launches the app for it
    if (o == qApp && e->type() == QEvent::FileOpen) {
        const QString path = static_cast<QFileOpenEvent *>(e)->file();
        if (path.isEmpty()) return false;
        // Not a file: nothing to open, and no dialog to hold the application. (AppKit hands the application the arguments
        // it was started with as files to open: a test run by name, `nyxmap_ui_tests show_look_ui`, got its own name, and
        // waited forever on the error box.)
        if (!QFileInfo::exists(path)) return true;
        const QString open = QFileInfo(m_engine->projectPath()).canonicalFilePath();
        if (open.isEmpty() || open != QFileInfo(path).canonicalFilePath()) { // the one open already: nothing to do
            if (maybeSave()) openProject(path);
        }
        return true;
    }
    // Shift+1 / Shift+2 / Shift+3 switch the left tabs (Media Bin / Layers / Interactions), whatever the keyboard: the digit with Shift
    // (AZERTY) or the symbol it gives (QWERTY "!" "@", UK "\""). Not while typing in a text field.
    // Keys are sources of the interactions (not while a text is typed, nor a key chosen)
    // Each key once: to the widget with the focus, else to the window that has it (the main one with no focus, an
    // output window shown fullscreen — a QWindow of its own, not a widget's)
    const bool keyTarget = o == QApplication::focusWidget() || (!QApplication::focusWidget() && o == this) ||
                           (o->isWindowType() && !o->inherits("QWidgetWindow"));
    // Ctrl+Esc (Cmd+Esc on macOS) is a show-wide safety command, including when an editor has keyboard focus.
    // Plain Esc is left to the widgets (cancel a drawing, a rename, close a dialog).
    // Only the actual target sees it, once per physical key press (no repeats).
    if (e->type() == QEvent::KeyPress && keyTarget) {
        const auto *k = static_cast<QKeyEvent *>(e);
        if (k->key() == Qt::Key_Escape && (k->modifiers() & Qt::ControlModifier)) {
            if (!k->isAutoRepeat()) emergencyStop();
            return true;
        }
    }
    if ((e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease) && keyTarget) {
        auto *k = static_cast<QKeyEvent *>(e);
        QWidget *f = QApplication::focusWidget();
        const bool typing = qobject_cast<QLineEdit *>(f) || qobject_cast<QAbstractSpinBox *>(f) ||
                            (f && f->inherits("QTextEdit")) || (f && f->inherits("QPlainTextEdit")) ||
                            (f && f->inherits("QKeySequenceEdit"));
        if (!typing && !k->isAutoRepeat() && m_interactions)
            m_interactions->keyEvent(k->key(), k->modifiers(), e->type() == QEvent::KeyPress);
    }
    // The keys of the window with the keyboard: this window, or one of its own (Controls, the Device Manager)
    QWidget *activeWindow = QApplication::activeWindow();
    const bool ownKeyboard = activeWindow && (activeWindow == this || activeWindow->parentWidget() == this);
    if (e->type() == QEvent::KeyPress && ownKeyboard) {
        auto *k = static_cast<QKeyEvent *>(e);
        QWidget *f = QApplication::focusWidget();
        const bool typing = qobject_cast<QLineEdit *>(f) || qobject_cast<QAbstractSpinBox *>(f) ||
                            (f && f->inherits("QTextEdit")) || (f && f->inherits("QPlainTextEdit"));
        if (!typing && (k->modifiers() & Qt::ShiftModifier) && !(k->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
            int tab = -1;
            if (k->key() == Qt::Key_1 || k->key() == Qt::Key_Exclam) tab = 0;
            if (k->key() == Qt::Key_2 || k->key() == Qt::Key_At || k->key() == Qt::Key_QuoteDbl) tab = 1;
            if (k->key() == Qt::Key_3 || k->key() == Qt::Key_NumberSign || k->key() == Qt::Key_sterling) tab = m_leftTabs->indexOf(m_fixtures);
            if (k->key() == Qt::Key_4 || k->key() == Qt::Key_Dollar) tab = m_leftTabs->indexOf(m_interactions);
            if (tab >= 0 && !k->isAutoRepeat()) {
                m_leftTabs->setCurrentIndex(tab);
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(o, e);
}

bool MainWindow::handleControlKey(int key, Qt::KeyboardModifiers mods)
{
    const bool ctrl = mods & Qt::ControlModifier;
    const bool shift = mods & Qt::ShiftModifier;
    const bool alt = mods & Qt::AltModifier;
    if (ctrl && key == Qt::Key_Escape) emergencyStop();
    else if (ctrl && key == Qt::Key_B) setBlackout(!m_composition->isBlackout());
    else if (ctrl && shift && key == Qt::Key_F) toggleAllOutputs(1);
    else if (ctrl && key == Qt::Key_F) toggleAllOutputs(2);
    else if (!ctrl && alt && shift && key == Qt::Key_Space) sequenceBackWithoutTiming();
    else if (!ctrl && alt && key == Qt::Key_Space) sequenceBack();
    else if (!ctrl && shift && key == Qt::Key_Space) sequenceGoWithoutTiming();
    else if (!ctrl && key == Qt::Key_Space) sequenceGo();
    else return false;
    return true;
}

void MainWindow::setBlackout(bool on)
{
    m_composition->setBlackout(on);
    QSignalBlocker b(m_blackoutAction);
    m_blackoutAction->setChecked(on);
}

// ---------------------------------------------------------------------------
// Menus
// ---------------------------------------------------------------------------

void MainWindow::buildMenus()
{
    QMenu *help = menuBar()->addMenu(QStringLiteral("&Help"));
    help->addAction(QStringLiteral("Console (messages, errors and warnings)"), this, &MainWindow::toggleConsole);
    help->addSeparator();
    auto *about = help->addAction(QStringLiteral("About ") + QStringLiteral(NYXMAP_APP_NAME), this, [this] {
        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("About ") + QStringLiteral(NYXMAP_APP_NAME));
        // The licence files travel with the program: Contents/Resources on macOS, next to it elsewhere
#ifdef Q_OS_MACOS
        const QString docs = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(QStringLiteral("../Resources"));
#else
        const QString docs = QCoreApplication::applicationDirPath();
#endif
        const auto link = [&](const QString &file, const QString &label) {
            const QString path = QDir(docs).absoluteFilePath(file);
            return QFileInfo::exists(path)
                       ? QStringLiteral("<a href=\"%1\">%2</a>").arg(QUrl::fromLocalFile(path).toString(), label)
                       : label;
        };
        box.setTextFormat(Qt::RichText);
        box.setTextInteractionFlags(Qt::TextBrowserInteraction);
        box.setText(QStringLiteral("<h2>NYXMAP</h2><p>Pixels In New Optical Languages</p><p>Version %1</p>"
                                   "<p>© 2025-2026 PIXEL STEREO. Released under the %2, without any warranty.</p>"
                                   "<p>Built with Qt and FFmpeg (GNU LGPL) and other open source components: see the %3.</p>"
                                   "<p>TouchEngine and TouchDesigner are products of Derivative Inc. "
                                   "TouchEngine SDK: Shared Use License (licenses/touchengine.txt). "
                                   "Playback requires a separately installed and licensed TouchDesigner or TouchPlayer.</p>"
                                   "<p>NDI® is a registered trademark of Vizrt NDI AB. "
                                   "<a href=\"https://ndi.video\">ndi.video</a></p>")
                        .arg(QCoreApplication::applicationVersion(), link(QStringLiteral("LICENSE"), QStringLiteral("GNU AGPL v3 or later")),
                             link(QStringLiteral("THIRD-PARTY-NOTICES.md"), QStringLiteral("third-party notices"))));
        box.setIconPixmap(QPixmap(QStringLiteral(":/branding/nyxmap.png")).scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        box.exec();
    });
    about->setMenuRole(QAction::AboutRole);
    help->addAction(QStringLiteral("About Qt"), qApp, &QApplication::aboutQt)->setMenuRole(QAction::AboutQtRole);
    QMenu *file = menuBar()->addMenu(QStringLiteral("&File"));
    file->addAction(QStringLiteral("New Project"), QKeySequence::New, this, &MainWindow::newProject);
    file->addAction(QStringLiteral("Open…"), QKeySequence::Open, this, &MainWindow::openProjectDialog);
    file->addSeparator();
    file->addAction(QStringLiteral("Save"), QKeySequence::Save, this, &MainWindow::save);
    file->addAction(QStringLiteral("Save As…"), QKeySequence::SaveAs, this, &MainWindow::saveAs);
    file->addAction(QStringLiteral("Collect Files…"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_S), this, &MainWindow::collectFiles)
        ->setToolTip(QStringLiteral("The project and every file it uses (media, shaders, transitions) in one folder"));
    file->addSeparator();
    file->addAction(QStringLiteral("Import to Media Bin…"), QKeySequence(Qt::CTRL | Qt::Key_I), this, [this] {
        QSettings s;
        const QStringList files = QFileDialog::getOpenFileNames(this, QStringLiteral("Import to Media Bin"),
                                                                s.value("dirs/video").toString(),
                                                                QStringLiteral("Videos, Images, Audio and TouchDesigner components (*)"));
        if (!files.isEmpty()) m_bin->importFiles(files);
    });
    file->addSeparator();
    QAction *quit = file->addAction(QStringLiteral("Quit"), QKeySequence::Quit, this, &QWidget::close);
    quit->setMenuRole(QAction::QuitRole);

    // Undo / redo: custom actions so the whole UI refreshes afterwards
    QMenu *edit = menuBar()->addMenu(QStringLiteral("&Edit"));
    m_undoAction = edit->addAction(QStringLiteral("Undo"));
    m_undoAction->setShortcut(QKeySequence::Undo);
    m_undoAction->setObjectName(QStringLiteral("editUndo")); // also in the animation windows
    m_redoAction = edit->addAction(QStringLiteral("Redo"));
    m_redoAction->setObjectName(QStringLiteral("editRedo"));
    {
        // Ctrl+Shift+Z and Ctrl+Y everywhere (Cmd on Mac), without duplicating the native shortcut
        QList<QKeySequence> redo = QKeySequence::keyBindings(QKeySequence::Redo);
        for (const QKeySequence &k : {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), QKeySequence(Qt::CTRL | Qt::Key_Y)})
            if (!redo.contains(k)) redo << k;
        m_redoAction->setShortcuts(redo);
    }
    auto updateUndoActions = [this] {
        m_undoAction->setEnabled(m_undo->canUndo());
        m_redoAction->setEnabled(m_undo->canRedo());
        m_undoAction->setText(m_undo->canUndo() ? QStringLiteral("Undo %1").arg(m_undo->undoText())
                                                : QStringLiteral("Undo"));
        m_redoAction->setText(m_undo->canRedo() ? QStringLiteral("Redo %1").arg(m_undo->redoText())
                                                : QStringLiteral("Redo"));
    };
    connect(m_undo, &QUndoStack::indexChanged, this, updateUndoActions);
    connect(m_undo, &QUndoStack::undoTextChanged, this, updateUndoActions);
    updateUndoActions();
    connect(m_undoAction, &QAction::triggered, this, [this] {
        m_undo->undo();
        refreshAll();
    });
    connect(m_redoAction, &QAction::triggered, this, [this] {
        m_undo->redo();
        refreshAll();
    });
    edit->addSeparator();
    auto *controlsPage = edit->addAction(QStringLiteral("Controls Edit Mode"), this, [this] { m_controls->toggleEdit(); });
    controlsPage->setObjectName(QStringLiteral("controlsPageAction"));
    controlsPage->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    controlsPage->setShortcutContext(Qt::ApplicationShortcut);
    // The presets' Edit mode, from anywhere: ⌘P on macOS, Ctrl+P elsewhere (the Edit button of the Presets panel follows)
    if (PresetEditor *presets = PresetEditor::instance()) {
        QAction *presetEdit = edit->addAction(QStringLiteral("Preset Edit Mode"));
        presetEdit->setObjectName(QStringLiteral("presetEditAction"));
        presetEdit->setCheckable(true);
        presetEdit->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_P));
        presetEdit->setShortcutContext(Qt::ApplicationShortcut);
        presetEdit->setChecked(presets->editing());
        connect(presetEdit, &QAction::toggled, presets, &PresetEditor::setEditing);
        connect(presets, &PresetEditor::editingChanged, presetEdit, [presetEdit](bool on) {
            const QSignalBlocker b(presetEdit);
            presetEdit->setChecked(on);
        });
        edit->addSeparator();
    }
    // On macOS, Qt moves it to the application menu (NyxMap ▸ Settings…, ⌘,)
    QAction *prefs = edit->addAction(QStringLiteral("Preferences…"), QKeySequence::Preferences, this,
                                     [this] { m_tabs->setCurrentWidget(m_settingsTab); });
    prefs->setMenuRole(QAction::PreferencesRole);
    if (prefs->shortcut().isEmpty()) prefs->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma)); // Linux / Windows

    QMenu *layer = menuBar()->addMenu(QStringLiteral("&Layer"));
    auto *zones = layer->addMenu(QStringLiteral("Zones"));
    connect(zones, &QMenu::aboutToShow, this, [this, zones] {
        zones->clear();
        fillZonesMenu(zones, currentLayer());
    });
    // A layer is created empty; media is then dropped onto it (Media Bin, Finder)
    layer->addAction(QStringLiteral("New Layer"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N), this,
                     &MainWindow::addEmptyLayer);
    if (webPagesAvailable()) // the Web Page generator into the selected layer (as dropped from the Media Bin)
        layer->addAction(QStringLiteral("Load Web Page…"), this, [this] { loadIntoLayer(currentLayer(), kWebGeneratorPath); });
    QAction *dup = layer->addAction(QStringLiteral("Duplicate"), this, &MainWindow::duplicateCurrentLayer);
    dup->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    for (auto entry : {std::pair<const char *, QKeySequence::StandardKey>{"Copy Layers", QKeySequence::Copy},
                       {"Cut Layers", QKeySequence::Cut}, {"Paste Layers", QKeySequence::Paste}}) {
        auto *action = new QAction(QString::fromLatin1(entry.first), m_layerTable->table());
        action->setShortcut(QKeySequence(entry.second));
        action->setShortcutContext(Qt::WidgetShortcut);
        m_layerTable->table()->addAction(action);
        layer->addAction(action);
        connect(action, &QAction::triggered, this, [this, key = entry.second] {
            if (key == QKeySequence::Paste) pasteLayers(); else copyLayers(key == QKeySequence::Cut);
        });
    }
    // Copy a layer, then paste all of it or some of its parts onto others (as DaVinci Resolve's Paste Attributes)
    layer->addAction(QStringLiteral("Copy Attributes"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C), this, [this] {
        if (currentLayer() >= 0) copyLayerParams(currentLayer());
    });
    layer->addAction(QStringLiteral("Paste Attributes…"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_V), this,
                     &MainWindow::pasteAttributesDialog);
    layer->addAction(QStringLiteral("Paste All Attributes"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_V), this,
                     [this] { pasteLayerParams(Engine::PartAll, QStringLiteral("Attributes")); });
    layer->addAction(QStringLiteral("Delete (Del in list)"), this, &MainWindow::removeCurrentLayer);
    layer->addSeparator();
    layer->addAction(QStringLiteral("New Group (selected layers go into it)"), QKeySequence(Qt::CTRL | Qt::Key_G), this,
                     &MainWindow::createGroup);
    layer->addAction(QStringLiteral("Ungroup"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G), this,
                     &MainWindow::ungroupCurrent);
    // 3D: a scene renders its models (FBX, glTF, OBJ: dropped onto a layer) under its lights, seen by its camera
    layer->addAction(QStringLiteral("New 3D Scene"), this, &MainWindow::createScene);
    layer->addAction(QStringLiteral("Add Light to 3D Scene"), this, &MainWindow::addLightToScene);
    layer->addAction(QStringLiteral("New Merge 3D (selected 3D objects go into it)"), this, [this] { createMerge3d(); });
    layer->addAction(QStringLiteral("New Empty (a Merge 3D: a point to place, hold or aim at)"), this,
                     [this] { createMerge3d(QStringLiteral("Empty")); });
    layer->addAction(QStringLiteral("New Path (points and paths: circle, grid, spiral…)"), this, &MainWindow::addPathToScene);
    layer->addAction(QStringLiteral("Add Camera to 3D Scene"), this, &MainWindow::addCameraToScene);
    layer->addAction(QStringLiteral("New Instance of the Selected Model (same meshes, its own place)"), this,
                     &MainWindow::createInstance);
    layer->addAction(QStringLiteral("Lock / Unlock"), QKeySequence(Qt::CTRL | Qt::Key_L), this, &MainWindow::toggleLockCurrent);
    layer->addAction(QStringLiteral("Rename (F2 in list, or double-click)"), this,
                     [this] { m_layerTable->startRename(currentLayer()); });
    layer->addSeparator();
    layer->addAction(QStringLiteral("Move Up"), QKeySequence(Qt::CTRL | Qt::Key_BracketRight), this,
                     [this] { moveCurrentLayer(-1); });
    layer->addAction(QStringLiteral("Move Down"), QKeySequence(Qt::CTRL | Qt::Key_BracketLeft), this,
                     [this] { moveCurrentLayer(+1); });
    layer->addSeparator();
    layer->addAction(QStringLiteral("Play / Pause"), this, &MainWindow::togglePlayCurrent);

    QMenu *seq = menuBar()->addMenu(QStringLiteral("&Sequence"));
    seq->addAction(QStringLiteral("GO — next step (Space)"), this, &MainWindow::sequenceGo);
    seq->addAction(QStringLiteral("GO BACK — previous step (Alt+Space)"), this, &MainWindow::sequenceBack);
    seq->addAction(QStringLiteral("Next step without its timing, straight to its state (Shift+Space)"), this, &MainWindow::sequenceGoWithoutTiming);
    seq->addAction(QStringLiteral("Previous step without its timing, straight to its state (Alt+Shift+Space)"), this, &MainWindow::sequenceBackWithoutTiming);
    seq->addAction(QStringLiteral("Stop the waits (pre-waits and follows still to come)"), &m_engine->sequencer(), &Sequencer::stop);
    // The key is handled by the event filter (also from the output windows): only shown here, after the tab
    { // A real shortcut of the application: the macOS menu catches Cmd+Esc itself (the key filter alone may not see it)
        QAction *stop = seq->addAction(QStringLiteral("STOP ALL"), this, &MainWindow::emergencyStop);
        stop->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Escape));
        stop->setShortcutContext(Qt::ApplicationShortcut);
    }
    seq->addSeparator();
    seq->addAction(QStringLiteral("Sequences…"), this, &MainWindow::openSequences);
    seq->addAction(QStringLiteral("Timelines…"), this, &MainWindow::openTimelines);
    auto *show = seq->addAction(QStringLiteral("Open Show Control in Browser…"), this, &MainWindow::openShowControl);
    show->setObjectName(QStringLiteral("openShowControlWeb"));

    QMenu *comp = menuBar()->addMenu(QStringLiteral("C&omposition"));
    comp->addAction(QStringLiteral("Composition Size (Composition tab)"), this, [this] { m_tabs->setCurrentWidget(m_compositionTab); });
    comp->addAction(QStringLiteral("New Viewport"), this, &MainWindow::addViewport);
    comp->addSeparator();
    QAction *outlines = comp->addAction(QStringLiteral("Show Outlines of Other Layers"));
    outlines->setCheckable(true);
    outlines->setChecked(true);
    connect(outlines, &QAction::toggled, m_view, &MappingView::setShowAllOutlines);

    QMenu *out = menuBar()->addMenu(QStringLiteral("&Output"));
    // Every viewport at once; each one also has its own buttons, in its Output tab
    m_fullscreenAction = out->addAction(QStringLiteral("All Viewports Fullscreen"));
    m_fullscreenAction->setCheckable(true);
    m_fullscreenAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F));
    m_fullscreenAction->setShortcutContext(Qt::ApplicationShortcut);
    connect(m_fullscreenAction, &QAction::triggered, this, [this] { toggleAllOutputs(2); });
    m_windowedAction = out->addAction(QStringLiteral("All Viewports in Windows"));
    m_windowedAction->setCheckable(true);
    m_windowedAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
    m_windowedAction->setShortcutContext(Qt::ApplicationShortcut);
    connect(m_windowedAction, &QAction::triggered, this, [this] { toggleAllOutputs(1); });
    out->addAction(QStringLiteral("Hide All Viewports"), this, [this] {
        m_modesBefore.clear();
        setAllOutputs({}, 0);
    });
    out->addSeparator();
    m_blackoutAction = out->addAction(QStringLiteral("Blackout (Fade)"));
    m_blackoutAction->setCheckable(true);
    m_blackoutAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_B));
    m_blackoutAction->setShortcutContext(Qt::ApplicationShortcut);
    connect(m_blackoutAction, &QAction::toggled, this, &MainWindow::setBlackout);

    // Window: the Device Manager floats in its own window (Ctrl+K; Cmd+K on macOS)
    QMenu *windowMenu = menuBar()->addMenu(QStringLiteral("&Window"));
    QAction *deviceManager = windowMenu->addAction(QStringLiteral("Device Manager"));
    deviceManager->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_K));
    deviceManager->setShortcutContext(Qt::ApplicationShortcut);
    connect(deviceManager, &QAction::triggered, this, [this] { m_deviceWindow->openWindow(); });
    // Controls: its window, shown or hidden (⌘M); checked while it is on screen
    m_controlsAction = windowMenu->addAction(QStringLiteral("Controls"));
    m_controlsAction->setObjectName(QStringLiteral("controlsWindowAction"));
    m_controlsAction->setCheckable(true);
    m_controlsAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_M));
    m_controlsAction->setShortcutContext(Qt::ApplicationShortcut);
    connect(m_controlsAction, &QAction::triggered, this, [this] { showControls(!m_controlsWindow->isVisible()); });
    m_controlsWindow->installEventFilter(this); // shows and hides: the check mark follows

    // Help is the last menu, after Output (it is made first: its About actions keep their macOS roles)
    menuBar()->removeAction(help->menuAction());
    menuBar()->addAction(help->menuAction());

    // The ISF library's settings are in Settings › ISF; its rescan keeps its shortcut
    auto *rescanIsf = new QAction(QStringLiteral("Rescan ISF Library"), this);
    rescanIsf->setShortcut(QKeySequence::Refresh);
    rescanIsf->setShortcutContext(Qt::ApplicationShortcut);
    connect(rescanIsf, &QAction::triggered, this, &MainWindow::rescanLibrary);
    addAction(rescanIsf);

    // macOS: Qt gives application-menu roles from the action texts (an action starting with "Settings" became the
    // preferences item). Only the actions meant for that menu keep a role.
    for (QAction *menuAction : menuBar()->actions())
        if (QMenu *m = menuAction->menu())
            for (QAction *a : m->actions())
                if (a->menuRole() == QAction::TextHeuristicRole) a->setMenuRole(QAction::NoRole);
}

// ---------------------------------------------------------------------------
// Output
// ---------------------------------------------------------------------------

void MainWindow::syncOutputs()
{
    struct Want {
        quint64 id;
        QString name, screen;
        int mode;
    };
    std::vector<Want> want;
    {
        Engine::Lock lk(&m_engine->mutex());
        for (int i : m_engine->viewports())
            if (const Layer *l = m_engine->layer(i)) want.push_back({l->id, l->name, l->vpScreen, l->vpMode});
    }
    // Viewports gone: their window goes (once off screen)
    for (auto it = m_outputs.begin(); it != m_outputs.end();) {
        const quint64 id = it->first;
        if (std::none_of(want.begin(), want.end(), [id](const Want &w) { return w.id == id; })) {
            it->second.window->dispose();
            it = m_outputs.erase(it);
        } else {
            ++it;
        }
    }
    bool changed = false, front = false;
    for (const Want &w : want) {
        QScreen *sc = OutputWindow::screenNamed(w.screen);
        const QString scName = sc ? sc->name() : QString();
        {
            Engine::Lock lock(&m_engine->mutex());
            if (Layer *layer = m_engine->layer(m_engine->indexOfId(w.id))) layer->vpResolvedScreen = scName;
        }
        if (w.mode == 0 && m_outputs.find(w.id) == m_outputs.end()) continue;
        Output &o = m_outputs[w.id];
        if (!o.window) {
            o.window = new OutputWindow(m_engine, w.id);
            const quint64 id = w.id;
            connect(o.window, &OutputWindow::closeRequested, this, [this, id] {
                const int i = m_engine->indexOfId(id);
                Engine::Lock lk(&m_engine->mutex());
                if (const Layer *l = m_engine->layer(i)) m_engine->setViewportOutput(i, l->vpScreen, 0);
            });
            // With the output window in front (a click on the projector, or fullscreen on the main screen),
            // the show-control shortcuts still work
            connect(o.window, &OutputWindow::keyPressed, this,
                    [this](int key, Qt::KeyboardModifiers mods) { handleControlKey(key, mods); });
        }
        const QString title = QStringLiteral("NyxMap — %1").arg(w.name);
        if (o.title != title) o.window->setTitle(o.title = title);
        if (o.mode == w.mode && (w.mode == 0 || o.screen == scName)) continue;
        o.mode = w.mode;
        o.screen = scName;
        changed = true;
        m_autosaveDone = false; // part of the session to restore
        if (w.mode == 0) {
            o.window->hideOutput();
            continue;
        }
        o.window->showOn(sc, w.mode == 2);
        if (w.mode == 2 && sc == screen()) {
            // Fullscreen on the screen of the interface: the output comes to the front and keeps the keyboard
            o.window->raise();
            o.window->requestActivate();
            front = true;
        }
    }
    const auto all = [&](int mode) {
        return !want.empty() && std::all_of(want.begin(), want.end(), [mode](const Want &w) { return w.mode == mode; });
    };
    m_fullscreenAction->setChecked(all(2));
    m_windowedAction->setChecked(all(1));
    if (front) statusBar()->showMessage(QStringLiteral("Fullscreen on the main screen: ⌘F / Ctrl+F to return."), 8000);
    else if (changed) activateWindow();
}

void MainWindow::setAllOutputs(const std::map<quint64, int> &modes, int otherwise)
{
    for (int i : m_engine->viewports()) {
        QString screen;
        quint64 id = 0;
        {
            Engine::Lock lk(&m_engine->mutex());
            const Layer *l = m_engine->layer(i);
            if (!l) continue;
            screen = l->vpScreen;
            id = l->id;
        }
        const auto it = modes.find(id);
        m_engine->setViewportOutput(i, screen, it != modes.end() ? it->second : otherwise);
    }
    m_inspector->refreshDynamic();
    m_viewportInspector->refreshDynamic(); // the Output tab of the selected viewport
}

// First time: every viewport goes to `mode`, each on its own screen. Second time: back to how each one was
// (hidden if they already all were in that mode).
void MainWindow::toggleAllOutputs(int mode)
{
    std::map<quint64, int> now;
    {
        Engine::Lock lk(&m_engine->mutex());
        for (int i : m_engine->viewports())
            if (const Layer *l = m_engine->layer(i)) now[l->id] = l->vpMode;
    }
    const bool allThere = !now.empty() && std::all_of(now.begin(), now.end(), [mode](const auto &p) { return p.second == mode; });
    if (!allThere) {
        m_modesBefore = now;
        setAllOutputs({}, mode);
        return;
    }
    std::map<quint64, int> back = m_modesBefore;
    m_modesBefore.clear();
    if (back == now) back.clear(); // nothing to go back to: hidden
    setAllOutputs(back, 0);
}

void MainWindow::addViewport()
{
    const int i = m_engine->addViewport();
    if (i < 0) return;
    m_undo->push(new cmd::AddLayer(m_engine, i, QStringLiteral("New Viewport")));
    selectLayer(i);
    statusBar()->showMessage(QStringLiteral("Viewport added: place it in the composition (Spatial), "
                                            "choose its screen (Output)."),
                             5000);
}

// ---------------------------------------------------------------------------
// Layer list
// ---------------------------------------------------------------------------

// Each kind of layer its colour in the list
static QColor layerColor(SourceType t)
{
    switch (t) {
    case SourceType::Video: return QColor(172, 156, 214); // videos and images: mauve; ISF: blue
    case SourceType::Image: return QColor(172, 156, 214);
    case SourceType::Isf: return QColor(122, 164, 218);
    case SourceType::Text: return QColor(214, 204, 152);
    case SourceType::Audio: return QColor(132, 196, 142);
    case SourceType::Layer: return QColor(185, 185, 195);
    case SourceType::Input: return QColor(214, 142, 136);
    case SourceType::Tox: return QColor(212, 142, 184);
    case SourceType::Web: return QColor(146, 184, 164);
    case SourceType::Model: return QColor(112, 188, 178);
    case SourceType::Light: return QColor(218, 200, 122);
    case SourceType::Path: return QColor(128, 176, 212);
    case SourceType::Camera: return QColor(150, 184, 222);
    default: return QColor(226, 226, 230);
    }
}

static QString layerTag(SourceType t)
{
    switch (t) {
    case SourceType::Video: return QStringLiteral("▶");
    case SourceType::Image: return QStringLiteral("▣");
    case SourceType::Isf: return QStringLiteral("◆");
    case SourceType::Text: return QStringLiteral("T");
    case SourceType::Audio: return QStringLiteral("♪");
    case SourceType::Layer: return QStringLiteral("⧉");
    case SourceType::Input: return QStringLiteral("◉");
    case SourceType::Tox: return QStringLiteral("◈");
    case SourceType::Web: return QStringLiteral("◍");
    case SourceType::Model: return QStringLiteral("⬢");
    case SourceType::Light: return QStringLiteral("✦");
    case SourceType::Path: return QStringLiteral("⁘");
    case SourceType::Camera: return QStringLiteral("⎔");
    default: return QStringLiteral("○");
    }
}

// A running time in whole seconds (the hundredths of a second would shift the line at every frame)
static QString fmtSeconds(double s)
{
    if (s < 0) s = 0;
    const int whole = int(s);
    return QStringLiteral("%1:%2").arg(whole / 60, 2, 10, QChar('0')).arg(whole % 60, 2, 10, QChar('0'));
}

static QString fmtClock(double s)
{
    if (s < 0) s = 0;
    const int m = int(s) / 60;
    return QStringLiteral("%1:%2").arg(m, 2, 10, QChar('0')).arg(s - m * 60, 5, 'f', 2, QChar('0'));
}

void MainWindow::toggleSolo(int row)
{
    {
        Engine::Lock lk(&m_engine->mutex());
        Layer *l = m_engine->layer(row);
        if (!l || l->isViewport) return;
        l->solo = !l->solo;
    }
    refreshLayerList();
    if (row == m_inspector->layerIndex()) m_inspector->rebuild();
}

void MainWindow::refreshLayerList()
{
    refreshLayerListFromEngine(true);
}

void MainWindow::refreshLayerListFromEngine(bool wait)
{
    std::vector<LayerTable::Row> rows;
    const bool audioRunning = m_engine->audioOutput().isRunning();
    {
        std::unique_lock<Engine::Mutex> lock(m_engine->mutex(), std::defer_lock);
        if (wait) lock.lock();
        else if (!lock.try_lock()) return;
        const std::vector<bool> leftOut = m_engine->soloLeftOut();
        for (int i = 0; i < m_engine->layerCount(); ++i) {
            Layer *l = m_engine->layer(i);
            LayerTable::Row r;
            r.id = l->id;
            r.name = l->name;
            r.solo = l->solo && !l->isViewport;
            r.soloHidden = leftOut[size_t(i)];
            r.tag = l->isMappingZone ? QStringLiteral("◈") : l->isViewport ? QStringLiteral("▭")
                    : l->scene3d  ? QStringLiteral("⬡")
                    : l->merge3d  ? QStringLiteral("◇")
                    : l->isGroup  ? QStringLiteral("▤")
                                  : l->type == SourceType::Light ? QStringList{QStringLiteral("☀"), QStringLiteral("✦"), QStringLiteral("▽")}.value(l->light.type, QStringLiteral("✦"))
                                  : layerTag(l->type != SourceType::None ? l->type : l->missingType);
            r.viewport = l->isViewport;
            r.hidden = l->isViewport;
            r.color = l->isMappingZone ? QColor(160, 148, 214) : l->isViewport ? QColor(146, 184, 220) : l->scene3d ? QColor(216, 152, 100) : l->merge3d ? QColor(218, 190, 118) : l->isGroup ? QColor(222, 206, 178) : layerColor(l->type != SourceType::None ? l->type : l->missingType);
            r.group = l->isGroup;
            r.collapsed = l->isGroup && l->collapsed;
            r.locked = l->locked;
            r.lockedByGroup = !l->locked && m_engine->isLocked(i);
            r.effectsOn = l->effectsEnabled;
            // Depth, and hidden inside a folded group (at any level above)
            for (quint64 up = l->parent; up;) {
                const Layer *g = m_engine->layer(m_engine->indexOfId(up));
                if (!g) break;
                ++r.depth;
                r.hidden = r.hidden || g->collapsed;
                up = g->parent;
            }
            r.category = l->scene3d || l->merge3d ? 2
                         : l->isGroup ? 0
                         : l->isMappingZone ? 4
                         : l->type == SourceType::Audio ? 3
                         : l->type == SourceType::Isf ? 5
                         : l->type == SourceType::Model || l->type == SourceType::Light || l->type == SourceType::Path || l->type == SourceType::Camera ? 2
                                                                                                                                                         : 1;
            r.enabled = l->enabled;
            r.opacity = l->opacity;
            r.blend = blendModeName(l->blend);
            r.error = !l->error.isEmpty();
            r.noPicture = !l->hasPicture(); // a sound, a 3D object (drawn by its scene): no opacity or blend
            if (l->isViewport) {
                static const QString kShown[] = {QStringLiteral("hidden"), QStringLiteral("window"), QStringLiteral("fullscreen")};
                const QSize vs = l->viewportSize();
                r.source = QStringLiteral("viewport %1 × %2").arg(vs.width()).arg(vs.height());
                r.playback = QStringLiteral("%1 × %2 · %3").arg(vs.width()).arg(vs.height()).arg(kShown[std::clamp(l->vpMode, 0, 2)]);
                rows.push_back(r);
                continue;
            }
            switch (l->isGroup ? SourceType::Image : l->type) {
            case SourceType::Video:
            case SourceType::Audio:
            case SourceType::Image:
                r.source = l->merge3d ? QStringLiteral("Merge 3D of %1 object(s)").arg(m_engine->groupMembers(i).size())
                           : l->scene3d  ? QStringLiteral("3D scene of %1 object(s) · %2 triangles").arg(m_engine->groupMembers(i).size()).arg(QLocale().toString(m_engine->sceneTriangles(i)))
                           : l->isGroup ? QStringLiteral("group of %1 layer(s)").arg(m_engine->groupMembers(i).size())
                                        : QFileInfo(l->sourcePath).fileName();
                break;
            case SourceType::Isf: r.source = QStringLiteral("generator ") + QFileInfo(l->sourcePath).completeBaseName(); break;
            case SourceType::Text: r.source = QStringLiteral("text ") + l->text.content.left(40).replace('\n', ' '); break;
            case SourceType::Input:
                r.source = liveInputKind(l->sourcePath) + QStringLiteral(" ") + liveInputName(l->sourcePath);
                r.error = r.error || !l->input;
                break;
            case SourceType::Tox:
                r.source = QStringLiteral("TouchDesigner ") + QFileInfo(l->sourcePath).fileName();
                break;
            case SourceType::Model:
                if (l->instanceOf) {
                    const Layer *o = m_engine->originalOf(*l);
                    r.source = o ? QStringLiteral("instance of %1").arg(o->name) : QStringLiteral("instance (its original is gone)");
                    r.error = r.error || !o;
                    break;
                }
                r.source = QStringLiteral("3D model ") + QFileInfo(l->sourcePath).fileName() +
                           (l->model ? QStringLiteral(" · %1 triangles").arg(l->model->triangleCount()) : QString());
                break;
            case SourceType::Light:
                r.source = QStringLiteral("light · ") + QStringList{"directional", "point", "spot"}.value(l->light.type);
                break;
            case SourceType::Camera: {
                const Layer *scene = m_engine->layer(m_engine->sceneOfObject(i));
                r.source = scene && scene->activeCamera == l->id ? QStringLiteral("camera · its scene is seen through it")
                                                                 : QStringLiteral("camera");
                break;
            }
            case SourceType::Path:
                r.source = QStringLiteral("Path · %1 · %2 points").arg(Path3D::kindNames().value(l->path3d.kind))
                               .arg(l->path3d.pointCount());
                break;
            case SourceType::Web:
                r.source = QStringLiteral("web ") + (l->web.url.isEmpty() ? QStringLiteral("(blank)") : l->web.url.left(60));
                r.error = r.error || !l->webPage;
                break;
            case SourceType::Layer: {
                const Layer *src = m_engine->layer(m_engine->indexOfId(l->sourceLayer));
                r.source = QStringLiteral("layer %1 · %2")
                               .arg(src ? src->name : QStringLiteral("(gone)"),
                                    layerTapName(l->sourceTap).toLower());
                r.error = r.error || !src;
                break;
            }
            default: r.source = l->missingType != SourceType::None ? QFileInfo(l->sourcePath).fileName() + QStringLiteral(" — missing")
                                                                    : QStringLiteral("(empty)");
            }
            if (l->isMappingZone) {
                int bound = 0;
                for (int k = 0; k < m_engine->layerCount(); ++k)
                    if (const Layer *other = m_engine->layer(k); other && m_engine->mappingZoneFor(*other) == l) ++bound;
                r.source = bound == 0 ? QStringLiteral("Mapping Zone · no layer bound")
                           : bound == 1 ? QStringLiteral("Mapping Zone · 1 layer bound")
                                        : QStringLiteral("Mapping Zone · %1 layers bound").arg(bound);
                r.noPicture = true; // no opacity or blend controls for the geometry row
            } else if (const auto *zone = m_engine->mappingZoneFor(*l)) {
                r.zone = zone->name;
            }
            QStringList fx;
            for (const auto &e : l->effects) fx << (e->enabled ? e->name() : QStringLiteral("(") + e->name() + QStringLiteral(")"));
            r.effects = fx.join(QStringLiteral(" › "));
            r.effectCount = int(l->effects.size());
            if (l->audio) {
                r.hasAudio = true;
                if (audioRunning) {
                    r.audioLeft = l->audio->outputMeter().peak(0);
                    r.audioRight = l->audio->outputMeter().peak(1);
                }
                const QString vol = l->muted ? QStringLiteral("muted") : QStringLiteral("%1%").arg(std::lround(l->volume * 100));
                r.source += (l->type == SourceType::Video ? QStringLiteral("   ♪ ") : QStringLiteral("   ")) + vol;
            }
            if (l->type == SourceType::Video || l->type == SourceType::Audio) {
                static const QString kModeSymbol[] = {QStringLiteral("→|"), QStringLiteral("↻"), QStringLiteral("⇄"),
                                                      QStringLiteral("→■")};
                // Fields (the list paints each in a space of its own, so that the running time moves nothing): the state,
                // the position in whole seconds, the duration, the mode
                r.playback = QStringList{l->ended ? QStringLiteral("■") : !l->playing ? QStringLiteral("❚❚") : l->speed < 0 ? QStringLiteral("◀") : QStringLiteral("▶"),
                                         fmtSeconds(l->position()), fmtClock(l->duration()), kModeSymbol[int(l->mode)]}
                                 .join(QLatin1Char('\x1f'));
            } else if (l->type == SourceType::Isf || l->type == SourceType::Text) {
                r.playback = QStringLiteral("real time");
            } else if (l->type == SourceType::Web) {
                r.playback = QStringLiteral("%1 × %2 · %3 fps").arg(l->web.width).arg(l->web.height).arg(l->web.fps);
            }
            rows.push_back(r);
        }
    }
    const int n = int(rows.size());
    const bool filled = m_listedRows == 0 && n > 0;
    m_listedRows = n;
    const bool changed = m_layerTable->setRows(rows);
    if (filled && m_layerTable->currentRow() < 0) {
        const auto first = std::find_if(rows.begin(), rows.end(), [](const auto &row) { return !row.hidden && !row.viewport; });
        if (first != rows.end()) m_layerTable->setCurrentRow(int(first - rows.begin()));
    }
    const int selected = m_layerTable->currentRow();
    if (changed || selected != m_inspector->layerIndex() ||
        (selected >= 0 && m_engine->layerId(selected) != m_inspector->layerId()))
        syncLayerSelection(selected, false);
    refreshViewports();
}

void MainWindow::refreshViewports()
{
    const auto indices = m_engine->viewports();
    bool rebuild = m_viewportList->count() != int(indices.size());
    for (int k = 0; !rebuild && k < int(indices.size()); ++k) {
        Engine::Lock lock(&m_engine->mutex());
        const Layer *layer = m_engine->layer(indices[size_t(k)]);
        rebuild = !layer || m_viewportList->item(k)->data(Qt::UserRole).toULongLong() != layer->id
                        || m_viewportList->item(k)->text() != layer->name;
    }
    QSignalBlocker blocker(m_viewportList);
    if (rebuild) {
        m_viewportList->clear();
        for (int index : indices) {
            Engine::Lock lock(&m_engine->mutex());
            const Layer *layer = m_engine->layer(index);
            if (!layer) continue;
            auto *item = new QListWidgetItem(layer->name, m_viewportList);
            item->setData(Qt::UserRole, QVariant::fromValue(layer->id));
            item->setFlags(item->flags() | Qt::ItemIsEditable);
        }
    }
    QListWidgetItem *selected = nullptr;
    for (int k = 0; k < m_viewportList->count(); ++k)
        if (m_viewportList->item(k)->data(Qt::UserRole).toULongLong() == m_selectedViewport) selected = m_viewportList->item(k);
    if (!selected && m_viewportList->count()) selected = m_viewportList->item(0);
    if (m_viewportList->currentItem() != selected) m_viewportList->setCurrentItem(selected); // keeps a multiple selection
    m_selectedViewport = selected ? selected->data(Qt::UserRole).toULongLong() : 0;
    const int index = m_engine->indexOfId(m_selectedViewport);
    if (m_viewportInspector->layerIndex() != index || (index >= 0 && m_viewportInspector->layerId() != m_selectedViewport))
        m_viewportInspector->setLayer(index);
    if (viewportMode()) m_view->setLayer(index);
    updateCoTargets();
}

void MainWindow::updateCoTargets()
{
    QList<quint64> layers, viewports;
    for (int row : m_layerTable->selectedRows()) layers << m_engine->layerId(row);
    for (QListWidgetItem *item : m_viewportList->selectedItems()) viewports << item->data(Qt::UserRole).toULongLong();
    m_inspector->setCoTargets(layers);
    m_viewportInspector->setCoTargets(viewports);
}

void MainWindow::refreshAll()
{
    refreshLayerList();
    m_inspector->rebuild();
    m_view->update();
    m_bin->refresh();
    m_viewportInspector->rebuild();
}

void MainWindow::selectLayer(int index)
{
    { Engine::Lock lock(&m_engine->mutex());
      const Layer *layer = m_engine->layer(index);
      if (layer && layer->isViewport) {
          m_selectedViewport = layer->id;
          refreshViewports();
          showInspectorPage(1);
          m_view->setLayer(index);
          return;
      }
    }
    {
        Engine::Lock lock(&m_engine->mutex());
        for (int group = m_engine->groupIndexOf(index); group >= 0; group = m_engine->groupIndexOf(group))
            m_engine->layer(group)->collapsed = false;
    }
    refreshLayerList();
    m_layerTable->setCurrentRow(index);
    syncLayerSelection(m_layerTable->currentRow(), true);
}

void MainWindow::syncLayerSelection(int row, bool focusInspector)
{
    const quint64 id = m_engine->layerId(row);
    if (row != m_inspector->layerIndex() || id != m_inspector->layerId()) m_inspector->setLayer(row);
    m_previews->setCurrentLayer(id);
    if (focusInspector && row >= 0) showInspectorPage(0);
    if (!viewportMode()) {
        if (m_timelineWindow) m_timelineWindow->setCurrentLayer(id);
        m_view->setLayer(row);
    }
    updateCoTargets();
}

bool MainWindow::viewportMode() const { return m_tabs && m_viewportsTab && m_tabs->currentWidget() == m_viewportsTab; }

// The tab of the panel of a layer (0), a viewport (1: the Viewports tab) or a fixture (2: the Inspector's second page)
void MainWindow::showInspectorPage(int page)
{
    if (page == 1) { // a viewport: its own tab
        m_tabs->setCurrentWidget(m_viewportsTab);
        return;
    }
    m_tabs->setCurrentWidget(m_inspectorStack);
    m_inspectorStack->setCurrentIndex(page == 2 ? 1 : 0); // the layer page, or the fixture's
}

// The menu of the fixtures, in the order of the list
void MainWindow::refreshFixturePicker()
{
    const FixturePatch patch = m_engine->fixturePatch();
    const quint64 shown = m_fixtureInspector->fixture();
    QString key = QString::number(shown) + QLatin1Char('|');
    for (const Fixture &f : patch.fixtures) key += QStringLiteral("%1:%2;").arg(f.id).arg(f.name);
    if (key == m_fixturePickerKey) return;
    m_fixturePickerKey = key;
    const QSignalBlocker block(m_fixturePicker);
    m_fixturePicker->clear();
    int current = -1;
    for (const Fixture &f : patch.fixtures) {
        if (f.id == shown) current = m_fixturePicker->count();
        m_fixturePicker->addItem(QStringLiteral("▦ ") + (f.name.isEmpty() ? QStringLiteral("Untitled") : f.name), QVariant::fromValue<qulonglong>(f.id));
    }
    m_fixturePicker->setCurrentIndex(current);
}

void MainWindow::stepFixturePicker(int delta)
{
    const int k = m_fixturePicker->currentIndex() + delta;
    if (k < 0 || k >= m_fixturePicker->count()) return;
    const quint64 id = m_fixturePicker->itemData(k).toULongLong();
    if (!id) return;
    m_fixtures->selectFixture(id);
    m_view->setFixture(id);
    m_fixtureInspector->setFixture(id);
    refreshFixturePicker();
}

int MainWindow::currentLayer() const { return viewportMode() ? m_engine->indexOfId(m_selectedViewport) : m_layerTable->currentRow(); }

// What the layer actions act on: the viewports selected in their list (Viewports tab), otherwise the layers selected
// in the layer list; the current one when nothing is selected
QList<int> MainWindow::selectedRows() const
{
    QList<int> rows;
    if (viewportMode()) {
        for (QListWidgetItem *item : m_viewportList->selectedItems()) {
            const int index = m_engine->indexOfId(item->data(Qt::UserRole).toULongLong());
            if (index >= 0) rows << index;
        }
    } else {
        rows = m_layerTable->selectedRows();
    }
    if (rows.isEmpty() && currentLayer() >= 0) rows << currentLayer();
    return rows;
}

// ---------------------------------------------------------------------------
// Layer actions (all undoable)
// ---------------------------------------------------------------------------

void MainWindow::assignZone(const QList<quint64> &layers, quint64 zone)
{
    struct Link {
        quint64 layer, oldZone;
        Mapping before, after;
    };
    class ChangeZone : public QUndoCommand {
    public:
        ChangeZone(Engine *engine, quint64 zone, std::vector<Link> links)
            : QUndoCommand(zone ? QStringLiteral("Assign to Zone") : QStringLiteral("Unlink from Zone")),
              engine(engine), zone(zone), links(std::move(links)) {}
        void undo() override {
            for (const auto &link : links) engine->setMappingZone(link.layer, link.oldZone, link.before);
        }
        void redo() override {
            for (const auto &link : links) engine->setMappingZone(link.layer, zone, link.after);
        }
    private:
        Engine *engine;
        quint64 zone;
        std::vector<Link> links;
    };
    std::vector<Link> links;
    {
        Engine::Lock lock(&m_engine->mutex());
        const auto *destination = zone ? m_engine->layer(m_engine->indexOfId(zone)) : nullptr;
        if (zone && (!destination || !destination->isMappingZone)) return;
        for (quint64 id : layers) {
            const int row = m_engine->indexOfId(id);
            const auto *layer = m_engine->layer(row);
            if (!layer || layer->isMappingZone || layer->isViewport || !layer->hasPicture() ||
                m_engine->isLocked(row) || layer->mappingZone == zone ||
                (destination && destination->parent != layer->parent)) continue;
            const auto *previous = m_engine->mappingZoneFor(*layer);
            links.push_back({id, previous ? previous->id : 0, layer->mapping,
                             zone ? layer->mapping : m_engine->effectiveMapping(*layer)});
        }
    }
    if (!links.empty()) m_undo->push(new ChangeZone(m_engine, zone, std::move(links)));
}

void MainWindow::fillZonesMenu(QMenu *menu, int row)
{
    Engine::Lock lock(&m_engine->mutex());
    const auto *layer = m_engine->layer(row);
    if (!layer || layer->isViewport || !layer->hasPicture()) {
        menu->addAction(QStringLiteral("Select a mapped layer"))->setEnabled(false);
        return;
    }
    const quint64 id = layer->id;
    if (layer->isMappingZone) {
        if (auto *editor = PresetEditor::instance())
            editor->fillCategoryMenu(menu, id, QStringLiteral("Spatial"));
        return;
    }
    QList<quint64> targets;
    const auto selection = selectedRows();
    for (int index : selection.contains(row) ? selection : QList<int>{row})
        targets << m_engine->layerId(index);
    const auto *linked = m_engine->mappingZoneFor(*layer);
    if (linked) {
        menu->addAction(QStringLiteral("Edit Zone · %1").arg(linked->name), this, [this, zone = linked->id] {
            selectLayer(m_engine->indexOfId(zone));
        });
    }
    const bool hasLink = std::any_of(targets.begin(), targets.end(), [this](quint64 target) {
        const auto *layer = m_engine->layer(m_engine->indexOfId(target));
        return layer && layer->mappingZone;
    });
    menu->addAction(QStringLiteral("Unlink and Keep Mapping"), this, [this, targets] { assignZone(targets, 0); })->setEnabled(hasLink);
    auto *assign = menu->addMenu(QStringLiteral("Assign to Zone"));
    for (int i = 0; i < m_engine->layerCount(); ++i) {
        const auto *zone = m_engine->layer(i);
        if (!zone->isMappingZone || zone->parent != layer->parent) continue;
        auto *action = assign->addAction(zone->name, this, [this, targets, zoneId = zone->id] { assignZone(targets, zoneId); });
        action->setCheckable(true);
        action->setChecked(zone == linked);
    }
    assign->setEnabled(!assign->isEmpty());
    menu->addAction(QStringLiteral("Create Zone from Layer…"), this, [this, id, targets, suggested = layer->name] {
        bool accepted = false;
        const QString name = QInputDialog::getText(this, QStringLiteral("Create Zone"), QStringLiteral("Name"),
            QLineEdit::Normal, suggested, &accepted).trimmed();
        if (!accepted || name.isEmpty()) return;
        const int from = m_engine->indexOfId(id);
        if (from < 0 || m_engine->isLocked(from)) return;
        const int created = m_engine->addMappingZone(from, name);
        if (created < 0) return;
        const quint64 zone = m_engine->layerId(created);
        m_undo->beginMacro(QStringLiteral("Create Mapping Zone"));
        m_undo->push(new cmd::AddLayer(m_engine, created, QStringLiteral("Create Mapping Zone")));
        assignZone(targets, zone);
        m_undo->endMacro();
        selectLayer(m_engine->indexOfId(zone));
    })->setEnabled(!m_engine->isLocked(row));
}

bool MainWindow::loadIntoLayer(int i, const QString &path)
{
    {
        Engine::Lock lock(&m_engine->mutex());
        if (const auto *layer = m_engine->layer(i); layer && layer->isMappingZone) return false;
    }
    if (i < 0 || i >= m_engine->layerCount()) {
        statusBar()->showMessage(QStringLiteral("Create a layer with + first, then drop the media onto it."), 6000);
        return false;
    }
    if (refuseLocked(i)) return false;
    if (isPath3dPath(path) || isEmpty3dPath(path) || isCamera3dPath(path)) { // into the 3D scene it is dropped on
        {   // only into a 3D scene or one of its objects: never onto a video, an image or any other 2D layer
            const LayerTree t = m_engine->structure();
            const auto holds3d = [&](int k) { return t[size_t(k)].role == TreeNode::Scene3d || t[size_t(k)].role == TreeNode::Merge3d; };
            int s = i;
            if (!holds3d(s)) s = t[size_t(s)].parent ? tree::indexOf(t, t[size_t(s)].parent) : -1;
            if (s < 0 || !holds3d(s)) {
                statusBar()->showMessage(QStringLiteral("A Path, a Camera or an Empty goes into a 3D scene: drop it onto one, or use Load into New 3D Scene."), 6000);
                return false;
            }
        }
        selectLayer(i);
        if (isPath3dPath(path)) addPathToScene();
        else if (isCamera3dPath(path)) addCameraToScene();
        else createMerge3d(QStringLiteral("Empty"));
        return true;
    }
    if (isTimecodeGeneratorPath(path)) { // the built-in Timecode generator, dragged from the Media Bin
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && (l->isGroup || l->isViewport)) {
                lk.unlock();
                statusBar()->showMessage(QStringLiteral("A group or a viewport has no source: drop the timecode onto a layer."), 6000);
                return false;
            }
        }
        const QJsonObject before = m_engine->layerJson(i);
        const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(i));
        if (!m_engine->setLayerTimecode(i, TimecodeSettings{})) return false;
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && l->name.startsWith(QStringLiteral("Layer "))) l->name = QStringLiteral("Timecode");
        }
        m_undo->push(new cmd::ReplaceLayer(m_engine, i, before, QStringLiteral("Load Timecode Generator"), beforeAnimations));
        selectLayer(i);
        refreshAll();
        return true;
    }
    if (const std::optional<ClockKind> kind = clockGeneratorOfPath(path)) { // the built-in Countdown, Stopwatch, Clock
        const QString name = clockKindName(*kind);
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && (l->isGroup || l->isViewport)) {
                lk.unlock();
                statusBar()->showMessage(QStringLiteral("A group or a viewport has no source: drop the %1 onto a layer.")
                                             .arg(name.toLower()), 6000);
                return false;
            }
        }
        const QJsonObject before = m_engine->layerJson(i);
        const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(i));
        if (!m_engine->setLayerClock(i, *kind)) return false;
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && l->name.startsWith(QStringLiteral("Layer "))) l->name = name;
        }
        m_undo->push(new cmd::ReplaceLayer(m_engine, i, before, QStringLiteral("Load %1 Generator").arg(name), beforeAnimations));
        selectLayer(i);
        refreshAll();
        return true;
    }
    if (isCursiveGeneratorPath(path)) { // the built-in Cursive generator, dragged from the Media Bin
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && (l->isGroup || l->isViewport)) {
                lk.unlock();
                statusBar()->showMessage(QStringLiteral("A group or a viewport has no source: drop the cursive text onto a layer."), 6000);
                return false;
            }
        }
        const QJsonObject before = m_engine->layerJson(i);
        const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(i));
        if (!m_engine->setLayerCursive(i)) return false;
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && l->name.startsWith(QStringLiteral("Layer "))) l->name = QStringLiteral("Cursive");
        }
        m_undo->push(new cmd::ReplaceLayer(m_engine, i, before, QStringLiteral("Load Cursive Generator"), beforeAnimations));
        selectLayer(i);
        refreshAll();
        return true;
    }
    if (isTextGeneratorPath(path)) { // the built-in Text generator, dragged from the Media Bin
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && (l->isGroup || l->isViewport)) {
                lk.unlock();
                statusBar()->showMessage(QStringLiteral("A group or a viewport has no source: drop the text onto a layer."), 6000);
                return false;
            }
        }
        const QJsonObject before = m_engine->layerJson(i);
        const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(i));
        if (!m_engine->setLayerText(i)) return false;
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && l->name.startsWith(QStringLiteral("Layer "))) l->name = QStringLiteral("Text");
        }
        m_undo->push(new cmd::ReplaceLayer(m_engine, i, before, QStringLiteral("Load Text Generator"), beforeAnimations));
        selectLayer(i);
        refreshAll();
        return true;
    }
    if (isLineGeneratorPath(path)) { // the built-in Line generator, dragged from the Media Bin: a shader of the application
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && (l->isGroup || l->isViewport)) {
                lk.unlock();
                statusBar()->showMessage(QStringLiteral("A group or a viewport has no source: drop the lines onto a layer."), 6000);
                return false;
            }
        }
        const QJsonObject before = m_engine->layerJson(i);
        const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(i));
        QString err;
        if (!m_engine->setLayerIsf(i, kLineGeneratorPath, &err)) {
            QMessageBox::warning(this, QStringLiteral("Line"), err);
            return false;
        }
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && l->name.startsWith(QStringLiteral("Layer "))) l->name = QStringLiteral("Line");
        }
        m_undo->push(new cmd::ReplaceLayer(m_engine, i, before, QStringLiteral("Load Line Generator"), beforeAnimations));
        selectLayer(i);
        refreshAll();
        if (!m_quiet && m_engine->layerLines(m_engine->layerId(i)).empty()) { // as in MadMapper: its first line drawn now
            m_view->startLineDrawing();
            statusBar()->showMessage(QStringLiteral("Draw the line in the preview: click its points; a double-click, Enter or "
                                                    "its first point again ends it; Esc cancels"),
                                     10000);
        }
        return true;
    }
    if (isWebGeneratorPath(path)) { // the built-in Web Page generator, dragged from the Media Bin
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && (l->isGroup || l->isViewport)) {
                lk.unlock();
                statusBar()->showMessage(QStringLiteral("A group or a viewport has no source: drop the web page onto a layer."), 6000);
                return false;
            }
        }
        bool ok = m_quiet;
        const QString url = m_quiet ? QString()
                                    : QInputDialog::getText(this, QStringLiteral("Web Page"),
                                                            QStringLiteral("Address of the page (https://…, or a local .html file):"),
                                                            QLineEdit::Normal, QStringLiteral("https://"), &ok).trimmed();
        if (!ok) return false;
        WebSource web;
        web.url = url == QLatin1String("https://") ? QString() : url;
        const QSize comp = m_engine->compositionSize(); // the composition's size, as Millumin's browser media
        web.width = comp.width();
        web.height = comp.height();
        const QJsonObject before = m_engine->layerJson(i);
        const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(i));
        QString err;
        if (!m_engine->setLayerWeb(i, web, &err)) {
            QMessageBox::warning(this, QStringLiteral("Web Page"), err);
            return false;
        }
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && l->name.startsWith(QStringLiteral("Layer "))) l->name = QStringLiteral("Web Page");
        }
        m_undo->push(new cmd::ReplaceLayer(m_engine, i, before, QStringLiteral("Load Web Page"), beforeAnimations));
        selectLayer(i);
        refreshAll();
        return true;
    }
    if (const QString uri = liveInputUriOfPath(path); !uri.isEmpty()) { // a camera, NDI, OMT or Syphon source
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && (l->isGroup || l->isViewport)) {
                lk.unlock();
                statusBar()->showMessage(QStringLiteral("A group or a viewport has no source: drop the input onto a layer."), 6000);
                return false;
            }
        }
        const QJsonObject before = m_engine->layerJson(i);
        const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(i));
        QString err;
        // A sound card's input is a sound: the layer has no picture (its volume, its Audio FX, its levels)
        const bool sound = isAudioInputUri(uri);
        if (!(sound ? m_engine->setLayerAudio(i, uri, &err) : m_engine->setLayerInput(i, uri, &err))) {
            QMessageBox::warning(this, QStringLiteral("Input"), liveInputName(uri) + QStringLiteral(": ") + err);
            return false;
        }
        {
            Engine::Lock lk(&m_engine->mutex());
            Layer *l = m_engine->layer(i);
            if (l && l->name.startsWith(QStringLiteral("Layer "))) l->name = liveInputName(uri);
        }
        m_undo->push(new cmd::ReplaceLayer(m_engine, i, before, QStringLiteral("Load Input \"%1\"").arg(liveInputName(uri)), beforeAnimations));
        selectLayer(i);
        refreshAll();
        return true;
    }
    const QFileInfo fi(path);
    const QString ext = fi.suffix().toLower();
    auto fail = [&](const QString &err) {
        const QString msg = fi.fileName() + QStringLiteral(": ") + err.section('\n', 0, 0);
        if (m_quiet) statusBar()->showMessage(msg, 8000);
        else QMessageBox::warning(this, QStringLiteral("Load"), msg);
        return false;
    };
    if (kIsfExt.contains(ext)) {
        const IsfInstance::Header h = IsfInstance::readHeader(path);
        if (!h.ok) return fail(QStringLiteral("not a valid ISF shader."));
        if (h.isFilter) { // an ISF effect joins the layer's (or the group's) effect chain
            const QJsonArray before = m_engine->effectsJson(i);
            const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(i));
            QString err;
            if (m_engine->addEffect(i, path, &err) < 0) return fail(err); // refused: the chain is unchanged
            m_undo->push(new cmd::SetEffects(m_engine, i, before, QStringLiteral("Add FX %1").arg(fi.completeBaseName()), beforeAnimations));
            selectLayer(i);
            refreshAll();
            return true;
        }
    }
    {
        Engine::Lock lk(&m_engine->mutex());
        if (m_engine->layer(i)->isGroup && (m_engine->layer(i)->scene3d || m_engine->layer(i)->merge3d) && Model3D::isModelFile(path)) {
            lk.unlock(); // a model dropped onto a 3D scene: a new object of it
            const quint64 sid = m_engine->layerId(i);
            m_undo->beginMacro(QStringLiteral("Add \"%1\" to 3D Scene").arg(fi.fileName()));
            const int li = m_engine->addLayer(fi.completeBaseName(), i + 1);
            m_undo->push(new cmd::AddLayer(m_engine, li, QStringLiteral("Add Model")));
            const quint64 id = m_engine->layerId(li);
            const QJsonObject before = m_engine->layerJson(li);
            QString err;
            const bool ok = m_engine->setLayerModel(li, path, &err);
            if (ok) {
                m_undo->push(new cmd::ReplaceLayer(m_engine, li, before, QStringLiteral("Load \"%1\"").arg(fi.fileName())));
                const LayerTree t = m_engine->structure();
                const LayerTree after = tree::intoGroup(t, {id}, sid);
                if (after != t) m_undo->push(new cmd::SetStructure(m_engine, t, after, QStringLiteral("Into 3D Scene")));
            }
            m_undo->endMacro();
            if (!ok) {
                m_undo->undo();
                return fail(err);
            }
            selectLayer(m_engine->indexOfId(id));
            refreshAll();
            return true;
        }
        if (m_engine->layer(i)->isGroup) {
            lk.unlock();
            statusBar()->showMessage(QStringLiteral("A group has no source: drop the media onto one of its layers."), 6000);
            return false;
        }
        if (m_engine->layer(i)->isViewport) {
            lk.unlock();
            statusBar()->showMessage(QStringLiteral("A viewport has no source: it shows the composition. "
                                                    "Drop the media onto a layer."), 6000);
            return false;
        }
    }
    // 3D: a model goes into a 3D scene (one is made around it); a scene's objects take models only
    const bool modelFile = Model3D::isModelFile(path);
    bool inScene = false;
    {
        const LayerTree t = m_engine->structure();
        const int g = t[size_t(i)].parent ? tree::indexOf(t, t[size_t(i)].parent) : -1;
        inScene = g >= 0 && (t[size_t(g)].role == TreeNode::Scene3d || t[size_t(g)].role == TreeNode::Merge3d);
    }
    if (inScene && !modelFile) {
        statusBar()->showMessage(QStringLiteral("A 3D scene holds models (FBX, glTF, OBJ) and lights: drop this onto a layer "
                                                "outside it."), 6000);
        return false;
    }
    const QJsonObject before = m_engine->layerJson(i);
    const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(i));
    QString err;
    // A shader that does not compile is refused: the source shown stays, the error is said
    if (kIsfExt.contains(ext)) {
        if (!m_engine->setLayerIsf(i, path, &err)) return fail(err);
    } else if (!m_engine->setLayerFile(i, path, &err)) return fail(err);
    // Its name: a stream's host and path, a sequence's folder, a file's name
    const QString streamUrl = Engine::streamUrlOfPath(path);
    const QString shown = !streamUrl.isEmpty() ? Engine::streamName(streamUrl) : fi.isDir() ? fi.fileName() : fi.completeBaseName();
    {
        Engine::Lock lk(&m_engine->mutex());
        Layer *l = m_engine->layer(i);
        if (l && l->name.startsWith(QStringLiteral("Layer "))) l->name = shown;
    }
    const bool wrap = modelFile && !inScene;
    if (wrap) m_undo->beginMacro(QStringLiteral("Load \"%1\" into a 3D Scene").arg(fi.fileName()));
    m_undo->push(new cmd::ReplaceLayer(m_engine, i, before, QStringLiteral("Load \"%1\"").arg(streamUrl.isEmpty() ? fi.fileName() : shown),
                                       beforeAnimations));
    if (wrap) {
        const quint64 id = m_engine->layerId(i);
        wrapInScene(i);
        m_undo->endMacro();
        i = m_engine->indexOfId(id);
    }
    selectLayer(i);
    refreshAll();
    if (!err.isEmpty()) statusBar()->showMessage(fi.fileName() + QStringLiteral(": ") + err.section('\n', 0, 0), 8000);
    return true;
}

void MainWindow::dropOnLayerTable(int row, const QStringList &paths)
{
    if (row >= 0) { // onto a layer: that layer takes the media (a model makes a 3D scene around it)
        loadDropped(row, paths);
        return;
    }
    // Onto the list itself, below or between the layers: a 3D model goes into the first 3D scene, one is made
    // when there is none; any other media is a new layer
    QStringList models, rest;
    for (const QString &p : paths) (Model3D::isModelFile(p) ? models : rest) << p;
    if (!models.isEmpty()) {
        int scene = -1;
        const LayerTree t = m_engine->structure();
        for (int k = 0; k < int(t.size()) && scene < 0; ++k)
            if (t[size_t(k)].role == TreeNode::Scene3d) scene = k;
        if (scene < 0) {
            createScene();
            scene = currentLayer();
        }
        for (const QString &p : models) loadIntoLayer(scene, p);
    }
    for (const QString &p : rest) loadIntoNewLayer(p);
}

void MainWindow::loadDropped(int layer, const QStringList &paths)
{
    // The first source file is loaded into the layer, ISF effects join its chain,
    // the other media go to the Media Bin (only "+" creates layers).
    bool sourceLoaded = false;
    QStringList toBin;
    for (const QString &p : paths) {
        const QString ext = QFileInfo(p).suffix().toLower();
        const bool effect = kIsfExt.contains(ext) && IsfInstance::readHeader(p).isFilter;
        if (isTextGeneratorPath(p) || isCursiveGeneratorPath(p) || isTimecodeGeneratorPath(p) || clockGeneratorOfPath(p) || isWebGeneratorPath(p) || isLineGeneratorPath(p) ||
            Model3D::isPrimitivePath(p) || isPath3dPath(p) || isEmpty3dPath(p) || isCamera3dPath(p) ||
            !liveInputUriOfPath(p).isEmpty() ||
            !Engine::streamUrlOfPath(p).isEmpty()) { // built in, or live (a stream comes from the Media Bin): never imported again
            if (!sourceLoaded) sourceLoaded = loadIntoLayer(layer, p);
        } else if (effect) {
            loadIntoLayer(layer, p);
        } else if (!sourceLoaded) {
            sourceLoaded = loadIntoLayer(layer, p);
            if (!kIsfExt.contains(ext)) toBin << p;
        } else if (!kIsfExt.contains(ext)) {
            toBin << p;
        }
    }
    if (toBin.size() > 1 || (!sourceLoaded && !toBin.isEmpty())) {
        m_bin->importFiles(toBin);
        if (toBin.size() > 1) statusBar()->showMessage(QStringLiteral("%1 file(s) added to the Media Bin").arg(toBin.size()), 5000);
    }
}

void MainWindow::relinkMedia(const QString &from, const QString &to)
{
    const QList<int> layers = m_engine->layersUsingMedia(from);
    QStringList errors;
    // A single undo step: the layers that show the file, and the Media Bin's item (what the snapshots and the
    // presets name: they have the new file without being touched)
    m_undo->beginMacro(QStringLiteral("Replace \"%1\"").arg(QFileInfo(from).fileName()));
    for (int i : layers) {
        const QJsonObject before = m_engine->layerJson(i);
        const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(i));
        QString err;
        if (m_engine->relinkLayerMedia(i, from, to, &err))
            m_undo->push(new cmd::ReplaceLayer(m_engine, i, before, QStringLiteral("Replace"), beforeAnimations));
        else if (!err.isEmpty()) errors << err;
    }
    const auto itemsBefore = m_engine->mediaItems();
    m_engine->relinkBinItem(from, to);
    m_undo->push(new cmd::SetMediaItems(m_engine, itemsBefore, m_engine->mediaItems(), QStringLiteral("Replace")));
    m_undo->endMacro();
    markDirty();
    refreshAll();
    if (!errors.isEmpty()) QMessageBox::warning(this, QStringLiteral("Relink"), errors.join('\n'));
    else statusBar()->showMessage(QStringLiteral("\"%1\" replaced in %2 layer(s)").arg(QFileInfo(from).fileName()).arg(layers.size()), 5000);
}

bool MainWindow::refuseLocked(int layer)
{
    if (!m_engine->isLocked(layer)) return false;
    statusBar()->showMessage(QStringLiteral("This layer is locked: unlock it (padlock) to edit it."), 4000);
    return true;
}

// A new layer (above the selected one) with that media: one undo step
void MainWindow::loadIntoNewLayer(const QString &path)
{
    // A Path, a Camera or an Empty goes into a 3D scene: a new one (with its light) is made for it, not a 2D layer
    const bool object3d = isPath3dPath(path) || isEmpty3dPath(path) || isCamera3dPath(path);
    m_undo->beginMacro(object3d ? QStringLiteral("Load into New 3D Scene") : QStringLiteral("Load into New Layer"));
    if (object3d) createScene();
    else addEmptyLayer();
    const bool ok = loadIntoLayer(currentLayer(), path);
    m_undo->endMacro();
    if (!ok) m_undo->undo(); // nothing loaded: no empty layer left behind
}

void MainWindow::addEmptyLayer()
{
    // Above the selected layer; inside its group if it is a member (or an open group's first layer)
    int at = 0;
    const int cur = currentLayer();
    if (cur >= 0 && m_engine->groupIndexOf(cur) >= 0) at = cur;
    if (cur >= 0 && m_engine->groupIndexOf(cur) >= 0 && m_engine->isLocked(m_engine->groupIndexOf(cur))) at = 0;
    { // a 3D scene holds no 2D layer: above the scene instead
        const LayerTree t = m_engine->structure();
        for (int g = at < int(t.size()) && t[size_t(at)].parent ? tree::indexOf(t, t[size_t(at)].parent) : -1; g >= 0;
             g = t[size_t(g)].parent ? tree::indexOf(t, t[size_t(g)].parent) : -1)
            if (t[size_t(g)].role == TreeNode::Scene3d) at = g;
    }
    int i = m_engine->addLayer(QString(), at);
    m_undo->push(new cmd::AddLayer(m_engine, i, QStringLiteral("Add Layer")));
    selectLayer(i);
}

QString MainWindow::layersInUse(const QSet<int> &rows) const
{
    QSet<quint64> going;
    for (int r : rows) going.insert(m_engine->layerId(r));
    QStringList lines;
    for (int r : rows) {
        const quint64 id = m_engine->layerId(r);
        QString name;
        {
            Engine::Lock lk(&m_engine->mutex());
            if (const Layer *l = m_engine->layer(r)) name = l->name;
        }
        for (const Engine::LayerUse &use : m_engine->layerUses(id))
            if (!going.contains(use.layer)) lines << QStringLiteral("“%1”: %2").arg(name, use.what); // what goes with it does not count
    }
    if (lines.size() > 12) {
        const int more = int(lines.size()) - 12;
        lines = lines.mid(0, 12);
        lines << QStringLiteral("and %1 more").arg(more);
    }
    return lines.join('\n');
}

QSet<int> MainWindow::sourceUsers(const QSet<int> &rows) const
{
    QSet<int> found;
    QList<int> todo = rows.values();
    while (!todo.isEmpty()) {
        const quint64 id = m_engine->layerId(todo.takeLast());
        for (const Engine::LayerUse &use : m_engine->layerUses(id)) {
            const int user = m_engine->indexOfId(use.layer);
            if (!use.asSource || user < 0 || rows.contains(user) || found.contains(user) || m_engine->isLocked(user)) continue;
            found.insert(user);
            todo << user;
        }
    }
    return found;
}

void MainWindow::removeCurrentLayer()
{
    const bool viewportSelection = viewportMode();
    const QList<int> rows = selectedRows();
    if (rows.isEmpty()) return;
    // A group goes with its layers; locked layers stay
    QSet<int> victims;
    const LayerTree structure = m_engine->structure();
    int skipped = 0;
    for (int r : rows) {
        if (m_engine->isLocked(r)) {
            ++skipped;
            continue;
        }
        QList<int> members;
        for (quint64 id : tree::descendants(structure, m_engine->layerId(r)))
            members << m_engine->indexOfId(id);
        bool lockedMember = false;
        for (int m : members) lockedMember |= m_engine->isLocked(m);
        if (lockedMember) {
            ++skipped;
            continue;
        }
        victims.insert(r);
        for (int m : members) victims.insert(m);
    }
    if (skipped) statusBar()->showMessage(QStringLiteral("%1 locked layer(s) not deleted.").arg(skipped), 4000);
    if (victims.isEmpty()) return;
    if (const QString used = m_quiet ? QString() : layersInUse(victims); !used.isEmpty()) {
        QMessageBox box(QMessageBox::Warning, QStringLiteral("Delete"), QStringLiteral("What you are deleting is used elsewhere."), QMessageBox::NoButton, this);
        box.setInformativeText(used);
        QPushButton *remove = box.addButton(QStringLiteral("Delete"), QMessageBox::DestructiveRole);
        const QSet<int> users = sourceUsers(victims);
        QPushButton *withUsers = users.isEmpty() ? nullptr
                                                 : box.addButton(QStringLiteral("Delete with the %1 Layer(s) Using It as a Source").arg(users.size()), QMessageBox::DestructiveRole);
        box.setDefaultButton(box.addButton(QMessageBox::Cancel));
        box.exec();
        if (box.clickedButton() == withUsers && withUsers) victims.unite(users);
        else if (box.clickedButton() != remove) return;
    }
    const auto order = victims.values();
    const int first = *std::min_element(order.begin(), order.end());
    m_undo->push(new cmd::RemoveLayers(m_engine, order));
    if (viewportSelection) { refreshViewports(); showInspectorPage(1); }
    else selectLayer(qMin(first, m_engine->layerCount() - 1));
}

void MainWindow::duplicateCurrentLayer()
{
    // The Fixtures list has the keyboard: its selected fixtures are duplicated, not the layer under them
    if (m_fixtures && m_fixtures->hasFocusInside()) return m_fixtures->duplicateFixtures();
    const int i = currentLayer();
    if (i < 0) return;
    const int members = int(tree::descendants(m_engine->structure(), m_engine->layerId(i)).size());
    const int ni = m_engine->duplicateLayer(i);
    if (ni < 0) return;
    m_undo->beginMacro(members ? QStringLiteral("Duplicate Group") : QStringLiteral("Duplicate Layer"));
    for (int k = 0; k <= members; ++k) m_undo->push(new cmd::AddLayer(m_engine, ni + k, QStringLiteral("Duplicate Layer")));
    m_undo->endMacro();
    selectLayer(ni);
}

// ---------------------------------------------------------------------------
// Copy / paste of layer parameters (right-click on a layer)
// ---------------------------------------------------------------------------

// The parts of a layer a paste can carry, as the menus and the dialog name them
static std::vector<std::pair<int, QString>> attributeParts()
{
    return {{Engine::PartSource, QStringLiteral("Source (media, generator, text)")},
            {Engine::PartTransport, QStringLiteral("Transport and Sound (speed, mode, in / out, play, volume)")},
            {Engine::PartRoi, QStringLiteral("ROI")},
            {Engine::PartColor, QStringLiteral("Color")},
            {Engine::PartSpatial, QStringLiteral("Spatial (mapping, corners, mesh)")},
            {Engine::PartMasks, QStringLiteral("Masks")},
            {Engine::PartEffects, QStringLiteral("FX")},
            {Engine::PartCompositing, QStringLiteral("Compositing (opacity, blend)")},
            {Engine::PartViewports, QStringLiteral("Viewports (routing)")},
            {Engine::PartAnimations, QStringLiteral("Animations")}};
}

// Paste Attributes ›: everything, the choice, or one part, onto the selection of the list shown (layers or viewports)
void MainWindow::addPasteMenu(QMenu *menu, bool enabled, bool noSource)
{
    QMenu *paste = menu->addMenu(m_paramClipboardName.isEmpty()
                                     ? QStringLiteral("Paste Attributes")
                                     : QStringLiteral("Paste Attributes from \"%1\"").arg(m_paramClipboardName));
    paste->setEnabled(enabled && !m_paramClipboard.isEmpty());
    if (!paste->isEnabled()) return;
    auto add = [&](const QString &label, int parts, const QString &what) {
        paste->addAction(label, this, [this, parts, what] { pasteLayerParams(parts, what); });
    };
    add(QStringLiteral("Everything"), Engine::PartAll, QStringLiteral("Attributes"));
    paste->addAction(QStringLiteral("Choose…"), this, &MainWindow::pasteAttributesDialog);
    paste->addSeparator();
    for (const auto &[part, label] : attributeParts()) {
        if (noSource && part == Engine::PartSource) continue;
        add(label, part, label);
    }
}

void MainWindow::pasteAttributesDialog()
{
    if (m_paramClipboard.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("Copy a layer's attributes first (right-click › Copy Attributes, Ctrl+Alt+C)."), 5000);
        return;
    }
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Paste Attributes from \"%1\"").arg(m_paramClipboardName));
    auto *v = new QVBoxLayout(&dlg);
    QSettings s;
    const int last = s.value("ui/pasteParts", int(Engine::PartAll & ~Engine::PartSource)).toInt();
    std::vector<std::pair<int, QCheckBox *>> boxes;
    const bool viewports = viewportMode(); // no source of their own
    for (const auto &[part, label] : attributeParts()) {
        if (viewports && part == Engine::PartSource) continue;
        auto *b = new QCheckBox(label);
        b->setChecked(last & part);
        if (part == Engine::PartSource)
            b->setToolTip(QStringLiteral("The media is opened again in the layers pasted onto (their media changes)"));
        v->addWidget(b);
        boxes.push_back({part, b});
    }
    auto *row = new QHBoxLayout;
    auto *all = new QPushButton(QStringLiteral("All"));
    auto *none = new QPushButton(QStringLiteral("None"));
    row->addWidget(all);
    row->addWidget(none);
    row->addStretch();
    v->addLayout(row);
    connect(all, &QPushButton::clicked, &dlg, [&] { for (auto &[p, b] : boxes) b->setChecked(true); });
    connect(none, &QPushButton::clicked, &dlg, [&] { for (auto &[p, b] : boxes) b->setChecked(false); });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Paste"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) return;
    int parts = 0;
    QStringList names;
    for (const auto &[p, b] : boxes)
        if (b->isChecked()) {
            parts |= p;
            names << b->text().section(' ', 0, 0);
        }
    s.setValue("ui/pasteParts", parts);
    if (parts) pasteLayerParams(parts, parts == Engine::PartAll ? QStringLiteral("Attributes") : names.join(QStringLiteral(", ")));
}

void MainWindow::copyLayers(bool cut)
{
    const auto selected = m_layerTable->selectedRows();
    if (selected.isEmpty()) return;
    QSet<int> rows;
    for (int row : selected) {
        if (cut && m_engine->isLocked(row)) return;
        rows.insert(row);
        for (auto id : tree::descendants(m_engine->structure(), m_engine->layerId(row)))
            rows.insert(m_engine->indexOfId(id));
    }
    QList<int> ordered = rows.values(); std::sort(ordered.begin(), ordered.end());
    QJsonArray states;
    for (int row : ordered) if (row >= 0) states.append(m_engine->layerJson(row));
    auto *mime = new QMimeData;
    mime->setData("application/x-nyxmap-layers", QJsonDocument(states).toJson(QJsonDocument::Compact));
    QApplication::clipboard()->setMimeData(mime);
    if (cut) removeCurrentLayer();
}

void MainWindow::pasteLayers()
{
    const auto *mime = QApplication::clipboard()->mimeData();
    if (!mime || !mime->hasFormat("application/x-nyxmap-layers")) return;
    const auto document = QJsonDocument::fromJson(mime->data("application/x-nyxmap-layers"));
    if (!document.isArray()) return;
    std::vector<QJsonObject> states;
    for (const auto &value : document.array()) {
        if (!value.isObject()) return;
        states.push_back(value.toObject());
    }
    const int at = m_engine->insertLayerCopies(std::max(0, currentLayer()), states);
    if (at < 0) return;
    m_undo->beginMacro(QStringLiteral("Paste Layers"));
    for (int k = 0; k < int(states.size()); ++k) m_undo->push(new cmd::AddLayer(m_engine, at + k, QStringLiteral("Paste Layer")));
    m_undo->endMacro();
    selectLayer(at);
}

void MainWindow::copyLayerParams(int row)
{
    const QJsonObject o = m_engine->layerJson(row);
    if (o.isEmpty()) return;
    m_paramClipboard = o;
    m_paramClipboardName = o.value("name").toString();
    statusBar()->showMessage(QStringLiteral("Attributes of \"%1\" copied: Paste Attributes… (Ctrl+Alt+V) onto other layers.").arg(m_paramClipboardName), 5000);
}

// Pastes the chosen parts onto every selected layer (the one under the cursor if nothing is selected)
void MainWindow::pasteLayerParams(int parts, const QString &what)
{
    if (m_paramClipboard.isEmpty()) return;
    const QList<int> rows = selectedRows();
    QList<int> targets;
    for (int i : rows)
        if (i >= 0 && i < m_engine->layerCount() && !m_engine->isLocked(i)) targets << i;
    if (targets.isEmpty()) {
        statusBar()->showMessage(QStringLiteral("Nothing to paste onto (locked layer?)."), 4000);
        return;
    }
    const QString text = QStringLiteral("Paste %1").arg(what);
    if (targets.size() > 1) m_undo->beginMacro(text);
    for (int i : targets) {
        const QJsonObject before = m_engine->layerJson(i);
        const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(i));
        if (m_engine->applyLayerParts(i, m_paramClipboard, parts))
            m_undo->push(new cmd::ReplaceLayer(m_engine, i, before, text, beforeAnimations));
    }
    if (targets.size() > 1) m_undo->endMacro();
    refreshAll();
    statusBar()->showMessage(QStringLiteral("%1 from \"%2\" onto %3 layer(s).").arg(text, m_paramClipboardName).arg(targets.size()), 4000);
}

// The picture of the layer at `sourceRow` as the source of the layer at `target` (after its effects; the Source tab
// changes the tap): undoable
void MainWindow::useLayerAsSource(int target, int sourceRow)
{
    if (refuseLocked(target)) return;
    const quint64 id = m_engine->layerId(sourceRow);
    if (!id) return;
    const QJsonObject before = m_engine->layerJson(target);
    const auto beforeAnimations = m_engine->captureAnimationTargets(m_engine->layerId(target));
    QString err;
    if (!m_engine->setLayerSourceLayer(target, id, LayerTap::PostFx, &err)) {
        if (!err.isEmpty()) QMessageBox::warning(this, QStringLiteral("Source"), err);
        return;
    }
    m_undo->push(new cmd::ReplaceLayer(m_engine, target, before, QStringLiteral("Use Layer as Source"), beforeAnimations));
    selectLayer(target);
    refreshAll();
}

void MainWindow::layerContextMenu(int row, const QPoint &globalPos)
{
    QMenu menu(this);
    const bool onLayer = row >= 0 && row < m_engine->layerCount();
    bool group = false, locked = false;
    if (onLayer) {
        Engine::Lock lk(&m_engine->mutex());
        Layer *l = m_engine->layer(row);
        group = l && (l->isGroup || l->isViewport); // no source of their own
        locked = m_engine->isLocked(row);
    }
    if (onLayer) {
        menu.addAction(QStringLiteral("Rename"), this, [this, row] { m_layerTable->startRename(row); })->setEnabled(!locked);
        menu.addAction(QStringLiteral("Duplicate"), this, &MainWindow::duplicateCurrentLayer);
        menu.addAction(locked ? QStringLiteral("Unlock") : QStringLiteral("Lock"), this, &MainWindow::toggleLockCurrent);
        menu.addAction(QStringLiteral("Delete"), this, &MainWindow::removeCurrentLayer)->setEnabled(!locked);
        QString media;
        {
            Engine::Lock lk(&m_engine->mutex());
            if (const Layer *l = m_engine->layer(row); l && !l->isGroup && !l->isViewport) media = l->sourcePath;
        }
        QAction *inBin = menu.addAction(QStringLiteral("Show in Media Bin"), this, [this, media] {
            m_leftTabs->setCurrentWidget(m_bin);
            if (!m_bin->reveal(media)) statusBar()->showMessage(QStringLiteral("Not in the Media Bin: %1").arg(media), 4000);
        });
        inBin->setEnabled(!media.isEmpty());
        menu.addSeparator();
        // Its picture as the source of another layer: the layers that can take it (not one it already depends on)
        QMenu *into = menu.addMenu(QStringLiteral("Load into Layer"));
        {
            std::vector<std::pair<int, QString>> targets;
            {
                Engine::Lock lk(&m_engine->mutex());
                const Layer *src = m_engine->layer(row);
                for (int k = 0; src && !src->isViewport && k < m_engine->layerCount(); ++k) {
                    const Layer *t = m_engine->layer(k);
                    if (!t || k == row || t->isGroup || t->isViewport || m_engine->isLocked(k) ||
                        m_engine->layerDependsOn(src->id, t->id))
                        continue;
                    targets.push_back({k, t->name});
                }
            }
            for (const auto &[k, name] : targets)
                into->addAction(name, this, [this, row, k = k] { useLayerAsSource(k, row); });
            into->setEnabled(!targets.empty());
            into->setToolTip(QStringLiteral("This layer's picture becomes the source of the one chosen"));
        }
        fillZonesMenu(menu.addMenu(QStringLiteral("Zones")), row);
        menu.addAction(QStringLiteral("Copy Attributes"), this, [this, row] { copyLayerParams(row); });
        if (PresetEditor *pe = PresetEditor::instance()) { // any of its values into a preset
            menu.addSeparator();
            pe->fillLayerMenu(&menu, m_engine->layerId(row));
        }
    }
    menu.addAction(QStringLiteral("Copy Layers"), this, [this] { copyLayers(false); })->setEnabled(onLayer);
    menu.addAction(QStringLiteral("Cut Layers"), this, [this] { copyLayers(true); })->setEnabled(onLayer && !locked);
    const auto *layerMime = QApplication::clipboard()->mimeData();
    menu.addAction(QStringLiteral("Paste Layers"), this, &MainWindow::pasteLayers)->setEnabled(layerMime && layerMime->hasFormat("application/x-nyxmap-layers"));
    addPasteMenu(&menu, onLayer && !locked, group);
    menu.addSeparator();
    menu.addAction(QStringLiteral("New Layer"), this, &MainWindow::addEmptyLayer);
    menu.addSeparator();
    fill3dMenu(&menu);
    menu.exec(globalPos);
}

// Up / down among the layers of the same level (a group moves with its layers)
void MainWindow::moveCurrentLayer(int delta)
{
    const int i = currentLayer();
    if (i < 0 || refuseLocked(i)) return;
    const LayerTree t = m_engine->structure();
    const TreeNode cur = t[size_t(i)];
    std::vector<quint64> siblings;
    for (const TreeNode &n : t)
        if (n.parent == cur.parent) siblings.push_back(n.id);
    const int k = int(std::find(siblings.begin(), siblings.end(), cur.id) - siblings.begin());
    quint64 before = 0;
    if (delta < 0) {
        if (k == 0) return;
        before = siblings[size_t(k - 1)];
    } else {
        if (k + 1 >= int(siblings.size())) return;
        if (k + 2 < int(siblings.size())) {
            before = siblings[size_t(k + 2)];
        } else if (cur.parent) { // last layer of its group: before what follows the group
            const int g = tree::indexOf(t, cur.parent);
            for (size_t x = size_t(g) + 1; x < t.size(); ++x)
                if (t[x].parent != cur.parent) {
                    before = t[x].id;
                    break;
                }
        }
    }
    const LayerTree after = tree::moved(t, {cur.id}, before, cur.parent);
    if (after == t || refuse3d(after)) return;
    m_undo->push(new cmd::SetStructure(m_engine, t, after, QStringLiteral("Reorder Layers")));
}

void MainWindow::moveRows(const QList<int> &rows, int beforeRow, int parentRow)
{
    const LayerTree t = m_engine->structure();
    std::vector<quint64> ids;
    int skipped = 0;
    for (int r : rows) {
        if (r < 0 || r >= int(t.size())) continue;
        if (m_engine->isLocked(r)) {
            ++skipped;
            continue;
        }
        ids.push_back(t[size_t(r)].id);
    }
    if (skipped) statusBar()->showMessage(QStringLiteral("Locked layers stay where they are."), 4000);
    if (ids.empty()) return;
    if (parentRow >= 0 && m_engine->isLocked(parentRow)) {
        statusBar()->showMessage(QStringLiteral("This group is locked."), 4000);
        return;
    }
    const quint64 before = beforeRow >= 0 && beforeRow < int(t.size()) ? t[size_t(beforeRow)].id : 0;
    const quint64 parent = parentRow >= 0 && parentRow < int(t.size()) ? t[size_t(parentRow)].id : 0;
    const LayerTree after = tree::moved(t, ids, before, parent);
    if (after == t || refuse3d(after)) return;
    const bool into = parent && std::any_of(ids.begin(), ids.end(), [&](quint64 id) { return t[size_t(tree::indexOf(t, id))].parent != parent; });
    m_undo->push(new cmd::SetStructure(m_engine, t, after, into ? QStringLiteral("Move into Group") : QStringLiteral("Move Layers")));
    const int moved = m_engine->indexOfId(ids.front());
    if (!m_layerTable->selectedRows().contains(moved)) selectLayer(moved);
}

void MainWindow::createGroup()
{
    // The Interactions list has the keyboard: its selected interactions are grouped, not the layers
    if (m_interactions && m_interactions->hasFocusInside()) return m_interactions->groupSelected();
    if (m_fixtures && m_fixtures->hasFocusInside()) return m_fixtures->groupSelected();
    // Selected layers and groups (not locked) go into the new group, placed where the first of them was
    const LayerTree t = m_engine->structure();
    std::vector<quint64> ids;
    int at = -1;
    for (int r : m_layerTable->selectedRows()) {
        if (r < 0 || r >= int(t.size()) || t[size_t(r)].kind == TreeNode::Viewport || m_engine->isLocked(r)) continue;
        ids.push_back(t[size_t(r)].id);
        if (at < 0 || r < at) at = r; // the new group goes where the first of them is, in the same group
    }
    if (at < 0) at = 0;
    // A 3D object stays in its scene, and a scene holds no group
    const bool inScene = at < int(t.size()) && t[size_t(at)].parent && t[size_t(tree::indexOf(t, t[size_t(at)].parent))].role == TreeNode::Scene3d;
    if (inScene || std::any_of(ids.begin(), ids.end(), [&](quint64 id) { return t[size_t(tree::indexOf(t, id))].role == TreeNode::Object3d; })) {
        statusBar()->showMessage(QStringLiteral("A 3D scene holds models and lights only: its objects cannot be grouped."), 5000);
        return;
    }
    m_undo->beginMacro(QStringLiteral("New Group"));
    const int gi = m_engine->addGroup(QString(), at);
    m_undo->push(new cmd::AddLayer(m_engine, gi, QStringLiteral("New Group")));
    if (!ids.empty()) {
        const LayerTree before = m_engine->structure();
        const LayerTree after = tree::intoGroup(before, ids, m_engine->layerId(gi));
        m_undo->push(new cmd::SetStructure(m_engine, before, after, QStringLiteral("Move into Group")));
    }
    m_undo->endMacro();
    selectLayer(m_engine->indexOfId(m_engine->layerId(gi)));
    statusBar()->showMessage(ids.empty() ? QStringLiteral("Empty group created: drag layers onto it.")
                                         : QStringLiteral("Group created with %1 layer(s).").arg(ids.size()),
                             4000);
}

// New 3D Scene; Add Light (a scene or one of its objects selected); Import 3D Model… (into the selected scene, or a new
// one)
void MainWindow::fill3dMenu(QMenu *menu)
{
    menu->addAction(QStringLiteral("New 3D Scene"), this, &MainWindow::createScene);
    const int cur = currentLayer();
    bool inScene = false;
    if (cur >= 0) {
        const LayerTree t = m_engine->structure();
        const auto holds3d = [&](int k) { return t[size_t(k)].role == TreeNode::Scene3d || t[size_t(k)].role == TreeNode::Merge3d; };
        const int g = holds3d(cur) ? cur : t[size_t(cur)].parent ? tree::indexOf(t, t[size_t(cur)].parent) : -1;
        inScene = g >= 0 && holds3d(g);
    }
    QAction *light = menu->addAction(QStringLiteral("Add Light to 3D Scene"), this, &MainWindow::addLightToScene);
    light->setEnabled(inScene);
    menu->addAction(QStringLiteral("New Merge 3D (selected 3D objects go into it)"), this, [this] { createMerge3d(); })->setEnabled(inScene);
    menu->addAction(QStringLiteral("New Empty"), this, [this] { createMerge3d(QStringLiteral("Empty")); })->setEnabled(inScene);
    menu->addAction(QStringLiteral("New Path"), this, &MainWindow::addPathToScene)->setEnabled(inScene);
    menu->addAction(QStringLiteral("Add Camera to 3D Scene"), this, &MainWindow::addCameraToScene)->setEnabled(inScene);
    menu->addAction(QStringLiteral("New Instance of the Selected Model"), this, &MainWindow::createInstance)->setEnabled(inScene);
    menu->addAction(QStringLiteral("New Primitive 3D"), this, [this, inScene] {
        const QString path = Model3D::primitivePath(QStringLiteral("Cube"));
        int target = currentLayer();
        if (inScene) {
            const LayerTree t = m_engine->structure();
            if (t[size_t(target)].role != TreeNode::Scene3d && t[size_t(target)].role != TreeNode::Merge3d)
                target = tree::indexOf(t, t[size_t(target)].parent);
            loadIntoLayer(target, path);
        } else loadIntoNewLayer(path);
    });
    menu->addAction(QStringLiteral("Import 3D Model…"), this, [this, inScene] {
        QStringList ext;
        for (const QString &e : Model3D::extensions()) ext << QStringLiteral("*.") + e;
        QSettings s;
        const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Import 3D Model"), s.value("dirs/model").toString(),
                                                       QStringLiteral("3D Models (%1)").arg(ext.join(' ')));
        if (f.isEmpty()) return;
        s.setValue("dirs/model", QFileInfo(f).absolutePath());
        m_bin->importFiles({f});
        int target = currentLayer();
        if (inScene) {
            const LayerTree t = m_engine->structure();
            if (t[size_t(target)].role != TreeNode::Scene3d && t[size_t(target)].role != TreeNode::Merge3d) target = tree::indexOf(t, t[size_t(target)].parent);
            loadIntoLayer(target, f); // a new object of that scene
        } else {
            loadIntoNewLayer(f); // a new scene around it
        }
    });
}

bool MainWindow::refuse3d(const LayerTree &after)
{
    if (tree::valid3d(after)) return false;
    statusBar()->showMessage(QStringLiteral("A 3D scene holds models and lights only, and they stay in it."), 5000);
    return true;
}

int MainWindow::addLightLayer(int scene)
{
    const quint64 sid = m_engine->layerId(scene);
    int count = 0;
    for (int m : m_engine->groupMembers(scene)) {
        Engine::Lock lk(&m_engine->mutex());
        if (const Layer *l = m_engine->layer(m); l && l->type == SourceType::Light) ++count;
    }
    const int li = m_engine->addLayer(QStringLiteral("Light %1").arg(count + 1), scene + 1);
    m_undo->push(new cmd::AddLayer(m_engine, li, QStringLiteral("Add Light")));
    const QJsonObject before = m_engine->layerJson(li);
    m_engine->setLayerLight(li);
    m_undo->push(new cmd::ReplaceLayer(m_engine, li, before, QStringLiteral("Add Light"), {}));
    const quint64 lid = m_engine->layerId(li);
    const LayerTree t = m_engine->structure();
    const LayerTree after = tree::intoGroup(t, {lid}, sid);
    if (after != t) m_undo->push(new cmd::SetStructure(m_engine, t, after, QStringLiteral("Add Light")));
    return m_engine->indexOfId(lid);
}

void MainWindow::createScene()
{
    int at = currentLayer();
    if (at < 0) at = 0;
    m_undo->beginMacro(QStringLiteral("New 3D Scene"));
    const int si = m_engine->addScene(QString(), at);
    m_undo->push(new cmd::AddLayer(m_engine, si, QStringLiteral("New 3D Scene")));
    const quint64 sid = m_engine->layerId(si);
    addLightLayer(si);
    m_undo->endMacro();
    selectLayer(m_engine->indexOfId(sid));
    statusBar()->showMessage(QStringLiteral("3D scene created: drop an FBX, glTF or OBJ onto it to add a model."), 5000);
}

// A new Merge 3D: in the 3D scene or the Merge 3D selected, or beside the 3D objects selected, which go into it.
// An Empty is a Merge 3D named so: a point of the scene to place things under, to aim a light or the camera at
void MainWindow::createMerge3d(const QString &kind)
{
    const bool empty = kind == QLatin1String("Empty");
    const LayerTree t = m_engine->structure();
    const auto holds3d = [&](int k) { return t[size_t(k)].role == TreeNode::Scene3d || t[size_t(k)].role == TreeNode::Merge3d; };
    std::vector<quint64> ids;
    quint64 holder = 0;
    int at = -1;
    for (int r : m_layerTable->selectedRows()) {
        if (r < 0 || r >= int(t.size())) continue;
        if (t[size_t(r)].role == TreeNode::Scene3d) {
            holder = t[size_t(r)].id;
            continue;
        }
        if (t[size_t(r)].role != TreeNode::Object3d && t[size_t(r)].role != TreeNode::Merge3d) continue;
        if (m_engine->isLocked(r)) continue;
        if (!holder) holder = t[size_t(r)].parent;
        if (t[size_t(r)].parent == holder) ids.push_back(t[size_t(r)].id); // those of one place
        if (at < 0 || r < at) at = r;
    }
    if (!holder) {
        const int cur = currentLayer();
        if (cur >= 0 && holds3d(cur)) holder = t[size_t(cur)].id;
        else if (cur >= 0 && t[size_t(cur)].parent) holder = t[size_t(cur)].parent;
    }
    if (!holder) {
        statusBar()->showMessage(QStringLiteral("Select a 3D scene or some of its objects to make a Merge 3D."), 4000);
        return;
    }
    const int holderRow = tree::indexOf(t, holder);
    if (holderRow < 0 || !holds3d(holderRow)) {
        statusBar()->showMessage(QStringLiteral("A Merge 3D is made in a 3D scene or in another Merge 3D."), 4000);
        return;
    }
    if (at < 0) at = holderRow + 1;
    m_undo->beginMacro(empty ? QStringLiteral("New Empty") : QStringLiteral("New Merge 3D"));
    QString name;
    if (empty) {
        int count = 0;
        for (int k = 0; k < m_engine->layerCount(); ++k) {
            Engine::Lock lk(&m_engine->mutex());
            if (const Layer *l = m_engine->layer(k); l && l->merge3d && l->name.startsWith(QLatin1String("Empty"))) ++count;
        }
        name = QStringLiteral("Empty %1").arg(count + 1);
    }
    const int mi = m_engine->addMerge3d(name, at);
    const quint64 mid = m_engine->layerId(mi);
    m_undo->push(new cmd::AddLayer(m_engine, mi, QStringLiteral("New Merge 3D")));
    const LayerTree before = m_engine->structure();
    LayerTree after = tree::intoGroup(before, {mid}, holder);
    if (!ids.empty()) after = tree::intoGroup(after, ids, mid);
    if (after != before) m_undo->push(new cmd::SetStructure(m_engine, before, after, QStringLiteral("Into Merge 3D")));
    m_undo->endMacro();
    selectLayer(m_engine->indexOfId(mid));
    statusBar()->showMessage(ids.empty() ? QStringLiteral("Empty Merge 3D: drag 3D objects onto it, or other Merge 3Ds.")
                                         : QStringLiteral("Merge 3D of %1 object(s): move it, and they follow.").arg(ids.size()), 4000);
}

// A Path in the 3D scene (or Merge 3D) selected, or in the scene of the 3D object selected
void MainWindow::addPathToScene()
{
    int s = currentLayer();
    if (s < 0) return;
    const LayerTree t = m_engine->structure();
    const auto holds3d = [&](int k) { return t[size_t(k)].role == TreeNode::Scene3d || t[size_t(k)].role == TreeNode::Merge3d; };
    if (!holds3d(s)) s = t[size_t(s)].parent ? tree::indexOf(t, t[size_t(s)].parent) : -1;
    if (s < 0 || !holds3d(s)) {
        statusBar()->showMessage(QStringLiteral("Select a 3D scene (or one of its objects) to add a Path to it."), 4000);
        return;
    }
    if (refuseLocked(s)) return;
    const quint64 sid = m_engine->layerId(s);
    int count = 0;
    for (int k = 0; k < m_engine->layerCount(); ++k) {
        Engine::Lock lk(&m_engine->mutex());
        if (const Layer *l = m_engine->layer(k); l && l->type == SourceType::Path) ++count;
    }
    m_undo->beginMacro(QStringLiteral("New Path"));
    const int li = m_engine->addLayer(QStringLiteral("Path %1").arg(count + 1), s + 1);
    m_undo->push(new cmd::AddLayer(m_engine, li, QStringLiteral("New Path")));
    const QJsonObject before = m_engine->layerJson(li);
    m_engine->setLayerPath(li);
    m_undo->push(new cmd::ReplaceLayer(m_engine, li, before, QStringLiteral("New Path"), {}));
    const quint64 id = m_engine->layerId(li);
    const LayerTree now = m_engine->structure();
    const LayerTree after = tree::intoGroup(now, {id}, sid);
    if (after != now) m_undo->push(new cmd::SetStructure(m_engine, now, after, QStringLiteral("Into 3D Scene")));
    m_undo->endMacro();
    selectLayer(m_engine->indexOfId(id));
    statusBar()->showMessage(QStringLiteral("Path: choose its kind and points in its 3D tab; lights and the camera can travel along it."), 5000);
}

// A camera in the 3D scene (or Merge 3D) selected, or in the scene of the 3D object selected. The scene's first camera
// becomes the one it is seen through
void MainWindow::addCameraToScene()
{
    int s = currentLayer();
    if (s < 0) return;
    const LayerTree t = m_engine->structure();
    const auto holds3d = [&](int k) { return t[size_t(k)].role == TreeNode::Scene3d || t[size_t(k)].role == TreeNode::Merge3d; };
    if (!holds3d(s)) s = t[size_t(s)].parent ? tree::indexOf(t, t[size_t(s)].parent) : -1;
    if (s < 0 || !holds3d(s)) {
        statusBar()->showMessage(QStringLiteral("Select a 3D scene (or one of its objects) to add a camera to it."), 4000);
        return;
    }
    if (refuseLocked(s)) return;
    const quint64 holder = m_engine->layerId(s);
    int count = 0;
    for (int k = 0; k < m_engine->layerCount(); ++k) {
        Engine::Lock lk(&m_engine->mutex());
        if (const Layer *l = m_engine->layer(k); l && l->type == SourceType::Camera) ++count;
    }
    m_undo->beginMacro(QStringLiteral("Add Camera"));
    const int li = m_engine->addLayer(QStringLiteral("Camera %1").arg(count + 1), s + 1);
    m_undo->push(new cmd::AddLayer(m_engine, li, QStringLiteral("Add Camera")));
    const QJsonObject before = m_engine->layerJson(li);
    m_engine->setLayerCamera(li);
    m_undo->push(new cmd::ReplaceLayer(m_engine, li, before, QStringLiteral("Add Camera"), {}));
    const quint64 id = m_engine->layerId(li);
    const LayerTree now = m_engine->structure();
    const LayerTree after = tree::intoGroup(now, {id}, holder);
    if (after != now) m_undo->push(new cmd::SetStructure(m_engine, now, after, QStringLiteral("Into 3D Scene")));
    const int scene = m_engine->sceneOfObject(m_engine->indexOfId(id));
    bool first = false;
    {
        Engine::Lock lk(&m_engine->mutex());
        const Layer *sl = m_engine->layer(scene);
        first = sl && !sl->activeCamera;
    }
    if (first) {
        const QJsonObject sceneBefore = m_engine->layerJson(scene);
        m_engine->setActiveCamera(scene, id);
        m_undo->push(new cmd::ReplaceLayer(m_engine, scene, sceneBefore, QStringLiteral("Active Camera"), {}));
    }
    m_undo->endMacro();
    selectLayer(m_engine->indexOfId(id));
    statusBar()->showMessage(first ? QStringLiteral("Camera added: its scene is now seen through it (Scene tab › Seen Through).")
                                   : QStringLiteral("Camera added: choose it in the scene's Scene tab › Seen Through."), 5000);
}

// An Instance of the model selected (of its original, for an instance), beside it: the same meshes and material, its own
// place and 3D FX. Edit the original, and every instance follows
void MainWindow::createInstance()
{
    const int cur = currentLayer();
    quint64 original = 0;
    QString name;
    {
        Engine::Lock lk(&m_engine->mutex());
        const Layer *l = m_engine->layer(cur);
        const Layer *o = l && l->type == SourceType::Model ? m_engine->originalOf(*l) : nullptr;
        if (o && o->model) original = o->id, name = o->name;
    }
    if (!original) {
        statusBar()->showMessage(QStringLiteral("Select a 3D model (a primitive, an FBX, an OBJ…) to make an instance of it."), 4000);
        return;
    }
    const LayerTree t = m_engine->structure();
    const quint64 holder = t[size_t(cur)].parent;
    if (!holder) return;
    if (refuseLocked(tree::indexOf(t, holder))) return;
    int count = 0;
    for (int k = 0; k < m_engine->layerCount(); ++k) {
        Engine::Lock lk(&m_engine->mutex());
        if (const Layer *l = m_engine->layer(k); l && l->instanceOf == original) ++count;
    }
    m_undo->beginMacro(QStringLiteral("New Instance"));
    const int li = m_engine->addLayer(QStringLiteral("%1 Instance %2").arg(name).arg(count + 1), cur);
    m_undo->push(new cmd::AddLayer(m_engine, li, QStringLiteral("New Instance")));
    const QJsonObject before = m_engine->layerJson(li);
    m_engine->setLayerInstance(li, original);
    m_undo->push(new cmd::ReplaceLayer(m_engine, li, before, QStringLiteral("New Instance"), {}));
    const quint64 id = m_engine->layerId(li);
    const LayerTree now = m_engine->structure();
    const LayerTree after = tree::intoGroup(now, {id}, holder);
    if (after != now) m_undo->push(new cmd::SetStructure(m_engine, now, after, QStringLiteral("Into 3D Scene")));
    m_undo->endMacro();
    selectLayer(m_engine->indexOfId(id));
    statusBar()->showMessage(QStringLiteral("Instance of \"%1\": move it, give it its own FX; edit the original and it follows.").arg(name), 5000);
}

void MainWindow::addLightToScene()
{
    int s = currentLayer();
    if (s < 0) return;
    const LayerTree t = m_engine->structure();
    const auto holds3d = [&](int k) { return t[size_t(k)].role == TreeNode::Scene3d || t[size_t(k)].role == TreeNode::Merge3d; };
    if (!holds3d(s)) s = t[size_t(s)].parent ? tree::indexOf(t, t[size_t(s)].parent) : -1;
    if (s < 0 || !holds3d(s)) {
        statusBar()->showMessage(QStringLiteral("Select a 3D scene (or one of its objects) to add a light to it."), 4000);
        return;
    }
    if (refuseLocked(s)) return;
    m_undo->beginMacro(QStringLiteral("Add Light"));
    const int li = addLightLayer(s);
    m_undo->endMacro();
    selectLayer(li);
}

void MainWindow::wrapInScene(int layer)
{
    const quint64 id = m_engine->layerId(layer);
    const int si = m_engine->addScene(QString(), layer);
    m_undo->push(new cmd::AddLayer(m_engine, si, QStringLiteral("New 3D Scene")));
    const quint64 sid = m_engine->layerId(si);
    const LayerTree t = m_engine->structure();
    const LayerTree after = tree::intoGroup(t, {id}, sid);
    if (after != t) m_undo->push(new cmd::SetStructure(m_engine, t, after, QStringLiteral("Into 3D Scene")));
    addLightLayer(m_engine->indexOfId(sid));
}

void MainWindow::ungroupCurrent()
{
    int g = currentLayer();
    if (g < 0) return;
    const LayerTree t = m_engine->structure();
    if (!t[size_t(g)].isGroup()) g = m_engine->groupIndexOf(g); // a layer: its group
    if (g < 0) return;
    if (!t[size_t(g)].isGroup() || refuseLocked(g)) return;
    const quint64 gid = t[size_t(g)].id;
    if (refuse3d(tree::ungrouped(t, gid))) return;
    m_undo->beginMacro(QStringLiteral("Ungroup"));
    m_undo->push(new cmd::SetStructure(m_engine, t, tree::ungrouped(t, gid), QStringLiteral("Ungroup")));
    m_undo->push(new cmd::RemoveLayer(m_engine, m_engine->indexOfId(gid)));
    m_undo->endMacro();
    selectLayer(qMin(g, m_engine->layerCount() - 1));
}

void MainWindow::toggleLockCurrent()
{
    const QList<int> rows = selectedRows();
    if (rows.isEmpty()) return;
    const bool lock = !cmd::SetLayerProp::read(m_engine, m_engine->layerId(rows.first()), cmd::SetLayerProp::Locked).toBool();
    m_undo->beginMacro(lock ? QStringLiteral("Lock") : QStringLiteral("Unlock"));
    for (int r : rows) {
        const quint64 id = m_engine->layerId(r);
        const QVariant before = cmd::SetLayerProp::read(m_engine, id, cmd::SetLayerProp::Locked);
        if (before.isValid() && before.toBool() != lock)
            m_undo->push(new cmd::SetLayerProp(m_engine, id, cmd::SetLayerProp::Locked, before, lock));
    }
    m_undo->endMacro();
    m_inspector->rebuild();
}

void MainWindow::startOsc()
{
    // Runs in its own thread: OSC keeps answering while the interface is busy
    if (!m_oscThread) {
        m_oscThread = new QThread(this);
        m_oscThread->setObjectName("OSC");
        m_osc = new OscServer(m_engine);
        m_osc->moveToThread(m_oscThread);
        connect(m_oscThread, &QThread::finished, m_osc, &QObject::deleteLater);
        connect(m_osc, &OscServer::edited, this, [this] {
            markDirty();
            refreshLayerList();
            m_composition->syncFromEngine();
            m_inspectorTimer.start(); // the inspector follows (not during a gesture: it is rebuilt a bit later)
        });
        m_oscThread->start();
    }
    const bool on = SettingsPanel::oscEnabled();
    const int udp = SettingsPanel::oscPort(), http = SettingsPanel::oscQueryPort();
    const QString listen = SettingsPanel::oscListen();
    if (on) m_engine->devices().setOwnOscPort(quint16(udp));
    QString status;
    quint16 activePort = 0;
    QMetaObject::invokeMethod(
        m_osc,
        [this, on, udp, http, listen, &status, &activePort] {
            if (on) m_osc->start(quint16(udp), quint16(http), QStringLiteral("NyxMap"), true, listen);
            else m_osc->stop();
            status = m_osc->status();
            activePort = m_osc->oscPort();
        },
        Qt::BlockingQueuedConnection);
    m_engine->devices().setOwnOscPort(activePort);
    m_settings->setOscStatus(on ? status : QStringLiteral("OSC off"));
    if (on) statusBar()->showMessage(status, 6000);
}

// The remote: its own thread, as OSC has, so that a phone is answered while the interface is busy
void MainWindow::startRemote()
{
    if (!m_remoteThread) {
        m_remoteThread = new QThread(this);
        m_remoteThread->setObjectName("Remote");
        m_remote = new RemoteServer(m_engine);
        m_remote->moveToThread(m_remoteThread);
        connect(m_remote, &RemoteServer::showDriven, this, [this] {
            markDirty();
            refreshLayerList();
            m_composition->syncFromEngine();
            m_inspectorTimer.start(); // as OSC: not during a gesture, a bit later
        });
        connect(m_remote, &RemoteServer::layoutEdited, this, [this] { markDirty(); }); // the page laid out from a device
        connect(m_remoteThread, &QThread::finished, m_remote, &QObject::deleteLater);
        // The Controls panel shows the remote's page in a web view (when there is a browser): from a small server of its own, on the
        // loopback only, with a code of its own
        if (controlsweb::available()) {
            m_panelRemote = new RemoteServer(m_engine);
            m_panelRemote->moveToThread(m_remoteThread);
            connect(m_panelRemote, &RemoteServer::layoutEdited, this, [this] { markDirty(); });
            connect(m_remoteThread, &QThread::finished, m_panelRemote, &QObject::deleteLater);
        }
        m_remoteThread->start();
        if (m_panelRemote) {
            m_panelPin = RemoteServer::makePin(10);
            QMetaObject::invokeMethod(
                m_panelRemote,
                [this] {
                    if (m_panelRemote->start(0, m_panelPin, QStringLiteral("127.0.0.1"))) m_panelPort = m_panelRemote->port();
                },
                Qt::BlockingQueuedConnection);
            controlsweb::setUrlProvider([this] {
                return m_panelPort ? QStringLiteral("http://127.0.0.1:%1/control?pin=%2").arg(m_panelPort).arg(m_panelPin) : QString();
            });
        }
    }
    const bool on = SettingsPanel::remoteEnabled();
    const int port = SettingsPanel::remotePort();
    const QString pin = SettingsPanel::remotePin(), listen = SettingsPanel::oscListen();
    QString status;
    QMetaObject::invokeMethod(
        m_remote,
        [this, on, port, pin, listen, &status] {
            if (on) m_remote->start(quint16(port), pin, listen);
            else m_remote->stop();
            status = on ? m_remote->status() : QString();
        },
        Qt::BlockingQueuedConnection);
    m_settings->setRemoteStatus(on ? status : QStringLiteral("Remote off"));
    if (on) statusBar()->showMessage(status, 8000);
}

void MainWindow::setInOutAtPosition(bool in)
{
    const int i = currentLayer();
    if (i >= 0 && refuseLocked(i)) return;
    double pos;
    quint64 id;
    {
        Engine::Lock lk(&m_engine->mutex());
        Layer *l = m_engine->layer(i);
        if (!l || !l->hasTransport()) return;
        pos = l->position();
        id = l->id;
    }
    cmd::setValue(m_undo, m_engine, id, in ? QStringLiteral("in") : QStringLiteral("out"), pos,
                  in ? QStringLiteral("Set In Point") : QStringLiteral("Set Out Point"));
    m_inspector->rebuild();
    statusBar()->showMessage((in ? QStringLiteral("In point: %1 s") : QStringLiteral("Out point: %1 s")).arg(pos, 0, 'f', 2), 3000);
}

void MainWindow::emergencyStop()
{
    m_engine->stopShowPlayback();
    statusBar()->showMessage(QStringLiteral("STOP ALL (%1) — cues canceled, source/effect frames held. Play, recall or release Pause to resume")
                                 .arg(emergencyStopKeyText()), 5000);
}

void MainWindow::showControls(bool show)
{
    if (!show) {
        m_controlsWindow->hide();
        return;
    }
    m_controlsWindow->show();
    m_controlsWindow->raise();
    m_controlsWindow->activateWindow();
}

void MainWindow::toggleConsole() { m_consoleDock->setVisible(!m_consoleDock->isVisible()); }

void MainWindow::sequenceGo() { m_engine->sequencer().go(); }

void MainWindow::sequenceBack() { m_engine->sequencer().back(); }
void MainWindow::sequenceGoWithoutTiming() { m_engine->sequencer().goWithoutTiming(); }
void MainWindow::sequenceBackWithoutTiming() { m_engine->sequencer().backWithoutTiming(); }

// The step's GO: its pre-wait, then its snapshot (recalled through the undo stack, see the recaller), then what follows
void MainWindow::sequenceGoTo(int step) { m_engine->sequencer().goTo(step); }

void MainWindow::openShowControl()
{
    quint16 port = 0;
    if (m_remote && m_remoteThread->isRunning())
        QMetaObject::invokeMethod(m_remote, [this, &port] {
            if (m_remote->isRunning()) port = m_remote->port();
        }, Qt::BlockingQueuedConnection);
    if (!port) {
        statusBar()->showMessage(QStringLiteral("Enable the remote server in Settings › OSC › Remote to open Show Control."), 8000);
        return;
    }
    const QHostAddress binding(SettingsPanel::oscListen());
    QUrl url;
    url.setScheme(QStringLiteral("http"));
    url.setHost(binding == QHostAddress::AnyIPv6 ? QStringLiteral("::1")
                : binding.isNull() || binding == QHostAddress::Any || binding == QHostAddress::AnyIPv4
                      ? QStringLiteral("127.0.0.1") : binding.toString());
    url.setPort(port);
    url.setPath(QStringLiteral("/show"));
    QDesktopServices::openUrl(url);
}

void MainWindow::openSequences()
{
    m_workspaceTabs->setCurrentIndex(0);
    m_seqWindow->setFocus();
}

void MainWindow::openTimelines()
{
    m_workspaceTabs->setCurrentIndex(1);
    m_timelineWindow->editor()->setFocus();
}

void MainWindow::togglePlayCurrent()
{
    const int i = currentLayer();
    bool playing;
    {
        Engine::Lock lk(&m_engine->mutex());
        Layer *l = m_engine->layer(i);
        if (!l || !l->hasTransport()) return;
        playing = l->playing;
    }
    m_engine->setLayerPlaying(i, !playing);
    m_inspector->refreshDynamic();
    m_viewportInspector->refreshDynamic();
}

// ---------------------------------------------------------------------------
// Status
// ---------------------------------------------------------------------------

void MainWindow::statusTick()
{
    if (isMinimized()) return;
    if (m_inspector->isVisible()) m_inspector->refreshDynamic();
    if (m_viewportInspector->isVisible()) m_viewportInspector->refreshDynamic();
    if (m_composition->isVisible()) m_composition->refreshStatus();
}

// ---------------------------------------------------------------------------
// ISF Library
// ---------------------------------------------------------------------------

void MainWindow::rescanLibrary()
{
    m_engine->library().scan();
    refreshLibrary();
}

void MainWindow::refreshLibrary()
{
    m_settings->setTransitions(m_engine->library().transitions(), m_engine->defaultTransition());
    m_settings->refreshIsfFolders();
    m_bin->refresh();
    m_inspector->rebuild();
    m_viewportInspector->rebuild();
    statusBar()->showMessage(QStringLiteral("ISF Library: %1 generators, %2 FX, %3 transitions")
                                 .arg(m_engine->library().generators().size())
                                 .arg(m_engine->library().filters().size())
                                 .arg(m_engine->library().transitions().size()),
                             5000);
}

// ---------------------------------------------------------------------------
// Project, autosave, recovery
// ---------------------------------------------------------------------------

bool MainWindow::isDirty() const { return m_forceDirty || !m_undo->isClean(); }

void MainWindow::markDirty()
{
    m_forceDirty = true;
    m_autosaveDone = false;
    updateTitle();
}

void MainWindow::updateTitle()
{
    const QString p = m_engine->projectPath();
    setWindowTitle((p.isEmpty() ? QStringLiteral("Untitled") : QFileInfo(p).fileName()) + QStringLiteral("[*] — ") + QStringLiteral(NYXMAP_APP_NAME));
    setWindowModified(isDirty());
}

QJsonObject MainWindow::uiState() const
{
    QJsonObject o;
    o["selected_layer"] = currentLayer();
    o["views"] = viewsState();
    return o;
}

QJsonObject MainWindow::viewsState() const
{
    QJsonObject o = m_previews->state();
    const int layer = currentLayer();
    o["layer"] = QString::number(layer >= 0 ? m_engine->layerId(layer) : 0);
    return o;
}

void MainWindow::applyViews(const QJsonObject &views)
{
    if (views.isEmpty()) return;
    m_previews->setState(views);
    if (views.contains("layer")) {
        const int index = m_engine->indexOfId(views.value("layer").toString().toULongLong());
        if (index >= 0) selectLayer(index);
    }
}

bool MainWindow::maybeSave()
{
    if (!isDirty()) return true;
    QMessageBox box(QMessageBox::Question, QStringLiteral("NyxMap"), QStringLiteral("Save changes to the project?"),
                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
    // ⌘D / Ctrl+D discards, as everywhere else on macOS
    if (auto *discard = qobject_cast<QPushButton *>(box.button(QMessageBox::Discard)))
        discard->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    box.setDefaultButton(QMessageBox::Save);
    const int r = box.exec();
    if (r == QMessageBox::Cancel) return false;
    if (r == QMessageBox::Save) return save();
    return true;
}

void MainWindow::afterProjectLoaded(const QJsonObject &ui)
{
    m_undo->clear();
    m_autosaveDone = false;
    m_modesBefore.clear();
    m_composition->syncFromEngine();
    m_bin->refresh();
    m_snapshots->clearActive(); // the "recalled last" marker belonged to the previous project
    // The list starts afresh: its first layer chosen, then the one the project saved (a viewport leaves that first layer)
    m_listedRows = 0;
    m_layerTable->setCurrentRow(-1);
    refreshLayerList();
    selectLayer(qBound(-1, ui.value("selected_layer").toInt(0), m_engine->layerCount() - 1));
    applyViews(ui.value("views").toObject()); // how many views, what each shows, their zoom, as saved
    updateTitle();
}

void MainWindow::newProject()
{
    if (!maybeSave()) return;
    m_engine->newProject();
    m_forceDirty = false;
    afterProjectLoaded({});
}

void MainWindow::openProjectDialog()
{
    if (!maybeSave()) return;
    QSettings s;
    const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Open Project"), s.value("dirs/project").toString(),
                                                   QStringLiteral("NyxMap Projects (*.nyxmap *.json)"));
    if (!f.isEmpty()) openProject(f);
}

bool MainWindow::openProject(const QString &path, bool autoplay)
{
    QJsonObject ui;
    QString err;
    if (!m_engine->loadProject(path, &ui, &err) && !err.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Open Project"), err);
        return false;
    }
    m_forceDirty = false;
    afterProjectLoaded(ui);
    // Only an explicitly opened project autoplays. Never trigger this for
    // autosave recovery (which intentionally restores show outputs blacked out).
    if (autoplay) playStartupSequence();
    QSettings s;
    s.setValue("dirs/project", QFileInfo(path).absolutePath());
    s.setValue("project/last", QFileInfo(path).absoluteFilePath());
    if (!err.isEmpty() && m_quiet) statusBar()->showMessage(err.section('\n', 0, 0), 15000);
    else if (!err.isEmpty())
        QMessageBox::warning(this, QStringLiteral("Open Project"),
                             QStringLiteral("Project opened with warnings:\n\n") + err
                                 + QStringLiteral("\n\nMissing files are shown in red in the Media Bin: "
                                                  "use \"Replace…\" to relink them."));
    return true;
}

void MainWindow::playStartupSequence()
{
    m_engine->sequencer().playStartup();
}

void MainWindow::openStartupProject()
{
    const QString path = SettingsPanel::startupProject();
    // No startup project, or it is missing: an empty project, which starts with its default devices (newProject)
    if (path.isEmpty()) {
        m_engine->newProject();
        afterProjectLoaded({});
        return;
    }
    if (!QFileInfo::exists(path)) {
        statusBar()->showMessage(QStringLiteral("Startup project not found: %1 — empty project").arg(path), 15000);
        m_engine->newProject();
        afterProjectLoaded({});
        return;
    }
    QJsonObject ui;
    QString err;
    if (!m_engine->loadProjectAsTemplate(path, &ui, &err)) {
        m_engine->newProject(); // never half of it
        QMessageBox::warning(this, QStringLiteral("Startup Project"),
                             QStringLiteral("The startup project could not be opened:\n\n%1\n\nAn empty project is open "
                                            "instead (Settings ▸ Interface ▸ Startup).")
                                 .arg(err.isEmpty() ? path : err));
        afterProjectLoaded({});
        return;
    }
    m_forceDirty = false;
    afterProjectLoaded(ui);
    playStartupSequence(); // a show machine: the startup project starts as its own file would
    if (!err.isEmpty() && m_quiet) statusBar()->showMessage(err.section('\n', 0, 0), 15000);
    else if (!err.isEmpty())
        QMessageBox::warning(this, QStringLiteral("Startup Project"),
                             QStringLiteral("Startup project opened with warnings:\n\n") + err);
}

bool MainWindow::saveTo(const QString &path)
{
    QString err;
    if (!m_engine->saveProject(path, uiState(), &err)) {
        QMessageBox::warning(this, QStringLiteral("Save"), err);
        return false;
    }
    m_engine->setProjectPath(QFileInfo(path).absoluteFilePath());
    m_undo->setClean();
    m_forceDirty = false;
    updateTitle();
    statusBar()->showMessage(QStringLiteral("Saved: ") + path, 4000);
    return true;
}

bool MainWindow::save()
{
    const QString p = m_engine->projectPath();
    return p.isEmpty() ? saveAs() : saveTo(p);
}

bool MainWindow::saveAs()
{
    QSettings s;
    QString f = QFileDialog::getSaveFileName(this, QStringLiteral("Save Project"), s.value("dirs/project").toString(),
                                             QStringLiteral("NyxMap Projects (*.nyxmap)"));
    if (f.isEmpty()) return false;
    if (QFileInfo(f).suffix().isEmpty()) f += ".nyxmap";
    if (!saveTo(f)) return false;
    s.setValue("dirs/project", QFileInfo(f).absolutePath());
    s.setValue("project/last", f);
    return true;
}

QString MainWindow::autosavePath()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir + "/autosave.nyxmap";
}

void MainWindow::autosave()
{
    if (!m_autosaveEnabled || m_keepAutosave) return;
    if (m_autosaveDone && m_undoChanges == m_autosaveChanges) return; // nothing new
    QJsonObject ui = uiState();
    ui["autosave_of"] = m_engine->projectPath();
    ui["autosave_time"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    ui["autosave_dirty"] = isDirty();
    QString err;
    if (m_engine->saveProject(autosavePath(), ui, &err)) {
        m_autosaveChanges = m_undoChanges;
        m_autosaveDone = true;
    } else {
        statusBar()->showMessage(QStringLiteral("Autosave failed: ") + err, 6000);
    }
}

bool MainWindow::offerRecovery()
{
    const QString path = autosavePath();
    if (!QFile::exists(path)) return false;
    QFile f(path);
    QJsonObject ui;
    if (f.open(QIODevice::ReadOnly)) ui = QJsonDocument::fromJson(f.readAll()).object().value("ui").toObject();
    f.close();
    const QString original = ui.value("autosave_of").toString();
    const QDateTime when = QDateTime::fromString(ui.value("autosave_time").toString(), Qt::ISODate);
    QMessageBox box(QMessageBox::Warning, QStringLiteral("Recovery"), QStringLiteral("NyxMap did not quit normally."),
                    QMessageBox::NoButton, this);
    box.setInformativeText(QStringLiteral("Restore the session autosaved on %1 %2?")
                               .arg(when.isValid() ? when.toString("dd/MM 'at' HH:mm:ss") : QStringLiteral("(unknown date)"),
                                    original.isEmpty() ? QString() : QStringLiteral("(project %1)").arg(QFileInfo(original).fileName())));
    QPushButton *restore = box.addButton(QStringLiteral("Restore"), QMessageBox::AcceptRole);
    box.addButton(QStringLiteral("Ignore"), QMessageBox::RejectRole);
    box.setDefaultButton(restore);
    box.exec();
    if (box.clickedButton() != restore) {
        QFile::remove(path);
        return false;
    }
    QJsonObject loadedUi;
    QString err;
    if (!m_engine->loadProject(path, &loadedUi, &err)) {
        // Not restored: an empty project, never "Save" over the original one. The autosave stays as it is
        // (neither autosaved over nor removed on quit) to be offered again on the next launch.
        m_keepAutosave = true;
        m_engine->newProject();
        m_forceDirty = false;
        afterProjectLoaded({});
        QMessageBox::warning(this, QStringLiteral("Recovery"),
                             QStringLiteral("The autosaved session could not be restored:\n\n%1\n\nIt is kept (%2) and "
                                            "will be offered again on the next launch.")
                                 .arg(err.isEmpty() ? path : err, QDir::toNativeSeparators(path)));
        return false;
    }
    m_engine->setProjectPath(original); // "Save" writes to the original project
    m_forceDirty = ui.value("autosave_dirty").toBool(true);
    afterProjectLoaded(loadedUi);
    if (!err.isEmpty()) QMessageBox::warning(this, QStringLiteral("Recovery"), err);
    const bool shown = std::any_of(m_outputs.begin(), m_outputs.end(), [](const auto &p) { return p.second.mode != 0; });
    if (shown) {
        // The outputs come back, but blacked out: the operator decides when to bring them back up.
        m_engine->setBlackout(true, 0.0);
        setBlackout(true);
        statusBar()->showMessage(QStringLiteral("Session restored — outputs blacked out: Ctrl+B (⌘B) to bring them back"), 15000);
    } else {
        statusBar()->showMessage(QStringLiteral("Session restored"), 6000);
    }
    return true;
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (!m_quitting && !maybeSave()) {
        e->ignore();
        return;
    }
    m_quitting = true;
    QSettings s;
    s.setValue("ui/geometry", saveGeometry());
    if (auto *columns = findChild<QSplitter *>("mainColumns")) s.setValue("ui/mainColumns", columns->saveState());
    if (auto *split = findChild<QSplitter *>("mainSplit4")) s.setValue("ui/mainSplit4", split->saveState());
    if (auto *top = findChild<QSplitter *>("topSplit3")) s.setValue("ui/topSplit3", top->saveState());
    for (auto &[id, o] : m_outputs) o.window->hideOutput();
    // Normal exit: no recovery to offer on next launch.
    if (m_autosaveEnabled && !m_keepAutosave) QFile::remove(autosavePath());
    e->accept();
}

// ---------------------------------------------------------------------------
// Drag and drop (files from the system or the media bin)
// ---------------------------------------------------------------------------

void MainWindow::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *e)
{
    // Elsewhere than on a layer (preview, empty area): loaded into the selected layer
    QStringList paths;
    for (const QUrl &u : e->mimeData()->urls()) {
        const QString path = u.toLocalFile();
        if (path.isEmpty()) continue;
        if (QFileInfo(path).suffix().toLower() == "nyxmap") {
            if (maybeSave()) openProject(path);
            e->acceptProposedAction();
            return;
        }
        paths << path;
    }
    if (!paths.isEmpty()) loadDropped(currentLayer(), paths);
    e->acceptProposedAction();
}

// ---------------------------------------------------------------------------
// Collect Files: the project and its media in one folder (Engine::planCollect / collect)
// ---------------------------------------------------------------------------

void MainWindow::collectFiles()
{
    QSettings s;
    const QString current = m_engine->projectPath();
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Collect Files"));
    auto *form = new QFormLayout(&dlg);
    auto *where = new QLineEdit(s.value("dirs/collect", current.isEmpty() ? QDir::homePath() : QFileInfo(current).absolutePath()).toString());
    auto *browse = new QPushButton(QStringLiteral("Choose…"));
    auto *whereRow = new QHBoxLayout;
    whereRow->addWidget(where, 1);
    whereRow->addWidget(browse);
    form->addRow(QStringLiteral("In"), whereRow);
    auto *name = new QLineEdit(current.isEmpty() ? QStringLiteral("Project") : QFileInfo(current).completeBaseName());
    form->addRow(QStringLiteral("Folder name"), name);
    auto *copy = new QRadioButton(QStringLiteral("Copy the files (the originals stay where they are)"));
    auto *move = new QRadioButton(QStringLiteral("Move the files (the originals are deleted once copied)"));
    copy->setChecked(true);
    form->addRow(QStringLiteral("Files"), copy);
    form->addRow(QString(), move);
    auto *summary = new QLabel;
    summary->setWordWrap(true);
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(summary);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Collect"));
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(browse, &QPushButton::clicked, &dlg, [&] {
        const QString d = QFileDialog::getExistingDirectory(&dlg, QStringLiteral("Collect Files In"), where->text());
        if (!d.isEmpty()) where->setText(d);
    });
    Engine::CollectPlan plan;
    auto refresh = [&] {
        plan = m_engine->planCollect(where->text(), name->text(), uiState());
        auto mb = [](qint64 b) { return QString::number(double(b) / (1024.0 * 1024.0), 'f', 1); };
        QString text = QStringLiteral("<b>%1</b><br>%2 files, %3 MB, into MEDIA/ (MOVIES, PICTS, AUDIO, ISF, OTHER).")
                           .arg(plan.projectFile.toHtmlEscaped())
                           .arg(plan.files.size())
                           .arg(mb(plan.bytes));
        if (QFileInfo::exists(plan.folder))
            text += QStringLiteral("<br><span style='color:#e05050'>This folder exists already: choose another name.</span>");
        if (!plan.missing.isEmpty())
            text += QStringLiteral("<br><span style='color:#e0a040'>%1 file(s) not found, left as they are: %2</span>")
                        .arg(plan.missing.size())
                        .arg(plan.missing.mid(0, 5).join(QStringLiteral(", ")).toHtmlEscaped());
        if (!plan.skipped.isEmpty())
            text += QStringLiteral("<br><span style='color:#e0a040'>%1 ISF image(s) outside their shader's folder, not collected.</span>")
                        .arg(plan.skipped.size());
        if (!plan.kept.isEmpty())
            text += QStringLiteral("<br>%1 file(s) from an ISF library: copied, never deleted by Move.").arg(plan.kept.size());
        text +=QStringLiteral("<br>The default transition of Settings is this machine's, not the project's: not collected."
                               "<br>The collected project is opened afterwards; the project file open now is left as it "
                               "was last saved.");
        summary->setText(text);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!QFileInfo::exists(plan.folder) && !name->text().trimmed().isEmpty());
    };
    connect(where, &QLineEdit::textChanged, &dlg, refresh);
    connect(name, &QLineEdit::textChanged, &dlg, refresh);
    refresh();
    if (dlg.exec() != QDialog::Accepted) return;
    plan = m_engine->planCollect(where->text(), name->text(), uiState());
    if (move->isChecked() &&
        QMessageBox::question(this, QStringLiteral("Collect Files"),
                              QStringLiteral("Move %1 files into %2?\n\nThe originals are deleted once every copy is "
                                             "made and the collected project is open. Other projects that use them will "
                                             "not find them any more. Files from an ISF library are copied and "
                                             "left where they are.")
                                  .arg(plan.files.size())
                                  .arg(plan.folder),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;
    QString err;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = m_engine->collect(plan, &err);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("Collect Files"), err);
        return;
    }
    s.setValue("dirs/collect", where->text());
    if (!openProject(plan.projectFile, false)) return; // the same show, moved: it does not start again
    QString done = QStringLiteral("%1 files collected in %2.").arg(plan.files.size()).arg(plan.folder);
    if (move->isChecked()) {
        QStringList failed;
        const int removed = Engine::removeCollectedOriginals(plan, &failed);
        done = QStringLiteral("%1 files moved to %2.").arg(removed).arg(plan.folder);
        if (!failed.isEmpty())
            QMessageBox::warning(this, QStringLiteral("Collect Files"),
                                 QStringLiteral("Copied, but these originals could not be deleted:\n\n") + failed.join('\n'));
    }
    statusBar()->showMessage(done, 8000);
}


void MainWindow::scheduleRecallRefresh()
{
    if (!m_recallRefreshTimer.isActive()) m_recallRefreshTimer.start();
}
