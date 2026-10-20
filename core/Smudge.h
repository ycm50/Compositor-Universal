#pragma once
//
// The Smudge tool: colors dragged along the stroke, the way a finger smears wet paint.
//
// Each dab pulls the pixels it covers toward the color already under the brush, so a stroke leaves
// a smear in the direction it moved rather than a blur in place.

#include "Brush.h"

#include <QImage>
#include <QPointF>

namespace comp {

/// Smears `pixels` (straight RGBA) at `center` by `strength` (0…1), shaped by the brush and capped
/// where `limit` (8-bit gray, same size) is partial.
void smudgeDab(QImage &pixels, const QPointF &center, const BrushSettings &settings, double strength,
               double scale = 1, const QImage *limit = nullptr);

/// The dabs between `from` and `to`, so a fast drag smears continuously.
void smudgeStroke(QImage &pixels, const QPointF &from, const QPointF &to, const BrushSettings &settings,
                  double strength, double scale = 1, const QImage *limit = nullptr);

} // namespace comp
