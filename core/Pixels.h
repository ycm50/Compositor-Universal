#pragma once
//
// Copying pixels out of a selection: Copy, Cut and Paste within a document.
//
// The clipboard is a picture plus where it came from, so a paste can land back in place, and the
// same clipboard can be pasted again somewhere else.

#include "CompPackage.h"
#include "Selection.h"

#include <QImage>
#include <QPoint>

namespace comp {

struct PixelClipboard {
    QImage pixels; // straight RGBA, the size of the selection's bounds in layer pixels
    QPoint origin; // where those pixels were, in document pixels

    bool isEmpty() const { return pixels.isNull(); }
    void clear();
};

/// Copies what the selection covers of `layerId`'s pixels. With `cut`, those pixels are cleared
/// from the layer as well, in the same step.
PixelClipboard copySelection(Project &project, QUuid layerId, const Selection &selection, bool cut);

/// Adds the clipboard's pixels as a new layer at `origin` plus `offset`, and returns its id.
QUuid pastePixels(Project &project, const PixelClipboard &clipboard, QPoint offset = QPoint());

} // namespace comp
