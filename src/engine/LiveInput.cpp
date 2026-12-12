// Live inputs (LiveInput.h): cameras, screens and windows through Qt Multimedia, NDI, OMT and DeckLink through pxs-av, Syphon in LiveInputSyphon.mm, Spout in
// LiveInputSpout.cpp.
#include "LiveInput.h"
#include "DeckLink.h"
#include "NetVideo.h"
#include "Permissions.h"

#include <QColor>
#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QMetaObject>
#include <QMutex>
#include "AnnotatedMutex.h"
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QWindow>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <functional>
#include <thread>

#ifdef NYXMAP_HAS_CAMERA
#include <QCamera>
#include <QCameraDevice>
#include <QCameraFormat>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QVideoFrame>
#include <QVideoSink>
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QPermissions>
#include <QScreen>
#include <QScreenCapture>
#define NYXMAP_HAS_SCREEN_CAPTURE // Qt 6.5: the screens
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
#include <QCapturableWindow>
#include <QWindowCapture>
#define NYXMAP_HAS_WINDOW_CAPTURE // Qt 6.6: the other applications' windows
#endif
#endif

#ifdef NYXMAP_HAS_SPOUT
#include "SpoutInput.h"
#endif

#ifdef NYXMAP_HAS_SYPHON
std::vector<LiveInputInfo> listSyphonInputs();
std::unique_ptr<LiveInput> createSyphonInput(const QString &name, QString *err);
#endif

namespace {

QString part(const QString &uri, int k) { return uri.section(QLatin1Char(':'), k, k); }
QString rest(const QString &uri) { return uri.section(QLatin1Char(':'), 2); } // after "input:<kind>:"

// The newest frame, from a thread of its own, taken by the render thread
class LatestFrame
{
public:
    // `rows` of `stride` bytes, from the top row down; bgra: blue first (swapped to RGBA here). Stored bottom row first,
    // as the still images and the other textures are (Texture2D expects it), so a live picture is not upside down.
    void put(const uint8_t *data, int w, int h, int stride, bool bgra)
    {
        if (!data || w <= 0 || h <= 0) return;
        QMutexLocker lk(&m_mutex);
        m_rgba.resize(qsizetype(w) * h * 4);
        uchar *dst = reinterpret_cast<uchar *>(m_rgba.data());
        for (int y = 0; y < h; ++y) {
            const uint8_t *s = data + qsizetype(y) * stride;
            uchar *d = dst + qsizetype(h - 1 - y) * w * 4;
            if (!bgra) {
                std::memcpy(d, s, size_t(w) * 4);
            } else {
                for (int x = 0; x < w; ++x, s += 4, d += 4) {
                    d[0] = s[2];
                    d[1] = s[1];
                    d[2] = s[0];
                    d[3] = s[3];
                }
            }
        }
        m_w = w;
        m_h = h;
        m_fresh = true;
    }
    bool takeImage(QImage *out) // the same, as a picture (QRhi): RGBA, the first row the bottom
    {
        QMutexLocker lk(&m_mutex);
        if (!m_fresh) return false;
        m_fresh = false;
        *out = QImage(reinterpret_cast<const uchar *>(m_rgba.constData()), m_w, m_h, m_w * 4, QImage::Format_RGBA8888).copy();
        return true;
    }

private:
    Annotated<QMutex> m_mutex; // the camera thread writes, the render thread reads
    QByteArray m_rgba;
    int m_w = 0, m_h = 0;
    bool m_fresh = false;
};

// --- A solid color (tests)
class TestInput : public LiveInput
{
public:
    explicit TestInput(const QColor &c)
    {
        QImage img(64, 36, QImage::Format_RGBA8888);
        img.fill(c);
        m_frame.put(img.constBits(), img.width(), img.height(), int(img.bytesPerLine()), false);
    }
    bool takeFrame(QImage *image) override { return m_frame.takeImage(image); }

private:
    LatestFrame m_frame;
};

// --- NDI and OMT (pxs-av): pulled by a thread of its own
class NetInput : public LiveInput
{
public:
    using Open = std::function<std::unique_ptr<pxs::av::VideoReceiver>(std::string *error)>;
    // `open` runs in the input's thread: a library may take a while to make its receiver
    NetInput(Open open, const QString &transport) : m_transport(transport)
    {
        m_thread = std::thread([this, open = std::move(open)] { run(open); });
    }
    ~NetInput() override
    {
        m_quit = true;
        if (m_thread.joinable()) m_thread.join();
    }
    bool takeFrame(QImage *image) override { return m_frame.takeImage(image); }
    QString status() const override
    {
        QMutexLocker lk(&m_mutex);
        if (!m_error.isEmpty()) return m_error;
        return m_connected ? QString() : QStringLiteral("Waiting for the %1 source").arg(m_transport);
    }

private:
    void run(const Open &open)
    {
        using pxs::av::PixelFormat;
        std::string error;
        const auto receiver = open(&error);
        if (!receiver) {
            QMutexLocker lk(&m_mutex);
            m_error = QString::fromStdString(error);
            return;
        }
        while (!m_quit) {
            const pxs::av::VideoFrame *f = receiver->capture(100);
            if (!f) continue;
            const bool bgra = f->format == PixelFormat::Bgra || f->format == PixelFormat::Bgrx;
            if (!bgra && f->format != PixelFormat::Rgba && f->format != PixelFormat::Rgbx) continue;
            m_connected = true;
            m_frame.put(f->data, f->width, f->height, f->stride, bgra);
        }
    }
    const QString m_transport;
    mutable QMutex m_mutex; // m_error
    QString m_error;
    LatestFrame m_frame;
    std::atomic<bool> m_quit{false}, m_connected{false};
    std::thread m_thread;
};

// The sources on the network: one finder for the program's life per transport (it keeps listening), never destroyed
static std::vector<LiveInputInfo> netSources(pxs::av::Finder *finder, const QString &prefix, const QString &kind)
{
    std::vector<LiveInputInfo> out;
    if (!finder) return out;
    for (const pxs::av::Source &s : finder->sources()) {
        const QString id = QString::fromStdString(s.id);
        out.push_back({prefix + id, QString::fromStdString(s.name), kind});
    }
    return out;
}

std::vector<LiveInputInfo> ndiSources(const QString &folder)
{
    static pxs::av::Finder *finder = nullptr;
    static QMutex mutex;
    QMutexLocker lk(&mutex);
    if (!finder) finder = pxs::av::ndi::createFinder(loadOptions(folder)).release();
    return netSources(finder, QStringLiteral("input:ndi:"), QStringLiteral("NDI"));
}

std::vector<LiveInputInfo> omtSources(const QString &folder)
{
    static pxs::av::Finder *finder = nullptr;
    static QMutex mutex;
    QMutexLocker lk(&mutex);
    if (!finder) finder = pxs::av::omt::createFinder(loadOptions(folder)).release();
    return netSources(finder, QStringLiteral("input:omt:"), QStringLiteral("OMT"));
}

#ifdef NYXMAP_HAS_CAMERA
// The format a camera is opened in. Left to itself, the system may pick a square one (the cameras with Center
// Stage, the iPhone's Continuity Camera offer them): the whole picture is wanted, so a wide format (not square),
// at least 24 fps, as large as possible up to 4K, then the highest rate up to 60.
static QCameraFormat bestCameraFormat(const QCameraDevice &device)
{
    QCameraFormat best;
    double bestScore = -1;
    for (const QCameraFormat &f : device.videoFormats()) {
        const QSize s = f.resolution();
        if (s.isEmpty()) continue;
        const bool wide = double(s.width()) / double(s.height()) > 1.2;
        const double fps = std::min(double(f.maxFrameRate()), 60.0);
        const double area = std::min(double(s.width()) * double(s.height()), 3840.0 * 2160.0);
        const double score = (wide ? 1e15 : 0) + (fps >= 24 ? 1e14 : 0) + area * 100 + fps;
        if (score > bestScore) {
            bestScore = score;
            best = f;
        }
    }
    return best;
}

// --- A camera: Qt Multimedia, in the application's thread; each frame converted to RGBA there
class CameraInput : public LiveInput
{
public:
    explicit CameraInput(const QCameraDevice &device)
    {
        m_holder = new QObject;
        QObject *holder = m_holder;
        auto frame = m_frame;
        auto status = m_status;
        auto start = [holder, device, frame, status] {
            auto *camera = new QCamera(device, holder);
            const QCameraFormat format = bestCameraFormat(device);
            if (!format.isNull()) {
                camera->setCameraFormat(format);
                qInfo("Camera %s: %dx%d, %.0f fps", qPrintable(device.description()), format.resolution().width(),
                      format.resolution().height(), double(format.maxFrameRate()));
            }
            auto *session = new QMediaCaptureSession(holder);
            auto *sink = new QVideoSink(holder);
            session->setCamera(camera);
            session->setVideoSink(sink);
            QObject::connect(sink, &QVideoSink::videoFrameChanged, holder, [frame](const QVideoFrame &f) {
                const QImage img = f.toImage().convertToFormat(QImage::Format_RGBA8888);
                if (!img.isNull()) frame->put(img.constBits(), img.width(), img.height(), int(img.bytesPerLine()), false);
            });
            QObject::connect(camera, &QCamera::errorOccurred, holder, [status](QCamera::Error, const QString &e) {
                QMutexLocker lk(&status->mutex);
                status->text = e;
            });
            camera->start();
        };
        // Its objects live in the application's thread (the one with an event loop)
        QObject *app = QCoreApplication::instance();
        if (app) holder->moveToThread(app->thread());
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        if (app) {
            QMetaObject::invokeMethod(app, [holder, start, status] {
                QCameraPermission permission;
                switch (qApp->checkPermission(permission)) {
                case Qt::PermissionStatus::Granted: start(); break;
                case Qt::PermissionStatus::Undetermined:
                    qApp->requestPermission(permission, holder, [start, status](const QPermission &p) {
                        if (p.status() == Qt::PermissionStatus::Granted) start();
                        else {
                            QMutexLocker lk(&status->mutex);
                            status->text = QStringLiteral("Camera access refused (System Settings › Privacy)");
                        }
                    });
                    break;
                case Qt::PermissionStatus::Denied: {
                    QMutexLocker lk(&status->mutex);
                    status->text = QStringLiteral("Camera access refused (System Settings › Privacy)");
                    break;
                }
                }
            });
        }
#else
        if (app) QMetaObject::invokeMethod(app, start);
#endif
    }
    ~CameraInput() override { m_holder->deleteLater(); } // stopped and released in its own thread
    bool takeFrame(QImage *image) override { return m_frame->takeImage(image); }
    QString status() const override
    {
        QMutexLocker lk(&m_status->mutex);
        return m_status->text;
    }

private:
    struct Status {
        QMutex mutex;
        QString text;
    };
    QObject *m_holder;
    std::shared_ptr<LatestFrame> m_frame = std::make_shared<LatestFrame>();
    std::shared_ptr<Status> m_status = std::make_shared<Status>();
};
#endif

// --- DeckLink: the card's pictures, in whatever mode comes in; 4:2:2 made RGBA in the card's thread
class DeckLinkInput : public LiveInput
{
public:
    bool open(const QString &port, QString *err)
    {
        m_in = decklink::openInput(port, [this](const pxs::av::decklink::InputFrame &f) { receive(f.video); }, err);
        return bool(m_in);
    }
    bool takeFrame(QImage *image) override { return m_frame.takeImage(image); }
    QString status() const override
    {
        const auto status = m_in->status();
        if (status.signal) return {};
        const QString text = decklink::inputStatus(status);
        return status.receiving ? text : text + QStringLiteral(" — waiting for a signal");
    }

private:
    void receive(const pxs::av::VideoFrame &f) // the card's thread
    {
        if (!f.data || f.width <= 0 || f.height <= 0) return; // no signal: the last picture stays
        if (f.format == pxs::av::PixelFormat::Bgra) {
            m_frame.put(f.data, f.width, f.height, f.stride, true);
            return;
        }
        if (f.format != pxs::av::PixelFormat::Uyvy && f.format != pxs::av::PixelFormat::V210) return;
        m_rgba.resize(size_t(f.width) * size_t(f.height) * 4);
        const auto convert = f.format == pxs::av::PixelFormat::Uyvy ? pxs::av::uyvyToRgba : pxs::av::v210ToRgba;
        convert(f.data, f.stride, f.width, f.height, m_rgba.data(), f.width * 4);
        m_frame.put(m_rgba.data(), f.width, f.height, f.width * 4, false);
    }
    LatestFrame m_frame;
    std::vector<uint8_t> m_rgba; // the card's thread only
    std::unique_ptr<pxs::av::decklink::Input> m_in; // last: it goes first, and no frame comes after
};

#ifdef NYXMAP_HAS_SPOUT
// --- Spout: the sender's texture copied on the GPU, on QRhi's Direct3D 11 device, into a texture QRhi samples
class SpoutInput : public LiveInput
{
public:
    explicit SpoutInput(const QString &name) : m_name(name) {}
    QRhiTexture *takeTexture(QRhi *rhi, QSize *size, bool *flipped) override // QRhi (Direct3D 11)
    {
        if (!m_rhiReceive) m_rhiReceive = createSpoutReceiveRhi(m_name);
        QRhiTexture *t = m_rhiReceive->receive(rhi, size);
        if (t) m_seen = m_found = true;
        *flipped = true; // Direct3D's first row is the picture's top
        return t;
    }
    QString status() const override
    {
        if (!m_seen) return QStringLiteral("Waiting for the Spout sender \"%1\"").arg(m_name);
        return m_found ? QString() : QStringLiteral("Spout sender \"%1\" not found — its last picture kept").arg(m_name);
    }

private:
    QString m_name;
    std::unique_ptr<SpoutReceiveRhi> m_rhiReceive;
    std::atomic<bool> m_found{false}, m_seen{false};
};
#endif

#ifdef NYXMAP_HAS_SCREEN_CAPTURE
const QString kScreenPermission = QStringLiteral("Screen Recording permission needed: System Settings › Privacy & Security");

// The screens, by name (else by place, from 1)
std::vector<std::pair<QString, QScreen *>> screensById()
{
    std::vector<std::pair<QString, QScreen *>> out;
    if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance())) return out;
    const QList<QScreen *> screens = QGuiApplication::screens();
    for (int k = 0; k < screens.size(); ++k)
        out.push_back({screens[k]->name().isEmpty() ? QString::number(k + 1) : screens[k]->name(), screens[k]});
    return out;
}
#endif

#ifdef NYXMAP_HAS_WINDOW_CAPTURE
// NyxMap's own windows are not offered (a layer showing its own output window: a picture fed back into itself).
// Qt does not say whose a window is: by its title, NyxMap's (in the application's thread, its windows' titles too)
bool isOwnWindow(const QString &title)
{
    if (title.contains(QLatin1String("NyxMap"), Qt::CaseInsensitive)) return true;
    QCoreApplication *app = QCoreApplication::instance();
    if (qobject_cast<QGuiApplication *>(app) && QThread::currentThread() == app->thread())
        for (const QWindow *w : QGuiApplication::topLevelWindows())
            if (w->title() == title) return true;
    return false;
}

// The other applications' windows, by title: the same after a restart (a window's handle is not). Two of the same
// title: the second "<title> #2", in the system's order
std::vector<std::pair<QString, QCapturableWindow>> windowsById()
{
    std::vector<std::pair<QString, QCapturableWindow>> out;
    QHash<QString, int> seen;
    for (const QCapturableWindow &w : QWindowCapture::capturableWindows()) {
        const QString title = w.description().trimmed();
        if (title.isEmpty() || isOwnWindow(title)) continue;
        const int n = ++seen[title];
        out.push_back({n == 1 ? title : QStringLiteral("%1 #%2").arg(title).arg(n), w});
    }
    return out;
}
#endif

#ifdef NYXMAP_HAS_SCREEN_CAPTURE
// --- A screen or a window: Qt Multimedia, in the application's thread, as a camera. Looked for again every few
// seconds while it is not there (a window closed, a screen unplugged), the last picture kept meanwhile
class ScreenInput : public LiveInput
{
public:
    ScreenInput(bool window, const QString &id)
    {
        m_holder = new QObject;
        QObject *holder = m_holder;
        auto frame = m_frame;
        auto status = m_status;
        auto setStatus = [status](const QString &t) {
            QMutexLocker lk(&status->mutex);
            status->text = t;
        };
        auto start = [holder, window, id, frame, setStatus] {
            auto *session = new QMediaCaptureSession(holder);
            auto *sink = new QVideoSink(holder);
            session->setVideoSink(sink);
            QObject::connect(sink, &QVideoSink::videoFrameChanged, holder, [frame, setStatus](const QVideoFrame &f) {
                const QImage img = f.toImage().convertToFormat(QImage::Format_RGBA8888);
                if (img.isNull()) return;
                frame->put(img.constBits(), img.width(), img.height(), int(img.bytesPerLine()), false);
                setStatus(QString());
            });
            // An error: the permission (macOS) when it is missing, else what Qt says
            auto failed = [setStatus](const QString &e) { setStatus(screenCaptureAllowed(false) ? e : kScreenPermission); };
            std::function<bool()> attach; // found (again) and started; false: not there now
            if (!window) {
                auto *capture = new QScreenCapture(holder);
                session->setScreenCapture(capture);
                QObject::connect(capture, &QScreenCapture::errorOccurred, holder,
                                 [failed](QScreenCapture::Error, const QString &e) { failed(e); });
                attach = [capture, id, setStatus] {
                    if (capture->isActive()) return true;
                    for (const auto &s : screensById()) {
                        if (s.first != id) continue;
                        capture->setScreen(s.second);
                        capture->start();
                        return true;
                    }
                    setStatus(QStringLiteral("Screen \"%1\" not found").arg(id));
                    return false;
                };
            } else {
#ifdef NYXMAP_HAS_WINDOW_CAPTURE
                auto *capture = new QWindowCapture(holder);
                session->setWindowCapture(capture);
                QObject::connect(capture, &QWindowCapture::errorOccurred, holder,
                                 [failed](QWindowCapture::Error, const QString &e) { failed(e); });
                attach = [capture, id, setStatus] {
                    if (capture->isActive() && capture->window().isValid()) return true;
                    for (const auto &w : windowsById()) {
                        if (w.first != id) continue;
                        capture->setWindow(w.second);
                        capture->start();
                        return true;
                    }
                    setStatus(QStringLiteral("Window \"%1\" not found").arg(id));
                    return false;
                };
#endif
            }
            if (!attach) return;
            attach();
            auto *again = new QTimer(holder);
            again->setInterval(3000);
            QObject::connect(again, &QTimer::timeout, holder, attach);
            again->start();
        };
        QObject *app = QCoreApplication::instance();
        if (!app) return;
        holder->moveToThread(app->thread());
        QMetaObject::invokeMethod(app, [start, setStatus] {
            // macOS: asked once (the system's prompt); granted, it applies when NyxMap is opened again
            if (!screenCaptureAllowed(true)) setStatus(kScreenPermission);
            else start();
        });
    }
    ~ScreenInput() override { m_holder->deleteLater(); } // stopped and released in its own thread
    bool takeFrame(QImage *image) override { return m_frame->takeImage(image); }
    QString status() const override
    {
        QMutexLocker lk(&m_status->mutex);
        return m_status->text;
    }

private:
    struct Status {
        QMutex mutex;
        QString text;
    };
    QObject *m_holder;
    std::shared_ptr<LatestFrame> m_frame = std::make_shared<LatestFrame>();
    std::shared_ptr<Status> m_status = std::make_shared<Status>();
};
#endif

} // namespace

static const QString kInputsFolder = QStringLiteral("/NyxMap/Inputs/");

QString liveInputPath(const QString &uri) { return kInputsFolder + QString::fromLatin1(QUrl::toPercentEncoding(uri)); }

QString liveInputUriOfPath(const QString &path)
{
    const QString p = QString(path).replace(QLatin1Char('\\'), QLatin1Char('/'));
    const int at = p.indexOf(kInputsFolder);
    if (at < 0) return {};
    const QString uri = QUrl::fromPercentEncoding(p.mid(at + kInputsFolder.size()).toLatin1());
    return isLiveInputUri(uri) ? uri : QString();
}

QString liveInputKind(const QString &uri)
{
    const QString k = part(uri, 1);
    if (k == QLatin1String("camera")) return QStringLiteral("Camera");
    if (k == QLatin1String("ndi")) return QStringLiteral("NDI");
    if (k == QLatin1String("omt")) return QStringLiteral("OMT");
    if (k == QLatin1String("syphon")) return QStringLiteral("Syphon");
    if (k == QLatin1String("spout")) return QStringLiteral("Spout");
    if (k == QLatin1String("decklink")) return QStringLiteral("DeckLink");
    if (k == QLatin1String("screen")) return QStringLiteral("Screen");
    if (k == QLatin1String("window")) return QStringLiteral("Window");
    if (k == QLatin1String("test")) return QStringLiteral("Test");
    if (k == QLatin1String("audio")) return QStringLiteral("Audio");
    return {};
}

QString liveInputName(const QString &uri)
{
#ifdef NYXMAP_HAS_CAMERA
    if (part(uri, 1) == QLatin1String("camera"))
        for (const QCameraDevice &d : QMediaDevices::videoInputs())
            if (QString::fromUtf8(d.id()) == rest(uri)) return d.description();
#endif
    if (part(uri, 1) == QLatin1String("decklink"))
        for (const decklink::Port &p : decklink::inputPorts())
            if (p.id == rest(uri)) return p.name;
    return rest(uri);
}

std::vector<LiveInputInfo> listLiveInputs(const QString &folder)
{
    std::vector<LiveInputInfo> out;
#ifdef NYXMAP_HAS_CAMERA
    for (const QCameraDevice &d : QMediaDevices::videoInputs())
        out.push_back({QStringLiteral("input:camera:") + QString::fromUtf8(d.id()), d.description(), QStringLiteral("Camera")});
#endif
    for (const LiveInputInfo &i : ndiSources(folder)) out.push_back(i);
    for (const LiveInputInfo &i : omtSources(folder)) out.push_back(i);
#ifdef NYXMAP_HAS_SYPHON
    for (const LiveInputInfo &i : listSyphonInputs()) out.push_back(i);
#endif
#ifdef NYXMAP_HAS_SPOUT
    for (const QString &name : spoutSenders()) out.push_back({QStringLiteral("input:spout:") + name, name, QStringLiteral("Spout")});
#endif
    // The ports that take a signal in (looked up once: decklink::rescan looks again); none without the driver
    for (const decklink::Port &p : decklink::inputPorts())
        out.push_back({QStringLiteral("input:decklink:") + p.id, p.name, QStringLiteral("DeckLink")});
#ifdef NYXMAP_HAS_SCREEN_CAPTURE
    for (const auto &s : screensById()) {
        const QSize size = s.second->size() * s.second->devicePixelRatio();
        out.push_back({QStringLiteral("input:screen:") + s.first, QStringLiteral("%1 (%2 × %3)").arg(s.first).arg(size.width()).arg(size.height()),
                       QStringLiteral("Screen")});
    }
#endif
#ifdef NYXMAP_HAS_WINDOW_CAPTURE
    for (const auto &w : windowsById()) out.push_back({QStringLiteral("input:window:") + w.first, w.first, QStringLiteral("Window")});
#endif
    return out;
}

std::unique_ptr<LiveInput> createLiveInput(const QString &uri, const QString &folder, QString *err)
{
    auto fail = [err](const QString &e) -> std::unique_ptr<LiveInput> {
        if (err) *err = e;
        return nullptr;
    };
    const QString kind = part(uri, 1), what = rest(uri);
    if (!isLiveInputUri(uri) || what.isEmpty()) return fail(QStringLiteral("Not an input: ") + uri);
    if (kind == QLatin1String("test")) {
        const QStringList c = what.split(QLatin1Char(','));
        return std::make_unique<TestInput>(QColor(c.value(0).toInt(), c.value(1).toInt(), c.value(2).toInt()));
    }
    if (kind == QLatin1String("ndi") || kind == QLatin1String("omt")) {
        pxs::av::ReceiverOptions o;
        o.name = "NyxMap";
        o.load = loadOptions(folder);
        o.preferred = pxs::av::PixelFormat::Rgba; // OMT gives BGRA
        const bool ndi = kind == QLatin1String("ndi");
        const pxs::av::Runtime runtime = ndi ? pxs::av::ndi::runtime(o.load) : pxs::av::omt::runtime(o.load);
        if (!runtime.ok) return fail(QString::fromStdString(runtime.error));
        auto open = [ndi, id = what.toStdString(), o](std::string *error) {
            return ndi ? pxs::av::ndi::createReceiver(id, o, error) : pxs::av::omt::createReceiver(id, o, error);
        };
        return std::make_unique<NetInput>(std::move(open), liveInputKind(uri));
    }
    if (kind == QLatin1String("camera")) {
#ifdef NYXMAP_HAS_CAMERA
        for (const QCameraDevice &d : QMediaDevices::videoInputs())
            if (QString::fromUtf8(d.id()) == what) return std::make_unique<CameraInput>(d);
        return fail(QStringLiteral("Camera not found: ") + what);
#else
        return fail(QStringLiteral("Cameras: this build has no Qt Multimedia"));
#endif
    }
    if (kind == QLatin1String("syphon")) {
#ifdef NYXMAP_HAS_SYPHON
        return createSyphonInput(what, err);
#else
        return fail(QStringLiteral("Syphon is only available on macOS"));
#endif
    }
    if (kind == QLatin1String("spout")) {
#ifdef NYXMAP_HAS_SPOUT
        return std::make_unique<SpoutInput>(what);
#else
        return fail(QStringLiteral("Spout is only available on Windows"));
#endif
    }
    if (kind == QLatin1String("decklink")) {
        if (!decklink::compiledIn()) return fail(QStringLiteral("DeckLink: this build has no DeckLink SDK"));
        auto input = std::make_unique<DeckLinkInput>();
        QString e;
        if (!input->open(what, &e)) return fail(e);
        return input;
    }
    if (kind == QLatin1String("screen") || kind == QLatin1String("window")) {
#ifdef NYXMAP_HAS_WINDOW_CAPTURE
        return std::make_unique<ScreenInput>(kind == QLatin1String("window"), what);
#elif defined(NYXMAP_HAS_SCREEN_CAPTURE)
        if (kind == QLatin1String("screen")) return std::make_unique<ScreenInput>(false, what);
        return fail(QStringLiteral("Window capture needs Qt 6.6 or later"));
#else
        return fail(QStringLiteral("Screen and window capture need Qt Multimedia 6.5 or later"));
#endif
    }
    return fail(QStringLiteral("Unknown input: ") + uri);
}
