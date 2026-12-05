#include "RhiVideoTexture.h"
#include "RhiTarget.h"
#include "VideoBudget.h"
#include "VideoDecoder.h"
#include "RhiDevice.h"
#include "RhiVideoSurface.h"

extern "C" {
#include <libavutil/frame.h>
}

#include <QFile>
#include <rhi/qrhi.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

// A shader of the engine, baked at build time (qt_add_shaders, prefix /shaders)
static QShader engineShader(const QString &name)
{
    QFile f(QStringLiteral(":/shaders/") + name + QStringLiteral(".qsb"));
    return f.open(QIODevice::ReadOnly) ? QShader::fromSerialized(f.readAll()) : QShader();
}

static bool compressed(VideoLayout::Texels t) { return t != VideoLayout::Texels::U8 && t != VideoLayout::Texels::U16; }

// The texture format of a plane (a plane of three channels: one channel, three times as wide); false: none
static bool planeFormat(const VideoLayout::Plane &p, QRhiTexture::Format *f, QSize *size)
{
    *size = QSize(p.width, p.height);
    switch (p.texels) {
    case VideoLayout::Texels::Dxt1: *f = QRhiTexture::BC1; return true;
    case VideoLayout::Texels::Dxt5: *f = QRhiTexture::BC3; return true;
    case VideoLayout::Texels::Rgtc1: *f = QRhiTexture::BC4; return true;
    case VideoLayout::Texels::Bc7: *f = QRhiTexture::BC7; return true;
    case VideoLayout::Texels::Bc6u: *f = QRhiTexture::BC6H; return true;
    case VideoLayout::Texels::Bc6s: return false; // signed BC6H: no QRhi format
    case VideoLayout::Texels::U8:
    case VideoLayout::Texels::U16: break;
    }
    const bool wide = p.texels == VideoLayout::Texels::U16;
    switch (p.channels) {
    case 1: *f = wide ? QRhiTexture::R16 : QRhiTexture::R8; return true;
    case 2: *f = wide ? QRhiTexture::RG16 : QRhiTexture::RG8; return true;
    case 4:
        if (!wide) {
            *f = QRhiTexture::RGBA8;
            return true;
        }
        [[fallthrough]]; // no 16-bit RGBA format: laid out as one channel, as three channels are
    case 3:
        *f = wide ? QRhiTexture::R16 : QRhiTexture::R8;
        size->setWidth(p.width * p.channels);
        return true;
    default: return false;
    }
}

struct RhiVideoTexture::Impl {
    QRhi *rhi = nullptr;
    RhiVideoSurface surface;
    std::unique_ptr<QRhiTexture> planes[4]; // uploaded planes
    std::unique_ptr<QRhiTexture> out, previousOut;
    std::unique_ptr<QRhiTextureRenderTarget> rt;
    std::unique_ptr<QRhiRenderPassDescriptor> rp;
    std::unique_ptr<QRhiBuffer> ubuf;
    std::unique_ptr<QRhiSampler> sampler;
    std::unique_ptr<QRhiShaderResourceBindings> srb;
    std::unique_ptr<QRhiGraphicsPipeline> ps;
    quint64 bound[4] = {}; // resource IDs survive reuse of the C++ address
    uint64_t uploads = 0;

    explicit Impl(QRhi *r) : rhi(r), surface(r) {}

    bool ensureTarget(int w, int h)
    {
        const QRhiTexture::Format format = RhiTarget::workingFormat(); // the pictures' precision (8, or 10 bits as half floats)
        if (out && out->pixelSize() == QSize(w, h) && out->format() == format) return true;
        std::unique_ptr<QRhiTexture> candidate(rhi->newTexture(format, QSize(w, h), 1,
                                                                  QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        if (!candidate->create()) return false;
        std::unique_ptr<QRhiTextureRenderTarget> target(rhi->newTextureRenderTarget({candidate.get()}));
        std::unique_ptr<QRhiRenderPassDescriptor> pass(target->newCompatibleRenderPassDescriptor());
        target->setRenderPassDescriptor(pass.get());
        if (!target->create()) return false;
        ps.reset();
        rt = std::move(target);
        rp = std::move(pass);
        if (!previousOut && uploads) previousOut = std::move(out);
        out = std::move(candidate);
        return true;
    }

    size_t planeBytes[4] = {0, 0, 0, 0};
    void releasePlane(int p)
    {
        if (planeBytes[p]) videoBudget::removeGpu(videoBudget::Gpu::VideoPlanes, planeBytes[p]);
        planeBytes[p] = 0;
        planes[p].reset();
    }
    ~Impl()
    {
        for (int p = 0; p < 4; ++p) releasePlane(p);
    }

    bool ensurePlane(int p, const VideoLayout::Plane &shape)
    {
        QRhiTexture::Format f;
        QSize size;
        if (!planeFormat(shape, &f, &size) || !rhi->isTextureFormatSupported(f)) return false;
        if (planes[p] && planes[p]->format() == f && planes[p]->pixelSize() == size) return true;
        releasePlane(p);
        planes[p].reset(rhi->newTexture(f, size));
        if (!planes[p]->create()) {
            planes[p].reset();
            return false;
        }
        // Counted in the graphics memory report: the texels' bytes (compressed: the blocks')
        planeBytes[p] = shape.size ? shape.size : size_t(shape.width) * size_t(shape.height) * size_t(shape.channels) *
                                                      (shape.texels == VideoLayout::Texels::U16 ? 2 : 1);
        videoBudget::addGpu(videoBudget::Gpu::VideoPlanes, planeBytes[p]);
        return true;
    }

    bool ensurePipeline(QRhiTexture *const tex[4])
    {
        quint64 ids[4];
        std::transform(tex, tex + 4, ids, [](QRhiTexture *texture) { return texture->globalResourceId(); });
        if (!std::equal(ids, ids + 4, bound)) {
            const bool fresh = !srb;
            if (fresh) srb.reset(rhi->newShaderResourceBindings());
            const auto all = QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;
            const auto fs = QRhiShaderResourceBinding::FragmentStage;
            srb->setBindings({QRhiShaderResourceBinding::uniformBuffer(0, all, ubuf.get()),
                              QRhiShaderResourceBinding::sampledTexture(1, fs, tex[0], sampler.get()),
                              QRhiShaderResourceBinding::sampledTexture(2, fs, tex[1], sampler.get()),
                              QRhiShaderResourceBinding::sampledTexture(3, fs, tex[2], sampler.get()),
                              QRhiShaderResourceBinding::sampledTexture(4, fs, tex[3], sampler.get())});
            if (fresh && !srb->create()) {
                srb.reset();
                return false;
            }
            if (!fresh) srb->updateResources(QRhiShaderResourceBindings::BindingsAreSorted);
            std::copy(ids, ids + 4, bound);
        }
        if (ps) return true;
        static const QShader vs = engineShader(QStringLiteral("videoconvert.vert")),
                             fsh = engineShader(QStringLiteral("videoconvert.frag"));
        if (!vs.isValid() || !fsh.isValid()) return false;
        ps.reset(rhi->newGraphicsPipeline());
        ps->setShaderStages({{QRhiShaderStage::Vertex, vs}, {QRhiShaderStage::Fragment, fsh}});
        ps->setShaderResourceBindings(srb.get());
        ps->setRenderPassDescriptor(rp.get());
        if (ps->create()) return true;
        ps.reset();
        return false;
    }
};

RhiVideoTexture::RhiVideoTexture(QRhi *rhi) : d(std::make_unique<Impl>(rhi))
{
    d->ubuf.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 20 * 16));
    d->sampler.reset(rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None, QRhiSampler::ClampToEdge,
                                     QRhiSampler::ClampToEdge));
    d->ubuf->create();
    d->sampler->create();
}

RhiVideoTexture::~RhiVideoTexture() = default;

RhiVideoTexture::Upload RhiVideoTexture::upload(QRhiCommandBuffer *cb, const VideoFrame &f)
{
    if (!f.layout || !cb) return Upload::Failed;
    const VideoLayout &L = *f.layout;
    if (L.planeCount < 1 || L.planeCount > 4 || !d->ensureTarget(L.width, L.height)) return Upload::Failed;
    const bool hap = L.mode >= VideoLayout::Mode::HapRgb;
    QRhiResourceUpdateBatch *u = d->rhi->nextResourceUpdateBatch();
    QRhiTexture *planeTex[4] = {nullptr, nullptr, nullptr, nullptr};
    if (L.surface) { // on the GPU already
        if (!d->surface.take(cb, f)) {
            u->release();
            if (!f.av || !f.av->hw_frames_ctx) return Upload::Failed;
            // Subsequent frames use the decoder's CPU-compatible delivery path.
            if (VideoDecoder::refuseSurface(f.av))
                qWarning("Video: native surface import failed; the decoder will transfer subsequent frames");
            return Upload::SurfaceRejected;
        }
        for (int p = 0; p < L.planeCount; ++p) planeTex[p] = d->surface.plane(p);
    } else {
        if (f.staging >= 0) { // staging buffers from the decoders (the renderer hands none)
            u->release();
            return Upload::Failed;
        }
        for (int p = 0; p < L.planeCount; ++p) {
            const VideoLayout::Plane &pl = L.plane[p];
            if (!d->ensurePlane(p, pl)) {
                u->release();
                return Upload::Failed;
            }
            // From the decoder's own frame (rows of its own length) or packed at the layout's offsets
            const bool own = f.bytes.empty() && f.av && !compressed(pl.texels);
            QRhiTextureSubresourceUploadDescription sub;
            if (own) {
                const uint8_t *data = f.av->data[p];
                const ptrdiff_t stride = f.av->linesize[p];
                if (!data || size_t(std::abs(stride)) < pl.rowBytes) {
                    u->release();
                    return Upload::Failed;
                }
                if (stride < 0) {
                    QByteArray packed(qsizetype(pl.size), Qt::Uninitialized);
                    for (int y = 0; y < pl.height; ++y)
                        std::memcpy(packed.data() + size_t(y) * pl.rowBytes, data + y * stride, pl.rowBytes);
                    sub = QRhiTextureSubresourceUploadDescription(packed);
                    sub.setDataStride(quint32(pl.rowBytes));
                } else {
                    const size_t bytes = size_t(stride) * size_t(pl.height - 1) + pl.rowBytes;
                    sub = QRhiTextureSubresourceUploadDescription(data, quint32(bytes));
                    sub.setDataStride(quint32(stride));
                }
            } else {
                if (pl.offset > f.bytes.size() || pl.size > f.bytes.size() - pl.offset || !pl.size) {
                    u->release();
                    return Upload::Failed;
                }
                sub = QRhiTextureSubresourceUploadDescription(f.bytes.data() + pl.offset, quint32(pl.size));
                if (!compressed(pl.texels)) sub.setDataStride(quint32(pl.rowBytes));
            }
            u->uploadTexture(d->planes[p].get(), QRhiTextureUploadDescription({0, 0, sub}));
            planeTex[p] = d->planes[p].get();
        }
    }

    // Each output channel's texture and what it reads
    float c[80] = {};
    QRhiTexture *tex[4];
    for (int k = 0; k < 4; ++k) {
        const int plane = hap ? std::min(k, L.planeCount - 1) : (L.srcPlane[k] >= 0 ? L.srcPlane[k] : 0);
        tex[k] = planeTex[plane];
        if (!hap && L.srcPlane[k] >= 0) {
            c[k * 4 + std::clamp(L.srcChannel[k], 0, 3)] = 1;
            const VideoLayout::Plane &pl = L.plane[plane];
            if (!L.surface && (pl.channels == 3 || (pl.channels == 4 && pl.texels == VideoLayout::Texels::U16)))
                c[32 + k] = float(pl.channels); // laid out as one channel
            if (L.mode == VideoLayout::Mode::Yuv && (k == 1 || k == 2)) {
                const VideoLayout::Plane &pl = L.plane[plane];
                c[16 + k * 4] = L.chromaShift[0] / float(std::max(1, pl.width));
                c[16 + k * 4 + 1] = L.chromaShift[1] / float(std::max(1, pl.height));
            }
        }
    }
    std::copy(L.scale, L.scale + 4, &c[36]);
    for (int r = 0; r < 3; ++r) std::copy(L.matrix + r * 3, L.matrix + r * 3 + 3, &c[40 + r * 4]);
    c[52] = L.yOffset, c[53] = L.yScale, c[54] = L.cOffset, c[55] = L.cScale;
    const VideoLayout::Plane &p0 = L.plane[0];
    c[56] = float(L.width) / float(std::max(1, p0.width));
    c[57] = float(L.height) / float(std::max(1, p0.height));
    // HAP's textures are rounded up to 4: never sampled beyond the picture's last texel centre
    c[58] = hap ? (float(L.width) - 0.5f) / float(std::max(1, p0.width)) : 1.0f;
    c[59] = hap ? (float(L.height) - 0.5f) / float(std::max(1, p0.height)) : 1.0f;
    int mode = 0;
    switch (L.mode) {
    case VideoLayout::Mode::Yuv: mode = 0; break;
    case VideoLayout::Mode::Rgb: mode = 1; break;
    case VideoLayout::Mode::Gray: mode = 2; break;
    case VideoLayout::Mode::HapRgb: mode = 3; break;
    case VideoLayout::Mode::HapYCoCg: mode = 4; break;
    case VideoLayout::Mode::HapYCoCgAlpha: mode = 5; break;
    case VideoLayout::Mode::HapAlphaOnly: mode = 6; break;
    }
    c[60] = float(mode);
    c[61] = L.alpha ? 1.0f : 0.0f;
    c[62] = rhidevice::ndcFlip(d->rhi);
    // NV12, P010 and other semiplanar layouts put both chroma channels at the same sample position.
    c[63] = L.mode == VideoLayout::Mode::Yuv && L.srcPlane[1] >= 0 && L.srcPlane[1] == L.srcPlane[2] &&
            c[33] == 0 && c[34] == 0 ? 1.0f : 0.0f;
    if (std::any_of(tex, tex + 4, [](QRhiTexture *t) { return !t; }) || !d->ensurePipeline(tex)) {
        u->release();
        return Upload::Failed;
    }
    u->updateDynamicBuffer(d->ubuf.get(), 0, sizeof c, c);
    cb->beginPass(d->rt.get(), Qt::black, {1.0f, 0}, u);
    cb->setGraphicsPipeline(d->ps.get());
    cb->setViewport({0, 0, float(L.width), float(L.height)});
    cb->setShaderResources(d->srb.get());
    cb->draw(3);
    cb->endPass();
    ++d->uploads;
    d->previousOut.reset();
    return Upload::Converted;
}

QRhiTexture *RhiVideoTexture::texture() const
{
    if (d->previousOut) return d->previousOut.get();
    return d->uploads ? d->out.get() : nullptr;
}

int RhiVideoTexture::width() const { const auto *picture = texture(); return picture ? picture->pixelSize().width() : 0; }
int RhiVideoTexture::height() const { const auto *picture = texture(); return picture ? picture->pixelSize().height() : 0; }
uint64_t RhiVideoTexture::uploads() const { return d->uploads; }
