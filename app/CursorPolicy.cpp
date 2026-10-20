#include "CursorPolicy.h"

namespace comp {
namespace cursor {

Qt::CursorShape forTool(CanvasView::Tool tool)
{
    switch (tool) {
    case CanvasView::Tool::Pan:
        // The hand appears while the space bar is held or the hand tool is picked; the arrow is what
        // the canvas shows otherwise.
        return Qt::ArrowCursor;
    case CanvasView::Tool::Move:
        return Qt::SizeAllCursor;
    case CanvasView::Tool::Type:
        return Qt::IBeamCursor;
    case CanvasView::Tool::Eyedropper:
        return Qt::PointingHandCursor;
    case CanvasView::Tool::Marquee:
    case CanvasView::Tool::Ellipse:
    case CanvasView::Tool::Lasso:
    case CanvasView::Tool::Polygon:
    case CanvasView::Tool::Wand:
    case CanvasView::Tool::Brush:
    case CanvasView::Tool::Heal:
    case CanvasView::Tool::Gradient:
    case CanvasView::Tool::Shape:
    case CanvasView::Tool::Clone:
    case CanvasView::Tool::Crop:
    case CanvasView::Tool::Smudge:
    case CanvasView::Tool::Blur:
    case CanvasView::Tool::Zoom:
        // Every tool that picks a place on the picture wants a crosshair: the exact pixel matters.
        return Qt::CrossCursor;
    }
    return Qt::CrossCursor;
}

Qt::CursorShape afterInteraction(CanvasView::Tool tool, bool spaceHeld)
{
    if (spaceHeld)
        return Qt::OpenHandCursor;
    return forTool(tool);
}

Qt::CursorShape forArea(Area area, Qt::CursorShape toolShape, bool dragging)
{
    switch (area) {
    case Area::Canvas:
        return toolShape;
    case Area::Navigator:
        // The overview is dragged around like a picture, so it shows a frame to grab and a closed
        // hand while it is being dragged.
        return dragging ? Qt::ClosedHandCursor : Qt::CrossCursor;
    case Area::Panel:
        return Qt::ArrowCursor;
    case Area::Ruler:
        // Guides are pulled out of a ruler, which is a sideways or downwards drag.
        return Qt::SplitHCursor;
    case Area::ScrubField:
        // A number here changes when it is dragged sideways, which is what the cursor says.
        return Qt::SizeHorCursor;
    case Area::Splitter:
        return Qt::SplitHCursor;
    }
    return Qt::ArrowCursor;
}

} // namespace cursor
} // namespace comp
