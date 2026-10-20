#pragma once
//
// The small pictures the layer list shows beside each layer.
//
// A thumbnail keeps the canvas's shape: a 400 x 200 canvas fills a 36-wide box as 36 x 18, so the
// pictures line up with the document instead of each layer's own shape. The layer's pixels sit
// where the layer places them on the canvas, and everything else is the checkerboard that says
// "nothing here".

#include "Types.h"

#include <QImage>
#include <QSize>

namespace comp {

/// A canvas fitted inside a `box`-wide square, keeping its aspect. An empty canvas takes the box.
QSize thumbnailFittedSize(QSize canvas, int box);

/// The canvas as a checkerboard with one layer over it, scaled into `box`. A null image leaves the
/// checkerboard alone, which is how an empty layer looks.
QImage layerThumbnail(const QImage &pixels, const Transform &placement, QSize canvas, int box);

/// A small copy for a navigator or a thumbnail at `target`. A big reduction goes down by whole steps
/// first, which is what keeps it cheap on a large picture, and only the last step is smooth, so it
/// looks the same as one smooth scale would make with far less work. Images no bigger than their
/// target come back unchanged.
QImage downsampleForDisplay(const QImage &image, QSize target);

} // namespace comp
