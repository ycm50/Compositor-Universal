#pragma once
//
// Document-wide edits: the ones that change pixels or geometry without a filter — canvas
// size, image size, crop, and flipping a layer or the whole canvas.
//
// They take the project by reference and leave it consistent: layers moved with the canvas,
// pixels resampled for Image Size, masks and guides carried along. Every operation reports a
// reason instead of half-applying when it cannot run.

#include "CompPackage.h"
#include "Selection.h"

#include <QPointF>
#include <QRect>
#include <QSize>
#include <QString>

namespace comp {

/// Canvas Size: `newSize` with the old content placed `offset` pixels into it (negative moves
/// the content up/left, as Photoshop's anchor grid does).
bool resizeCanvas(Project &project, QSize newSize, QPoint offset, QString *reason = nullptr);

/// Image Size: every layer's pixels and placement scaled to `newSize`.
bool resizeImage(Project &project, QSize newSize, QString *reason = nullptr);

/// Crop: the canvas becomes `rect`, with every layer, mask and guide moved to match.
bool cropCanvas(Project &project, QRect rect, QString *reason = nullptr);

/// Image > Trim: the canvas shrinks to the bounds of what the visible layers actually paint.
/// Refuses when everything is transparent, so an empty document is not collapsed to nothing.
bool trimToContent(Project &project, QString *reason = nullptr);

/// Flips one layer's pixels, leaving where it sits alone.
void flipLayer(LayerRecord &layer, QImage &pixels, bool horizontal);

/// Flips one layer's pixels at both depths: a 16-bit layer keeps one picture, so its deep pixels turn
/// with the 8-bit ones rather than being left behind.
void flipLayerPixels(Project &project, QUuid id, bool horizontal);

/// Flips everything: each layer's pixels, its placement, and its rotation.
void flipCanvas(Project &project, bool horizontal);

/// Rotates the whole document by `degrees` clockwise: 90, 180 or 270. The canvas swaps its sides
/// for 90 and 270, and every layer keeps its pixels — only where it sits and how it is turned
/// change, so nothing is resampled.
bool rotateCanvas(Project &project, int degrees, QString *reason = nullptr);
/// Rotates the whole document by any angle, clockwise. Like the quarter turns, the layers keep
/// their pixels: their placement is turned about the canvas centre and their own angle gains the
/// rotation, so nothing is resampled. The canvas grows to the bounding box of the turned picture,
/// which is why a tilted crop can be taken from a frame larger than the document. Guides are left
/// where they are: a guide has no angle to turn to, so a tilted canvas would leave them misleading
/// and the caller is expected to clear them.
bool rotateCanvasBy(Project &project, double degrees, QString *reason = nullptr);

/// The selection after the canvas turns a quarter turn: its coverage turns with it, so an edit that
/// was being set up stays where it was put rather than being dropped. `newDocument` is the canvas
/// after the turn. A selection that was inactive stays inactive.
Selection rotateSelection(const Selection &selection, int degrees, QSize newDocument);

} // namespace comp
