// Spout publishing (Windows): Spout copies the BGRA8 viewport into a shared texture on the renderer's D3D11 device.

#include "Publish.h"

#include "SpoutDX.h"

#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

class SpoutPublisher : public GpuPublisher
{
public:
    ~SpoutPublisher() override { m_sender.ReleaseSender(); }

    bool start(QRhi *rhi, const QString &name, QString *err) override
    {
        if (rhi && rhi->backend() == QRhi::D3D11) {
            const auto *handles = static_cast<const QRhiD3D11NativeHandles *>(rhi->nativeHandles());
            if (handles && handles->dev && m_sender.OpenDirectX11(static_cast<ID3D11Device *>(handles->dev))) {
                m_name = name.toUtf8();
                m_sender.SetSenderName(m_name.constData());
                return true;
            }
        }
        if (err) *err = QStringLiteral("Spout could not start on the renderer's Direct3D 11 device.");
        return false;
    }

    void record(QRhiCommandBuffer *, QRhiTexture *texture) override
    {
        m_texture = reinterpret_cast<ID3D11Texture2D *>(quintptr(texture->nativeTexture().object));
    }

    void frameFinished(bool success) override
    {
        if (success && m_texture) m_sender.SendTexture(m_texture);
        m_texture = nullptr;
    }

private:
    spoutDX m_sender;
    QByteArray m_name;
    ID3D11Texture2D *m_texture = nullptr;
};

std::unique_ptr<GpuPublisher> createSpoutPublisher() { return std::make_unique<SpoutPublisher>(); }
