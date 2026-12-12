// Syphon publishing (macOS): copy the viewport into the server's BGRA8 IOSurface on the renderer's Metal queue.

#include "Publish.h"

#include <pxs/texshare/syphon.h>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

#import <Metal/Metal.h>

class SyphonPublisher : public GpuPublisher
{
public:
    bool start(QRhi *rhi, const QString &name, QString *err) override
    {
        const auto *handles = rhi && rhi->backend() == QRhi::Metal
            ? static_cast<const QRhiMetalNativeHandles *>(rhi->nativeHandles()) : nullptr;
        std::string reason;
        m_sender = pxs::texshare::syphon::createServer(handles ? (__bridge void *)handles->dev : nullptr, name.toStdString(), &reason);
        if (!m_sender && err) *err = QString::fromStdString(reason);
        return bool(m_sender);
    }

    void record(QRhiCommandBuffer *cb, QRhiTexture *texture) override
    {
        cb->beginExternal();
        const auto *handles = static_cast<const QRhiMetalCommandBufferNativeHandles *>(cb->nativeHandles());
        m_ready = handles && m_sender->record((__bridge void *)handles->commandBuffer,
                                              reinterpret_cast<void *>(texture->nativeTexture().object));
        cb->endExternal();
    }

    void frameFinished(bool success) override
    {
        if (success && m_ready) {
            m_sender->publish();
            m_clients = m_sender->hasClients() ? 1 : 0;
        }
        m_ready = false;
    }

    int receivers() const override { return m_clients; }

private:
    std::unique_ptr<pxs::texshare::syphon::Server> m_sender;
    bool m_ready = false;
    int m_clients = 0;
};

std::unique_ptr<GpuPublisher> createSyphonPublisher() { return std::make_unique<SyphonPublisher>(); }
