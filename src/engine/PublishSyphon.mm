// Syphon publishing (macOS): copy the viewport into the server's BGRA8 IOSurface on the renderer's Metal queue.

#include "Publish.h"

#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#import <Syphon/SyphonServerBase.h>
#import <Syphon/SyphonSubclassing.h>

class SyphonPublisher : public GpuPublisher
{
public:
    ~SyphonPublisher() override
    {
        @autoreleasepool {
            [m_server stop];
        }
    }

    bool start(QRhi *rhi, const QString &name, QString *err) override
    {
        @autoreleasepool {
            if (rhi && rhi->backend() == QRhi::Metal) {
                const auto *handles = static_cast<const QRhiMetalNativeHandles *>(rhi->nativeHandles());
                if (handles) m_device = (id<MTLDevice>)handles->dev;
            }
            if (m_device) {
                NSString *n = [NSString stringWithUTF8String:name.toUtf8().constData()];
                m_server = [[SyphonServerBase alloc] initWithName:n options:nil];
            }
            if (!m_server && err) *err = QStringLiteral("Syphon could not start on the renderer's Metal device.");
            return m_server != nil;
        }
    }

    void record(QRhiCommandBuffer *cb, QRhiTexture *texture) override
    {
        @autoreleasepool {
            id<MTLTexture> source = (__bridge id<MTLTexture>)reinterpret_cast<void *>(quintptr(texture->nativeTexture().object));
            if (!source) return;
            IOSurfaceRef surface = [m_server newSurfaceForWidth:source.width height:source.height options:nil];
            if (!surface) return;
            const IOSurfaceID surfaceId = IOSurfaceGetID(surface);
            if (!m_texture || m_surfaceId != surfaceId) {
                auto *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                width:source.width height:source.height mipmapped:NO];
                desc.storageMode = MTLStorageModeShared;
                m_texture = [m_device newTextureWithDescriptor:desc iosurface:surface plane:0];
                m_surfaceId = surfaceId;
            }
            CFRelease(surface);
            if (!m_texture) return;

            cb->beginExternal();
            const auto *handles = static_cast<const QRhiMetalCommandBufferNativeHandles *>(cb->nativeHandles());
            id<MTLCommandBuffer> commands = handles ? (id<MTLCommandBuffer>)handles->commandBuffer : nil;
            id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
            if (blit) {
                [blit copyFromTexture:source sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                           sourceSize:MTLSizeMake(source.width, source.height, 1)
                            toTexture:m_texture destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
                [blit endEncoding];
                m_ready = true;
            }
            cb->endExternal();
        }
    }

    void frameFinished(bool success) override
    {
        if (success && m_ready) {
            @autoreleasepool {
                [m_server publish];
                m_clients = m_server.hasClients ? 1 : 0;
            }
        }
        m_ready = false;
    }

    int receivers() const override { return m_clients; }

private:
    SyphonServerBase *m_server = nil;
    id<MTLDevice> m_device = nil;
    id<MTLTexture> m_texture = nil;
    IOSurfaceID m_surfaceId = 0;
    bool m_ready = false;
    int m_clients = 0;
};

std::unique_ptr<GpuPublisher> createSyphonPublisher() { return std::make_unique<SyphonPublisher>(); }
