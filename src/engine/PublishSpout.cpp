// Spout publishing (Windows): Spout copies the BGRA8 viewport into a shared texture on the renderer's D3D11 device.

#include "Publish.h"

#include <pxs/texshare/spout.h>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

class SpoutPublisher : public GpuPublisher
{
public:
    bool start(QRhi *rhi, const QString &name, QString *err) override
    {
        const auto *handles = rhi && rhi->backend() == QRhi::D3D11
            ? static_cast<const QRhiD3D11NativeHandles *>(rhi->nativeHandles()) : nullptr;
        std::string reason;
        m_sender = pxs::texshare::spout::createSender(handles ? handles->dev : nullptr, name.toStdString(), &reason);
        if (!m_sender && err) *err = QString::fromStdString(reason);
        return bool(m_sender);
    }

    void record(QRhiCommandBuffer *, QRhiTexture *texture) override
    {
        m_texture = reinterpret_cast<void *>(texture->nativeTexture().object);
    }

    void frameFinished(bool success) override
    {
        if (success && m_texture) m_sender->send(m_texture);
        m_texture = nullptr;
    }

private:
    std::unique_ptr<pxs::texshare::spout::Sender> m_sender;
    void *m_texture = nullptr;
};

std::unique_ptr<GpuPublisher> createSpoutPublisher() { return std::make_unique<SpoutPublisher>(); }
