#pragma once
// A 3D scene and its editor view, recorded on the render thread of a single QRhi.

#include "Model3D.h"

#include <memory>
#include <vector>

class QRhi;
class QRhiCommandBuffer;
class QRhiResourceUpdateBatch;
class QRhiTexture;

class RhiScene
{
public:
    explicit RhiScene(QRhi *rhi);
    ~RhiScene();
    RhiScene(const RhiScene &) = delete;
    RhiScene &operator=(const RhiScene &) = delete;

    // The view's picture, w × h, RGBA8, premultiplied, the bottom row first (as every picture here); recorded in `cb`
    // (outside any pass) with `u` carrying uploads. When requested, `changed` reports whether a new picture was drawn.
    QRhiTexture *drawView(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *u, const SceneSettings &s,
                          const std::vector<Scene3D::Item> &items, int w, int h, Scene3D::ViewLook look, bool *changed = nullptr);
    // A lit scene (Scene3D::draw's port, the first step): its models under its lights (directional, point, spot, area) and
    // the studio's light, physically based, antialiased as `quality` asks, then graded (colours, vignette). Same picture
    // conventions as drawView. environment: a layer's picture (equirectangular, its first row at the bottom), copied with its
    // blurred levels; linear: its values are linear light (an HDR file as read), else display encoded.
    QRhiTexture *draw(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *u, const SceneSettings &s, const std::vector<Scene3D::Item> &items,
                      const std::vector<Scene3D::Lamp> &lamps, int w, int h, const Scene3DQuality &quality = {},
                      QRhiTexture *environment = nullptr, bool environmentLinear = false, quint64 environmentRevision = 0);
    QRhi *rhiOwner() const; // the QRhi it draws with
    // Triangles it drew in its last frame
    int triangles() const { return m_triangles; }

private:
    // draw() keeps the last picture while nothing it shows changes (as the OpenGL scene did): the frames that follow cost
    // nothing, after a few that let the reflections settle. A layer's picture on a model can change at any frame
    QRhiTexture *drawNow(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *u, const SceneSettings &s, const std::vector<Scene3D::Item> &items, // with their materials resolved
                         const std::vector<Scene3D::Lamp> &lamps, int w, int h, const Scene3DQuality &quality, QRhiTexture *environment,
                         bool environmentLinear, quint64 environmentRevision);
    std::vector<Scene3D::Item> withMaterials(QRhiResourceUpdateBatch *u, const std::vector<Scene3D::Item> &items);
    struct Impl;
    std::unique_ptr<Impl> d;
    int m_triangles = 0;
};
