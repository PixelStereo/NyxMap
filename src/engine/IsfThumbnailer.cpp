#include "IsfThumbnailer.h"
#include "Isf.h"
#include "ImageUtil.h"
#include "RhiDevice.h"
#include "RhiResources.h"
#include "RhiTarget.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPainter>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>

namespace {
// Changed when the picture changes (its size, its TIME, how it is drawn): the pictures kept before are not used
constexpr int kVersion = 1;

// One picture: the shader at TIME kTime, its default values, read back top row first
QImage draw(QRhi *rhi, const QString &path)
{
    IsfInstance isf;
    if (!isf.loadRhi(path, rhi) || !isf.isValidRhi()) return {};
    QImage picture;
    {
        RhiTarget target;
        const QSize size(IsfThumbnailer::kWidth, IsfThumbnailer::kHeight);
        target.ensure(rhi, size, QRhiTexture::RGBA8);
        QRhiCommandBuffer *cb = nullptr;
        if (target.ready() && rhi->beginOffscreenFrame(&cb) == QRhi::FrameOpSuccess) {
            IsfRenderContext rc;
            rc.dt = 1.0 / 60.0;
            rc.elapsed = IsfThumbnailer::kTime; // TIME goes from 0 to kTime in this one frame
            isf.renderRhi(cb, rc, nullptr, target, size);
            QRhiReadbackResult result;
            QRhiResourceUpdateBatch *u = rhi->nextResourceUpdateBatch();
            u->readBackTexture({target.texture()}, &result);
            cb->resourceUpdate(u);
            rhi->endOffscreenFrame(); // waits for the GPU: the result is there
            const int w = result.pixelSize.width(), h = result.pixelSize.height();
            const auto *data = reinterpret_cast<const uchar *>(result.data.constData());
            if (w > 0 && h > 0 && result.data.size() >= qsizetype(w) * h * 4) {
                if (result.format == QRhiTexture::RGBA16F)
                    picture = QImage(data, w, h, w * 8, QImage::Format_RGBA16FPx4).convertToFormat(QImage::Format_RGBA8888);
                else if (result.format == QRhiTexture::BGRA8)
                    picture = QImage(data, w, h, w * 4, QImage::Format_ARGB32).convertToFormat(QImage::Format_RGBA8888);
                else
                    picture = QImage(data, w, h, w * 4, QImage::Format_RGBA8888).copy();
                picture = flippedVertically(picture); // NyxMap's pictures are stored bottom row first (RhiDevice.h)
                // Shown on the card's dark ground: a transparent shader is seen as it would be over black
                QImage opaque(picture.size(), QImage::Format_RGB32);
                opaque.fill(Qt::black);
                QPainter p(&opaque);
                p.drawImage(0, 0, picture);
                p.end();
                picture = opaque;
            }
        }
        isf.releaseRhi();
    }
    return picture;
}
}

IsfThumbnailer::IsfThumbnailer(QObject *parent) : QObject(parent) {}

IsfThumbnailer::~IsfThumbnailer()
{
    if (!m_thread) return;
    {
        QMutexLocker lk(&m_mutex);
        m_stop = true;
        m_queue.clear();
    }
    m_wake.wakeAll();
    m_thread->wait();
    delete m_thread;
}

QString IsfThumbnailer::cacheFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/isf-thumbnails");
}

QString IsfThumbnailer::cacheFile(const QString &path)
{
    const QFileInfo f(path);
    if (!f.exists()) return {};
    const QByteArray key = QDir::cleanPath(f.absoluteFilePath()).toUtf8() + '\n' +
                           QByteArray::number(f.lastModified().toMSecsSinceEpoch()) + '\n' + QByteArray::number(f.size()) +
                           '\n' + QByteArray::number(kVersion) + '\n' + QByteArray::number(kWidth) + 'x' +
                           QByteArray::number(kHeight) + '@' + QByteArray::number(kTime);
    return cacheFolder() + '/' + QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex()) +
           QStringLiteral(".png");
}

void IsfThumbnailer::request(const QString &path)
{
    {
        QMutexLocker lk(&m_mutex);
        if (m_queue.contains(path)) return;
        m_queue << path;
        if (!m_thread) {
            m_thread = QThread::create([this] { run(); });
            m_thread->setObjectName(QStringLiteral("IsfThumbnailer"));
            m_thread->start(QThread::LowPriority);
        }
    }
    m_wake.wakeAll();
}

void IsfThumbnailer::run()
{
    std::unique_ptr<QRhi> rhi;
    bool tried = false; // the QRhi is made at the first shader to draw (none when every picture is in the cache)
    QPointer<IsfThumbnailer> self(this);
    for (;;) {
        QString path;
        {
            QMutexLocker lk(&m_mutex);
            while (!m_stop && m_queue.isEmpty()) m_wake.wait(&m_mutex);
            if (m_stop) break;
            path = m_queue.takeFirst();
        }
        const QString file = cacheFile(path);
        const QString failMark = file.isEmpty() ? QString() : file + QStringLiteral(".failed");
        QImage picture;
        bool failed = file.isEmpty() || QFile::exists(failMark); // a shader that failed is not drawn again while unchanged
        if (!failed) picture.load(file);
        if (!failed && picture.isNull()) {
            if (!tried) {
                tried = true;
                rhi = rhidevice::create();
            }
            if (rhi) picture = draw(rhi.get(), path);
            if (picture.isNull()) {
                failed = true;
                if (rhi) { // an error of the shader, not a missing GPU: kept
                    QDir().mkpath(cacheFolder());
                    QFile mark(failMark);
                    if (mark.open(QIODevice::WriteOnly)) mark.close();
                }
            } else {
                QDir().mkpath(cacheFolder());
                QSaveFile out(file);
                if (out.open(QIODevice::WriteOnly) && picture.save(&out, "PNG")) out.commit();
            }
        }
        QMetaObject::invokeMethod(
            this,
            [self, path, picture, failed] {
                if (!self) return;
                if (failed) emit self->failed(path);
                else emit self->ready(path, picture);
            },
            Qt::QueuedConnection);
    }
    if (rhi) {
        RhiResources::release(rhi.get());
        rhi.reset();
    }
}
