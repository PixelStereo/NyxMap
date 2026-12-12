// Syphon inputs (macOS): the servers other applications publish, received as Metal textures of QRhi's device (no CPU copy).
#include "LiveInput.h"

#include <pxs/texshare/syphon.h>
#import <Metal/Metal.h>
#include <rhi/qrhi.h>

std::vector<LiveInputInfo> listSyphonInputs()
{
    std::vector<LiveInputInfo> out;
    for (const auto &source : pxs::texshare::syphon::servers())
        out.push_back({QStringLiteral("input:syphon:") + QString::fromStdString(source.id),
                       QString::fromStdString(source.name), QStringLiteral("Syphon")});
    return out;
}

class SyphonInput : public LiveInput
{
public:
    explicit SyphonInput(const QString &name) : m_name(name) {}
    QRhiTexture *takeTexture(QRhi *rhi, QSize *size, bool *flipped) override
    {
        if (!rhi || rhi->backend() != QRhi::Metal) return nullptr;
        if (!m_client) {
            const auto *handles = static_cast<const QRhiMetalNativeHandles *>(rhi->nativeHandles());
            if (!handles || !handles->dev) return nullptr;
            m_client = pxs::texshare::syphon::createClient((__bridge void *)handles->dev, m_name.toStdString());
            if (!m_client) return nullptr;
        }
        int width = 0, height = 0;
        id<MTLTexture> image = (__bridge id<MTLTexture>)m_client->frame(&width, &height);
        if (!image) return nullptr;
        if (image != m_image || !m_rhiTexture) {
            m_rhiTexture.reset();
            m_image = image;
            m_rhiTexture.reset(rhi->newTexture(QRhiTexture::BGRA8, QSize(width, height)));
            if (!m_rhiTexture->createFrom({quint64(quintptr((__bridge void *)image)), 0})) m_rhiTexture.reset();
        }
        if (!m_rhiTexture) return nullptr;
        m_seen = true;
        *size = m_rhiTexture->pixelSize();
        *flipped = false;
        return m_rhiTexture.get();
    }
    QString status() const override { return m_seen ? QString() : QStringLiteral("Waiting for the Syphon server \"%1\"").arg(m_name); }

private:
    QString m_name;
    std::unique_ptr<pxs::texshare::syphon::Client> m_client;
    id<MTLTexture> m_image = nil;
    std::unique_ptr<QRhiTexture> m_rhiTexture;
    bool m_seen = false;
};

std::unique_ptr<LiveInput> createSyphonInput(const QString &name, QString *)
{
    return std::make_unique<SyphonInput>(name);
}
