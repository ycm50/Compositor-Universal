/// The GPU canvas through Qt's RHI. Vulkan is tried first because it is the same API on Windows and
/// Linux; Direct 3D 11 is the Windows fallback, and OpenGL the last resort. Which one a machine ends
/// up with is decided at run time, so one build serves every machine.
///
/// This file is only compiled when CMake found Qt's RHI headers, a shader builder and a Vulkan
/// loader; otherwise `GpuCanvasNone.cpp` is compiled in its place, so no shared source needs a
/// feature macro.

#include "GpuCanvas.h"

#include <QtGui/private/qrhivulkan_p.h>
#include <rhi/qrhi.h>
#include <rhi/qshader.h>

#include <QVulkanInstance>

// `__has_include` asks the compiler what the Qt install actually carries, which is the same answer a
// platform macro would give and needs no per-platform branch.
#if __has_include(<QtGui/private/qrhid3d11_p.h>)
#include <QtGui/private/qrhid3d11_p.h>
#define COMP_GPU_HAS_D3D11 1
#endif

#include <QFile>
#include <QVector4D>

#include <cstdio>
#include <cstring>

namespace comp {
namespace {

/// The shader a `.qsb` file holds, or an empty one when it cannot be read. Shaders are built next to
/// the binaries by the build itself, and their location is passed in at configure time.
QShader loadShader(const QString &name)
{
    QFile file(QStringLiteral(COMP_SHADER_DIR "/") + name);
    if (!file.open(QIODevice::ReadOnly))
        return QShader();
    return QShader::fromSerialized(file.readAll());
}

/// One device for the whole run: creating a Vulkan instance is slow, and the canvas path is called
/// more than once in a session.
struct Device {
    bool tried = false;
    bool ok = false;
    QString backend;
    QString device;
    QString reason;
    QRhi *rhi = nullptr;
};

Device &device()
{
    static Device cached;
    if (cached.tried)
        return cached;
    cached.tried = true;

    QString reason;
    // Vulkan first: one API for Windows and Linux, and the one this project tests on.
    {
        QVulkanInstance *instance = new QVulkanInstance; // owned for the life of the process
        if (instance->create()) {
            QRhiVulkanInitParams params;
            params.inst = instance;
            if (QRhi *rhi = QRhi::create(QRhi::Vulkan, &params)) {
                cached.rhi = rhi;
                cached.backend = QStringLiteral("vulkan");
                reason.clear();
            } else {
                reason = QStringLiteral("the Vulkan device could not be created");
            }
        } else {
            reason = QStringLiteral("no Vulkan instance could be created");
        }
    }
#ifdef COMP_GPU_HAS_D3D11
    if (!cached.rhi) {
        QRhiD3D11InitParams params;
        if (QRhi *rhi = QRhi::create(QRhi::D3D11, &params)) {
            cached.rhi = rhi;
            cached.backend = QStringLiteral("d3d11");
            reason.clear();
        } else if (reason.isEmpty()) {
            reason = QStringLiteral("Direct 3D 11 was not available either");
        }
    }
#endif
    if (!cached.rhi) {
        QRhiGles2InitParams params;
        if (QRhi *rhi = QRhi::create(QRhi::OpenGLES2, &params)) {
            cached.rhi = rhi;
            cached.backend = QStringLiteral("opengl");
            reason.clear();
        } else if (reason.isEmpty()) {
            reason = QStringLiteral("no graphics API could be initialized");
        }
    }

    cached.ok = cached.rhi != nullptr;
    cached.reason = reason;
    if (cached.ok)
        cached.device = cached.rhi->driverInfo().deviceName;
    return cached;
}

/// Six vertices of a quad in clip space with their texture coordinates; the rectangle is filled in
/// per layer, the texture coordinates never change.
void quadVertices(float x0, float y0, float x1, float y1, float *out)
{
    const float data[6][4] = {
        { x0, y0, 0.0f, 0.0f }, { x1, y0, 1.0f, 0.0f }, { x1, y1, 1.0f, 1.0f },
        { x0, y0, 0.0f, 0.0f }, { x1, y1, 1.0f, 1.0f }, { x0, y1, 0.0f, 1.0f },
    };
    std::memcpy(out, data, sizeof(data));
}

} // namespace

GpuInfo gpuInfo()
{
    GpuInfo info;
    Device &found = device();
    info.available = found.ok;
    info.backend = found.backend;
    info.device = found.device;
    info.reason = found.ok ? QString()
                           : (found.reason.isEmpty()
                                  ? QStringLiteral("the GPU path was not configured in this build")
                                  : found.reason);
    return info;
}

namespace {

/// Draws one tile of the canvas on the GPU and reads it back, straight alpha. `tile` is in document
/// pixels; the picture drawn is only that rectangle, so each tile is a small render target.
QImage renderTile(QRhi *rhi, const QSize &canvasSize, const QVector<GpuLayer> &layers,
                  const QRect &tile)
{
    Q_UNUSED(canvasSize);
    const QSize size = tile.size();

    const QShader vertexShader = loadShader(QStringLiteral("canvas.vert.qsb"));
    const QShader fragmentShader = loadShader(QStringLiteral("canvas.frag.qsb"));
    if (!vertexShader.isValid() || !fragmentShader.isValid()) {
        std::fprintf(stderr, "  [gpu] shader load failed in %s\n", COMP_SHADER_DIR);
        return QImage();
    }

    // The picture is drawn into an offscreen texture and read back, which is what a canvas that is
    // not on screen does anyway.
    QRhiTexture *canvas = rhi->newTexture(QRhiTexture::RGBA8, size, 1,
                                          QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource);
    if (!canvas->create()) {
        std::fprintf(stderr, "  [gpu] canvas texture create failed\n");
        return QImage();
    }
    QRhiTextureRenderTarget *target =
        rhi->newTextureRenderTarget({ QRhiColorAttachment(canvas) });
    QRhiRenderPassDescriptor *pass = target->newCompatibleRenderPassDescriptor();
    target->setRenderPassDescriptor(pass);
    if (!target->create()) {
        std::fprintf(stderr, "  [gpu] render target create failed\n");
        return QImage();
    }

    // One segment of six vertices per layer, so nothing has to be rewritten inside the pass.
    QRhiBuffer *vertices = rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                          sizeof(float) * 24 * layers.size());
    // One 256-byte slot per layer: a uniform buffer view has to start on a 256-byte boundary.
    const int uniformSlot = 256;
    QRhiBuffer *uniforms = rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                          uniformSlot * layers.size());
    if (!vertices->create() || !uniforms->create()) {
        std::fprintf(stderr, "  [gpu] buffers create failed\n");
        return QImage();
    }

    QRhiSampler *sampler = rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                           QRhiSampler::None, QRhiSampler::ClampToEdge,
                                           QRhiSampler::ClampToEdge);
    if (!sampler->create())
        return QImage();

    // One vertex layout shared by every layer; the textures and the bindings are per layer because a
    // sampled texture cannot be swapped inside a binding.
    QRhiVertexInputLayout layout;
    layout.setBindings({ QRhiVertexInputBinding(4 * sizeof(float)) });
    layout.setAttributes({
        QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float2, 0),
        QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float2, 2 * sizeof(float)),
    });

    QVector<QRhiTexture *> textures;
    QVector<QRhiShaderResourceBindings *> bindings;
    for (int index = 0; index < layers.size(); ++index) {
        const GpuLayer &layer = layers.at(index);
        QRhiTexture *texture = rhi->newTexture(QRhiTexture::RGBA8, layer.pixels.size(), 1);
        if (!texture->create())
            return QImage();
        QRhiShaderResourceBindings *resources = rhi->newShaderResourceBindings();
        resources->setBindings({
            QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                      texture, sampler),
            QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::FragmentStage,
                                                     uniforms, index * uniformSlot, 16),
        });
        if (!resources->create())
            return QImage();
        textures.append(texture);
        bindings.append(resources);
    }

    // Straight alpha in, premultiplied out: the blend is One / OneMinusSrcAlpha, so what lands in the
    // canvas is a premultiplied picture, which the read-back turns back into straight alpha.
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;

    bool ok = true;
    QVector<QRhiGraphicsPipeline *> pipelines;
    for (int index = 0; index < layers.size(); ++index) {
        QRhiGraphicsPipeline *pipeline = rhi->newGraphicsPipeline();
        pipeline->setShaderStages({
            { QRhiShaderStage::Vertex, vertexShader },
            { QRhiShaderStage::Fragment, fragmentShader },
        });
        pipeline->setVertexInputLayout(layout);
        pipeline->setShaderResourceBindings(bindings.at(index));
        pipeline->setRenderPassDescriptor(pass);
        pipeline->setTargetBlends({ blend });
        pipeline->setDepthTest(false);
        pipeline->setDepthWrite(false);
        if (!pipeline->create()) {
            std::fprintf(stderr, "  [gpu] pipeline create failed\n");
            ok = false;
            break;
        }
        pipelines.append(pipeline);
    }
    if (!ok)
        return QImage();

    QRhiCommandBuffer *commands = nullptr;
    rhi->beginOffscreenFrame(&commands);
    // Everything the draws need is in place before the pass opens: texture uploads and buffer writes
    // inside a pass are where drivers tend to disagree.
    const int segment = int(sizeof(float) * 24);
    QRhiResourceUpdateBatch *updates = rhi->nextResourceUpdateBatch();
    for (int index = 0; index < layers.size(); ++index) {
        const GpuLayer &layer = layers.at(index);
        float quad[24];
        // Document pixels to clip space: x right, y down, so the canvas keeps the picture's sense.
        const float left = float((layer.offset.x() - tile.x()) / size.width()) * 2.0f - 1.0f;
        const float top = float((layer.offset.y() - tile.y()) / size.height()) * 2.0f - 1.0f;
        const float right =
            float((layer.offset.x() + layer.pixels.width() - tile.x()) / size.width()) * 2.0f - 1.0f;
        const float bottom =
            float((layer.offset.y() + layer.pixels.height() - tile.y()) / size.height()) * 2.0f - 1.0f;
        // Vulkan hands the rows back bottom first and Direct 3D top first, so the quad is laid out
        // to match the back end in use rather than one orientation being declared correct.
        if (rhi->backend() == QRhi::Vulkan)
            quadVertices(left, top, right, bottom, quad);
        else
            quadVertices(left, -top, right, -bottom, quad);
        updates->updateDynamicBuffer(vertices, index * segment, segment, quad);
        updates->uploadTexture(textures.at(index), layer.pixels);
    }
    for (int index = 0; index < layers.size(); ++index) {
        const float opacity = float(layers.at(index).opacity);
        updates->updateDynamicBuffer(uniforms, index * uniformSlot, sizeof(float), &opacity);
    }
    commands->resourceUpdate(updates);

    // One pass for the whole canvas: a pass per layer would clear what the layer before it drew.
    commands->beginPass(target, QColor(0, 0, 0, 0), { 1.0f, 0 });
    for (int index = 0; index < layers.size(); ++index) {
        commands->setGraphicsPipeline(pipelines.at(index));
        commands->setViewport({ 0, 0, float(size.width()), float(size.height()) });
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput input(vertices, index * segment);
        commands->setVertexInput(0, 1, &input);
        commands->draw(6);
    }
    commands->endPass();

    QRhiReadbackResult readback;
    QRhiResourceUpdateBatch *readBack = rhi->nextResourceUpdateBatch();
    readBack->readBackTexture(QRhiReadbackDescription(canvas), &readback);
    commands->resourceUpdate(readBack);
    rhi->endOffscreenFrame();

    for (QRhiGraphicsPipeline *pipeline : pipelines)
        pipeline->destroy();
    for (int index = 0; index < textures.size(); ++index) {
        bindings.at(index)->destroy();
        textures.at(index)->destroy();
    }
    sampler->destroy();
    vertices->destroy();
    uniforms->destroy();
    target->destroy();
    pass->destroy();
    canvas->destroy();

    if (readback.data.isEmpty()) {
        std::fprintf(stderr, "  [gpu] read-back empty (%dx%d)\n", readback.pixelSize.width(),
                     readback.pixelSize.height());
        return QImage();
    }
    const QImage premultiplied(reinterpret_cast<const uchar *>(readback.data.constData()),
                               readback.pixelSize.width(), readback.pixelSize.height(),
                               readback.pixelSize.width() * 4, QImage::Format_RGBA8888);

    // The canvas holds premultiplied colors; the rest of the program uses straight alpha.
    QImage straight = premultiplied.copy();
    for (int y = 0; y < straight.height(); ++y) {
        uchar *line = straight.scanLine(y);
        for (int x = 0; x < straight.width(); ++x) {
            uchar *pixel = line + x * 4;
            const int alpha = pixel[3];
            if (alpha == 0 || alpha == 255)
                continue;
            for (int channel = 0; channel < 3; ++channel)
                pixel[channel] = uchar(std::min(255, (pixel[channel] * 255 + alpha / 2) / alpha));
        }
    }
    return straight;
}

} // namespace

QImage compositeLayersOnGpu(const QSize &size, const QVector<GpuLayer> &layers,
                            const QSize &tileSize)
{
    Device &found = device();
    if (!found.ok || layers.isEmpty() || size.isEmpty())
        return QImage();

    // The tiles, row by row. An empty or non-positive tile size means one tile of the whole canvas,
    // which is the untitled path.
    QVector<QRect> tiles;
    if (tileSize.isEmpty() || tileSize.width() <= 0 || tileSize.height() <= 0) {
        tiles.append(QRect(QPoint(0, 0), size));
    } else {
        for (int y = 0; y < size.height(); y += tileSize.height()) {
            for (int x = 0; x < size.width(); x += tileSize.width()) {
                tiles.append(QRect(x, y, std::min(tileSize.width(), size.width() - x),
                                   std::min(tileSize.height(), size.height() - y)));
            }
        }
    }

    QImage picture(size, QImage::Format_RGBA8888);
    picture.fill(0);
    for (const QRect &tile : tiles) {
        const QImage piece = renderTile(found.rhi, size, layers, tile);
        if (piece.isNull())
            return QImage();
        if (piece.size() != tile.size())
            return QImage();
        for (int row = 0; row < tile.height(); ++row)
            std::memcpy(picture.scanLine(tile.y() + row) + qint64(tile.x()) * 4,
                        piece.constScanLine(row), size_t(tile.width()) * 4);
    }
    return picture;
}

} // namespace comp
