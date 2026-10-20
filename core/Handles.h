#pragma once
//
// The eight resize handles around a layer, the rotation handle above it, and the geometry of
// dragging them. Kept apart from the canvas so the arithmetic can be tested without a window.

#include "CompPackage.h"
#include "Types.h"

#include <QPointF>

#include <optional>
#include <QRectF>

namespace comp {

enum class TransformHandle {
    None,
    TopLeft,
    Top,
    TopRight,
    Right,
    BottomRight,
    Bottom,
    BottomLeft,
    Left,
    Rotate,
};

/// Which handle is within `radius` of `point`, given a layer's bounds on the canvas.
TransformHandle handleAt(const QRectF &bounds, const QPointF &point, double radius);

/// The bounds after dragging `handle` by `delta` (document pixels). Corners move both axes, edge
/// handles one, and a drag never collapses a side below `minimum` pixels.
QRectF resizeBounds(const QRectF &bounds, TransformHandle handle, const QPointF &delta, double minimum = 1.0);

/// The angle to turn by when the rotation handle is dragged from `from` to `to` around `center`,
/// normalized to (-180, 180].
double rotationFor(const QPointF &center, const QPointF &from, const QPointF &to);

/// True when a layer has something to move or scale: it is not a folder, and its pixels are not
/// entirely transparent, which is what a blank layer is.
bool canTransform(const Project &project, const QUuid &id);

/// Whether a press with the Move tool picks the layer under the pointer. Auto Select decides, and
/// holding the command key flips it for as long as it is held, as Photoshop does: with the box off a
/// held command picks the layer under the pointer, and with it on the command leaves the active layer
/// where the drag goes.
bool autoSelectForPress(bool autoSelectOn, bool commandHeld);

/// The topmost visible layer whose rectangle contains a document point and which has pixels of its
/// own: what a click picks with Auto-Select on. Nil when nothing there can be picked.
std::optional<QUuid> layerAtPoint(const Project &project, const QPointF &documentPoint);

} // namespace comp
