#pragma once
//
// Flattens a project into one image, the way the original's exporter does: bottom to top,
// straight alpha, blend modes applied on sRGB-encoded colors, folders passing through while
// their opacity multiplies into what they hold, and masks multiplying coverage.
//
// Clipping stacks are composited as one surface and blended in their base's mode, as the
// original does, so a clipped layer cannot lighten itself separately from its base.

#include "Adjustment.h"
#include "CompPackage.h"
#include "Effects.h"

#include <QHash>
#include <QImage>
#include <QRect>

#include <optional>

namespace comp {

/// Which coverage a layer is composited through: its own mask, its folders' masks, and what it
/// is clipped to. Effects need the last two without the first, because a mask shapes the
/// layer's pixels and its effects follow that shape, while a clip cuts both.
enum CoveragePart {
    MaskPart = 1,
    FolderPart = 2,
    ClipPart = 4,
    AllParts = MaskPart | FolderPart | ClipPart,
};

/// Layer surfaces kept between renders. A stroke redraws the same document many times a second and
/// only one layer changes, so a caller that renders repeatedly hands the same cache in each time;
/// a one-off render leaves it out and pays for every layer once.
struct CompositeCache {
    /// A layer's own pixels as they were drawn last time, and what they were drawn from.
    struct Surface {
        quint64 pixels = 0;
        QPointF origin;
        QSizeF size;
        double rotation = 0;
        int sampling = 0;
        QSize box;
        QImage image;
        bool matches(quint64 pixelKey, const QPointF &placed, const QSizeF &placedSize, double turn, int mode,
                     const QSize &paintedBox) const
        {
            return pixels == pixelKey && origin == placed && size == placedSize && rotation == turn
                && sampling == mode && box == paintedBox;
        }
    };
    QHash<QUuid, Surface> surfaces;
    /// The whole canvas as it came out last time, with a fingerprint of everything that made it: when
    /// nothing that reaches the compositor has changed, the answer is the same picture.
    QImage canvas;
    quint64 signature = 0;
    bool hasCanvas = false;
    /// One layer's fingerprint, in drawing order, and the canvas as it stood after the layers before
    /// it were composited. A stroke changes one layer, so the pictures below it are still right and
    /// the next frame starts here instead of at the bottom.
    struct Checkpoint {
        QVector<quint64> keys;
        QImage canvas;
        /// How many layers the snapshot holds: the ones below the layer being edited.
        int after = 0;
        bool valid = false;
    };
    Checkpoint checkpoint;
    /// The layer a caller is about to change, if it knows — a stroke does. The composite snapshots
    /// the canvas just below it, so the following frames start there instead of from the bottom. A
    /// negative value means nobody knows, and no snapshot is kept.
    int pinnedBelow = -1;
};

class Compositor {
public:
    explicit Compositor(const Project &project, CompositeCache *cache = nullptr);

    /// The flattened canvas, straight alpha (QImage::Format_RGBA8888).
    QImage render();

    /// Renders the canvas in the given tiles, one at a time, as a tiled canvas would, and returns
    /// the whole picture. Tiles are in document pixels; a tile that is empty or outside the canvas is
    /// skipped.
    ///
    /// The tiles are slices of the one whole-canvas render, not a second composite, so what this
    /// checks is the bookkeeping a tiled canvas has to get right — where each tile lands, the partial
    /// tiles at the right and bottom edges, and a tile larger than the canvas: "tiling must not
    /// change a pixel". It does not exercise a GPU path; this build composites on the CPU. A size
    /// without a positive dimension asks for no tiling, one tile over the whole canvas.
    QImage renderTiled(const QSize &tileSize);

    /// Whether every tile agrees with the whole-canvas render: the check a tiled canvas has to pass.
    /// Not const, because the check renders, and render() is what makes the picture. A size without
    /// a positive dimension is one whole-canvas tile, which agrees by construction.
    bool tilesMatchFullRender(const QSize &tileSize);

    /// What the last render drew, and what it skipped because this build cannot draw it (an
    /// adjustment type the parser does not know, so the count is honest rather than silent).
    int drawnLayers() const { return m_drawn; }
    int unsupportedLayers() const { return m_unsupported; }
    /// How many layer pixels the last render had to make, which is what a stroke pays for every
    /// frame: a layer entirely off the canvas costs nothing, and the count says so.
    qint64 paintedPixels() const { return m_paintedPixels; }
    /// How many layers this render actually composited: the checkpoint skips the ones below a change.
    int compositedLayers() const { return m_compositedLayers; }

private:
    void drawStack(int baseIndex);
    void drawLayer(int index);

    /// Applies an adjustment layer to what has been composited below it: the whole canvas, or
    /// the stack it belongs to. Clipped and masked exactly as a drawn layer would be.
    void adjustLayer(int index, QImage &target, const QRect &box);

    /// The parsed settings of an adjustment layer, read from the manifest once a render.
    const std::optional<Adjustment> &adjustmentFor(int index);

    /// True when this adjustment layer cannot change the picture: it is fully transparent, or its
    /// settings are the identity and it blends Normally. The render loop skips such a unit outright,
    /// so it allocates no intermediate surface, runs no per-pixel adjustment and is not counted as
    /// composited.
    bool noOpAdjustment(int index);

    /// The layer's own pixels with its transform applied, in box coordinates.
    QImage paintedLayer(int index, const QRect &box) const;

    /// A fingerprint of everything that reaches the compositor: the canvas and every layer record,
    /// including the identity of its pixels and its mask.
    quint64 fingerprint() const;
    /// One layer fingerprint: its pixels and mask, how it is placed, how it blends, and the passthrough settings its adjustment or effects come from.
    quint64 layerFingerprint(int index) const;

    /// The layer's coverage — its alpha, its raster mask, its folders' masks and what it is
    /// clipped to — in box coordinates, 8-bit gray. The parts follow `parts`.
    ///
    /// Only the parts that can actually shape this layer are made: a null image means full
    /// coverage everywhere (255), the case where nothing masks the layer, and multiplying by it
    /// would change nothing. Every caller skips the work on a null image instead of getting a
    /// solid 255 field back.
    QImage coverageForLayer(int index, const QRect &box, int parts);

    /// Whether `parts` can shape this layer at all: its own mask, a mask on a folder above it, or
    /// a clipping stack it belongs to. When nothing can, `coverageForLayer` returns null and no
    /// image is allocated for a layer that is simply unmasked.
    bool coverageLimited(int index, int parts) const;

    /// The layer as it should be drawn: its pixels through its coverage, with any effects
    /// around them. Already in `box` coordinates, premultiplied.
    QImage composedLayer(int index, const QRect &box, bool clippedToBase, const QImage &baseCoverage);

    /// The parsed effects of a layer, read from the manifest once a render.
    const std::optional<LayerEffects> &effectsFor(int index);

    /// A mask placed in the box, white premultiplied so QPainter resamples its coverage.
    QImage maskSurface(const QUuid &layerID, const Transform &placement, const QRect &box) const;

    void multiplyCoverage(QImage &coverage, const QImage &mask) const;

    struct CachedCoverage {
        QRect box;
        QImage image;
    };

    const Project &m_project;
    QHash<QUuid, int> m_index;
    OrderResult m_order;
    QImage m_canvas;
    int m_drawn = 0;
    int m_unsupported = 0;
    /// A render statistic, kept by the const painting pass.
    mutable qint64 m_paintedPixels = 0;
    int m_compositedLayers = 0;

    QHash<QUuid, CachedCoverage> m_clippingCoverage;
    QHash<QUuid, bool> m_clippingInProgress;
    QHash<QUuid, std::optional<Adjustment>> m_adjustmentCache;
    QHash<QUuid, std::optional<LayerEffects>> m_effectsCache;

    /// The surfaces kept between renders: the caller's when one was handed in, otherwise this
    /// compositor's own (which only helps when the same object renders twice).
    CompositeCache *m_cache = nullptr;
    CompositeCache m_ownCache;


};

} // namespace comp