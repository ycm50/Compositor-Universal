#pragma once
//
// The brush: a dab of coverage stamped into a layer's pixels, and the dabs a dragged stroke
// lays down between two points.
//
// Painting works on the layer's own pixels (straight alpha, the format a .comp stores), so a
// stroke survives saving without a conversion. Where the layer is scaled, the caller passes
// the scale so the brush keeps its document size.

#include "Types.h"

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QVector>

namespace comp {

struct BrushSettings {
    /// Diameter in document pixels.
    double diameter = 30;
    /// 0…1: how much of the radius is solid before the falloff starts.
    double hardness = 1;
    /// The stroke's own opacity, applied to every dab at once (not accumulated).
    double opacity = 1;
    QColor color{0, 0, 0};
    bool erase = false;
};

/// The next quarter of hardness, up or down: what Shift-] and Shift-[ step. 0.8 up is 1, 0.8 down is
/// 0.75.
double steppedHardness(double hardness, bool increase);

/// The next brush size: `]` grows it, `[` shrinks it, and it never goes below a pixel.
double steppedDiameter(double diameter, bool increase);

/// The opacity a typed digit stands for. Alone, `5` is half and `0` is all of it; as the second of a
/// two-digit entry the pair is read as hundredths, so `45` is 0.45 and `05` is 0.05.
double opacityFromDigits(int first, int second = -1);

/// How much a pixel `distance` from a dab's centre is covered: 1 in the solid core, easing to
/// 0 at the radius, with a smoothstep shoulder that a hardness of 1 removes entirely.
double dabCoverage(double distance, double radius, double hardness);

/// Stamps one dab into `pixels` (Format_RGBA8888, straight alpha) at `center`, which is in
/// that image's own coordinates. `scale` is document pixels per image pixel, so a layer
/// scaled to 200% keeps a brush of the same document size. `limit` (8-bit gray, same size as
/// `pixels`) caps the coverage where it is partial: a selection, in the layer's own grid.
void paintDab(QImage &pixels, const QPointF &center, const BrushSettings &settings, double scale = 1,
              const QImage *limit = nullptr);

/// The dabs between `from` and `to`, spaced by the brush's spacing, so a fast drag still
/// leaves a continuous stroke.
void paintStroke(QImage &pixels, const QPointF &from, const QPointF &to, const BrushSettings &settings,
                 double scale = 1, const QImage *limit = nullptr);

/// The same brush along a path of samples: the curve through them rather than the straight chords
/// between them, which is what a hand drawn with sparse mouse samples needs. One sample leaves a dab.
void paintStrokePath(QImage &pixels, const QVector<QPointF> &points, const BrushSettings &settings,
                     double scale = 1, const QImage *limit = nullptr);

/// The piece of the curve between `p1` and `p2`, with `p0` and `p3` giving its tangents: what a live
/// stroke paints as each new sample completes a span, so sparse samples follow the hand.
void paintStrokeSpan(QImage &pixels, const QPointF &p0, const QPointF &p1, const QPointF &p2, const QPointF &p3,
                     const BrushSettings &settings, double scale = 1, const QImage *limit = nullptr);

} // namespace comp
