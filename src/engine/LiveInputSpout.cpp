// Spout inputs (Windows): the senders other applications share, copied on the GPU, on QRhi's Direct3D 11 device, into a
// texture QRhi samples. Compiled only on Windows (NYXMAP_HAS_SPOUT), with the Spout2 SDK (BSD license).

#include "SpoutInput.h"

#include <pxs/texshare/spout.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

QStringList spoutSenders()
{
    QStringList out;
    for (const auto &sender : pxs::texshare::spout::senders())
        out << QString::fromStdString(sender.id);
    return out;
}

class SpoutReceiveDx : public SpoutReceiveRhi
{
public:
    explicit SpoutReceiveDx(const QString &sender) : m_name(sender.toStdString()) {}
    QRhiTexture *receive(QRhi *rhi, QSize *size) override
    {
        if (!rhi || rhi->backend() != QRhi::D3D11) return nullptr;
        if (!m_receiver) {
            const auto *handles = static_cast<const QRhiD3D11NativeHandles *>(rhi->nativeHandles());
            if (!handles || !handles->dev) return nullptr;
            m_receiver = pxs::texshare::spout::createReceiver(handles->dev, m_name);
            if (!m_receiver) return nullptr;
        }
        int w = 0, h = 0;
        auto *texture = static_cast<ID3D11Texture2D *>(m_receiver->frame(&w, &h));
        if (!texture) return nullptr;
        if (texture != m_texture.Get() || !m_rhiTexture) {
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM) return nullptr;
            m_rhiTexture.reset();
            m_texture = texture;
            const auto format = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM ? QRhiTexture::BGRA8 : QRhiTexture::RGBA8;
            m_rhiTexture.reset(rhi->newTexture(format, QSize(w, h)));
            if (!m_rhiTexture->createFrom({quint64(quintptr(texture)), 0})) m_rhiTexture.reset();
        }
        if (!m_rhiTexture) return nullptr;
        *size = m_rhiTexture->pixelSize();
        return m_rhiTexture.get();
    }

private:
    std::string m_name;
    std::unique_ptr<pxs::texshare::spout::Receiver> m_receiver;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_texture;
    std::unique_ptr<QRhiTexture> m_rhiTexture;
};

std::unique_ptr<SpoutReceiveRhi> createSpoutReceiveRhi(const QString &sender) { return std::make_unique<SpoutReceiveDx>(sender); }
