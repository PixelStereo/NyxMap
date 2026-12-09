#pragma once
#include <memory>
#include <QElapsedTimer>
#include <QPointer>
#include "LayerTree.h"
#include <QJsonObject>
#include <QMainWindow>
#include <QTimer>
#include <map>

namespace pxs::devices { class DeviceManagerWindow; }
namespace pxs::devicemanager { struct Context; }
class Engine;
class MappingView;
class LayerInspector;
class LayerTable;
class MediaBin;
class LogPanel;
class StatusLine;
class ConsolePanel;
class QDockWidget;
class CompositionPanel;
class SettingsPanel;
class FixturePanel;
class FixtureInspector;
class SnapshotPanel;
class SequenceFeedback;
class SequenceWindow;
class TimelineWindow;
class OutputWindow;
class QLabel;
class QMenu;
class QAction;
class QActionGroup;
class QScreen;
class QTabWidget;
class QUndoStack;
class OscServer;
class QThread;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(Engine *engine, QWidget *parent = nullptr);
    QString layersInUse(const QSet<int> &rows) const; // what refers to these rows, apart from themselves (empty: nothing)
    QSet<int> sourceUsers(const QSet<int> &rows) const; // the layers made from them, and those made from these... (unlocked)
    ~MainWindow() override;

    // autoplay: its startup sequence (Composition) sends GO — not when the project opened is the one already playing
    // under another path (Collect Files)
    bool openProject(const QString &path, bool autoplay = true);
    // Offers to restore the session if the application did not exit normally.
    bool offerRecovery(); // true: the autosaved session was restored
    void openStartupProject(); // at launch: the startup project of the settings, as a template (none: stays empty)
    void playStartupSequence(); // the project's startup sequence (Composition), if it has one: GO on its first step
    bool maybeSave();     // unsaved changes: save, discard, or cancel (false)
    void setAutosaveEnabled(bool on) { m_autosaveEnabled = on; }
    void setQuiet(bool on) { m_quiet = on; } // tests: warnings in the status bar, no dialog

    // The status bar's NyxMap memory (Engine::resourcesJson): its text, and the detail shown when hovered
    static QString showMemoryText(const QJsonObject &resources);
    static QString showMemoryHelp(const QJsonObject &resources);
protected:
    void showEvent(QShowEvent *e) override;
    void closeEvent(QCloseEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    bool m_quitting = false; // closing: the project question is asked once, the outputs leave fullscreen first
    void fitToAvailableScreen();
    void buildMenus();
    void refreshLayerList();
    void refreshLayerListFromEngine(bool wait);
    void scheduleRecallRefresh();
    void refreshViewports();
    void updateCoTargets(); // the inspectors edit the whole selection of their list
    void addPasteMenu(class QMenu *menu, bool enabled, bool noSource);
    QList<int> selectedRows() const; // the selection the layer actions act on (layers, or viewports in their tab)
    void refreshAll();
    void selectLayer(int index);
    bool viewportMode() const;          // the Inspector shows a viewport
    void showInspectorPage(int page);   // 0 layer, 1 viewport, 2 fixture
    void refreshFixturePicker();
    void stepFixturePicker(int delta);
    void syncLayerSelection(int row, bool focusInspector);
    void fillZonesMenu(QMenu *menu, int row);
    void assignZone(const QList<quint64> &layers, quint64 zone);
    void toggleSolo(int row); // a setup aid: not undone, not saved
    int currentLayer() const;
    void statusTick();
    void updateTitle();
    void markDirty();

    void newProject();
    void openProjectDialog();
    void collectFiles(); // File › Collect Files…: the project and its media in one folder, copied or moved
    bool save();
    bool saveAs();
    bool saveTo(const QString &path);
    bool isDirty() const;
    QJsonObject uiState() const;
    QJsonObject viewsState() const;          // the views and the layer selected (a project, a preset, a snapshot)
    void applyViews(const QJsonObject &views); // shown as they were
    void autosave();
    static QString autosavePath();
    void afterProjectLoaded(const QJsonObject &ui);

    void loadIntoNewLayer(const QString &path);          // right-click in the media bin
    bool loadIntoLayer(int layer, const QString &path); // media, ISF generator or ISF effect (undoable)
    void loadDropped(int layer, const QStringList &paths);
    void dropOnLayerTable(int row, const QStringList &paths); // row -1: dropped on the list, not on a layer
    void addEmptyLayer();
    void removeCurrentLayer(); // the selected layers (a group with its layers)
    void createGroup();         // the selected layers go into it
    void createScene();         // a new 3D Scene with a light
    void fill3dMenu(QMenu *menu); // the 3D button's and the list's context menu entries
    void createMerge3d(const QString &kind = {});
    void addPathToScene();
    void addCameraToScene();
    void createInstance();       // a new Merge 3D, holding the 3D objects selected
    void addLightToScene();     // a light in the selected 3D scene (or the scene of the selected object)
    int addLightLayer(int scene); // its index (undoable steps, in the caller's macro)
    void wrapInScene(int layer);  // a model outside any scene goes into a new one, with a light
    void ungroupCurrent();
    void toggleLockCurrent();
    void moveRows(const QList<int> &rows, int beforeRow, int parentRow);
    void startOsc();
    void startRemote();
    bool refuseLocked(int layer); // status message if locked
    bool refuse3d(const LayerTree &after); // status message if a 3D object would leave its scene, or a scene take a 2D layer
    void duplicateCurrentLayer();
    void moveCurrentLayer(int delta);
    void useLayerAsSource(int target, int sourceRow);
    void layerContextMenu(int row, const QPoint &globalPos);
    void copyLayers(bool cut);
    void pasteLayers();
    void copyLayerParams(int row);                             // into m_paramClipboard
    void pasteAttributesDialog(); // Paste Attributes…: the parts chosen (as last time) onto the selected layers
    void pasteLayerParams(int parts, const QString &what);     // Engine::LayerParts, onto the selected layers
    void togglePlayCurrent();
    // Sequences: GO plays the next step of the current sequence, GO BACK the previous one (Space, Alt+Space); Shift+Space and Alt+Shift+Space: the next and the previous step without their timing
    void emergencyStop(); // Ctrl+Esc (Cmd+Esc on macOS) from the interface or any output window
    StatusLine *statusBar() const { return m_status; } // hides QMainWindow's: every message goes through the one line
    void toggleConsole();
    void sequenceGo();
    void sequenceBack();
    void sequenceGoWithoutTiming();    // Shift+Space: the next step at once, straight to its state
    void sequenceBackWithoutTiming();  // Alt+Shift+Space: the previous step at once, straight to its state
    void sequenceGoTo(int step);
    void openSequences();
    void showControls(bool show);
    void openShowControl();
    void setInOutAtPosition(bool in);
    void relinkMedia(const QString &from, const QString &to);

    // Outputs: one window per viewport, shown on its screen as its Output tab says
    void syncOutputs();
    void toggleAllOutputs(int mode); // ⌘F (fullscreen) / ⌘⇧F (window): every viewport, then back to how each was
    void setAllOutputs(const std::map<quint64, int> &modes, int otherwise);
    void addViewport();
    void rescanLibrary();
    void refreshLibrary();

    void setBlackout(bool on);
    bool handleControlKey(int key, Qt::KeyboardModifiers mods); // show-control shortcuts, also from the output window

    Engine *m_engine;
    QUndoStack *m_undo = nullptr;
    class InteractionPanel *m_interactions = nullptr;
    class ControlsPanel *m_controls = nullptr;
    QWidget *m_controlsWindow = nullptr; // the Controls panel in a window of its own (⌘M)
    QAction *m_controlsAction = nullptr; // its check in the Window menu
    MappingView *m_view = nullptr;
    class PreviewWorkspace *m_previews = nullptr;
    LayerInspector *m_inspector = nullptr;
    LayerInspector *m_viewportInspector = nullptr;
    class QListWidget *m_viewportList = nullptr;
    quint64 m_selectedViewport = 0;
    LayerTable *m_layerTable = nullptr;
    MediaBin *m_bin = nullptr;
    LogPanel *m_logs = nullptr;
    StatusLine *m_status = nullptr;     // the status bar: one line, and the alert button
    QDockWidget *m_consoleDock = nullptr; // the Console, below
    CompositionPanel *m_composition = nullptr;
    SettingsPanel *m_settings = nullptr;
    std::unique_ptr<pxs::devicemanager::Context> m_deviceContext; // before the window: the pages use it
    pxs::devices::DeviceManagerWindow *m_deviceWindow = nullptr;
    FixturePanel *m_fixtures = nullptr;
    FixtureInspector *m_fixtureInspector = nullptr;
    QWidget *m_fixtureTab = nullptr; // the fixture's page of the Inspector
    class QStackedWidget *m_inspectorStack = nullptr;
    class QComboBox *m_fixturePicker = nullptr;
    QString m_fixturePickerKey;
    QWidget *m_settingsTab = nullptr, *m_compositionTab = nullptr, *m_viewportsTab = nullptr;
    SnapshotPanel *m_snapshots = nullptr;
    SequenceFeedback *m_feedback = nullptr;
    SequenceWindow *m_seqWindow = nullptr;
    TimelineWindow *m_timelineWindow = nullptr;
    class QTabBar *m_workspaceTabs = nullptr;
    void openTimelines();
    int m_cueUndoIndex = -1; // undo index when the current step was played: anything since is a change
    QTabWidget *m_leftTabs = nullptr;
    QTabWidget *m_tabs = nullptr;
    struct Output {
        OutputWindow *window = nullptr;
        QString screen, title;
        int mode = 0;
    };
    std::map<quint64, Output> m_outputs;      // by viewport id
    std::map<quint64, int> m_modesBefore;     // modes before ⌘F / ⌘⇧F, to go back to
    void showContextHelp(QWidget *widget, QString text);
    QLabel *m_contextHelp = nullptr;
    QPointer<QWidget> m_helpWidget;
    OscServer *m_osc = nullptr;
    QThread *m_oscThread = nullptr;
    class RemoteServer *m_remote = nullptr;
    class RemoteServer *m_panelRemote = nullptr; // the Controls page of the panel, on the loopback, with its own code
    QString m_panelPin;
    quint16 m_panelPort = 0;
    QThread *m_remoteThread = nullptr;
    QTimer m_recallRefreshTimer;
    QTimer m_statusTimer, m_layerStatusTimer, m_renderTimer, m_autosaveTimer, m_binTimer, m_inspectorTimer;
    QTimer m_previewTimer, m_layerThumbTimer, m_mouseTimer; // the pointer over the preview: the show's mouse/x and mouse/y // the layer list's pictures: one layer every moment, not live
    int m_layerThumbNext = 0;
    bool m_layerThumbInspected = false; // the thumbnail timer's turn: the inspected layer or the next of the list
    QElapsedTimer m_previewClock;

    QAction *m_fullscreenAction = nullptr, *m_windowedAction = nullptr, *m_undoAction = nullptr, *m_redoAction = nullptr,
            *m_blackoutAction = nullptr;
    int m_listedRows = 0; // rows the layer list had (0: empty, a layer chosen as it fills)
    QJsonObject m_paramClipboard;       // layer parameters copied with the right-click menu
    QString m_paramClipboardName;       // the layer they come from (shown in the menu)

    bool m_forceDirty = false;          // change outside the undo stack (composition, publishing, media bin)
    bool m_autosaveEnabled = true;
    bool m_quiet = false;
    quint64 m_undoChanges = 0;          // undo stack moves (indexChanged), whatever the index
    quint64 m_autosaveChanges = 0;      // m_undoChanges at the last autosave
    bool m_autosaveDone = false;
    bool m_keepAutosave = false;        // an autosave that could not be restored: kept for the next launch
};
