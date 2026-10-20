#pragma once

#include "Adjustment.h"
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

/// The lookup tables a colour adjustment becomes on the GPU: one per channel, and one keyed by
/// luminance. They are built by running the CPU's own adjustment over a 256-wide ramp, which is what
/// keeps the two sides' numbers identical rather than merely close.
struct GpuAdjustment {
    QImage channelLut;   ///< 256x1 RGBA8; R, G and B each map their own channel.
    QImage luminanceLut; ///< 256x1 RGBA8; the mapping for a gray input.
    bool byLuminance = false;
    bool active = false;
};

/// Fills `out` for a colour adjustment a per-pixel mapping can express. Returns false for the ones
/// that need a neighbourhood (the blurs) or a random source (noise, grain).
bool makeAdjustmentLuts(const Adjustment &adjustment, GpuAdjustment *out);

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