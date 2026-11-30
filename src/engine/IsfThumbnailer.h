#pragma once
// A picture of each ISF generator, for the Media Bin: the shader drawn once at TIME 1.5 s with its default values,
// 96 × 54, on a thread of its own with a QRhi of its own (the renderer is not touched). The pictures are kept on disk
// (the cache folder), by the file's path, date and size: a shader is drawn again only when it changes.
// A shader that cannot be drawn (no GPU, an error) gives no picture.

#include <QHash>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QStringList>
#include <QWaitCondition>
#include <memory>

class QThread;

class IsfThumbnailer : public QObject
{
    Q_OBJECT
public:
    static constexpr int kWidth = 96, kHeight = 54;
    static constexpr double kTime = 1.5;

    explicit IsfThumbnailer(QObject *parent = nullptr);
    ~IsfThumbnailer() override; // waits for the shader being drawn

    // Asked once per path (again only after a failure was reported); the answer comes as ready() or failed()
    void request(const QString &path);
    // Where the pictures are kept: <cache>/isf-thumbnails
    static QString cacheFolder();
    // The file a picture of this shader as it is now is kept in (empty: the shader does not exist)
    static QString cacheFile(const QString &path);

signals:
    // On this object's thread, as each picture is ready (read from the cache or drawn)
    void ready(const QString &path, const QImage &picture);
    void failed(const QString &path);

private:
    void run();

    QMutex m_mutex;
    QWaitCondition m_wake;
    QStringList m_queue;
    bool m_stop = false;
    QThread *m_thread = nullptr;
};
