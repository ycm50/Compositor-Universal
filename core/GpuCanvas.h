#pragma once

#include "Adjustment.h"
#include "Geometry.h"
#include "Types.h"

#include <QImage>
#include <QPointF>
#include <QString>
#include <QVector>

namespace comp {

/// What the GPU side of this build can do, and what it found on this machine. Two files implement
/// everything below and CMake compiles one of them: `GpuCanvasRhi.cpp` when Qt's RHI and a Vulkan
/// loader are both present, `GpuCanvasNone.cpp` otherwise. No shared source needs a feature macro.
struct GpuInfo {
    bool available = false;
    /// Which graphics API the backend would use, for the log and the report ("vulkan", "d3d11", ...).
    QString backend;
    /// The adapter's name as the driver reports it.
    QString device;
    /// Why the GPU path is not available, in words a person can act on.
    QString reason;
};

/// Probes the machine. Cheap enough to call once at startup, and it caches its answer.
GpuInfo gpuInfo();

/// What a colour adjustment becomes on the GPU: tables for the kinds that are a per-pixel map, or the
/// parameters of a neighbourhood pass. The tables are built by running the CPU's own adjustment over a
/// 256-wide ramp, which is what keeps the two sides' numbers identical rather than merely close.
struct GpuAdjustment {
    /// How the adjustment is carried out on the GPU.
    enum class Kind {
        None,
        Table,        ///< a per-pixel colour map, through the tables below
        GaussianBlur, ///< separable blur, two passes
        MotionBlur,   ///< one pass along an angle
        Noise,        ///< per-pixel hash noise, no neighbourhood needed
        Grain,        ///< the smooth seeded field grain uses, with its size and roughness
        BlackWhite,   ///< the six-colour mixer, which is a per-pixel function after all
    };
    Kind kind = Kind::None;

    /// The tables a `Table` adjustment maps through.
    QImage channelLut;   ///< 256x1 RGBA8; R, G and B each map their own channel.
    QImage luminanceLut; ///< 256x1 RGBA8; the mapping for a gray input.
    bool byLuminance = false;

    /// What the neighbourhood kinds need.
    double sigma = 0;    ///< gaussian: the sigma the kernel is built from
    double angle = 0;    ///< motion: degrees
    double distance = 0; ///< motion: pixels
    double amount = 0;   ///< noise and grain: percent
    double grainSize = 1;        ///< grain: how many pixels a feature spans
    double grainRoughness = 50;  ///< grain: how much of the finer field comes through
    double unitsPerPixel = 1;    ///< grain: document units one pixel covers
    /// black and white: the six colour-range weights, and the tint that can go over the gray.
    double bwWeights[6] = { 0.4, 0.6, 0.4, 0.6, 0.2, 0.8 };
    bool bwTint = false;
    double bwTintHue = 40;
    double bwTintSaturation = 20;
    bool noiseGaussian = false;
    bool monochromeNoise = false;
    std::uint32_t seed = 0;

    bool active() const { return kind != Kind::None; }
};

/// Works out how `adjustment` can be carried out on the GPU. False when it cannot be: the kinds that
/// need a three-dimensional table or a cube, and the gaussian blurs whose radius one dispatch cannot
/// carry, are left to the CPU rather than approximated here.
bool makeGpuAdjustment(const Adjustment &adjustment, GpuAdjustment *out);

/// A drop shadow around a layer: the layer's own shape, softened by a gaussian, offset, and painted in
/// one colour underneath it. `sigma` is the blur the CPU builds the shadow with, which is half the
/// effect's blur.
struct GpuShadow {
    bool enabled = false;
    QPointF offset;      ///< in document pixels
    double sigma = 0;
    QColor color{0, 0, 0};
    double opacity = 1.0;
};

/// A warp of a layer: the picture bent so its four corners land where the free transform put them.
/// The matrix is the one the warp is sampled with — destination pixel to the unit square — so the
/// shader does the same arithmetic the CPU does.
struct GpuWarp {
    bool enabled = false;
    double inverse[9] = {};
    QSize sourceSize;
    bool bicubic = false;
};

/// Works out the matrix `applyFreeTransform` would sample with, so the GPU can warp the same picture.
bool makeGpuWarp(const FreeTransformCorners &corners, const QSize &sourceSize, bool bicubic,
                 GpuWarp *out);

/// A glow around a layer: its shape blurred and painted outside it.
struct GpuOuterGlow {
    bool enabled = false;
    double sigma = 0;
    QColor color{255, 255, 255};
    double opacity = 1.0;
};

/// An effect painted onto the layer itself rather than under it: an inner glow or an inner shadow.
struct GpuInnerEffect {
    bool enabled = false;
    bool shadow = false;   ///< true for an inner shadow, false for an inner glow
    QPointF offset;        ///< in document pixels, for a shadow
    double sigma = 0;
    QColor color{0, 0, 0};
    double opacity = 1.0;
};

/// A colour laid over the layer wherever it has pixels.
struct GpuColorOverlay {
    bool enabled = false;
    QColor color{0, 0, 0};
    double opacity = 1.0;
};

/// A stroke around a layer: its shape grown by `reach`, less the shape itself.
struct GpuStroke {
    bool enabled = false;
    double reach = 0;
    QColor color{0, 0, 0};
    double opacity = 1.0;
};

/// One layer for the GPU compositor: its pixels and where they sit on the canvas. Only what a
/// canvas blit needs is here; the CPU compositor stays the reference for everything else.
struct GpuLayer {
    QImage pixels;      ///< RGBA8888, straight alpha, as the CPU compositor sees it.
    QPointF offset;     ///< Top left corner on the canvas, in document pixels.
    double opacity = 1.0;
    /// How the layer mixes with what is under it: every mode of `BlendMode`, the way the CPU does it.
    BlendMode blend = BlendMode::Normal;
    /// Coverage for this layer, the same size as `pixels`. Empty means fully covered.
    QImage mask;
    /// The alpha of the layer a clipped layer hangs from, the same size as `pixels`. Empty means the
    /// layer is not clipped: a clipped layer only shows where that shape shows.
    QImage clipAlpha;
    /// Index in the list of the layer this one is clipped to, or -1. A base and the layers clipped to
    /// it are composited as one group and blended once, which is what the CPU compositor does.
    int clipOf = -1;
    /// When set, this entry adjusts what is already on the canvas instead of drawing pixels of its
    /// own: it reads the pixel under it, maps it through the tables, and blends the result back.
    GpuAdjustment adjustment;
    /// A shadow drawn underneath this layer, before the layer itself goes down.
    GpuShadow shadow;
    /// A warp applied to this layer's own pixels as they are drawn.
    GpuWarp warp;
    /// A glow and a stroke, also drawn underneath it.
    GpuOuterGlow glow;
    GpuStroke stroke;
    /// Effects painted onto the layer itself, as it is drawn.
    GpuInnerEffect innerGlow;
    GpuInnerEffect innerShadow;
    GpuColorOverlay overlay;
    /// True for a folder: it has no pixels of its own, and the layers whose `clipOf` points at it are
    /// its children. The children are composited into a canvas first, then that canvas is blended on
    /// with the folder's own mode and opacity. One level of nesting, which is what this path covers.
    bool isFolder = false;
};

/// Composites `layers` bottom up onto a canvas of `size` on the GPU and reads the picture back.
/// Blend modes other than Normal, masks, clipping and clipping stacks are not handled here: the
/// point of this path is to show that the same canvas arithmetic runs on the GPU at all.
///
/// `tileSize` splits the canvas into rectangles drawn one at a time, the way a tiled canvas works.
/// An empty size draws the whole canvas in one go. Tiling must not change a pixel, which is what the
/// check compares.
///
/// Returns a null image when there is no GPU backend, when `layers` is empty, or when the GPU
/// refuses the work; `gpuInfo().reason` then says why.
QImage compositeLayersOnGpu(const QSize &size, const QVector<GpuLayer> &layers,
                            const QSize &tileSize = QSize());

} // namespace comp