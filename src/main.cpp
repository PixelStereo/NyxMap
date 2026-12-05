#include "Engine.h"
#include "AppConsole.h"
#include "MiddleDragPan.h"
#include "EnduranceLogger.h"
#include "MainWindow.h"
#include "NetVideo.h"
#include "NyxMapVersion.h"
#include "Permissions.h"
#include "WebPageQt.h"
#include "Widgets.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QApplication>
#include <QIcon>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

#ifdef NYXMAP_CHECK_QT_MULTIMEDIA
#include <QMediaPlayer>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoSink>
#endif

#ifdef Q_OS_MACOS
#include "MacPresentation.h"
#endif

static std::atomic<bool> s_quitDone{false}; // set once quitting is over (the watchdog below)

// What Qt and the libraries warn about is kept for the Console, then goes where it went (the terminal)
static QtMessageHandler s_previousMessageHandler = nullptr;
static void consoleMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg)
        AppConsole::instance().add(type == QtWarningMsg ? AppConsole::Warning : AppConsole::Error, QStringLiteral("Qt"), message);
    if (s_previousMessageHandler) s_previousMessageHandler(type, context, message);
}

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    s_previousMessageHandler = qInstallMessageHandler(consoleMessageHandler);
    ignoreWheelOnFields(&app); // the trackpad scrolls the panels, it never changes a value
    QApplication::setApplicationName("NyxMap");
    QApplication::setOrganizationName("NyxMap");
    QApplication::setApplicationVersion(NYXMAP_VERSION);
    QApplication::setApplicationDisplayName(NYXMAP_APP_NAME);
#ifdef Q_OS_MACOS
    app.setWindowIcon(QIcon(QStringLiteral(":/branding/nyxmap-app.png")));
#else
    app.setWindowIcon(QIcon(QStringLiteral(":/branding/nyxmap.png")));
#endif
    theme::applyToApplication(app);
    MiddleDragPan::install(&app); // the middle button pans any scrolling area

    QCommandLineParser cli;
    cli.setApplicationDescription("NyxMap — multi-layer video mapping, FFmpeg playback, ISF shaders");
    cli.addHelpOption();
    cli.addVersionOption();
    QCommandLineOption renderOpt("render", "Render the project headless and save the output as PNG.", "output.png");
    QCommandLineOption framesOpt("frames", "Number of frames to render before capture (with --render).", "n", "30");
    QCommandLineOption shotOpt("screenshot", "Capture the main window, then quit (tests).", "capture.png");
    QCommandLineOption enduranceOpt("endurance-csv", "Write 1 Hz frame/resource metrics and deadline events to a CSV and JSONL pair.", "session.csv");
    QCommandLineOption viewportsOpt("viewports", "With --render: also save each viewport's picture, next to the output (<output>-viewport-<n>.png).");
    QCommandLineOption guideOpt("guide", "With --render: the blend guide on every viewport (1 pattern, 2 white, 3 grey, 4 black).", "mode");
    QCommandLineOption strictOpt("strict", "With --render: a layer or effect in error fails the render (exit code 4).");
    // A show played headless: its startup sequence, for a time, a numbered picture every so often (a preview to make a
    // video of, with its soundtrack: the pictures' times are those of the show)
    QCommandLineOption playOpt("play", "With --render: play the project's startup sequence, as when it is opened (its sound on a silent device).");
    QCommandLineOption secondsOpt("seconds", "With --render: render for this many seconds instead of a number of frames.", "s");
    QCommandLineOption everyOpt("every", "With --render: also save a picture every s seconds, numbered in place of the #### "
                                         "of the output's name (out/frame-####.jpg).", "s");
    cli.addOption(renderOpt);
    cli.addOption(viewportsOpt);
    cli.addOption(guideOpt);
    cli.addOption(strictOpt);
    cli.addOption(framesOpt);
    cli.addOption(playOpt);
    cli.addOption(secondsOpt);
    cli.addOption(everyOpt);
    cli.addOption(shotOpt);
    cli.addOption(enduranceOpt);
    QCommandLineOption libsOpt("check-libraries", "Load the NDI and OMT libraries as publishing does, print where they "
                                                  "were found, then quit (exit code 5 if one does not load).");
    cli.addOption(libsOpt);
#ifdef NYXMAP_CHECK_QT_MULTIMEDIA
    QCommandLineOption multimediaOpt("check-qt-multimedia", "Decode a video frame with Qt Multimedia.", "video");
    cli.addOption(multimediaOpt);
#endif
    cli.addPositionalArgument("project", ".nyxmap project to open");
    // --render exit codes: 0 rendered, 1 no graphics API, 2 output not written, 3 project not loaded,
    // 4 a layer or an effect in error (--strict)
    cli.process(app);
    const QString project = cli.positionalArguments().value(0);

    // The packages ship NDI and OMT: their smoke test checks that both load from where they were put
    if (cli.isSet(libsOpt)) {
        const QString defaultRuntimePath;
        const ndi::Lib &n = ndi::lib(defaultRuntimePath);
        const omt::Lib &o = omt::lib(defaultRuntimePath);
        std::printf("NDI: %s\nOMT: %s\n", qPrintable(n.ok ? n.path : n.error), qPrintable(o.ok ? o.path : o.error));
        return n.ok && o.ok ? 0 : 5;
    }

#ifdef NYXMAP_CHECK_QT_MULTIMEDIA
    if (cli.isSet(multimediaOpt)) {
        QVideoSink sink;
        QMediaPlayer player;
        QObject::connect(&sink, &QVideoSink::videoFrameChanged, &app, [&](const QVideoFrame &frame) {
            if (frame.isValid()) {
                std::puts("Qt Multimedia decoded a video frame");
                app.exit(0);
            }
        });
        QObject::connect(&player, &QMediaPlayer::errorOccurred, &app, [&](QMediaPlayer::Error, const QString &error) {
            std::fprintf(stderr, "Qt Multimedia: %s\n", qPrintable(error));
            app.exit(6);
        });
        QTimer::singleShot(15000, &app, [&] {
            std::fputs("Qt Multimedia: no video frame within 15 seconds\n", stderr);
            app.exit(6);
        });
        QTimer::singleShot(0, &app, [&] {
            player.setVideoSink(&sink);
            player.setSource(QUrl::fromLocalFile(cli.value(multimediaOpt)));
            player.play();
        });
        return app.exec();
    }
#endif

    registerWebPages(); // the Web Page generator's browser (Qt WebEngine), before any project is opened

    Engine engine;
    QString err;
    if (!engine.initialize(&err)) {
        if (cli.isSet(renderOpt)) {
            qCritical("%s", qPrintable(err));
            return 1;
        }
        QMessageBox::critical(nullptr, "NyxMap", QStringLiteral("Could not initialize the engine:\n") + err);
        return 1;
    }

    // Headless mode: render N frames and write the output (automated tests, project checking).
    if (cli.isSet(renderOpt)) {
        if (!project.isEmpty()) {
            QString perr;
            if (!engine.loadProject(project, nullptr, &perr)) {
                qCritical("Project not loaded: %s", qPrintable(perr.isEmpty() ? project : perr));
                engine.shutdown();
                return 3;
            }
            if (!perr.isEmpty()) qWarning("%s", qPrintable(perr)); // loaded, with warnings (missing media…)
        }
        if (cli.isSet(playOpt)) {
            // The sound goes through a silent device: heard by the analysis (audio interactions, ISF audio inputs) and
            // played on its own clock, as in the app, without a sound card
            QString aerr;
            if (!engine.startAudio(QString(), &aerr, true)) qWarning("Audio not started: %s", qPrintable(aerr));
            engine.sequencer().playStartup();
        }
        if (cli.isSet(guideOpt)) engine.setBlendGuide(0, cli.value(guideOpt).toInt(), false, true);
        const int frames = qMax(1, cli.value(framesOpt).toInt());
        const double seconds = cli.value(secondsOpt).toDouble(), every = cli.value(everyOpt).toDouble();
        const QString pattern = cli.value(renderOpt);
        QElapsedTimer run;
        run.start();
        int shots = 0;
        for (int i = 0; seconds > 0 ? run.elapsed() < seconds * 1000 : i < frames; ++i) {
            engine.renderFrame();
            QCoreApplication::processEvents(); // what the show does on the engine's thread (GO, recalls): as the app
            if (every > 0 && run.elapsed() >= shots * every * 1000) {
                const QString name = QString(pattern).replace(QStringLiteral("####"), QStringLiteral("%1").arg(shots + 1, 4, 10, QLatin1Char('0')));
                if (!engine.grabOutput().save(name)) qWarning("Picture not written: %s", qPrintable(name));
                ++shots;
                continue; // a picture takes its time: no wait
            }
            QThread::msleep(seconds > 0 ? 4 : 16);
        }
        bool layerErrors = false;
        for (int i = 0; i < engine.layerCount(); ++i) {
            Layer *l = engine.layer(i);
            if (!l->error.isEmpty()) {
                qWarning("Layer %s: %s", qPrintable(l->name), qPrintable(l->error));
                layerErrors = true;
            }
            for (auto &fx : l->effects)
                if (!fx->error().isEmpty()) {
                    qWarning("FX %s: %s", qPrintable(fx->name()), qPrintable(fx->error()));
                    layerErrors = true;
                }
        }
        for (int v : engine.viewports()) {
            const quint64 id = engine.layerId(v);
            for (int k = 0; k < kPublishKindCount; ++k) {
                const PublishState st = engine.publishState(id, PublishKind(k));
                if (st.level != PublishState::Off)
                    qInfo("Publishing %s %s: %s (receivers: %d)", qPrintable(engine.layer(v)->name),
                          qPrintable(publishKindName(PublishKind(k))), qPrintable(st.text), st.receivers);
            }
        }
        const QString lastName = QString(pattern).replace(QStringLiteral("####"), QStringLiteral("last"));
        if (cli.isSet(viewportsOpt)) {
            const QFileInfo out(lastName);
            int n = 0;
            for (int v : engine.viewports()) {
                const QString name = out.path() + QLatin1Char('/') + out.completeBaseName() + QStringLiteral("-viewport-%1.").arg(++n) + out.suffix();
                if (!engine.grabViewport(engine.layerId(v)).save(name)) qWarning("Picture not written: %s", qPrintable(name));
            }
        }
        const bool ok = engine.grabOutput().save(lastName);
        engine.shutdown();
        if (!ok) {
            qCritical("Output not written: %s", qPrintable(cli.value(renderOpt)));
            return 2;
        }
        return layerErrors && cli.isSet(strictOpt) ? 4 : 0;
    }

    // GUI: rendering runs in its own thread, independent of the UI. The system asks for the camera and local network
    // access first, before the media bin looks for NDI and OMT sources.
    requestSystemPermissions();
#ifdef Q_OS_MACOS
    macKeepLiveOutputActive();
#endif
    engine.start();
    // Start before any project-open or recovery dialog: a modal prompt must not
    // prevent telemetry from recording the show startup and subsequent events.
    EnduranceLogger endurance;
    if (cli.isSet(enduranceOpt)) {
        QString logError;
        if (!endurance.start(engine, cli.value(enduranceOpt), &logError))
            qWarning("NyxMap endurance recorder: %s", qPrintable(logError));
    }

    int rc;
    {
        MainWindow w(&engine);
        w.show();
        if (cli.isSet(shotOpt)) {
            w.setAutosaveEnabled(false);
            w.setQuiet(true);
        }
        const bool restored = !cli.isSet(shotOpt) && w.offerRecovery();
        // A project given to open after a session was restored: the restored session is not dropped silently —
        // the same project stays as restored; another one asks first whether to save the session
        if (!project.isEmpty()) {
            const auto same = [](const QString &a, const QString &b) {
                const QString ca = QFileInfo(a).canonicalFilePath(), cb = QFileInfo(b).canonicalFilePath();
                return !ca.isEmpty() && ca == cb;
            };
            if (!restored) w.openProject(project);
            else if (!same(project, engine.projectPath()) && w.maybeSave()) w.openProject(project);
        } else if (!restored && !cli.isSet(shotOpt)) {
            w.openStartupProject(); // the one chosen in Settings ▸ Interface, else stays empty
        }
        if (cli.isSet(shotOpt)) {
            QTimer::singleShot(2500, &w, [&w, &cli, &shotOpt] {
                w.grab().save(cli.value(shotOpt));
                QCoreApplication::exit(0); // no "Save?" dialog
            });
        }
        rc = app.exec();
        // Quitting: the windows, the render thread and the decoders stop below. A last resort if that never ends
        // (a driver or a screen that does not answer): after 10 s the process ends anyway, instead of staying hung
        // with no window left. Its project is already saved (or was declined) by then.
        std::thread([] {
            for (int k = 0; k < 100 && !s_quitDone.load(); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (s_quitDone.load()) return;
            std::fprintf(stderr, "NyxMap: quitting took more than 10 s, the process ends now\n");
            std::_Exit(3);
        }).detach();
    }
    endurance.stop();
    engine.shutdown();
    s_quitDone = true;
    return rc;
}
