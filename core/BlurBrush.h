#pragma once
//
// The Blur brush: pixels softened by the brush's own radius, whatever the brush's size and strength.
//
// The softening reads the picture the stroke started from, so dabs along one stroke soften it once
// rather than softening what the earlier dabs already softened — which is what keeps the reach a
// matter of the radius alone.

#include "Brush.h"

#include <QImage>
#include <QPointF>

namespace comp {

/// Softens `pixels` (straight RGBA) where the brush covers, reading what to soften from `source` (the
/// picture the stroke started from, the same size). `radius` is the reach in document pixels and
/// `strength` (0…1) how much of the softened picture is kept; `limit` (8-bit gray, same size) caps it
/// where a selection is partial.
void blurDab(QImage &pixels, const QImage &source, const QPointF &center, const BrushSettings &settings,
             double radius, double strength, double scale = 1, const QImage *limit = nullptr);

/// The dabs between `from` and `to`, so a fast drag softens continuously.
void blurStroke(QImage &pixels, const QImage &source, const QPointF &from, const QPointF &to,
                const BrushSettings &settings, double radius, double strength, double scale = 1,
                const QImage *limit = nullptr);

} // namespace comp
