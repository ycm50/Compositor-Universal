#pragma once
//
// A selection: which pixels an edit may touch. It is kept as 8-bit coverage over the whole
// document, so the marquee tools, feathering and the brush all speak the same language, and
// an inactive selection means everything.

#include <QColor>
#include <QImage>
#include <QPolygonF>
#include <QRect>
#include <QSize>
#include <QVector>

namespace comp {

/// How a new selection meets the one already there, which is what the modifier keys choose: plain
/// replaces, Shift adds, Alt subtracts, Shift and Alt together keep only the overlap.
enum class SelectionMode { Replace, Add, Subtract, Intersect };

class Selection {
public:
    Selection() = default;

    /// Everything selected: no coverage to test against.
    static Selection everything(QSize document);

    /// A rectangle or an ellipse, antialiased at the edges.
    static Selection rectangle(QSize document, const QRectF &rect);
    static Selection ellipse(QSize document, const QRectF &rect);
    /// Freehand and polygonal lassos, and any other closed outline.
    static Selection polygon(QSize document, const QPolygonF &points);

    bool isActive() const { return !m_coverage.isNull(); }
    QSize documentSize() const { return m_documentSize; }
    /// Document-space pixels the selection reaches; empty when nothing is selected.
    QRect bounds() const;
    /// 0…1 at a document pixel: 1 inside, 0 outside, fractional on a soft edge.
    double coverageAt(int x, int y) const;
    const QImage &coverage() const { return m_coverage; }

    /// Photoshop's four combination modes.
    Selection united(const Selection &other) const;
    Selection subtracted(const Selection &other) const;
    Selection intersected(const Selection &other) const;

    /// A soft edge, as Select > Modify > Feather.
    Selection feathered(double radius) const;
    /// Select > Modify > Expand / Contract, in document pixels.
    Selection expanded(int pixels) const;
    Selection contracted(int pixels) const;

    /// The Magic Wand: the pixels whose color is within `tolerance` (0–255, the largest channel
    /// difference) of the one at `seed`. With `contiguous`, only the region touching the seed.
    /// Run on the app's own C kernel, so a selection matches the macOS build's.
    static Selection flood(const QImage &documentPixels, QPoint seed, int tolerance, bool contiguous = true);

    /// The same, averaging the reference color over a (2 * radius + 1)² square around the seed
    /// so a noisy seed does not select the wrong region.
    static Selection floodWithRadius(const QImage &documentPixels, QPoint seed, int tolerance, int radius,
                                     bool contiguous = true);

    /// Picks every matching pixel in the document, not just the connected region.
    static Selection byColor(const QImage &documentPixels, QPoint seed, int tolerance);

    /// Select > Color Range: every pixel within `fuzziness` (0–255) of `wanted`, less the pixels an
    /// excluded color claims. "Within fuzziness" is the Color Range kernel's own measure: a pixel is
    /// in range when each of its red, green and blue channels differs from the sampled color by no
    /// more than `fuzziness`. A pixel is selected when no excluded color is at least as close to it
    /// as `wanted` is, so an excluded color next to a wanted one drops the colors nearest it
    /// (exclusion wins ties) while the wanted color's own core stays selected. With an empty
    /// `excluded` list the mask is pixel for pixel the one Select > Color Range makes today;
    /// transparent pixels are never selected.
    static Selection colorRange(const QImage &documentPixels, const QColor &wanted, double fuzziness,
                                const QVector<QColor> &excluded = {});

    /// A rough subject mask: the pixels that stand out from the border color, grown into a
    /// connected region and softened. This is image processing, not a segmentation model.
    static Selection subjectEstimate(const QImage &documentPixels, double tolerance = 0.25);

    /// A selection that already is a coverage mask (255 selected, 0 not).
    static Selection fromCoverage(const QImage &coverage);

    /// Nothing selected, which for an edit means everywhere.
    static Selection none() { return Selection(); }

private:
    QImage m_coverage; // Grayscale8, document size; null means "everything"
    QSize m_documentSize;
};

/// The mode the modifier keys ask for.
SelectionMode selectionModeFor(bool shift, bool alt);

/// The selection that results from a new one meeting the current one in `mode`. A Replace, or any
/// mode with nothing selected yet, is simply the new selection — Photoshop behaves the same way.
Selection combinedSelection(const Selection &current, const Selection &next, SelectionMode mode);

} // namespace comp
