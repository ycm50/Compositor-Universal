#pragma once

#include <QCursor>

#include "CanvasView.h"

namespace comp {
namespace cursor {

/// Which part of the window the pointer is in. A cursor is decided from the area and the state of the
/// tool, so every part of the window answers the same way instead of each widget keeping whatever it
/// last decided on its own. Nothing here is platform specific: Qt swaps the cursor as the pointer
/// crosses from one widget to the next, which is what following the pointer means here.
enum class Area {
    Canvas,      ///< the picture itself: the tool decides
    Navigator,   ///< the small overview: a frame to drag
    Panel,       ///< lists, buttons and the rest of a dock
    Ruler,       ///< dragging a guide out of a ruler
    ScrubField,  ///< a number that changes when dragged sideways
    Splitter,    ///< a edge between two areas
};

/// The cursor the canvas shows for a tool while nothing is happening.
Qt::CursorShape forTool(CanvasView::Tool tool);

/// The cursor the canvas shows once an interaction is over. Space panning wins while it is held,
/// otherwise the tool's own cursor comes back: a drag must not leave the canvas looking like it is
/// still in the middle of something.
Qt::CursorShape afterInteraction(CanvasView::Tool tool, bool spaceHeld);

/// The cursor an area shows for a state. The canvas passes its own tool cursor through unchanged.
Qt::CursorShape forArea(Area area, Qt::CursorShape toolShape, bool dragging);

} // namespace cursor
} // namespace comp
