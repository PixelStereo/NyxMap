// The show workspace as a user sees it, with a show in it: layers, snapshots, presets, timelines and a sequence with a group.
// NYXMAP_TEST_SHOTS=<dir> saves a picture of each tab (look-<tab>.png); without it, only the structure is checked.
#include "Engine.h"
#include "MainWindow.h"
#include "Widgets.h"
#include <QApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QSettings>
#include <QTabBar>
#include <QTableWidget>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QTemporaryDir>
#include <cstdio>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    app.setOrganizationName("NyxMapTests");
    app.setApplicationName("ShowLook");
    theme::applyToApplication(app);
    int failures = 0;
    auto check = [&](bool ok, const char *reason) { if (!ok) { ++failures; std::printf("FAIL show_look_ui: %s\n", reason); } };

    Engine engine;
    QString error;
    if (!engine.initialize(&error)) return 1;
    engine.newProject();
    const quint64 facade = engine.layerId(engine.addLayer(QStringLiteral("Facade")));
    const quint64 clouds = engine.layerId(engine.addLayer(QStringLiteral("Clouds")));
    engine.setParameter(facade, QStringLiteral("opacity"), 0.8);
    engine.setParameter(clouds, QStringLiteral("opacity"), 0.4);

    auto snapshot = [&](const QString &name, double fade) {
        Engine::Snapshot s;
        s.name = name;
        s.fade = fade;
        s.layers = engine.captureLayers(true);
        return engine.snapshot(engine.addSnapshot(s)).id;
    };
    const quint64 preshow = snapshot(QStringLiteral("Preshow"), 3);
    const quint64 storm = snapshot(QStringLiteral("Storm"), 3);
    const quint64 calm = snapshot(QStringLiteral("Calm after"), 6);
    const quint64 blackout = snapshot(QStringLiteral("Blackout"), 1);
    auto preset = [&](const QString &name, double fade, double value) {
        Engine::Preset p;
        p.name = name;
        p.fade = fade;
        p.values.push_back({facade, QStringLiteral("opacity"), value, -1, {}, 0});
        return engine.preset(engine.addPreset(p)).id;
    };
    const quint64 flash = preset(QStringLiteral("Lightning flash"), 0.5, 1.0);
    preset(QStringLiteral("Strobe A"), 0.1, 0.9);
    preset(QStringLiteral("Strobe B"), 0.1, 0.7);
    Animation rain;
    rain.name = ss(QStringLiteral("Rain loop"));
    rain.duration = 32;
    const quint64 rainId = engine.animation(engine.addAnimation(rain)).id;

    Sequencer::Sequence act;
    act.name = ss(QStringLiteral("Act II — Storm"));
    act.steps.resize(4);
    act.steps[0].snapshot = preshow;
    act.steps[0].description = ss(QStringLiteral("House to half — preshow look"));
    act.steps[1].description = ss(QStringLiteral("Storm builds"));
    {
        Sequencer::Step a, b;
        a.timeline = rainId;
        a.description = ss(QStringLiteral("Rain loop starts"));
        b.snapshot = storm;
        b.preWait = 1.5;
        b.fade.seconds = 9;
        b.fade.mode = StepFade::Mode::Scale;
        b.description = ss(QStringLiteral("Storm creeps in slowly"));
        act.steps[1].actions = {a, b};
    }
    act.steps[2].preset = flash;
    act.steps[2].postWait = 0.5;
    act.steps[2].next = Sequencer::Continue::AutoFollow;
    act.steps[2].description = ss(QStringLiteral("First lightning"));
    act.steps[3].snapshot = storm;
    act.steps[3].description = ss(QStringLiteral("The storm breaks"));
    act.steps[3].fade.seconds = 12;
    act.steps[3].fade.mode = StepFade::Mode::Scale;
    act.steps[3].fade.modeSet = true;
    engine.sequencer().setCurrent(engine.sequencer().add(act));
    (void) calm;
    (void) blackout;

    MainWindow window(&engine);
    window.setQuiet(true);
    window.setAutosaveEnabled(false);
    window.resize(1600, 1000);
    window.show();
    QApplication::processEvents();
    auto *tabs = window.findChild<QTabBar *>("showWorkspaceTabs");
    check(tabs && tabs->count() == 2, "the two workspace tabs");
    if (!tabs) return 1;
    // The picture is of the bottom workspace alone, on its own at the width of a show window (the offscreen screen is smaller)
    auto *workspace = window.findChild<QWidget *>("showWorkspace");
    check(workspace != nullptr, "the show workspace");
    if (!workspace) return 1;
    workspace->setParent(nullptr);
    workspace->resize(1600, 620);
    workspace->show();
    QApplication::processEvents();
    const char *names[] = {"sequences", "library", "timelines"};
    for (int tab = 0; tab < 3; ++tab) {
        tabs->setCurrentIndex(tab);
        QApplication::processEvents();
        if (tab == 1) // a row chosen, as a user does
            if (auto *list = workspace->findChild<QTreeWidget *>("snapshotList"); list && list->topLevelItemCount() > 0) {
                list->setCurrentItem(list->topLevelItem(1 < list->topLevelItemCount() ? 1 : 0));
                QApplication::processEvents();
            }
        if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty())
            workspace->grab().save(QString::fromLocal8Bit(shots) + QStringLiteral("/look-%1.png").arg(names[tab]));
        if (tab == 1) { // a value chosen in the sheet of the snapshot: its editor comes forward, in the inspector
            if (auto *values = workspace->findChild<QTreeWidget *>("snapshotValues")) {
                QTreeWidgetItem *chosen = nullptr;
                for (QTreeWidgetItemIterator it(values); *it && !chosen; ++it)
                    if ((*it)->childCount() == 0 && (*it)->data(0, Qt::UserRole + 1).isValid()) chosen = *it;
                if (chosen) {
                    for (QTreeWidgetItem *p = chosen->parent(); p; p = p->parent()) p->setExpanded(true);
                    values->setCurrentItem(chosen);
                    QApplication::processEvents();
                    if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty())
                        workspace->grab().save(QString::fromLocal8Bit(shots) + QStringLiteral("/look-library-value.png"));
                }
            }
            // The timing of the same snapshot, the other tab of the inspector
            if (auto *inspectorTabs = workspace->findChild<QTabBar *>("stepInspectorTabs")) {
                inspectorTabs->setCurrentIndex(0);
                QApplication::processEvents();
                if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty())
                    workspace->grab().save(QString::fromLocal8Bit(shots) + QStringLiteral("/look-library-timing.png"));
            }
        }
    }
    tabs->setCurrentIndex(0);
    // A step played, one standing by, and one fading: the states a row shows
    engine.sequencer().go();
    engine.sequencer().advance(0.4);
    QApplication::processEvents();
    if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty())
        workspace->grab().save(QString::fromLocal8Bit(shots) + QStringLiteral("/look-sequences-playing.png"));
    auto *steps = workspace->findChild<QTableWidget *>("sequenceSteps");
    check(steps && steps->rowCount() >= 5, "the sequence's steps are listed");
    if (steps) {
        steps->setCurrentCell(4, 1);
        QApplication::processEvents();
        if (const QByteArray shots = qgetenv("NYXMAP_TEST_SHOTS"); !shots.isEmpty())
            workspace->grab().save(QString::fromLocal8Bit(shots) + QStringLiteral("/look-sequences-step.png"));
    }
    engine.shutdown();
    return failures ? 1 : 0;
}
