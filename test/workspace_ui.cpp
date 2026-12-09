#include "Engine.h"
#include "MediaBin.h"
#include <pxs/devicemanager/Manager.h>
#include <QFile>
#include "MainWindow.h"
#include "StatusLine.h"
#include "SequencePanel.h"
#include "SnapshotPanel.h"
#include "TimelinePanel.h"
#include "PreviewWorkspace.h"
#include "LayerInspector.h"
#include "PresetEditor.h"
#include "SettingsPanel.h"
#include "ColorPicker.h"
#include "ViewportOutput.h"
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QEvent>
#include <QThread>
#include <QColorSpace>
#include <QComboBox>
#include "Commands.h"
#include "LayerTable.h"
#include "OutputWindow.h"
#include <QElapsedTimer>
#include <QScreen>
#include "Widgets.h"
#include <QTableWidget>
#include <QAction>
#include <QHeaderView>
#include <QHelpEvent>
#include <QStatusTipEvent>
#include <QMouseEvent>
#include <QMenu>
#include <QMap>
#include <QUndoStack>
#include <QListWidget>
#include <QLabel>
#include <QJsonObject>
#include <QJsonArray>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QToolButton>
#include <QDir>
#include <QTabWidget>
#include <QPushButton>
#include <QApplication>
#include <QClipboard>
#include <QMimeData>
#include <QCheckBox>
#include <QMenuBar>
#include <QSettings>
#include <QScreen>
#include <QScrollArea>
#include <QSplitter>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTabBar>
#include <QTemporaryDir>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <functional>
#include <utility>
int runColorParameterUiTests(Engine &engine, const QString &root);
int runXyParameterUiTests(Engine &engine, const QString &root);
int runClockPresetUiTests(Engine &engine);
int runLayerSourceUiTests(Engine &engine); // layer_source_ui.cpp
int runScene3dUiTests(Engine &engine);     // scene3d_ui.cpp
int runAudioFxUiTests(Engine &engine);     // audio_fx_ui.cpp
int runConsoleUiTests(Engine &engine);     // console_ui.cpp
int runControlsUiTests(Engine &engine);    // controls_ui.cpp
int runShowControlUiTests(Engine &engine); // show_control_ui.cpp

static void mediaBinColumnTests(Engine &engine, const std::function<void(bool, const char *)> &check)
{
    QSettings settings;
    settings.beginGroup("mediaBin");
    QMap<QString, QVariant> saved;
    for (const QString &key : settings.allKeys()) saved.insert(key, settings.value(key));
    settings.remove("");
    QTemporaryDir files;
    const QString alpha = files.filePath("alpha.png"), bravo = files.filePath("bravo.png"), charlie = files.filePath("charlie.png");
    for (const auto &entry : {std::make_pair(alpha, 32), std::make_pair(bravo, 16), std::make_pair(charlie, 8)}) {
        QImage image(entry.second, entry.second, QImage::Format_RGBA8888);
        image.fill(Qt::gray);
        if (entry.first != charlie) image.setColorSpace(entry.first == alpha ? QColorSpace::DisplayP3 : QColorSpace::SRgb);
        check(image.save(entry.first), "create media-bin sorting fixture");
    }
    engine.addBinItems({alpha, bravo, charlie});
    QString error;
    for (int i = 0; i < 12; ++i)
        check(engine.setLayerImage(engine.addLayer(QStringLiteral("Use %1").arg(i)), i < 10 ? alpha : bravo, &error),
              "create different media usage counts");
    {
        MediaBin bin(&engine);
        bin.resize(1000, 500); bin.show(); QApplication::processEvents();
        auto *tree = bin.findChild<QTreeWidget *>("mediaBinTree");
        auto *columns = bin.findChild<QToolButton *>("mediaBinColumns");
        check(tree && columns && columns->menu(), "media bin exposes a Columns menu");
        if (tree && columns && columns->menu()) {
            const auto actions = columns->menu()->actions();
            check(actions.size() == 4 && actions[0]->text() == "File" && actions[0]->isChecked() && !actions[0]->isEnabled(),
                  "File is always visible and cannot be hidden in the Columns menu");
            auto itemOf = [tree](const QString &path) -> QTreeWidgetItem * {
                for (QTreeWidgetItemIterator it(tree); *it; ++it)
                    if ((*it)->data(0, Qt::UserRole + 1).toString() == path) return *it;
                return nullptr;
            };
            auto *a = itemOf(alpha), *b = itemOf(bravo), *c = itemOf(charlie);
            check(a && b && c, "sorting fixtures appear in the media bin");
            if (a && b && c && actions.size() == 4) {
                auto *group = a->parent();
                QList<QTreeWidgetItem *> groups;
                for (int i = 0; i < tree->topLevelItemCount(); ++i) groups << tree->topLevelItem(i);
                for (int i = 0; i < group->parent()->childCount(); ++i) groups << group->parent()->child(i);
                auto orderIs = [group](QTreeWidgetItem *first, QTreeWidgetItem *second, QTreeWidgetItem *third) {
                    return group->childCount() == 3 && group->child(0) == first && group->child(1) == second && group->child(2) == third;
                };
                tree->setCurrentItem(a);
                tree->sortItems(3, Qt::AscendingOrder);
                QElapsedTimer wait; wait.start();
                while (wait.elapsed() < 5000 && (a->text(3) == "…" || b->text(3) == "…" || c->text(3) == "…")) {
                    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
                    QThread::msleep(1);
                }
                check(a->text(3).contains("P3") && b->text(3).contains("sRGB") && c->text(3).contains("Unknown"),
                      "asynchronous media-bin color metadata arrives");
                check(tree->sortColumn() == 3 && group->child(0) == a && bin.selectedPath() == alpha,
                      "metadata updates preserve color sorting and selection");
                tree->sortItems(0, Qt::AscendingOrder);
                check(orderIs(a, b, c), "File sorts media by name");
                auto clickHeader = [tree](int column) {
                    auto *header = tree->header();
                    const QPointF pos(header->sectionViewportPosition(column) + header->sectionSize(column) / 2, header->height() / 2);
                    const QPointF global = header->viewport()->mapToGlobal(pos.toPoint());
                    QMouseEvent down(QEvent::MouseButtonPress, pos, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                    QMouseEvent up(QEvent::MouseButtonRelease, pos, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                    QApplication::sendEvent(header->viewport(), &down); QApplication::sendEvent(header->viewport(), &up);
                };
                clickHeader(0);
                check(tree->header()->sortIndicatorOrder() == Qt::DescendingOrder && orderIs(c, b, a),
                      "clicking a header reverses its sort order");
                a->setText(1, "Zulu"); b->setText(1, "Alpha"); c->setText(1, "Mike");
                tree->sortItems(1, Qt::AscendingOrder);
                check(orderIs(b, c, a), "Info sorts by the displayed description");
                for (int column = 0; column < 4; ++column) {
                    clickHeader(column);
                    check(tree->sortColumn() == column, "every column header selects its sort key");
                    bin.refresh();
                    check(tree->sortColumn() == column, "refresh preserves the selected sort key");
                    check(tree->topLevelItemCount() == 3 && tree->topLevelItem(0) == groups[0] && tree->topLevelItem(1) == groups[1] && tree->topLevelItem(2) == groups[2],
                          "sorting keeps the Video, Audio and 3D roots in place");
                    for (int i = 0; i < group->parent()->childCount(); ++i)
                        check(group->parent()->child(i) == groups[3 + i], "sorting keeps media type groups in place");
                }
                tree->sortItems(2, Qt::AscendingOrder);
                check(orderIs(c, b, a), "Layers sorts zero, two and ten numerically");
                tree->sortItems(2, Qt::DescendingOrder); bin.refresh();
                check(orderIs(a, b, c) && tree->header()->sortIndicatorOrder() == Qt::DescendingOrder,
                      "descending numeric sorting survives a usage refresh");
                actions[2]->trigger();
                check(tree->isColumnHidden(2) && tree->sortColumn() == 0, "hiding the active sort column returns to File");
                actions[1]->trigger(); actions[3]->trigger();
                check(!tree->isColumnHidden(0) && tree->isColumnHidden(1) && tree->isColumnHidden(2) && tree->isColumnHidden(3),
                      "all optional columns can be hidden independently");
                actions[2]->trigger(); tree->sortItems(2, Qt::DescendingOrder);
                MediaBin reopened(&engine);
                auto *restored = reopened.findChild<QTreeWidget *>("mediaBinTree");
                check(restored && !restored->isColumnHidden(0) && restored->isColumnHidden(1) &&
                          !restored->isColumnHidden(2) && restored->isColumnHidden(3) && restored->sortColumn() == 2 &&
                          restored->header()->sortIndicatorOrder() == Qt::DescendingOrder,
                      "a new Media Bin restores column visibility and sorting");
            }
        }
    }
    engine.newProject();
    settings.remove("");
    for (auto it = saved.cbegin(); it != saved.cend(); ++it) settings.setValue(it.key(), it.value());
}

static void nestedGroupTests(Engine &engine, const std::function<void(bool, const char *)> &check)
{
    engine.newProject();
    const auto outer = engine.layerId(engine.addGroup("Outer", engine.layerCount()));
    const auto inner = engine.layerId(engine.addGroup("Inner", engine.layerCount()));
    const auto source = engine.layerId(engine.addLayer("Source", engine.layerCount()));
    const auto linked = engine.layerId(engine.addLayer("Linked", engine.layerCount()));
    const auto external = engine.layerId(engine.addLayer("External mask", engine.layerCount()));
    engine.setLayerText(engine.indexOfId(source)); engine.setLayerText(engine.indexOfId(external));
    auto structure = engine.structure();
    for (auto &node : structure) {
        if (node.id == inner) node.parent = outer;
        if (node.id == source || node.id == linked) node.parent = inner;
    }
    engine.setStructure(structure);
    check(engine.setLayerSourceLayer(engine.indexOfId(linked), source, LayerTap::PostFx), "create an internal group reference");
    LayerMatte matte; matte.layer = source;
    check(engine.setLayerMatte(engine.indexOfId(linked), matte), "create an internal matte reference");
    check(engine.setColorMask(engine.indexOfId(linked), external, false), "create an external mask reference");
    {
        MainWindow window(&engine); window.setQuiet(true); window.setAutosaveEnabled(false);
        window.show(); QApplication::processEvents();
        auto *table = window.findChild<LayerTable *>();
        auto *undo = window.findChild<QUndoStack *>();
        check(table && undo, "nested group UI fixture is available");
        if (table && undo) {
            const int before = engine.layerCount();
            table->setCurrentRow(engine.indexOfId(outer)); table->duplicateClicked();
            check(engine.layerCount() == before + 4, "duplicate includes all descendants of nested groups");
            const auto copy = engine.layerId(table->currentRow());
            const auto descendants = tree::descendants(engine.structure(), copy);
            check(descendants.size() == 3, "the copied nested structure is intact");
            if (descendants.size() == 3) {
                const auto *copiedLink = engine.layer(engine.indexOfId(descendants[2]));
                check(copiedLink && copiedLink->sourceLayer == descendants[1] && copiedLink->matte.layer == descendants[1] &&
                      copiedLink->color.maskLayer == external,
                      "copy redirects internal source/matte references and preserves external references");
            }
            undo->undo();
            check(engine.layerCount() == before && engine.structure() == structure, "Undo removes every duplicated descendant");
            undo->redo(); check(engine.layerCount() == before + 4, "Redo recreates the whole nested group");
            undo->undo();
            table->setCurrentRow(engine.indexOfId(outer)); table->removeClicked();
            check(engine.indexOfId(outer) < 0 && engine.indexOfId(inner) < 0 && engine.indexOfId(source) < 0 &&
                  engine.indexOfId(linked) < 0 && engine.indexOfId(external) >= 0,
                  "Delete removes the whole nested group and leaves unrelated layers alone");
            undo->undo(); check(engine.structure() == structure, "Undo restores all nested group members and parents");
            undo->setClean();
        }
    }
    engine.newProject();
}

static void systemIsfVisibilityTests(Engine &engine, const std::function<void(bool, const char *)> &check)
{
    const QStringList names{"showSystemIsfGenerators", "showSystemIsfFX", "showSystemIsfTransitions"};
    const QStringList keys{"isf/showSystemGenerators", "isf/showSystemFX", "isf/showSystemTransitions"};
    {
        MainWindow window(&engine); window.setQuiet(true); window.setAutosaveEnabled(false);
        auto *settings = window.findChild<SettingsPanel *>();
        auto *transition = settings ? settings->findChild<QComboBox *>("snapshotTransition") : nullptr;
        check(transition != nullptr, "default snapshot transition is accessible");
        if (transition) {
            const QString current = "/missing/system/HiddenTransition.fs";
            settings->setTransitions({}, current);
            check(transition->currentData().toString() == current && transition->currentText() == "HiddenTransition",
                  "hiding a transition keeps the current selection accurately displayed");
        }
        bool menu = false; // the ISF library's settings are in Settings › ISF, not in the menu bar
        for (QAction *a : window.menuBar()->actions()) menu = menu || a->text().contains("ISF");
        check(!menu, "no ISF Library menu in the menu bar");
        check(settings && settings->findChild<QWidget *>("isfFolders") && settings->findChild<QWidget *>("addIsfFolder") &&
                  settings->findChild<QWidget *>("rescanIsf") && settings->findChild<QWidget *>("forgetIsfFolders"),
              "the ISF tab holds the folders, Add, Rescan and Forget");
        for (int i = 0; i < names.size(); ++i) {
            auto *action = settings ? settings->findChild<QCheckBox *>(names[i]) : nullptr;
            check(action && action->isChecked(), "system shader categories default to visible");
            if (action) action->setChecked(false);
            check(!QSettings().value(keys[i], true).toBool(), "system shader visibility is saved immediately");
        }
        const auto visibility = engine.library().systemVisibility();
        check(!visibility.generators && !visibility.filters && !visibility.transitions, "all three preferences reach the library");
    }
    {
        MainWindow reopened(&engine); reopened.setQuiet(true); reopened.setAutosaveEnabled(false);
        auto *reopenedSettings = reopened.findChild<SettingsPanel *>();
        for (const auto &name : names) {
            auto *action = reopenedSettings ? reopenedSettings->findChild<QCheckBox *>(name) : nullptr;
            check(action && !action->isChecked(), "reopening restores hidden system shader categories");
            if (action) action->setChecked(true);
        }
        const auto visibility = engine.library().systemVisibility();
        check(visibility.generators && visibility.filters && visibility.transitions, "all categories can be shown again");
    }
    for (const auto &key : keys) QSettings().remove(key);
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    app.setOrganizationName("NyxMapTests"); app.setApplicationName("Workspace");
    Engine engine; QString error;
    if (!engine.initialize(&error)) return 1;
    engine.newProject();
    // Shared by workspace_ui (also under Valgrind), selection_ui (--selection) and color_parameter_ui (--color-animation).
    bool xy = false, selection = false, colorAnimation = false, clockPresets = false, systemIsf = false, layerSource = false, audioFx = false, controlsUi = false, scene3dUi = false, consoleUi = false;
    bool showControlUi = false;
    QString capture;
    for (int k = 1; k < argc; ++k) {
        const QString arg = QString::fromLocal8Bit(argv[k]);
        if (arg == QLatin1String("--xy")) xy = true;
        else if (arg == QLatin1String("--selection")) selection = true;
        else if (arg == QLatin1String("--color-animation")) colorAnimation = true;
        else if (arg == QLatin1String("--clock-presets")) clockPresets = true;
        else if (arg == QLatin1String("--layer-source")) layerSource = true;
        else if (arg == QLatin1String("--scene3d")) scene3dUi = true;
        else if (arg == QLatin1String("--audio-fx")) audioFx = true;
        else if (arg == QLatin1String("--console")) consoleUi = true;
        else if (arg == QLatin1String("--controls")) controlsUi = true;
        else if (arg == QLatin1String("--show-control")) showControlUi = true;
        else if (arg == QLatin1String("--system-isf")) systemIsf = true;
        else capture = arg;
    }
    if (xy) {
        const int failures = runXyParameterUiTests(engine, QStringLiteral(TEST_DIR));
        engine.shutdown();
        return failures ? 1 : 0;
    }
    if (showControlUi) {
        const int failures = runShowControlUiTests(engine);
        engine.shutdown();
        return failures ? 1 : 0;
    }
    if (controlsUi) {
        const int failures = runControlsUiTests(engine);
        engine.shutdown();
        return failures ? 1 : 0;
    }
    if (consoleUi) {
        const int failures = runConsoleUiTests(engine);
        engine.shutdown();
        return failures ? 1 : 0;
    }
    if (audioFx) {
        const int failures = runAudioFxUiTests(engine);
        engine.shutdown();
        return failures ? 1 : 0;
    }
    if (scene3dUi) {
        const int failures = runScene3dUiTests(engine);
        engine.shutdown();
        return failures ? 1 : 0;
    }
    if (layerSource) {
        const int failures = runLayerSourceUiTests(engine);
        engine.shutdown();
        return failures ? 1 : 0;
    }
    if (clockPresets) {
        const int failures = runClockPresetUiTests(engine);
        engine.shutdown();
        return failures ? 1 : 0;
    }
    if (colorAnimation) {
        const int failures = runColorParameterUiTests(engine, QStringLiteral(TEST_DIR));
        engine.shutdown();
        return failures ? 1 : 0;
    }
    int failures = 0;
    auto check = [&](bool ok, const char *reason) {
        if (!ok) { ++failures; std::printf("FAIL %s: %s\n", selection ? "selection_ui" : "workspace_ui", reason); }
    };
    {
        LayerTable list;
        std::vector<LayerTable::Row> rows(16);
        for (int i = 0; i < 16; ++i) rows[i].name = QStringLiteral("Layer %1").arg(i);
        list.setRows(rows); list.resize(1000, 650); list.show(); app.processEvents();
        {
            auto *video = list.findChild<QToolButton *>("layerPillVideo");
            check(video && video->text() == "Video", "the filter pills show their names when the panel is wide");
            list.resize(180, 650); app.processEvents();
            check(video && video->text().isEmpty() && video->toolButtonStyle() == Qt::ToolButtonIconOnly,
                  "the filter pills fall back to their symbols when the panel is narrow");
            list.resize(1000, 650); app.processEvents();
        }
        auto *table = static_cast<QTableWidget *>(list.table());
        auto click = [&](int row, Qt::KeyboardModifiers modifiers) {
            table->scrollToItem(table->item(row, 4));
            app.processEvents();
            const QPoint point = table->visualItemRect(table->item(row, 4)).center();
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), QPointF(table->viewport()->mapToGlobal(point)), Qt::LeftButton, Qt::LeftButton, modifiers);
            QApplication::sendEvent(table->viewport(), &press);
            QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), QPointF(table->viewport()->mapToGlobal(point)), Qt::LeftButton, Qt::NoButton, modifiers);
            QApplication::sendEvent(table->viewport(), &release);
        };
        click(13, Qt::NoModifier); click(3, Qt::ShiftModifier);
        QList<int> wanted; for (int i = 3; i <= 13; ++i) wanted << i;
        check(list.selectedRows() == wanted, "Shift click selects the exact upward layer range");
        click(1, Qt::NoModifier); click(11, Qt::ShiftModifier);
        wanted.clear(); for (int i = 1; i <= 11; ++i) wanted << i;
        check(list.selectedRows() == wanted, "a new plain click resets the Shift range anchor");
        click(5, Qt::ShiftModifier);
        wanted.clear(); for (int i = 1; i <= 5; ++i) wanted << i;
        check(list.selectedRows() == wanted, "repeated Shift click retains the original anchor");
        click(4, Qt::NoModifier);
        click(7, Qt::ControlModifier);
        check(list.selectedRows() == QList<int>({4, 7}) && list.currentRow() == 7,
              "modifier-click adds a row and makes it current");
        click(4, Qt::ControlModifier);
        check(list.selectedRows() == QList<int>{7} && list.currentRow() == 7,
              "modifier-clicking a secondary row keeps the primary row current");
        click(4, Qt::NoModifier);
        click(7, Qt::ControlModifier);
        click(7, Qt::ControlModifier);
        check(list.selectedRows() == QList<int>{4} && list.currentRow() == 4,
              "modifier-clicking the primary row leaves the remaining row current");
        click(4, Qt::ControlModifier);
        check(list.selectedRows().isEmpty() && list.currentRow() == -1,
              "modifier-clicking the last selected row clears the inspector target");
    }
    {
        // Fullscreen output is instant: no Space of its own on macOS, nothing to wait for on the way back
        engine.newProject();
        const quint64 viewport = engine.layerId(engine.addViewport(QStringLiteral("Fullscreen test")));
        auto *output = new OutputWindow(&engine, viewport);
        QScreen *screen = QGuiApplication::primaryScreen();
        QElapsedTimer clock;
        clock.start();
        output->showOn(screen, true);
        app.processEvents();
        check(output->isVisible() && output->geometry() == screen->geometry(), "fullscreen covers the whole screen");
#ifdef Q_OS_MACOS
        check((output->flags() & Qt::FramelessWindowHint) != 0, "fullscreen output is borderless (no Space of its own)");
#else
        check(output->windowStates() & Qt::WindowFullScreen, "fullscreen output is the system's fullscreen");
#endif
        output->showOn(screen, false);
        app.processEvents();
        check(output->isVisible() && !(output->flags() & Qt::FramelessWindowHint) &&
                  output->geometry() != screen->geometry(), "leaving fullscreen shows a framed window at once");
        check(clock.elapsed() < 500, "entering and leaving fullscreen take no animation time");
        output->hideOutput();
        check(!output->isVisible(), "hiding the output is immediate");
        output->dispose();
        app.processEvents();
    }
    {
        // Selecting another layer while renaming closes the editor and keeps the typed name
        LayerTable list;
        std::vector<LayerTable::Row> rows(6);
        for (int i = 0; i < 6; ++i) { rows[i].name = QStringLiteral("Layer %1").arg(i); rows[i].id = quint64(i + 1); }
        list.setRows(rows); list.resize(1000, 400); list.show(); app.processEvents();
        auto *table = static_cast<QTableWidget *>(list.table());
        QList<QPair<int, QString>> renames;
        QObject::connect(&list, &LayerTable::renamed, [&](int row, const QString &name) { renames.append({row, name}); });
        const auto editor = [&](int row) { return qobject_cast<QLineEdit *>(table->cellWidget(row, 4 /* name column */)); };
        list.setCurrentRow(2);
        list.startRename(2);
        app.processEvents();
        if (auto *edit = editor(2)) edit->setText(QStringLiteral("Renamed"));
        check(editor(2) != nullptr, "F2 opens the rename editor");
        list.setCurrentRow(4); // another layer selected elsewhere (mapping view, timeline)
        app.processEvents(); app.processEvents();
        check(editor(2) == nullptr, "selecting another layer closes the rename editor");
        check(renames == QList<QPair<int, QString>>{{2, QStringLiteral("Renamed")}},
              "selecting another layer keeps the name typed");
        list.startRename(4);
        app.processEvents();
        if (auto *edit = editor(4)) {
            edit->setText(QStringLiteral("Discarded"));
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(edit, &escape);
        }
        list.setCurrentRow(1);
        app.processEvents(); app.processEvents();
        check(editor(4) == nullptr && renames.size() == 1, "Esc then another selection leaves the name unchanged");
    }
    {
        auto *saved = new QMimeData;
        const auto *before = QApplication::clipboard()->mimeData();
        if (before) for (const auto &format : before->formats()) saved->setData(format, before->data(format));
        engine.newProject();
        engine.addLayer("Clipboard fixture");
        MainWindow window(&engine); window.setAutosaveEnabled(false); window.setQuiet(true);
        window.show(); app.processEvents();
        auto *layers = window.findChild<LayerTable *>();
        layers->setCurrentRow(0);
        auto action = [&](const QString &name) {
            for (auto *a : window.findChildren<QAction *>()) if (a->text() == name) { a->trigger(); return true; }
            return false;
        };
        const int count = engine.layerCount();
        const auto original = engine.layerId(0);
        check(action("Copy Layers") && action("Paste Layers"), "layer copy and paste actions are available");
        check(engine.layerCount() == count + 1 && engine.layerId(0) != original, "paste creates a new layer identity");
        auto *undo = window.findChild<QUndoStack *>();
        undo->undo(); check(engine.layerCount() == count, "layer paste is undoable");
        undo->redo(); check(engine.layerCount() == count + 1, "layer paste can be redone");
        layers->setCurrentRow(0);
        check(action("Cut Layers") && engine.layerCount() == count, "cut removes the selected layer");
        undo->undo(); check(engine.layerCount() == count + 1, "layer cut is undoable");
        const quint64 first = engine.layerId(engine.addLayer("Batch delete A", 0));
        const quint64 second = engine.layerId(engine.addLayer("Batch delete B", 1));
        const int a = engine.indexOfId(first), b = engine.indexOfId(second);
        auto *table = static_cast<QTableWidget *>(layers->table());
        table->setCurrentCell(a, 4, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        table->selectionModel()->select(table->model()->index(b, 0),
                                        QItemSelectionModel::Select | QItemSelectionModel::Rows);
        int notifications = 0;
        const auto connection = QObject::connect(&engine, &Engine::layersChanged, [&] { ++notifications; });
        auto deleted = [&] { return engine.indexOfId(first) < 0 && engine.indexOfId(second) < 0; };
        check(action("Delete (Del in list)") && deleted() && notifications == 1,
              "multiple layers are removed with one list notification");
        undo->undo();
        check(engine.indexOfId(first) == a && engine.indexOfId(second) == b,
              "one undo restores all removed layer identities and their order");
        notifications = 0;
        undo->redo();
        check(deleted() && notifications == 1, "redo removes the batch with one notification");
        QObject::disconnect(connection);
        QApplication::clipboard()->setMimeData(saved);
    }
    engine.newProject();
    if (systemIsf) {
        systemIsfVisibilityTests(engine, check);
        engine.shutdown();
        return failures ? 1 : 0;
    }
    if (!selection) {
        mediaBinColumnTests(engine, check);
        nestedGroupTests(engine, check);
        MainWindow window(&engine); window.setAutosaveEnabled(false); window.setQuiet(true);
        window.show(); app.processEvents();
        if (auto *controls = window.findChild<QAction *>("controlsPageAction")) {
            check(controls->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_E), "Controls Edit Mode is on Cmd/Ctrl+E");
            QWidget *panel = window.findChild<QWidget *>("Controls", Qt::FindDirectChildrenOnly);
            controls->trigger();
            check(panel && !panel->isVisible(), "Cmd/Ctrl+E does not open the Controls window (it is the page's Edit mode)");
        } else {
            check(false, "the Controls Page action exists");
        }
        // Controls in the Window menu: ⌘M shows and hides its window, the check mark follows
        if (auto *toggle = window.findChild<QAction *>("controlsWindowAction")) {
            QWidget *panel = window.findChild<QWidget *>("Controls", Qt::FindDirectChildrenOnly);
            check(toggle->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_M) && toggle->isCheckable(), "Controls is on Cmd/Ctrl+M in the Window menu");
            toggle->trigger(); app.processEvents();
            check(panel && panel->isVisible() && toggle->isChecked(), "Cmd/Ctrl+M shows the Controls window");
            toggle->trigger(); app.processEvents();
            check(panel && !panel->isVisible() && !toggle->isChecked(), "and hides it again");
        } else {
            check(false, "the Window menu has Controls");
        }
        // The presets' Edit mode from the menu and its shortcut (⌘P / Ctrl+P), the Edit button following
        {
            auto *action = window.findChild<QAction *>("presetEditAction");
            auto *button = window.findChild<QPushButton *>("presetEdit");
            check(action && action->shortcut() == QKeySequence(Qt::CTRL | Qt::Key_P) && action->isCheckable(), "Preset Edit Mode is on Cmd/Ctrl+P");
            if (action && PresetEditor::instance()) {
                action->trigger();
                check(PresetEditor::instance()->editing() && (!button || button->isChecked()), "the shortcut enters Edit mode and the button follows");
                action->trigger();
                check(!PresetEditor::instance()->editing() && (!button || !button->isChecked()), "and leaves it");
                if (button) {
                    button->setChecked(true);
                    check(action->isChecked(), "the button and the menu agree");
                    button->setChecked(false);
                }
            }
        }
        if (auto *line = window.findChild<StatusLine *>()) line->clearMessage(); // a message in the line hides what is hovered
        auto *contextHelp = window.findChild<QLabel *>("contextHelpStatus");
        auto *usageStatus = window.findChild<QLabel *>("systemUsageStatus");
        check(contextHelp && usageStatus, "context help and resource indicators have separate status fields");
        if (contextHelp && usageStatus) {
            const QPoint pos = usageStatus->rect().center();
            QHelpEvent help(QEvent::ToolTip, pos, usageStatus->mapToGlobal(pos));
            QApplication::sendEvent(usageStatus, &help);
            check(contextHelp->text().contains("System CPU and RAM usage"), "widget help goes to the status bar");
            QEvent leave(QEvent::Leave);
            QApplication::sendEvent(usageStatus, &leave);
            check(contextHelp->text().isEmpty(), "context help clears on leave");

            // NyxMap's memory beside the system's: GPU allocated, video frames against their budget, the detail hovered
            auto *memory = window.findChild<QLabel *>("showMemoryStatus");
            check(memory && memory->text().contains("GPU mem ") && memory->text().contains("Video ") && memory->text().contains(" / "),
                  "the status bar shows NyxMap's GPU and video memory");
            if (memory) {
                const QPoint at = memory->rect().center();
                QHelpEvent hover(QEvent::ToolTip, at, memory->mapToGlobal(at));
                QApplication::sendEvent(memory, &hover);
                check(contextHelp->text().startsWith("NyxMap's memory. GPU") && contextHelp->text().contains("render targets")
                          && contextHelp->text().contains("Decode threads"),
                      "hovered, the memory readout explains itself in the help line");
                QEvent out(QEvent::Leave);
                QApplication::sendEvent(memory, &out);
            }
            QJsonObject over{{"graphics_memory_allocated_mb", 1536.0}, {"video_memory_mb", 300.0}, {"video_memory_budget_mb", 2560.0},
                             {"warnings", QJsonArray{"decoded_frames", "graphics_memory"}}};
            check(MainWindow::showMemoryText(over) == QString::fromUtf8("⚠ GPU mem 1.5 GB  ·  Video 300 MB / 2.5 GB"),
                  "a budget exceeded is flagged, sizes read as MB and GB");
            const QString overHelp = MainWindow::showMemoryHelp(over);
            check(overHelp.contains("Over budget: decoded frames (videos keep fewer frames ahead), "
                                                                        "graphics card nearly full."),
                  "the help says which budget is exceeded and what it does");
            over.remove("warnings");
            check(!MainWindow::showMemoryText(over).startsWith(QString::fromUtf8("⚠")), "no flag within budget");

            QTableWidget actions(1, 1, &window);
            actions.setItem(0, 0, new QTableWidgetItem("Action"));
            actions.item(0, 0)->setToolTip("<b>Timeline</b> · play");
            actions.resize(240, 120);
            actions.show();
            app.processEvents();
            const QPoint cell = actions.visualItemRect(actions.item(0, 0)).center();
            QHelpEvent actionHelp(QEvent::ToolTip, cell, actions.viewport()->mapToGlobal(cell));
            QApplication::sendEvent(actions.viewport(), &actionHelp);
            check(contextHelp->text() == "Timeline · play", "table cell help shows as plain status text");
            QStatusTipEvent dragHelp("1.20 s → 0.5");
            QApplication::sendEvent(&actions, &dragHelp);
            check(contextHelp->text() == "1.20 s → 0.5", "live drag help uses the same field");
        }
        auto *defaultColorView = window.findChild<QComboBox *>("defaultColorPickerView");
        check(defaultColorView && defaultColorView->currentData().toInt() == int(ColorPicker::HSL), "Settings defaults to HSL");
        if (defaultColorView) {
            ColorPicker unchosen, chosen;
            chosen.setView(ColorPicker::Palette);
            defaultColorView->setCurrentIndex(defaultColorView->findData(int(ColorPicker::RGB)));
            check(unchosen.view() == ColorPicker::RGB && chosen.view() == ColorPicker::Palette,
                  "Settings changes reach unchosen pickers and preserve local choices");
            defaultColorView->setCurrentIndex(defaultColorView->findData(int(ColorPicker::HSL)));
        }
        auto *tabs = window.findChild<QTabBar *>("showWorkspaceTabs");
        auto *lists = window.findChild<QStackedWidget *>("snapshotPresetLists");
        auto *inspector = window.findChild<QStackedWidget *>("snapshotPresetInspector");
        auto *sequences = window.findChild<SequenceWindow *>();
        auto *timelines = window.findChild<TimelineWindow *>();
        check(tabs && lists && inspector && sequences && timelines, "all docked workspace controls present");
        // Regressions: pane minima and long status strings used to force the
        // native window wider than a screen, preventing macOS half-screen tiling.
        {
            const QSize original = window.size();
            const QRect available = window.screen()->availableGeometry();
            check(available.adjusted(-2, -2, 2, 2).contains(window.frameGeometry()),
                  "initial window including its title bar fits the available screen");
            auto *mainTabs = window.findChild<QTabWidget *>("mainInspectorTabs");
            auto *libraryArea = window.findChild<QScrollArea *>("mainLibraryScroll");
            auto *libraryTabs = libraryArea ? qobject_cast<QTabWidget *>(libraryArea->widget()) : nullptr;
            const QSize halfScreen(std::max(320, available.width() / 2 - 16), std::max(320, available.height() - 80));
            for (const QSize &compact : {halfScreen, QSize(640, 480), QSize(480, 360)}) {
                window.resize(compact);
                app.processEvents();
                for (int mode : {0, 1, 2, 3}) {
                    if (tabs) tabs->setCurrentIndex(mode);
                    if (mainTabs) mainTabs->setCurrentIndex(mode);
                    if (libraryTabs) libraryTabs->setCurrentIndex(mode);
                    app.processEvents();
                    check(window.width() <= compact.width() && window.height() <= compact.height(),
                          "switching workspace and inspector pages preserves a compact window size");
                }
                if (mainTabs) mainTabs->setCurrentIndex(3);
                app.processEvents();
                check(window.width() <= compact.width() && window.height() <= compact.height(),
                      "Devices fits in a compact inspector");
            }
            if (auto *status = window.findChild<QLabel *>("contextHelpStatus")) {
                const QString before = status->text();
                status->setText(QString(1000, QLatin1Char('W')));
                app.processEvents();
                check(window.width() <= 480 && window.height() <= 360,
                      "long context help cannot increase the window minimum size");
                status->setText(before);
            }
            auto *split = window.findChild<QSplitter *>("mainSplit4");
            auto *body = window.findChild<QScrollArea *>("layerInspectorBodyScroll");
            auto *layerPanel = body ? qobject_cast<LayerInspector *>(body->widget()) : nullptr;
            check(split && mainTabs && layerPanel, "the layer inspector has its own body scroll area");
            if (split && mainTabs && layerPanel) {
                const auto before = split->sizes();
                const QSize compact = window.size();
                window.resize(900, 650);
                mainTabs->setCurrentIndex(0);
                if (auto *pages = mainTabs->findChild<QStackedWidget *>("inspectorStack")) pages->setCurrentIndex(0);
                split->setSizes({1, split->height() - 1});
                app.processEvents();
                const QWidget *header = layerPanel->pinnedHeader();
                const QPoint top = header->mapTo(mainTabs, QPoint());
                check(!body->isAncestorOf(header) && header->height() > 0 &&
                          top.y() + header->height() <= mainTabs->height(),
                      "the pinned layer controls stay visible with a tall sequencer");
                body->verticalScrollBar()->setValue(body->verticalScrollBar()->maximum());
                app.processEvents();
                check(header->mapTo(mainTabs, QPoint()) == top, "scrolling inspector parameters leaves the header fixed");
                body->verticalScrollBar()->setValue(0);
                split->setSizes(before);
                window.resize(compact);
                app.processEvents();
            }
            auto *editor = window.findChild<QScrollArea *>("showEditorScroll");
            auto *showList = window.findChild<QScrollArea *>("showLibraryScroll");
            auto *sequencePane = window.findChild<QScrollArea *>("sequenceEditorScroll");
            check(editor && showList && sequencePane &&
                      !editor->horizontalScrollBar()->isVisible() && !showList->horizontalScrollBar()->isVisible() &&
                      !sequencePane->horizontalScrollBar()->isVisible(),
                  "show and sequence panes do not expose horizontal scrollbars");
            if (editor && tabs) {
                for (int mode : {1}) {
                    tabs->setCurrentIndex(mode);
                    app.processEvents();
                    check(editor->widget()->width() <= editor->viewport()->width(),
                          "the editor fits its viewport in every workspace mode");
                }
            }
            if (sequencePane && tabs) {
                tabs->setCurrentIndex(0);
                app.processEvents();
                auto *steps = sequencePane->findChild<QTableWidget *>("sequenceSteps");
                check(sequencePane->widget()->width() <= sequencePane->viewport()->width(),
                      "the sequence editor fits its viewport");
                check(steps && steps->horizontalHeader()->length() <= steps->viewport()->width(),
                      "the step columns fit the table viewport");
            }
            if (auto *showSplit = window.findChild<QSplitter *>("showLibrarySplit"))
                check(showSplit->orientation() == Qt::Vertical, "the narrow show workspace stacks its list and editor");
            // A saved window from a larger/disconnected screen must also recover.
            QWidget saved;
            saved.setGeometry(10000, 10000, 9000, 9000);
            window.hide();
            check(window.restoreGeometry(saved.saveGeometry()), "restore saved geometry from a larger screen");
            window.show();
            app.processEvents();
            check(window.screen()->availableGeometry().adjusted(-2, -2, 2, 2).contains(window.frameGeometry()),
                  "oversized restored geometry is brought back inside the available screen");
            window.resize(original);
            if (tabs) tabs->setCurrentIndex(0);
            if (mainTabs) mainTabs->setCurrentIndex(0);
            if (libraryTabs) libraryTabs->setCurrentIndex(1);
            app.processEvents();
        }
        if (tabs && lists && inspector && sequences && timelines) {
            check(!sequences->isWindow() && !timelines->isWindow(), "editors embedded rather than floating");
            check(tabs->count() == 2 && tabs->tabText(0) == "Sequences" && tabs->tabText(1) == "Timelines", "two named workspace tabs (the library is the rail of the sequences)");
            auto *workspace = window.findChild<QWidget *>("showWorkspace");
            check(workspace && tabs->parentWidget() == workspace, "the tabs span the bottom workspace, above its pages");
            auto *sequencePage = window.findChild<QScrollArea *>("sequenceEditorScroll");
            auto *bottomPages = window.findChild<QStackedWidget *>("showBottomPages");
            check(sequencePage && bottomPages && bottomPages->indexOf(sequencePage) == 0, "the sequence editor lives in the bottom workspace");
            // The library is the rail of the sequences, its content is edited in the inspector; the timelines have their own editor
            check(lists->parentWidget() && lists->isAncestorOf(window.findChild<QWidget *>("snapshotFilter")) &&
                      window.findChild<QWidget *>("libraryRail") && window.findChild<QWidget *>("libraryRail")->isAncestorOf(lists),
                  "the library's list is in the sequences' rail");
            for (int tab : {1, 0, 1, 0}) {
                tabs->setCurrentIndex(tab); app.processEvents();
                if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty()) // each tab, for a look
                    window.grab().save(QString::fromLocal8Bit(shots) + QStringLiteral("/tab%1.png").arg(tab));
                if (tab == 0) {
                    check(bottomPages->currentIndex() == 0 && sequences->isVisible(), "the sequence editor fills the workspace");
                    continue;
                }
                check(bottomPages->currentIndex() == 1, "the timelines and their editor follow the tab");
                check(timelines->editor()->isVisible(), "timeline editor replaces inspector in timeline tab");
            }
            tabs->setCurrentIndex(0);
            app.processEvents();
            auto *timingInspector = window.findChild<QScrollArea *>("showInspectorScroll");
            check(sequencePage && timingInspector && sequencePage->width() + timingInspector->width() + 12 >= window.width(),
                  "the sequences and the timing inspector take the whole width of the window");
            check(window.findChild<QSplitter *>("showInspectorSplit") && window.findChild<QWidget *>("stepInspector"),
                  "the timing inspector sits on the right of the workspace");
            if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty()) { // a picture of the window, for a look
                const QSize before = window.size();
                window.resize(1600, 1000);
                app.processEvents();
                window.grab().save(QString::fromLocal8Bit(shots) + "/workspace.png");
                window.resize(before);
                app.processEvents();
            }
            auto *viewportList = window.findChild<QListWidget *>("viewportList");
            auto *viewportInspector = window.findChild<LayerInspector *>("viewportInspector");
            auto *mainTabs = window.findChild<QTabWidget *>("mainInspectorTabs");
            auto *inspectorStack = window.findChild<QStackedWidget *>("inspectorStack");
            // The Device Manager is a window of its own, not a tab: its pages are the window's content
            auto *deviceWindow = window.findChild<QWidget *>("deviceManagerWindow");
            check(mainTabs && mainTabs->tabText(0) == "Inspector" && mainTabs->tabText(1) == "Viewports" && mainTabs->tabText(2) == "Composition" &&
                      mainTabs->count() == 4 && mainTabs->tabText(3) == "Settings" && inspectorStack && inspectorStack->count() == 2,
                  "Inspector, Viewports, Composition and Settings tabs");
            auto *deviceManager = deviceWindow ? deviceWindow->findChild<pxs::devicemanager::Manager *>("showDevices") : nullptr;
            check(deviceWindow && deviceWindow->isWindow() && deviceManager && deviceManager->pageCount() == 5 &&
                      deviceManager->page(3) && deviceManager->page(3)->findChild<QListWidget *>("dmxOutputs"),
                  "the Device Manager window holds the manager: OSC, OSCQuery, MIDI, DMX and the timecode outputs");
            // The views of a viewport have the Layer / Mask tool: a mask drawn in one lands on that viewport, as one undo step
            {
                auto *previews = window.findChild<PreviewWorkspace *>();
                const quint64 shown = engine.layerId(engine.viewports().front());
                if (previews) previews->setState(QJsonObject{{"count", 1}, {"cells", QJsonArray{QJsonObject{{"source", QString::number(shown)}}}}});
                app.processEvents();
                auto *mode = window.findChild<QToolButton *>("previewSelectionMode");
                check(mode && mode->isVisibleTo(&window) && mode->text() == "Layer", "a view of a viewport has the Layer / Mask button");
                if (mode && mode->parentWidget() && mode->parentWidget()->parentWidget()) {
                    QWidget *view = mode->parentWidget()->parentWidget(); // the bar's view
                    mode->setChecked(true);
                    app.processEvents();
                    check(mode->text() == "Mask", "the button says Mask once pressed");
                    const size_t before = engine.layerMasks(shown).size();
                    const int w = view->width(), h = view->height();
                    auto send = [&](QEvent::Type type, QPoint p) {
                        QMouseEvent e(type, QPointF(p), view->mapToGlobal(QPointF(p)), Qt::LeftButton,
                                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
                        QApplication::sendEvent(view, &e);
                        app.processEvents();
                    };
                    check(previews && previews->startMaskDrawing(shown), "the view in Mask mode takes the request to draw a mask");
                    for (QPoint p : {QPoint(w / 3, h / 3), QPoint(2 * w / 3, h / 3), QPoint(w / 2, 2 * h / 3)}) {
                        send(QEvent::MouseButtonPress, p);
                        send(QEvent::MouseButtonRelease, p);
                    }
                    send(QEvent::MouseButtonDblClick, QPoint(w / 2, 2 * h / 3));
                    send(QEvent::MouseButtonRelease, QPoint(w / 2, 2 * h / 3));
                    check(engine.layerMasks(shown).size() == before + 1, "clicking three points then double-clicking draws a mask on the viewport");
                    if (engine.layerMasks(shown).size() == before + 1) {
                        // the same editor as the mapping view: a point dragged moves, as one undo step
                        const Mask drawn = engine.layerMasks(shown).back();
                        send(QEvent::MouseButtonPress, QPoint(w / 3, h / 3));
                        send(QEvent::MouseMove, QPoint(w / 3 + 30, h / 3 + 20));
                        send(QEvent::MouseButtonRelease, QPoint(w / 3 + 30, h / 3 + 20));
                        const Mask moved = engine.layerMasks(shown).back();
                        check(moved.nodes.size() == drawn.nodes.size() && moved.nodes[0].p != drawn.nodes[0].p && moved.nodes[1].p == drawn.nodes[1].p,
                              "dragging a point of the mask in a view moves that point (the editor is the mapping view's)");
                        QUndoStack *undoStack = window.findChild<QUndoStack *>();
                        if (undoStack) {
                            undoStack->undo();
                            check(engine.layerMasks(shown).back().nodes[0].p == drawn.nodes[0].p, "a dragged point is one undo step");
                            undoStack->redo();
                        }
                        if (undoStack) {
                            undoStack->undo(); // the move, then the drawing
                            undoStack->undo();
                            check(engine.layerMasks(shown).size() == before, "the drawn mask is one undo step");
                            undoStack->redo();
                            undoStack->redo();
                        }
                    }
                    mode->setChecked(false);
                    app.processEvents();
                }
            }
            {
                QStringList titles;
                for (QAction *a : window.menuBar()->actions()) titles << a->text().remove('&');
                check(titles.size() >= 3 && titles.last() == "Help" && titles.at(titles.size() - 2) == "Window" && titles.at(titles.size() - 3) == "Output" &&
                          titles.first() == "File",
                      "the menus run File … Output, Window, then Help last");
            }
            check(window.findChild<QPushButton *>("addViewport") && window.findChild<QPushButton *>("removeViewport") && viewportList &&
                      viewportList->parentWidget() && viewportList->parentWidget()->isAncestorOf(viewportInspector),
                  "the Viewports tab has its list and the + and − buttons");
            check(viewportList && viewportList->currentRow() == 0 && viewportInspector && viewportInspector->layerIndex() == engine.viewports().front(), "first viewport selected by default");
            {
                const quint64 viewport = engine.layerId(engine.viewports().front());
                QUndoStack colorUndo;
                ViewportOutputPanel panel(&engine, viewport, &colorUndo);
                auto *input = panel.findChild<QComboBox *>("outputDecode");
                auto *output = panel.findChild<QComboBox *>("outputEncode");
                auto *exposure = panel.findChild<QDoubleSpinBox *>("outputExposure");
                auto *reset = panel.findChild<QPushButton *>("resetOutputColor");
                check(input && output && exposure && reset, "viewport output exposes named input/output spaces and exposure");
                if (input && output && exposure && reset) {
                    output->setCurrentIndex(output->findData("displayp3"));
                    output->activated(output->currentIndex());
                    exposure->setValue(1);
                    check(engine.parameterValue(viewport,"output/space") == "displayp3" &&
                          engine.parameterValue(viewport,"output/exposure").toDouble() == 1,
                          "output color widgets write viewport parameters");
                    reset->click();
                    check(engine.parameterValue(viewport,"output/space") == "same" && exposure->value() == 0,
                          "one reset restores neutral output and refreshes the widgets");
                    colorUndo.undo();
                    panel.refreshStatus();
                    check(output->currentData() == "displayp3" && exposure->value() == 1,
                          "Undo restores color controls as well as the rendered settings");
                    colorUndo.undo(); colorUndo.undo();
                }
            }
            auto *update = window.findChild<QPushButton *>("snapshotUpdate");
            check(update && lists->isAncestorOf(update), "snapshot Update is in library toolbar");
            auto *remove = window.findChild<QPushButton *>("presetDelete");
            check(remove && lists->isAncestorOf(remove) && remove->text() == "−", "preset minus is in library toolbar");
            // Media Bin commands must target a source layer even after inspecting a viewport.
            auto *bin = window.findChild<MediaBin *>();
            QTemporaryDir shaderDir;
            const auto shaderPath = shaderDir.filePath("generator.fs");
            QFile shader(shaderPath);
            check(shader.open(QIODevice::WriteOnly), "create ISF fixture");
            shader.write("/*{\"ISFVSN\":\"2\",\"INPUTS\":[]}*/\nvoid main(){gl_FragColor=vec4(1.0);}"); shader.close();
            if (bin && mainTabs) {
                const int before = engine.layerCount();
                mainTabs->setCurrentIndex(1);
                bin->loadIntoNewLayerRequested(shaderPath);
                check(engine.layerCount() == before + 1, "ISF new-layer action creates a layer from Viewports tab");
                int loaded = -1;
                for (int i = 0; i < engine.layerCount(); ++i)
                    if (engine.layer(i)->sourcePath == shaderPath) loaded = i;
                check(loaded >= 0 && engine.layer(loaded)->type == SourceType::Isf, "new layer loads ISF generator");
                check(mainTabs->currentIndex() == 0, "source layer becomes selected");
                if (loaded >= 0) {
                    engine.setLayerText(loaded);
                    mainTabs->setCurrentIndex(1);
                    bin->useAsSourceRequested(shaderPath);
                    check(engine.layer(loaded)->type == SourceType::Isf, "selected-layer action replaces source with ISF");
                }
                // Media Bin filters: by type, used / unused; the rebuild button; Replace… for an ISF generator
                auto *tree = bin->findChild<QTreeWidget *>();
                check(tree && tree->columnCount() == 4 && tree->headerItem()->text(3) == "Color space",
                      "media bin has an explicit source color-space column");
                auto *type = bin->findChild<QToolButton *>("typePillAll"); // the media buttons: All, Video, Audio, 3D
                auto *usage = bin->findChild<QComboBox *>("usageFilter");
                auto *rebuild = bin->findChild<QToolButton *>("rebuild");
                check(tree && type && usage && rebuild, "media bin has media buttons, a usage filter and a rebuild button");
                auto itemOf = [&](const QString &path) -> QTreeWidgetItem * {
                    for (QTreeWidgetItemIterator it(tree); *it; ++it)
                        if ((*it)->data(0, Qt::UserRole + 1).toString() == QDir::cleanPath(path)) return *it;
                    return nullptr;
                };
                auto shown = [](QTreeWidgetItem *it) {
                    for (; it; it = it->parent()) if (it->isHidden()) return false;
                    return true;
                };
                if (tree && type && usage && rebuild && loaded >= 0) {
                    bin->refresh();
                    {
                        QTemporaryDir profiles;
                        const QString tagged = profiles.path() + "/tagged.png", untagged = profiles.path() + "/untagged.png";
                        QImage image(16,16,QImage::Format_RGBA64);
                        image.fill(Qt::gray);
                        check(image.save(untagged), "create untagged media-bin fixture");
                        image.setColorSpace(QColorSpace::DisplayP3);
                        check(image.save(tagged), "create Display P3 media-bin fixture");
                        engine.addBinItems({tagged,untagged}); bin->refresh();
                        QElapsedTimer wait; wait.start();
                        while(wait.elapsed()<5000) {
                            // Deliver queued probe results without repainting the whole workspace.
                            // Under Valgrind, unrelated render timers can consume the entire deadline
                            // in one processEvents() call, before the second result is delivered.
                            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
                            auto *a=itemOf(tagged), *b=itemOf(untagged);
                            if(a && b && a->text(3)!="…" && b->text(3)!="…") break;
                            QThread::msleep(1);
                        }
                        auto *a=itemOf(tagged), *b=itemOf(untagged);
                        if (!a || !b || a->text(3) == "…" || b->text(3) == "…")
                            std::printf("Media-bin probe timeout after %lld ms: tagged=%s, untagged=%s\n",
                                        static_cast<long long>(wait.elapsed()),
                                        a ? qPrintable(a->text(3)) : "missing", b ? qPrintable(b->text(3)) : "missing");
                        check(a && a->text(3).contains("P3") && a->toolTip(3).contains("primaries:"),
                              "media-bin async probe displays the embedded source profile and detailed primaries");
                        check(b && b->text(3).contains("Unknown"), "media-bin async probe keeps untagged source space unknown");
                        engine.removeBinItem(tagged); engine.removeBinItem(untagged); bin->refresh();
                    }
                    QTreeWidgetItem *gen = itemOf(shaderPath);
                    check(gen && shown(gen), "used ISF generator listed in the media bin");
                    usage->setCurrentIndex(2); // Unused
                    check(gen && !shown(gen), "Unused hides a generator a layer uses");
                    usage->setCurrentIndex(1); // Used
                    check(gen && shown(gen), "Used shows it");
                    // Two roots, Video and Audio; the kind filter picks Files, Generators, Inputs or ISF in them
                    QTreeWidgetItem *videoRoot = tree->topLevelItem(0), *audioRoot = tree->topLevelItem(1), *videos = nullptr, *isfTop = nullptr;
                    check(tree->topLevelItemCount() == 3 && tree->topLevelItem(2)->text(0) == "3D" && videoRoot->text(0) == "Video" && audioRoot->text(0) == "Audio",
                          "the media bin has separate Video, Audio and 3D roots");
                    for (int c = 0; c < videoRoot->childCount(); ++c) {
                        if (videoRoot->child(c)->text(0).startsWith("Videos")) videos = videoRoot->child(c);
                        if (videoRoot->child(c)->text(0) == "ISF") isfTop = videoRoot->child(c);
                    }
                    auto *kind = bin->findChild<QComboBox *>("kindFilter");
                    check(videos && isfTop && kind, "Video holds Videos and ISF; the bin has a kind filter");
                    if (videos && isfTop && kind) {
                        usage->setCurrentIndex(0); // the use filter hides what is empty: not what these checks are about
                        kind->setCurrentIndex(kind->findText("ISF"));
                        check(videos->isHidden() && !isfTop->isHidden() && shown(gen), "kind filter ISF shows only ISF");
                        kind->setCurrentIndex(kind->findText("Files"));
                        check(!videos->isHidden() && isfTop->isHidden(), "kind filter Files hides the ISF");
                        kind->setCurrentIndex(0);
                        bin->findChild<QToolButton *>("typePillAll")->click(); // All takes every kind away
                        bin->findChild<QToolButton *>("typePillAudio")->click();
                        check(videoRoot->isHidden() && !audioRoot->isHidden(), "media filter Audio hides the Video root");
                        bin->findChild<QToolButton *>("typePillAudio")->click(); // added up: Audio off again
                        bin->findChild<QToolButton *>("typePillVideo")->click();
                        check(!videoRoot->isHidden() && audioRoot->isHidden(), "media filter Video hides the Audio root");
                    }
                    type->click();
                    usage->setCurrentIndex(0);
                    rebuild->click();
                    app.processEvents();
                    check(itemOf(shaderPath) && shown(itemOf(shaderPath)), "rebuild keeps the bin's items");
                    // Replace: the layer takes the other generator, one undo step brings the first back
                    const QString other = shaderDir.filePath("other.fs");
                    QFile o(other);
                    check(o.open(QIODevice::WriteOnly), "create second ISF fixture");
                    o.write("/*{\"ISFVSN\":\"2\",\"INPUTS\":[]}*/\nvoid main(){gl_FragColor=vec4(0.5);}"); o.close();
                    const quint64 id = engine.layerId(loaded);
                    bin->relinkRequested(QDir::cleanPath(shaderPath), other);
                    const int at = engine.indexOfId(id);
                    check(at >= 0 && engine.layer(at)->type == SourceType::Isf && engine.layer(at)->sourcePath == QDir::cleanPath(other),
                          "Replace swaps the ISF generator of the layers using it");
                    if (auto *u = window.findChild<QUndoStack *>()) u->undo();
                    check(at >= 0 && engine.layer(engine.indexOfId(id))->sourcePath == QDir::cleanPath(shaderPath), "Replace is undone");
                }
            }
            // A complete Spatial tab captures corner values and mesh in one undoable edit.
            auto *presets = PresetEditor::instance();
            auto *undo = window.findChild<QUndoStack *>();
            const int surface = engine.addLayer("Geometry surface");
            const quint64 surfaceId = engine.layerId(surface);
            Engine::Snapshot reference; reference.name = "Target cue"; reference.layers = engine.captureLayers();
            reference.composition = engine.captureComposition();
            const int snapshotIndex = engine.addSnapshot(reference);
            const quint64 snapshotId = engine.snapshot(snapshotIndex).id;
            auto *snapshotList = window.findChild<QTreeWidget *>("snapshotList");
            auto *snapshotRow = snapshotList && snapshotList->topLevelItemCount() ? snapshotList->topLevelItem(0) : nullptr;
            engine.recallSnapshot(snapshotIndex);
            check(snapshotRow && snapshotList->topLevelItem(0) == snapshotRow, "snapshot recall preserves library rows and parameter editors");
            auto *snapshotEditor = PresetEditor::instance();
            snapshotEditor->selectSnapshot(snapshotId);
            engine.setParameter(surfaceId, "opacity", .37);
            QMenu valueMenu;
            snapshotEditor->fillMenu(&valueMenu, surfaceId, {"opacity"});
            QAction *selectedUpdate = nullptr;
            QMenu *snapshotChoices = nullptr;
            for (auto *action : valueMenu.findChildren<QAction *>()) {
                if (action->text() == "Update in Selected Snapshot (Target cue)") selectedUpdate = action;
                if (action->text() == "Update in Snapshot") snapshotChoices = action->menu();
            }
            check(selectedUpdate && snapshotChoices && !snapshotChoices->actions().empty(), "snapshot update actions include selected name and target list");
            if (selectedUpdate) {
                const auto original = engine.snapshot(snapshotIndex).layers;
                selectedUpdate->trigger();
                const auto updated = engine.snapshot(snapshotIndex).layers;
                bool changed = false;
                for (int i = 0; i < updated.size(); ++i) {
                    auto a = original[i].toObject(), b = updated[i].toObject();
                    if (b.value("id").toString().toULongLong() != surfaceId) { check(a == b, "snapshot update preserves other layers"); continue; }
                    auto params = b.value("params").toObject();
                    check(std::abs(params.value("opacity").toDouble() - .37) < 1e-6, "selected snapshot receives live parameter value");
                    auto oldParams = a.value("params").toObject(); oldParams["opacity"] = params.value("opacity"); a["params"] = oldParams;
                    check(a == b, "snapshot update preserves every unrelated field"); changed = true;
                }
                check(changed, "target layer found in updated snapshot");
                window.findChild<QUndoStack *>()->undo();
                check(engine.snapshot(snapshotIndex).layers == original, "partial snapshot update is undoable");
            }

            engine.layer(surface)->mapping.resetMesh(5, 3);
            engine.layer(surface)->mapping.offsets[2] = QPointF(.1, -.2);
            ++engine.layer(surface)->mapping.revision;
            QMenu category;
            presets->fillCategoryMenu(&category, surfaceId, "Spatial");
            check(!category.actions().empty(), "Spatial tab offers preset capture");
            for (auto *action : category.findChildren<QAction *>())
                if (action->text() == "Add to New Preset") { action->trigger(); break; }
            const quint64 presetId = presets->selected();
            int presetIndex = engine.indexOfPreset(presetId);
            check(presetIndex >= 0 && engine.preset(presetIndex).geometry.contains(QString::number(surfaceId)), "Spatial capture includes mesh");
            check(presetIndex >= 0 && engine.preset(presetIndex).indexOf(surfaceId, "corner/top_left/x") >= 0, "Spatial capture includes four-corner geometry");
            if (presetIndex >= 0 && undo) {
                auto value = engine.preset(presetIndex).values.front();
                cmd::editPresets(undo, &engine, "Delay", [&](std::vector<Engine::Preset> &all) { all[size_t(presetIndex)].values.front().delay = 2; });
                check(engine.preset(presetIndex).values.front().delay == 2, "delay-only preset edit is retained");
                undo->undo(); check(engine.preset(presetIndex).values.front().delay == value.delay, "delay-only edit can be undone");
                engine.layer(surface)->mapping.resetMesh(7, 7);
                undo->push(new cmd::RecallPreset(&engine, presetId));
                check(engine.layer(surface)->mapping.cols == 5, "preset PLAY restores stored mesh");
                undo->undo(); check(engine.layer(surface)->mapping.cols == 7, "undo restores previous mesh");
                undo->redo(); check(engine.layer(surface)->mapping.cols == 5, "redo restores stored mesh again");
                Interaction driver = Interaction::made(InteractionSource::Osc);
                driver.layer = surfaceId; driver.param = "opacity"; driver.name = "Surface fader";
                const quint64 driverId = engine.addInteraction(driver);
                presets->addInteraction(driverId, false);
                check(engine.preset(engine.indexOfPreset(presetId)).interactions.size() == 1, "interaction-only edit is retained in selected preset");
                undo->undo(); check(engine.preset(engine.indexOfPreset(presetId)).interactions.empty(), "interaction capture is undoable");
                // Undo must cancel a delayed value; it must never return after its deadline.
                Engine::Preset delayed; delayed.name = "Delayed test"; delayed.fade = 0;
                auto target = engine.presetValue(surfaceId, "opacity"); target.value = .1; target.delay = 1;
                delayed.values = {target}; const int di = engine.addPreset(delayed);
                engine.setParameter(surfaceId, "opacity", .8);
                undo->push(new cmd::RecallPreset(&engine, engine.preset(di).id)); undo->undo();
                engine.advanceFades(2);
                check(std::abs(engine.parameterValue(surfaceId, "opacity").toDouble() - .8) < .01, "undone delayed recall stays canceled after deadline");
            }
            tabs->setCurrentIndex(0); app.processEvents();
            if (!capture.isEmpty()) check(window.grab().save(capture), "save workspace capture");
        }
        // The controller is a direct MainWindow child and may die before the reparented lists.
        delete window.findChild<PresetEditor *>();
        if (lists) {
            if (auto *library = lists->widget(0)->findChild<QTreeWidget *>())
                library->setCurrentItem(nullptr);
        }
        app.processEvents();
        window.hide();
    }
    // An opened project may put another layer at the index shown: the inspector follows the layer, not the index
    if (selection) {
        engine.newProject();
        const QString solid = QStringLiteral(TEST_DIR) + "/../isf/generators/SolidColor.fs";
        engine.addViewport("Front", QSize(640, 360));
        for (const char *name : {"Under", "Over"}) engine.setLayerIsf(engine.addLayer(name), solid, &error);
        QTemporaryDir dir;
        const QString project = dir.path() + "/reopen.nyxmap";
        check(engine.saveProject(project, {}, &error), "save project to reopen");
        MainWindow window(&engine); window.setAutosaveEnabled(false); window.setQuiet(true);
        window.show(); app.processEvents();
        check(window.openProject(project, false), "reopen project");
        app.processEvents();
        LayerInspector *inspector = nullptr;
        for (LayerInspector *candidate : window.findChildren<LayerInspector *>())
            if (candidate->objectName() != "viewportInspector") inspector = candidate;
        check(inspector && inspector->layerIndex() >= 0 &&
                  inspector->layerId() == engine.layerId(inspector->layerIndex()),
              "inspector edits the layer it shows after a project is opened");
        if (auto *opacity = inspector ? inspector->pinnedHeader()->findChild<SliderField *>("inspectorOpacity") : nullptr) {
            emit opacity->valueEdited(30);
            check(std::abs(engine.parameterValue(engine.layerId(inspector->layerIndex()), "opacity").toDouble() - .3) < 1e-6,
                  "inspector edit after opening a project reaches the layer");
        }
        window.hide();
    }
    // A multiple selection: the inspector's edits, the list's opacity bars and Paste Attributes reach all of it
    if (selection) {
        engine.newProject();
        const QString solid = QStringLiteral(TEST_DIR) + "/../isf/generators/SolidColor.fs";
        QList<quint64> ids;
        for (const char *name : {"A", "B", "C"}) {
            const int i = engine.addLayer(name);
            engine.setLayerIsf(i, solid, &error);
            ids << engine.layerId(i);
        }
        MainWindow window(&engine); window.setAutosaveEnabled(false); window.setQuiet(true);
        window.show(); app.processEvents();
        auto *table = qobject_cast<QTableWidget *>(window.findChild<LayerTable *>()->table());
        auto *undo = window.findChild<QUndoStack *>();
        LayerInspector *inspector = nullptr;
        for (LayerInspector *candidate : window.findChildren<LayerInspector *>())
            if (candidate->objectName() != "viewportInspector") inspector = candidate;
        auto opacityOf = [&](quint64 id) { return engine.parameterValue(id, "opacity").toDouble(); };
        check(table && undo && inspector, "layer list, undo stack and inspector present");
        if (table) { // the filter buttons: generators are ISF; none of the others is 3D or audio
            auto *list = window.findChild<LayerTable *>();
            auto *pill3d = list->findChild<QToolButton *>("layerPill3D"), *pillVideo = list->findChild<QToolButton *>("layerPillVideo"), *pillIsf = list->findChild<QToolButton *>("layerPillISF"),
                 *pillAll = list->findChild<QToolButton *>("layerPillAll");
            check(pill3d && pillVideo && pillIsf && pillAll, "the layer list has All, Video, ISF, 3D and Audio buttons");
            if (pill3d && pillVideo && pillIsf && pillAll) {
                // The kinds add up: All takes them all away, then 3D alone shows no generator (a video kind)
                pillAll->click(); app.processEvents();
                pill3d->click(); app.processEvents();
                bool anyGenerator = false;
                for (int r = 0; r < table->rowCount(); ++r) anyGenerator |= !table->isRowHidden(r) && engine.layer(r)->type == SourceType::Isf;
                check(!anyGenerator, "3D alone shows no generator");
                pillVideo->click(); app.processEvents(); // added to 3D: no generator either
                bool generatorShown = false;
                for (int r = 0; r < table->rowCount(); ++r) generatorShown |= !table->isRowHidden(r) && engine.layer(r)->type == SourceType::Isf;
                check(!generatorShown, "Video added to 3D shows no generator");
                pillIsf->click(); app.processEvents(); // added
                for (int r = 0; r < table->rowCount(); ++r) generatorShown |= !table->isRowHidden(r) && engine.layer(r)->type == SourceType::Isf;
                check(generatorShown, "ISF added shows the generators");
                pillAll->click(); app.processEvents(); // not all three: All selects them all
                // The fixtures have a tab of their own after the layers; the layers have no Light button any more
                auto *fixtures = window.findChild<QWidget *>("fixturePanel");
                auto *fixtureTabs = window.findChild<QTabWidget *>("workspaceLeftTabs");
                check(!list->findChild<QToolButton *>("layerPillLight"), "the layers' filters have no Light button");
                check(fixtures && fixtureTabs && fixtureTabs->tabText(fixtureTabs->indexOf(fixtures)) == "Fixtures" &&
                          fixtureTabs->indexOf(fixtures) == fixtureTabs->indexOf(list) + 1,
                      "the Fixtures tab follows the Layers tab");
                check(pillAll->isChecked(), "All is still on the layers' filters");
            }
            check(window.findChild<QToolButton *>("stopAllButton") != nullptr, "STOP ALL is a button of the bar at the bottom");
            auto *fixturePicker = window.findChild<QComboBox *>("fixturePicker");
            check(fixturePicker != nullptr, "the Inspector has a menu of the fixtures");
        }
        if (const QString captures = qEnvironmentVariable("NYXMAP_UI_CAPTURE_DIR"); !captures.isEmpty() && table) {
            theme::applyToApplication(app); // as the application looks
            table->setCurrentCell(0, 4);
            table->selectRow(0); // a selected row: its S keeps its own colour
            app.processEvents();
            window.findChild<LayerTable *>()->grab().save(captures + "/layer-list.png");
        }
        if (table && undo && inspector) {
            const int a = engine.indexOfId(ids[0]), b = engine.indexOfId(ids[1]), c = engine.indexOfId(ids[2]);
            table->clearSelection();
            table->setCurrentCell(a, 4);
            table->selectionModel()->select(table->model()->index(c, 0),
                                            QItemSelectionModel::Select | QItemSelectionModel::Rows);
            app.processEvents();
            check(inspector->coTargets() == QList<quint64>{ids[2]}, "inspector knows the other selected layer");
            // In the header pinned above the inspector's scroll area
            auto *note = inspector->pinnedHeader()->findChild<QLabel *>("multiSelectionNote");
            check(note && note->isVisible(), "inspector says the edit applies to the whole selection");
            auto *sourceSpace = inspector->pinnedHeader()->findChild<QComboBox *>("sourceColorSpace"); // pinned under the opacity
            check(sourceSpace && sourceSpace->findData("displayp3") >= 0, "source interpretation control is present");
            if (sourceSpace) {
                const int p3 = sourceSpace->findData("displayp3");
                sourceSpace->setCurrentIndex(p3);
                QMetaObject::invokeMethod(sourceSpace, "activated", Qt::DirectConnection, Q_ARG(int, p3));
                check(engine.parameterValue(ids[0], "source/color_space") == "displayp3" &&
                      engine.parameterValue(ids[2], "source/color_space") == "displayp3" &&
                      engine.parameterValue(ids[1], "source/color_space") == "auto",
                      "source declaration reaches the selection only");
                undo->undo();
                check(engine.parameterValue(ids[0], "source/color_space") == "auto" &&
                      engine.parameterValue(ids[2], "source/color_space") == "auto", "one Undo restores source interpretation");
                app.processEvents();
                undo->clear(); // the next scenario starts with no redo branch
            }
            auto *opacity = inspector->pinnedHeader()->findChild<SliderField *>("inspectorOpacity");
            check(opacity != nullptr, "inspector opacity field present");
            if (opacity) {
                const int steps = undo->count();
                emit opacity->valueEdited(40);
                check(std::abs(opacityOf(ids[0]) - .4) < 1e-6 && std::abs(opacityOf(ids[2]) - .4) < 1e-6,
                      "inspector opacity edit reaches every selected layer");
                check(std::abs(opacityOf(ids[1]) - 1) < 1e-6, "an unselected layer keeps its value");
                check(undo->count() == steps + 1, "one undo step for the whole selection");
                undo->undo();
                check(std::abs(opacityOf(ids[0]) - 1) < 1e-6 && std::abs(opacityOf(ids[2]) - 1) < 1e-6,
                      "undo restores every selected layer");
            }
            // The list's own opacity bar on a selected row
            if (auto *cell = table->cellWidget(c, 6); auto *bar = cell ? cell->findChild<SliderField *>() : nullptr) {
                emit bar->valueEdited(25);
                check(std::abs(opacityOf(ids[0]) - .25) < 1e-6 && std::abs(opacityOf(ids[2]) - .25) < 1e-6,
                      "list opacity bar of a selected row sets the whole selection");
                undo->undo();
            } else {
                check(false, "list opacity bar is the application's SliderField");
            }
            // Paste Attributes onto the selection: B's compositing copied onto A and C
            engine.setParameter(ids[1], "opacity", .6);
            QAction *copy = nullptr, *pasteAll = nullptr;
            for (QAction *act : window.findChildren<QAction *>()) {
                if (act->text() == "Copy Attributes") copy = act;
                if (act->text() == "Paste All Attributes") pasteAll = act;
            }
            check(copy && pasteAll, "Copy / Paste All Attributes actions present");
            if (copy && pasteAll) {
                table->clearSelection();
                table->setCurrentCell(b, 4); app.processEvents();
                copy->trigger();
                table->clearSelection();
                table->setCurrentCell(a, 4);
                table->selectionModel()->select(table->model()->index(c, 0),
                                                QItemSelectionModel::Select | QItemSelectionModel::Rows);
                app.processEvents();
                pasteAll->trigger();
                check(std::abs(opacityOf(ids[0]) - .6) < 1e-6 && std::abs(opacityOf(ids[2]) - .6) < 1e-6,
                      "paste reaches every selected layer");
            }
            // Deselecting: Cmd / Ctrl + click on the current row moves the current one to the row still selected,
            // and an empty selection survives the list refreshing
            table->clearSelection();
            table->setCurrentCell(a, 4);
            table->selectionModel()->select(table->model()->index(c, 0),
                                            QItemSelectionModel::Select | QItemSelectionModel::Rows);
            table->selectionModel()->select(table->model()->index(a, 0),
                                            QItemSelectionModel::Deselect | QItemSelectionModel::Rows);
            app.processEvents();
            check(table->currentRow() == c, "deselecting the current row makes the selected one current");
            table->selectionModel()->select(table->model()->index(c, 0),
                                            QItemSelectionModel::Deselect | QItemSelectionModel::Rows);
            app.processEvents();
            check(table->currentRow() == -1, "deselecting the last row leaves no current layer");
            emit engine.layersChanged();
            app.processEvents();
            check(table->currentRow() == -1 && table->selectionModel()->selectedRows().isEmpty(),
                  "a deselected list stays empty after a refresh");
            table->setCurrentCell(engine.indexOfId(ids[0]), 4);
            table->selectionModel()->select(table->model()->index(engine.indexOfId(ids[2]), 0),
                                            QItemSelectionModel::Select | QItemSelectionModel::Rows);
            const auto inserted = engine.layerId(engine.addLayer("Inserted ahead of selection", engine.indexOfId(ids[2])));
            app.processEvents();
            check(engine.layerId(table->currentRow()) == ids[0] && inspector->layerId() == ids[0] &&
                      inspector->coTargets() == QList<quint64>{ids[2]},
                  "inserting a layer preserves both selected IDs and the inspector target");
            engine.moveLayer(engine.indexOfId(ids[2]), engine.indexOfId(ids[0]));
            app.processEvents();
            check(engine.layerId(table->currentRow()) == ids[0] && inspector->coTargets() == QList<quint64>{ids[2]},
                  "reordering layers preserves the primary and secondary selection");
            engine.removeLayer(engine.indexOfId(inserted));
            const QJsonObject removed = engine.layerJson(engine.indexOfId(ids[0]));
            engine.removeLayer(engine.indexOfId(ids[0]));
            app.processEvents();
            check(engine.layerId(table->currentRow()) == ids[2] && inspector->layerId() == ids[2],
                  "deleting the current layer promotes a surviving selected layer");
            engine.insertLayerJson(engine.layerCount(), removed);
            // Viewports: several selected in their list, pasted onto together and edited together
            auto *tabs = window.findChild<QTabWidget *>("mainInspectorTabs");
            auto *viewportList = window.findChild<QListWidget *>("viewportList");
            auto *viewportInspector = window.findChild<LayerInspector *>("viewportInspector");
            const quint64 v1 = engine.layerId(engine.addViewport("V1")), v2 = engine.layerId(engine.addViewport("V2")),
                          v3 = engine.layerId(engine.addViewport("V3"));
            if (tabs) tabs->setCurrentIndex(1); // the Viewports tab
            app.processEvents();
            check(viewportList && viewportList->selectionMode() == QAbstractItemView::ExtendedSelection,
                  "viewport list takes a multiple selection");
            if (tabs && viewportList && viewportInspector && copy && pasteAll) {
                auto itemOf = [&](quint64 id) -> QListWidgetItem * {
                    for (int k = 0; k < viewportList->count(); ++k)
                        if (viewportList->item(k)->data(Qt::UserRole).toULongLong() == id) return viewportList->item(k);
                    return nullptr;
                };
                engine.setParameter(v1, "opacity", .3);
                viewportList->setCurrentItem(itemOf(v1)); app.processEvents();
                copy->trigger();
                viewportList->setCurrentItem(itemOf(v2));
                if (QListWidgetItem *item = itemOf(v3)) item->setSelected(true);
                app.processEvents();
                check(viewportInspector->coTargets() == QList<quint64>{v3}, "viewport inspector knows the selection");
                pasteAll->trigger();
                check(std::abs(opacityOf(v2) - .3) < 1e-6 && std::abs(opacityOf(v3) - .3) < 1e-6,
                      "paste reaches every selected viewport");
                if (auto *vo = viewportInspector->pinnedHeader()->findChild<SliderField *>("inspectorOpacity")) {
                    emit vo->valueEdited(70);
                    check(std::abs(opacityOf(v2) - .7) < 1e-6 && std::abs(opacityOf(v3) - .7) < 1e-6 &&
                              std::abs(opacityOf(v1) - .3) < 1e-6,
                          "viewport inspector edit reaches every selected viewport only");
                }
                emit table->cellClicked(table->currentRow(), 4);
                check(tabs->currentIndex() == 0 && inspector->layerId() == ids[2],
                      "clicking the already-selected layer returns from the Viewports inspector");
            }
        }
        window.hide();
    }
    engine.shutdown();
    return failures ? 1 : 0;
}
