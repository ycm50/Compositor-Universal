/// The GPU canvas through Qt's RHI. Vulkan is tried first because it is the same API on Windows and
/// Linux; Direct 3D 11 is the Windows fallback, and OpenGL the last resort. Which one a machine ends
/// up with is decided at run time, so one build serves every machine.
///
/// The compositing is one compute dispatch per layer: every invocation reads the canvas pixel it is
/// about to write, so no two invocations touch the same place and a single canvas is enough. Drawing
/// it as quads instead needs the canvas as a texture, which forces two canvases alternating, and that
/// path faults inside the Intel Vulkan driver (see docs/PORTING.md 8b).
///
/// A clipping stack gets a canvas of its own: its base and the layers clipped to it are drawn there,
/// then that canvas is composited onto the main one once, with the base's blend mode and opacity and
/// the base's coverage. That is what the CPU compositor does with a stack.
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

/// A coverage picture for a layer's own alpha, which is what a clipping stack hands down to the
/// layers riding on it, and what a stack takes as its own alpha when it is composited.
QImage coverageOf(const QImage &pixels)
{
    const QImage rgba = asRgba(pixels);
    QImage coverage(rgba.size(), QImage::Format_RGBA8888);
    for (int y = 0; y < rgba.height(); ++y) {
        const uchar *from = rgba.constScanLine(y);
        uchar *to = coverage.scanLine(y);
        for (int x = 0; x < rgba.width(); ++x) {
            const uchar alpha = from[x * 4 + 3];
            to[x * 4 + 0] = alpha;
            to[x * 4 + 1] = alpha;
            to[x * 4 + 2] = alpha;
            to[x * 4 + 3] = 255;
        }
    }
    return coverage;
}

/// A storage canvas of the tile size, with the pass descriptor that lets it be cleared.
struct Canvas {
    QRhiTexture *texture = nullptr;
    QRhiTextureRenderTarget *target = nullptr;
    QRhiRenderPassDescriptor *pass = nullptr;
    bool ownsPass = true;

    bool create(QRhi *rhi, const QSize &size, QRhiRenderPassDescriptor *shared = nullptr)
    {
        texture = rhi->newTexture(QRhiTexture::RGBA8, size, 1,
                                  QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource
                                      | QRhiTexture::UsedWithLoadStore);
        if (!texture->create())
            return false;
        target = rhi->newTextureRenderTarget({ QRhiColorAttachment(texture) });
        if (shared) {
            pass = shared;
            ownsPass = false;
        } else {
            pass = target->newCompatibleRenderPassDescriptor();
        }
        target->setRenderPassDescriptor(pass);
        return target->create();
    }

    void destroy()
    {
        if (target)
            target->destroy();
        if (pass && ownsPass)
            pass->destroy();
        if (texture)
            texture->destroy();
        target = nullptr;
        pass = nullptr;
        texture = nullptr;
    }
};

/// One dispatch: which canvas it writes, what it reads, and how it blends.
struct Step {
    int canvas = 0;       ///< 0 the main canvas, 1 the clipping group's canvas.
    int layer = -1;       ///< Index in `layers`, or -1 when the source is the group's canvas.
    int sourceKind = 0;   ///< 0 the layer texture, 1 the group canvas.
    int blend = 0;
    float opacity = 1.0f;
    int hasMask = 0;
    int hasClip = 0;      ///< 0 none, 1 multiply the source alpha, 2 replace it.
    QRhiTexture *clipTexture = nullptr;
    QPointF clipOffset;   ///< Where the coverage picture sits, for the stack composite step.
    QSize clipSize;
    int isAdjustment = 0;     ///< 1 when this entry maps the canvas through lookup tables.
    int lutByLuminance = 0;   ///< 1 when the table is keyed by luminance rather than per channel.
    int lutLayer = -1;        ///< Index in `layers` whose tables this step uses.
    int blurKind = 0;         ///< 0 none, 1 copy, 2 gaussian across, 3 gaussian down, 4 motion, 5 noise.
    float blurA = 0.0f;       ///< sigma, or the noise amount
    float blurB = 0.0f;       ///< kernel radius, or the motion distance
    float blurC = 0.0f;
    float dirX = 0.0f;
    float dirY = 0.0f;
    qint32 noiseSeed = 0;
    qint32 noiseGaussian = 0;
    qint32 noiseMono = 0;
    int effectKind = 0;       ///< 0 none, 1 shadow
    float effectSigma = 0.0f;
    float effectOpacity = 1.0f;
    float effectShiftX = 0.0f;
    float effectShiftY = 0.0f;
    float effectColor[3] = { 0.0f, 0.0f, 0.0f };
    float effectReach = 0.0f;
    float grainUnits = 1.0f;   ///< document units one pixel covers, for the grain field
    double bwWeights[6] = { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 };
    bool bwTint = false;
    double bwHue = 0.0;
    double bwSaturation = 0.0;
    int clearance = 0;    ///< 1 to clear this canvas before the dispatch (the start of a group).
};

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

    Canvas main;
    Canvas group;
    if (!main.create(rhi, size))
        return QImage();
    if (!group.create(rhi, size, main.pass))
        return QImage();

    QRhiSampler *sampler = rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest,
                                           QRhiSampler::None, QRhiSampler::ClampToEdge,
                                           QRhiSampler::ClampToEdge);
    if (!sampler->create())
        return QImage();

    // One transparent pixel stands in for a mask, a clipping shape or a layer texture a dispatch does
    // not use, so every binding always describes the same six slots.
    QRhiTexture *blank = rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1), 1);
    if (!blank->create())
        return QImage();

    QVector<QRhiTexture *> layerTextures;
    QVector<QRhiTexture *> maskTextures;
    QVector<QRhiTexture *> clipTextures;
    QVector<QRhiTexture *> coverageTextures;
    QVector<QRhiTexture *> channelTables;
    QVector<QRhiTexture *> luminanceTables;
    for (int index = 0; index < layers.size(); ++index) {
        const GpuLayer &layer = layers.at(index);
        // An adjustment entry has no pixels of its own; the slot still needs a texture to bind.
        const QSize pixelSize = layer.pixels.isNull() ? QSize(1, 1) : layer.pixels.size();
        QRhiTexture *texture = rhi->newTexture(QRhiTexture::RGBA8, pixelSize, 1);
        if (!texture->create())
            return QImage();
        layerTextures.append(texture);

        // The two tables an adjustment maps through, 256 wide and one tall.
        QRhiTexture *channelTable = blank;
        QRhiTexture *luminanceTable = blank;
        if (layer.adjustment.active()) {
            channelTable = rhi->newTexture(QRhiTexture::RGBA8, QSize(256, 1), 1);
            luminanceTable = rhi->newTexture(QRhiTexture::RGBA8, QSize(256, 1), 1);
            if (!channelTable->create() || !luminanceTable->create())
                return QImage();
        }
        channelTables.append(channelTable);
        luminanceTables.append(luminanceTable);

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

        // A layer that others are clipped to hands its coverage to the whole stack.
        QRhiTexture *coverage = blank;
        bool hasClipped = false;
        for (int other = 0; other < layers.size(); ++other) {
            if (layers.at(other).clipOf == index) {
                hasClipped = true;
                break;
            }
        }
        if (hasClipped && !layer.isFolder && !layer.pixels.isNull()) {
            coverage = rhi->newTexture(QRhiTexture::RGBA8, layer.pixels.size(), 1);
            if (!coverage->create())
                return QImage();
        }
        coverageTextures.append(coverage);
    }

    // The plan: what to dispatch and in which order. A base with layers clipped to it is drawn into
    // the group canvas first, then composited onto the main canvas once.
    QVector<Step> steps;
    QVector<bool> handled(layers.size(), false);
    for (int index = 0; index < layers.size(); ++index) {
        if (handled.at(index) || layers.at(index).clipOf >= 0)
            continue;
        if (layers.at(index).adjustment.active()) {
            const GpuLayer &layer = layers.at(index);
            const GpuAdjustment &adjustment = layer.adjustment;
            switch (adjustment.kind) {
            case GpuAdjustment::Kind::Table:
            case GpuAdjustment::Kind::Noise:
            case GpuAdjustment::Kind::Grain:
            case GpuAdjustment::Kind::BlackWhite: {
                Step step;
                step.canvas = 0;
                step.layer = index;
                step.isAdjustment = 1;
                step.lutLayer = index;
                step.blend = int(layer.blend);
                step.opacity = float(layer.opacity);
                step.hasMask = layer.mask.isNull() ? 0 : 1;
                if (adjustment.kind == GpuAdjustment::Kind::Table) {
                    step.lutByLuminance = adjustment.byLuminance ? 1 : 0;
                } else if (adjustment.kind == GpuAdjustment::Kind::Noise) {
                    step.blurKind = 5;
                    step.blurA = float(adjustment.amount);
                    step.noiseSeed = qint32(adjustment.seed);
                    step.noiseGaussian = adjustment.noiseGaussian ? 1 : 0;
                    step.noiseMono = adjustment.monochromeNoise ? 1 : 0;
                } else if (adjustment.kind == GpuAdjustment::Kind::Grain) {
                    step.blurKind = 6;
                    step.blurA = float(adjustment.amount);
                    step.blurB = float(adjustment.grainSize);
                    step.blurC = float(adjustment.grainRoughness);
                    step.grainUnits = float(adjustment.unitsPerPixel);
                    step.noiseSeed = qint32(adjustment.seed);
                } else {
                    step.blurKind = 7;
                    for (int weight = 0; weight < 6; ++weight)
                        step.bwWeights[weight] = adjustment.bwWeights[weight];
                    step.bwTint = adjustment.bwTint;
                    step.bwHue = adjustment.bwTintHue;
                    step.bwSaturation = adjustment.bwTintSaturation / 100.0;
                }
                steps.append(step);
                break;
            }
            case GpuAdjustment::Kind::GaussianBlur: {
                // Two separable passes, each reading a copy: the pass that writes a canvas cannot
                // read it at the same time.
                const int radius = std::max(1, int(std::ceil(adjustment.sigma * 3.0)));
                Step copyIn;
                copyIn.canvas = 1;
                copyIn.sourceKind = 2;
                copyIn.blurKind = 1;
                steps.append(copyIn);
                Step across;
                across.canvas = 0;
                across.sourceKind = 2;
                across.blurKind = 2;
                across.blurA = float(adjustment.sigma);
                across.blurB = float(radius);
                across.opacity = float(layer.opacity);
                across.blend = int(layer.blend);
                steps.append(across);
                Step copyBack;
                copyBack.canvas = 1;
                copyBack.sourceKind = 2;
                copyBack.blurKind = 1;
                steps.append(copyBack);
                Step down;
                down.canvas = 0;
                down.sourceKind = 2;
                down.blurKind = 3;
                down.blurA = float(adjustment.sigma);
                down.blurB = float(radius);
                steps.append(down);
                break;
            }
            case GpuAdjustment::Kind::MotionBlur: {
                const double radians = adjustment.angle * 3.14159265358979323846 / 180.0;
                Step copyIn;
                copyIn.canvas = 1;
                copyIn.sourceKind = 2;
                copyIn.blurKind = 1;
                steps.append(copyIn);
                Step streak;
                streak.canvas = 0;
                streak.sourceKind = 2;
                streak.blurKind = 4;
                // The streak distance goes in the slot the shader reads it from (blur.w), not the
                // radius slot a gaussian uses.
                streak.blurC = float(adjustment.distance);
                streak.dirX = float(std::cos(radians));
                streak.dirY = float(std::sin(radians));
                steps.append(streak);
                break;
            }
            case GpuAdjustment::Kind::None:
                break;
            }
            continue;
        }
        QVector<int> clipped;
        for (int other = index + 1; other < layers.size(); ++other) {
            if (layers.at(other).clipOf == index) {
                clipped.append(other);
                handled[other] = true;
            }
        }
        const GpuLayer &base = layers.at(index);
        // A shadow goes down before the layer it belongs to, reading the layer's own texture.
        if (base.shadow.enabled && base.shadow.opacity > 0.0) {
            Step shadow;
            shadow.canvas = 0;
            shadow.layer = index;
            shadow.sourceKind = 3;
            shadow.effectKind = 1;
            shadow.effectSigma = float(std::max(base.shadow.sigma, 0.05));
            shadow.effectOpacity = float(base.shadow.opacity);
            shadow.effectShiftX = float(base.shadow.offset.x());
            shadow.effectShiftY = float(base.shadow.offset.y());
            const QColor color = base.shadow.color;
            shadow.effectColor[0] = float(color.redF());
            shadow.effectColor[1] = float(color.greenF());
            shadow.effectColor[2] = float(color.blueF());
            steps.append(shadow);
        }
        // A glow and an outside stroke also go down before the layer.
        if (base.stroke.enabled && base.stroke.opacity > 0.0 && base.stroke.reach > 0.0) {
            Step stroke;
            stroke.canvas = 0;
            stroke.layer = index;
            stroke.sourceKind = 3;
            stroke.effectKind = 3;
            stroke.effectSigma = 0.0f;
            stroke.effectOpacity = float(base.stroke.opacity);
            stroke.effectReach = float(std::max(1.0, std::round(base.stroke.reach)));
            const QColor color = base.stroke.color;
            stroke.effectColor[0] = float(color.redF());
            stroke.effectColor[1] = float(color.greenF());
            stroke.effectColor[2] = float(color.blueF());
            steps.append(stroke);
        }
        if (base.glow.enabled && base.glow.opacity > 0.0 && base.glow.sigma > 0.0) {
            Step glow;
            glow.canvas = 0;
            glow.layer = index;
            glow.sourceKind = 3;
            glow.effectKind = 2;
            glow.effectSigma = float(base.glow.sigma);
            glow.effectOpacity = float(base.glow.opacity);
            const QColor color = base.glow.color;
            glow.effectColor[0] = float(color.redF());
            glow.effectColor[1] = float(color.greenF());
            glow.effectColor[2] = float(color.blueF());
            steps.append(glow);
        }
        if (clipped.isEmpty()) {
            Step step;
            step.canvas = 0;
            step.layer = index;
            step.blend = int(base.blend);
            step.opacity = float(base.opacity);
            step.hasMask = base.mask.isNull() ? 0 : 1;
            step.hasClip = base.clipAlpha.isNull() ? 0 : 1;
            step.clipTexture = clipTextures.at(index);
            steps.append(step);
            continue;
        }
        // The base goes into the group canvas on its own, then each layer clipped to it. A folder has
        // no pixels of its own, so only its children are drawn.
        if (!base.isFolder) {
            Step open;
            open.canvas = 1;
            open.layer = index;
            open.clearance = 1;
            open.opacity = 1.0f;
            open.hasMask = base.mask.isNull() ? 0 : 1;
            steps.append(open);
        } else {
            Step clear;
            clear.canvas = 1;
            clear.clearance = 1;
            clear.opacity = 0.0f;
            steps.append(clear);
        }
        for (int clippedIndex : clipped) {
            const GpuLayer &child = layers.at(clippedIndex);
            Step step;
            step.canvas = 1;
            step.layer = clippedIndex;
            step.blend = int(child.blend);
            step.opacity = float(child.opacity);
            step.hasMask = child.mask.isNull() ? 0 : 1;
            step.hasClip = child.clipAlpha.isNull() ? 0 : 1;
            step.clipTexture = clipTextures.at(clippedIndex);
            steps.append(step);
        }
        // The stack, as one thing, with the base's mode, opacity and coverage.
        Step composite;
        composite.canvas = 0;
        composite.layer = -1;
        composite.sourceKind = 1;
        composite.blend = int(base.blend);
        composite.opacity = float(base.opacity);
        // A clipping stack takes the base's coverage; a folder has no pixels of its own, so it keeps
        // the alpha its children built up.
        if (!base.isFolder) {
            composite.hasClip = 2;
            composite.clipTexture = coverageTextures.at(index);
            composite.clipOffset = base.offset;
            composite.clipSize = base.pixels.size();
        }
        steps.append(composite);
    }

    // One uniform slot per dispatch, 256-byte aligned; the block itself is 304 bytes; the slot is 512.
    const int uniformSlot = 512;
    QRhiBuffer *uniforms = rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                          uniformSlot * std::max(1, int(steps.size())));
    if (!uniforms->create())
        return QImage();

    // The bindings differ per dispatch: which canvas is written, which layer is read.
    QVector<QRhiShaderResourceBindings *> stageBindings;
    for (int index = 0; index < steps.size(); ++index) {
        const Step &step = steps.at(index);
        QRhiTexture *written = step.canvas == 0 ? main.texture : group.texture;
        // The "other" canvas is what a stack composite reads. It must never be the one being written:
        // one image bound both as a storage write and as a storage read is undefined, and Direct 3D
        // returns garbage for it where Vulkan happened to cope.
        QRhiTexture *other = step.canvas == 0 ? group.texture : main.texture;
        QRhiTexture *read = step.layer >= 0 ? layerTextures.at(step.layer) : blank;
        QRhiTexture *mask = step.layer >= 0 ? maskTextures.at(step.layer) : blank;
        QRhiTexture *clip = step.clipTexture ? step.clipTexture : blank;

        QRhiShaderResourceBindings *resources = rhi->newShaderResourceBindings();
        QVector<QRhiShaderResourceBinding> list;
        list.append(QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::ComputeStage, uniforms, index * uniformSlot, 304));
        list.append(QRhiShaderResourceBinding::sampledTexture(
            1, QRhiShaderResourceBinding::ComputeStage, read, sampler));
        list.append(QRhiShaderResourceBinding::sampledTexture(
            2, QRhiShaderResourceBinding::ComputeStage, mask, sampler));
        list.append(QRhiShaderResourceBinding::sampledTexture(
            3, QRhiShaderResourceBinding::ComputeStage, clip, sampler));
        list.append(QRhiShaderResourceBinding::imageLoadStore(
            4, QRhiShaderResourceBinding::ComputeStage, written, 0));
        list.append(QRhiShaderResourceBinding::imageLoadStore(
            5, QRhiShaderResourceBinding::ComputeStage, other, 0));
        QRhiTexture *channelTable = step.lutLayer >= 0 ? channelTables.at(step.lutLayer) : blank;
        QRhiTexture *luminanceTable = step.lutLayer >= 0 ? luminanceTables.at(step.lutLayer) : blank;
        list.append(QRhiShaderResourceBinding::sampledTexture(
            6, QRhiShaderResourceBinding::ComputeStage, channelTable, sampler));
        list.append(QRhiShaderResourceBinding::sampledTexture(
            7, QRhiShaderResourceBinding::ComputeStage, luminanceTable, sampler));
        resources->setBindings(list.begin(), list.end());
        if (!resources->create())
            return QImage();
        stageBindings.append(resources);
    }

    QRhiComputePipeline *pipeline = rhi->newComputePipeline();
    pipeline->setShaderStage({ QRhiShaderStage::Compute, shader });
    pipeline->setShaderResourceBindings(stageBindings.value(0));
    if (!pipeline->create())
        return QImage();

    QRhiCommandBuffer *commands = nullptr;
    rhi->beginOffscreenFrame(&commands);

    // Both canvases start empty. They are render targets, so they are cleared rather than uploaded
    // into; the group canvas is cleared again at the start of every stack.
    commands->beginPass(main.target, QColor(0, 0, 0, 0), { 1.0f, 0 });
    commands->endPass();
    commands->beginPass(group.target, QColor(0, 0, 0, 0), { 1.0f, 0 });
    commands->endPass();

    QRhiResourceUpdateBatch *updates = rhi->nextResourceUpdateBatch();
    for (int index = 0; index < layers.size(); ++index) {
        if (!layers.at(index).pixels.isNull())
            updates->uploadTexture(layerTextures.at(index), asRgba(layers.at(index).pixels));
        if (maskTextures.at(index) != blank)
            updates->uploadTexture(maskTextures.at(index), asRgba(layers.at(index).mask));
        if (clipTextures.at(index) != blank)
            updates->uploadTexture(clipTextures.at(index), asRgba(layers.at(index).clipAlpha));
        if (coverageTextures.at(index) != blank)
            updates->uploadTexture(coverageTextures.at(index), coverageOf(layers.at(index).pixels));
        if (channelTables.at(index) != blank) {
            updates->uploadTexture(channelTables.at(index), asRgba(layers.at(index).adjustment.channelLut));
            updates->uploadTexture(luminanceTables.at(index),
                                   asRgba(layers.at(index).adjustment.luminanceLut));
        }
    }
    for (int index = 0; index < steps.size(); ++index) {
        const Step &step = steps.at(index);
        // Laid out the way std140 wants it: eight 32-bit values, then two vec4s.
        struct Block {
            float opacity;
            qint32 blend;
            qint32 hasMask;
            qint32 hasClip;
            qint32 sourceKind;
            qint32 isAdjustment;
            qint32 lutByLuminance;
            qint32 padding1;
            float tileRect[4];
            float layerRect[4];
            float blur[4];
            float blurDir[4];
            qint32 noise[4];
            float effect[4];
            float effectShift[4];
            float effectColor[4];
            float warp0[4];
            float warp1[4];
            float warp2[4];
            float warpInfo[4];
            float overlay[4];
            float grain[4];
            float bw0[4];
            float bw1[4];
            float bw2[4];
        } block{};
        block.opacity = step.opacity;
        block.blend = step.blend;
        block.hasMask = step.hasMask;
        block.hasClip = step.hasClip;
        block.sourceKind = step.sourceKind;
        block.isAdjustment = step.isAdjustment;
        block.lutByLuminance = step.lutByLuminance;
        block.padding1 = 0;
        block.blur[0] = float(step.blurKind);
        block.blur[1] = step.blurA;
        block.blur[2] = step.blurB;
        block.blur[3] = step.blurC;
        block.blurDir[0] = step.dirX;
        block.blurDir[1] = step.dirY;
        block.blurDir[2] = 0.0f;
        block.blurDir[3] = 0.0f;
        block.noise[0] = step.noiseSeed;
        block.noise[1] = step.noiseGaussian;
        block.noise[2] = step.noiseMono;
        block.noise[3] = 0;
        block.effect[0] = float(step.effectKind);
        block.effect[1] = step.effectSigma;
        block.effect[2] = step.effectKind == 3
                              ? step.effectReach
                              : float(std::max(1, int(std::ceil(step.effectSigma * 3.0))));
        block.effect[3] = step.effectOpacity;
        block.effectShift[0] = step.effectShiftX;
        block.effectShift[1] = step.effectShiftY;
        block.effectShift[2] = 0.0f;
        block.effectShift[3] = 0.0f;
        block.effectColor[0] = step.effectColor[0];
        block.effectColor[1] = step.effectColor[1];
        block.effectColor[2] = step.effectColor[2];
        block.effectColor[3] = 0.0f;
        // A layer drawn through its free transform carries the matrix the CPU solved.
        const GpuWarp *warp = nullptr;
        if (step.layer >= 0 && step.sourceKind == 0 && layers.at(step.layer).warp.enabled)
            warp = &layers.at(step.layer).warp;
        for (int row = 0; row < 3; ++row) {
            float values[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            if (warp) {
                values[0] = float(warp->inverse[row * 3 + 0]);
                values[1] = float(warp->inverse[row * 3 + 1]);
                values[2] = float(warp->inverse[row * 3 + 2]);
            }
            for (int channel = 0; channel < 4; ++channel) {
                if (row == 0)
                    block.warp0[channel] = values[channel];
                else if (row == 1)
                    block.warp1[channel] = values[channel];
                else
                    block.warp2[channel] = values[channel];
            }
        }
        block.warpInfo[0] = warp ? float(warp->sourceSize.width()) : 0.0f;
        block.warpInfo[1] = warp ? float(warp->sourceSize.height()) : 0.0f;
        block.warpInfo[2] = (warp && warp->bicubic) ? 1.0f : 0.0f;
        block.warpInfo[3] = warp ? 1.0f : 0.0f;
        // Effects painted onto the layer itself reuse the effect slots a layer step does not use.
        block.overlay[0] = 0.0f;
        block.overlay[1] = 0.0f;
        block.overlay[2] = 0.0f;
        block.overlay[3] = 0.0f;
        block.grain[0] = step.blurA;
        block.grain[1] = step.blurB;
        block.grain[2] = step.blurC;
        block.grain[3] = step.grainUnits;
        block.bw0[0] = float(step.bwWeights[0]);
        block.bw0[1] = float(step.bwWeights[1]);
        block.bw0[2] = float(step.bwWeights[2]);
        block.bw0[3] = float(step.bwWeights[3]);
        block.bw1[0] = float(step.bwWeights[4]);
        block.bw1[1] = float(step.bwWeights[5]);
        block.bw1[2] = float(step.bwSaturation);
        block.bw1[3] = 0.0f;
        block.bw2[0] = step.bwTint ? 1.0f : 0.0f;
        block.bw2[1] = 0.0f;
        block.bw2[2] = 0.0f;
        block.bw2[3] = 0.0f;
        if (step.layer >= 0 && step.sourceKind == 0) {
            const GpuLayer &drawn = layers.at(step.layer);
            if (drawn.overlay.enabled && drawn.overlay.opacity > 0.0) {
                block.overlay[0] = float(drawn.overlay.color.redF());
                block.overlay[1] = float(drawn.overlay.color.greenF());
                block.overlay[2] = float(drawn.overlay.color.blueF());
                block.overlay[3] = float(drawn.overlay.opacity);
            }
            const GpuInnerEffect *inner = nullptr;
            if (drawn.innerShadow.enabled && drawn.innerShadow.opacity > 0.0
                && drawn.innerShadow.sigma > 0.0)
                inner = &drawn.innerShadow;
            else if (drawn.innerGlow.enabled && drawn.innerGlow.opacity > 0.0
                     && drawn.innerGlow.sigma > 0.0)
                inner = &drawn.innerGlow;
            if (inner) {
                block.effect[0] = inner->shadow ? 5.0f : 4.0f;
                block.effect[1] = float(std::max(inner->sigma, 0.05));
                block.effect[2] = float(std::max(1, int(std::ceil(inner->sigma * 3.0))));
                block.effect[3] = float(inner->opacity);
                block.effectShift[0] = float(inner->offset.x());
                block.effectShift[1] = float(inner->offset.y());
                const QColor color = inner->color;
                block.effectColor[0] = float(color.redF());
                block.effectColor[1] = float(color.greenF());
                block.effectColor[2] = float(color.blueF());
            }
        }
        if (step.layer >= 0 && layers.at(step.layer).warp.enabled)
            std::fprintf(stderr, "  [gpu] warp uniform for layer %d: enabled=%.0f matrix %.3f %.3f %.3f\\n",
                         step.layer, double(block.warpInfo[3]), double(block.warp0[0]),
                         double(block.warp1[1]), double(block.warp2[2]));
        block.tileRect[0] = float(tile.x());
        block.tileRect[1] = float(tile.y());
        block.tileRect[2] = float(size.width());
        block.tileRect[3] = float(size.height());
        // A stack composite reads its coverage picture, which is the base layer's size, so the
        // rectangle it maps through has to be the base's rather than the whole tile.
        // An adjustment reads the canvas itself, so its rectangle is the whole tile.
        const QSize layerSize = step.isAdjustment == 1
                                    ? size
                                    : step.sourceKind == 1 ? step.clipSize
                                    : step.layer >= 0      ? layers.at(step.layer).pixels.size()
                                                           : size;
        const QPointF layerOffset = step.isAdjustment == 1
                                        ? QPointF(0, 0)
                                        : step.sourceKind == 1 ? step.clipOffset
                                        : step.layer >= 0      ? layers.at(step.layer).offset
                                                               : QPointF(0, 0);
        block.layerRect[0] = float(layerOffset.x());
        block.layerRect[1] = float(layerOffset.y());
        block.layerRect[2] = float(layerSize.width());
        block.layerRect[3] = float(layerSize.height());
        updates->updateDynamicBuffer(uniforms, index * uniformSlot, int(sizeof(block)), &block);
    }
    commands->resourceUpdate(updates);

    const int groupX = (size.width() + 7) / 8;
    const int groupY = (size.height() + 7) / 8;
    for (int index = 0; index < steps.size(); ++index) {
        const Step &step = steps.at(index);
        if (step.clearance == 1) {
            commands->beginPass(group.target, QColor(0, 0, 0, 0), { 1.0f, 0 });
            commands->endPass();
        }
        // A folder only needed the clear; it has nothing of its own to draw.
        if (step.layer < 0 && step.sourceKind == 0)
            continue;
        commands->beginComputePass();
        commands->setComputePipeline(pipeline);
        commands->setShaderResources(stageBindings.at(index));
        commands->dispatch(groupX, groupY, 1);
        commands->endComputePass();
    }

    QRhiReadbackResult readback;
    QRhiResourceUpdateBatch *readBack = rhi->nextResourceUpdateBatch();
    readBack->readBackTexture(QRhiReadbackDescription(main.texture), &readback);
    commands->resourceUpdate(readBack);
    rhi->endOffscreenFrame();

    pipeline->destroy();
    for (QRhiShaderResourceBindings *bindings : stageBindings)
        bindings->destroy();
    for (int index = 0; index < layers.size(); ++index) {
        layerTextures.at(index)->destroy();
        if (maskTextures.at(index) != blank)
            maskTextures.at(index)->destroy();
        if (clipTextures.at(index) != blank)
            clipTextures.at(index)->destroy();
        if (coverageTextures.at(index) != blank)
            coverageTextures.at(index)->destroy();
        if (channelTables.at(index) != blank) {
            channelTables.at(index)->destroy();
            luminanceTables.at(index)->destroy();
        }
    }
    blank->destroy();
    sampler->destroy();
    uniforms->destroy();
    group.destroy();
    main.destroy();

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
