/// The GPU canvas through Qt's RHI. Vulkan is tried first because it is the same API on Windows and
/// Linux; Direct 3D 11 is the Windows fallback, and OpenGL the last resort. Which one a machine ends
/// up with is decided at run time, so one build serves every machine.
///
/// The compositing is one compute dispatch per layer: every invocation reads the canvas pixel it is
/// about to write, so no two invocations touch the same place and a single canvas is enough. Drawing
/// it as quads instead needs the canvas as a texture, which forces two canvases alternating, and that
/// path faults inside the Intel Vulkan driver (see docs/PORTING.md 8b).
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

#include <algorithm>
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

/// Turns a picture into the straight RGBA a sampler and a storage image both want.
QImage asRgba(const QImage &image)
{
    if (image.isNull())
        return image;
    if (image.format() == QImage::Format_RGBA8888)
        return image;
    return image.convertToFormat(QImage::Format_RGBA8888);
}

/// Composites one tile of the canvas and reads it back, straight alpha. `tile` is in document pixels;
/// only that rectangle is drawn, so each tile is a small canvas.
QImage renderTile(QRhi *rhi, const QVector<GpuLayer> &layers, const QRect &tile)
{
    const QSize size = tile.size();
    const QShader shader = loadShader(QStringLiteral("canvas.comp.qsb"));
    if (!shader.isValid()) {
        std::fprintf(stderr, "  [gpu] compute shader load failed in %s\n", COMP_SHADER_DIR);
        return QImage();
    }

    // A canvas that a compute dispatch can write and that can then be read back. The render target
    // flag is what lets it be cleared before the first layer.
    QRhiTexture *canvas =
        rhi->newTexture(QRhiTexture::RGBA8, size, 1,
                        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource
                            | QRhiTexture::UsedWithLoadStore);
    if (!canvas->create())
        return QImage();
    QRhiTextureRenderTarget *clearTarget =
        rhi->newTextureRenderTarget({ QRhiColorAttachment(canvas) });
    QRhiRenderPassDescriptor *clearPass = clearTarget->newCompatibleRenderPassDescriptor();
    clearTarget->setRenderPassDescriptor(clearPass);
    if (!clearTarget->create())
        return QImage();

    // One uniform slot per layer, 256-byte aligned; the block itself is 48 bytes.
    const int uniformSlot = 256;
    QRhiBuffer *uniforms = rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                          uniformSlot * layers.size());
    if (!uniforms->create())
        return QImage();

    QRhiSampler *sampler = rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                           QRhiSampler::None, QRhiSampler::ClampToEdge,
                                           QRhiSampler::ClampToEdge);
    if (!sampler->create())
        return QImage();

    // One transparent pixel stands in for a mask or a clipping shape a layer does not have, so the
    // bindings always describe the same set of samplers.
    QRhiTexture *blank = rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1), 1);
    if (!blank->create())
        return QImage();

    QRhiComputePipeline *pipeline = rhi->newComputePipeline();
    pipeline->setShaderStage({ QRhiShaderStage::Compute, shader });

    QVector<QRhiTexture *> layerTextures;
    QVector<QRhiTexture *> maskTextures;
    QVector<QRhiTexture *> clipTextures;
    QVector<QRhiShaderResourceBindings *> bindings;
    for (int index = 0; index < layers.size(); ++index) {
        const GpuLayer &layer = layers.at(index);
        QRhiTexture *texture = rhi->newTexture(QRhiTexture::RGBA8, layer.pixels.size(), 1);
        if (!texture->create())
            return QImage();
        layerTextures.append(texture);

        QRhiTexture *mask = blank;
        if (!layer.mask.isNull()) {
            mask = rhi->newTexture(QRhiTexture::RGBA8, layer.mask.size(), 1);
            if (!mask->create())
                return QImage();
        }
        maskTextures.append(mask);

        QRhiTexture *clip = blank;
        if (!layer.clipAlpha.isNull()) {
            clip = rhi->newTexture(QRhiTexture::RGBA8, layer.clipAlpha.size(), 1);
            if (!clip->create())
                return QImage();
        }
        clipTextures.append(clip);

        QRhiShaderResourceBindings *resources = rhi->newShaderResourceBindings();
        QVector<QRhiShaderResourceBinding> list;
        list.append(QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::ComputeStage, uniforms, index * uniformSlot, 48));
        list.append(QRhiShaderResourceBinding::sampledTexture(
            1, QRhiShaderResourceBinding::ComputeStage, texture, sampler));
        list.append(QRhiShaderResourceBinding::sampledTexture(
            2, QRhiShaderResourceBinding::ComputeStage, mask, sampler));
        list.append(QRhiShaderResourceBinding::sampledTexture(
            3, QRhiShaderResourceBinding::ComputeStage, clip, sampler));
        list.append(QRhiShaderResourceBinding::imageLoadStore(
            4, QRhiShaderResourceBinding::ComputeStage, canvas, 0));
        resources->setBindings(list.begin(), list.end());
        if (!resources->create())
            return QImage();
        bindings.append(resources);
    }

    // The pipeline wants a set of bindings up front; the dispatches use their own.
    pipeline->setShaderResourceBindings(bindings.value(0));
    if (!pipeline->create())
        return QImage();

    QRhiCommandBuffer *commands = nullptr;
    rhi->beginOffscreenFrame(&commands);

    // The canvas starts empty. It is a render target, so it is cleared rather than uploaded into.
    commands->beginPass(clearTarget, QColor(0, 0, 0, 0), { 1.0f, 0 });
    commands->endPass();

    QRhiResourceUpdateBatch *updates = rhi->nextResourceUpdateBatch();
    for (int index = 0; index < layers.size(); ++index) {
        const GpuLayer &layer = layers.at(index);
        updates->uploadTexture(layerTextures.at(index), asRgba(layer.pixels));
        if (maskTextures.at(index) != blank)
            updates->uploadTexture(maskTextures.at(index), asRgba(layer.mask));
        if (clipTextures.at(index) != blank)
            updates->uploadTexture(clipTextures.at(index), asRgba(layer.clipAlpha));

        // Laid out the way std140 wants it: four 32-bit values, then two vec4s.
        struct Block {
            float opacity;
            qint32 blend;
            qint32 hasMask;
            qint32 hasClip;
            float tileRect[4];
            float layerRect[4];
        } block{};
        block.opacity = float(layer.opacity);
        block.blend = qint32(int(layer.blend));
        block.hasMask = layer.mask.isNull() ? 0 : 1;
        block.hasClip = layer.clipAlpha.isNull() ? 0 : 1;
        block.tileRect[0] = float(tile.x());
        block.tileRect[1] = float(tile.y());
        block.tileRect[2] = float(size.width());
        block.tileRect[3] = float(size.height());
        block.layerRect[0] = float(layer.offset.x());
        block.layerRect[1] = float(layer.offset.y());
        block.layerRect[2] = float(layer.pixels.width());
        block.layerRect[3] = float(layer.pixels.height());
        updates->updateDynamicBuffer(uniforms, index * uniformSlot, int(sizeof(block)), &block);
    }
    commands->resourceUpdate(updates);

    const int groupX = (size.width() + 7) / 8;
    const int groupY = (size.height() + 7) / 8;
    for (int index = 0; index < layers.size(); ++index) {
        commands->beginComputePass();
        commands->setComputePipeline(pipeline);
        commands->setShaderResources(bindings.at(index));
        commands->dispatch(groupX, groupY, 1);
        commands->endComputePass();
    }

    QRhiReadbackResult readback;
    QRhiResourceUpdateBatch *readBack = rhi->nextResourceUpdateBatch();
    readBack->readBackTexture(QRhiReadbackDescription(canvas), &readback);
    commands->resourceUpdate(readBack);
    rhi->endOffscreenFrame();

    pipeline->destroy();
    for (int index = 0; index < bindings.size(); ++index) {
        bindings.at(index)->destroy();
        layerTextures.at(index)->destroy();
        if (maskTextures.at(index) != blank)
            maskTextures.at(index)->destroy();
        if (clipTextures.at(index) != blank)
            clipTextures.at(index)->destroy();
    }
    blank->destroy();
    sampler->destroy();
    uniforms->destroy();
    clearTarget->destroy();
    clearPass->destroy();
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

QImage compositeLayersOnGpu(const QSize &size, const QVector<GpuLayer> &layers,
                            const QSize &tileSize)
{
    Device &found = device();
    if (!found.ok || layers.isEmpty() || size.isEmpty())
        return QImage();

    // The tiles, row by row. An empty or non-positive tile size means one tile of the whole canvas.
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
        const QImage piece = renderTile(found.rhi, layers, tile);
        if (piece.isNull() || piece.size() != tile.size())
            return QImage();
        for (int row = 0; row < tile.height(); ++row)
            std::memcpy(picture.scanLine(tile.y() + row) + qint64(tile.x()) * 4,
                        piece.constScanLine(row), size_t(tile.width()) * 4);
    }
    return picture;
}

} // namespace comp
