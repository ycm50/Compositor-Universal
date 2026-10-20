#pragma once
//
// Selection from color: Select > Color Range, the magic wand's mask, and the outline of a
// selection for the marching ants.
//
// All three run the original app's own C (kernels/WandPixels.c) on premultiplied pixels, so a
// selection made here is the one the macOS build would make.

#include "Selection.h"

#include <QImage>
#include <QPolygonF>
#include <QVector>

namespace comp {

/// Select > Color Range. A pixel matches when every color channel is within `fuzziness` of one
/// of `include` and of none of `exclude`; transparent pixels never match. `invert` selects the
/// rest. Returns coverage where selected is 255.
QImage colorRangeMask(const QImage &premultiplied, const QVector<QColor> &include,
                      const QVector<QColor> &exclude, int fuzziness, bool invert);

/// The outline loops of a coverage mask, in pixel-edge coordinates, outer boundaries clockwise
/// and holes counterclockwise. Empty when the outline is too detailed to draw (the caller then
/// falls back to a rectangle).
QVector<QPolygonF> outlineLoops(const QImage &coverage, bool *tooDetailed = nullptr);

/// A wand selection of `premultiplied`, already wrapped as a Selection.
Selection wandSelection(const QImage &premultiplied, QPoint seed, int tolerance, int radius, bool contiguous);

} // namespace comp
