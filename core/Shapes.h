#pragma once
//
// The Shape tool: rectangles and ellipses filled in one color.
//
// Antialiasing comes from supersampling each pixel, so an ellipse has the smooth edge a selection
// drawn with the same shape does.

#include "CompPackage.h"
#include "Types.h"

#include <QColor>
#include <QImage>
#include <QPainterPath>
#include <QRectF>

namespace comp {

/// A shape's outline: a rectangle, a rounded rectangle, an ellipse — or, with `smoothing`, a
/// rectangle whose corners are Figma's cubic–arc–cubic continuous corners at 60%, which is the
/// iOS squircle's shape. A radius past half the shorter side makes a pill, and an ellipse takes no
/// radius or smoothing.
QPainterPath shapePath(const QRectF &rect, ShapeKind kind, double cornerRadius = 0, bool smoothing = false);

/// The shape filling a box of `size`, antialiased where it curves.
QImage renderShape(const ShapeStyle &style, QSize size);

/// The same shape drawn no larger than `maxDimension`, with its radius scaled by the same factor:
/// what a live shape shows while it is being dragged to a new size.
QImage renderShapePreview(const ShapeStyle &style, QSize size, int maxDimension = 2048);

/// A shape's pixels as the record's own drawing, for telling a live shape from plain pixels.
quint64 shapeImageHash(const QImage &image);

/// Whether the layer still is the shape it was drawn as: once its pixels are edited another way it is
/// plain pixels, exactly as the original stops calling it a live shape.
bool shapeIsLive(const Project &project, QUuid layerID);

/// Draws a shape layer again at its transform's size, keeping its record: this is what a shape scaled
/// to a new size does, so a rounded corner keeps its radius. False when the layer is not a live shape
/// or its size did not change. The caller keeps the history.
bool refreshShapeLayer(Project &project, QUuid layerID);

/// Paints `color` inside `rect` over `pixels` (straight RGBA), capped where `limit` (8-bit gray,
/// same size) is partial — a selection in the layer's own grid. A rounded rectangle's `cornerRadius`
/// is in pixels and is clamped to half the shorter side, so a radius past that makes a pill; ellipses
/// take no radius. `smoothing` rounds a rectangle's corners continuously instead of circularly.
void fillShape(QImage &pixels, const QRectF &rect, ShapeKind kind, const QColor &color,
               const QImage *limit = nullptr, double cornerRadius = 0, bool smoothing = false);

} // namespace comp
