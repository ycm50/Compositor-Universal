#pragma once
//
// The Clone Stamp: pixels copied from one place to another, dab by dab, at the brush's coverage.
//
// Sampling is aligned: the offset from where the source was set stays fixed for the whole stroke,
// which is what makes the stamp follow the brush the way Photoshop's does.

#include "Brush.h"

#include <QImage>
#include <QPointF>

namespace comp {

/// Copies from `sourceCenter` into `center` inside `pixels` (straight RGBA), shaped by the brush
/// and capped where `limit` (8-bit gray, same size) is partial.
void cloneDab(QImage &pixels, const QImage &source, const QPointF &center, const QPointF &sourceCenter,
              const BrushSettings &settings, double scale = 1, const QImage *limit = nullptr);

/// The dabs between `from` and `to`, so a fast drag stays continuous.
void cloneStroke(QImage &pixels, const QImage &source, const QPointF &from, const QPointF &to,
                 const QPointF &offset, const BrushSettings &settings, double scale = 1,
                 const QImage *limit = nullptr);

} // namespace comp
