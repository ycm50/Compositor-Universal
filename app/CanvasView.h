#pragma once
//
// The canvas: the flattened document, zoomed and panned, with a rectangular marquee for
// selecting part of it. Painting tools come with the tool milestone.

#include "Downsample.h"
#include "Geometry.h"
#include "Types.h"

#include <QColor>
#include <QElapsedTimer>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QPolygonF>
#include <QTimer>
#include <QVector>
#include <QWidget>

class CanvasView : public QWidget {
    Q_OBJECT

public:
    /// Which way a zoom drag runs: up or right zooms in, down or left zooms out. A zero-length drag
    /// keeps whatever the cursor already showed, which is what makes a click feel unchanged.
    enum class ZoomDrag { None, In, Out };
    /// The direction a drag from `from` to `to` means, with `optionHeld` meaning the original
    /// behavior of holding Option: the zoom inverts and keeps the direction until the button is up.
    static ZoomDrag zoomDragDirection(const QPointF &from, const QPointF &to, bool optionHeld,
                                      ZoomDrag current);
    /// The cursor a direction deserves. Exposed so the rule can be asserted without a cursor server.
    static Qt::CursorShape zoomDragCursor(ZoomDrag direction);
    enum class Tool { Pan, Marquee, Ellipse, Lasso, Polygon, Move, Wand, Brush, Heal, Gradient, Shape, Type, Clone, Crop, Smudge, Blur, Eyedropper, Zoom };

    explicit CanvasView(QWidget *parent = nullptr);

    void setDocument(const QImage &flattened, const QSize &documentSize);
    void clearDocument();

    /// Shows the line a progressive blur ramps along, in document points, and lets it be dragged.
    void setFilterLine(bool visible, const QPointF &start, const QPointF &end);
    /// The caret a text layer being edited shows, in document points, or hidden when not editing.
    void setTextCaret(const QPointF &documentPoint, bool visible);
    /// The words picked out while typing, in document pixels, drawn under the caret. An empty
    /// rectangle draws nothing.
    void setTextSelection(const QRectF &documentRect);
    bool filterLineVisible() const { return m_filterLineVisible; }
    QPointF filterLineStart() const { return m_filterLineStart; }
    QPointF filterLineEnd() const { return m_filterLineEnd; }
    /// Where a document point lands in this widget, the other way round from `toDocument`.
    QPointF viewPointFor(const QPointF &documentPoint) const;

    double zoom() const { return m_zoom; }
    void setZoom(double zoom, const QPointF &anchor = QPointF(-1, -1));
    void fitToView();
    void actualSize();
    /// Scrolls so `documentPoint` sits in the middle of the view, the way the navigator pans.
    void centerOnDocument(const QPointF &documentPoint);
    /// The part of the document on screen right now, for drawing the navigator's viewport box.
    QRectF visibleDocumentRect() const;

    void setTool(Tool tool);
    Tool tool() const { return m_tool; }

    /// How the Shape tool draws: filled with the brush color, stroked along its outline in that same
    /// color, or both. Not to be confused with the saved `comp::ShapeStyle` record, which is what a
    /// live shape layer keeps so it can be drawn again at another size.
    enum class ShapeStyle { Fill, Stroke, FillAndStroke };
    /// Fill is what the tool drew before there was a choice, so it stays the default and no caller
    /// has to know about this to keep the old picture.
    void setShapeStyle(ShapeStyle style);
    ShapeStyle shapeStyle() const { return m_shapeStyle; }
    /// The width of a stroke, in document pixels. It straddles the outline, as Photoshop's own stroke
    /// does, so half of it lands outside the dragged box. A fill on its own ignores it.
    void setShapeStrokeWidth(double width);
    double shapeStrokeWidth() const { return m_shapeStrokeWidth; }
    /// Draws the shape over `pixels` the way the current style asks. The parameters are the ones
    /// `comp::fillShape` takes - the box and the corner radius in the grid of `pixels`, a `limit`
    /// mask capping the drawing to a selection - so this is what the Shape tool commits instead of
    /// that call. A Fill comes out as the very same pixels `comp::fillShape` produced before the
    /// style existed; a Stroke or a FillAndStroke adds the outline around or over it.
    void drawShape(QImage &pixels, const QRectF &rect, comp::ShapeKind kind, const QColor &color,
                   const QImage *limit = nullptr, double cornerRadius = 0, bool smoothing = false) const;

    void setSelectionOutline(const QRectF &documentRect);
    /// The selection as its real outline loops (from the wand trace), not just a bounding box.
    void setSelectionLoops(const QVector<QPolygonF> &documentLoops);
    void clearSelectionOutline();

    /// A guide: a horizontal line at `position` (document y), or a vertical one (document x).
    struct GuideMark {
        bool horizontal = true;
        double position = 0;
    };
    void setGuideMarks(const QVector<GuideMark> &marks);
    /// Which overlays the canvas draws. Set from the View menu.
    void setOverlays(bool rulers, bool grid, bool guides);
    bool showRulers() const { return m_showRulers; }
    bool showGrid() const { return m_showGrid; }
    bool showGuides() const { return m_showGuides; }
    bool showPixelGrid() const { return m_showPixelGrid; }
    /// One line per document pixel, drawn only when the zoom makes the pixels far enough apart.
    void setPixelGrid(bool on);

    /// The active layer's bounds, drawn with the eight resize handles and the rotation handle.
    void setTransformBox(const QRectF &documentBounds, bool shown);

    /// Free Transform: the picture's four corners become square handles that can be dragged on the
    /// canvas. `source` is the picture as it stands and `box` where it already sits, in document
    /// pixels, so the untouched quad is that box. Nothing is written back: the canvas only draws the
    /// warp, and the caller takes it from `distortPreview()`.
    void beginDistort(const QImage &source, const QRectF &box);
    void endDistort();
    /// The warped picture as it currently stands, or a null image when no distort is running.
    QImage distortPreview() const;
    /// The four corners in document pixels, top left, top right, bottom right, bottom left: the order
    /// `applyFreeTransform` reads.
    comp::FreeTransformCorners distortCorners() const;
    /// Moves one corner while a distort runs, as a drag of that handle does: 0 is the top left, then
    /// clockwise. The point is in document pixels, and the preview is recomputed from the source so
    /// a slow drag never compounds into a blurry one.
    void moveDistortCorner(int index, const QPointF &documentPoint);
    /// Whether a distort is running, which is what a headless check looks at.
    bool distortActive() const { return m_distortActive; }

    /// A finished patch of a live stroke, drawn over the flattened image. The stroke itself is kept
    /// as patches until it is committed, so cancelling costs nothing.
    void setStrokeOverlay(const QImage &pixels, const QRect &documentRect);
    void clearStrokeOverlay();
    /// The orientation of the guide a ruler drag is starting: set before `guideDragged`.
    Qt::Orientation newGuideAxis() const;

signals:
    void zoomChanged(double zoom);
    /// Guides: a drag began on guide `index` (-1 means a new one, `isNew`), moved, and ended.
    void guideDragged(int index, const QPointF &documentPoint, bool isNew);
    void guideMoved(const QPointF &documentPoint);
    void guideReleased(int index, const QPointF &documentPoint, bool droppedOnRuler);
    /// A transform handle drag: which handle, where it started, and where it is now, in document
    /// pixels.
    void transformPressed(int handle, const QPointF &documentPoint);
    void transformDragged(const QPointF &documentPoint);
    void transformReleased();
    /// A completed drag, in document pixels.
    void marqueeSelected(const QRectF &documentRect, Qt::KeyboardModifiers modifiers);
    void ellipseSelected(const QRectF &documentRect, Qt::KeyboardModifiers modifiers);
    void lassoSelected(const QPolygonF &documentPoints, Qt::KeyboardModifiers modifiers);
    void selectionCleared();
    /// Moving the active layer: the drag's current point, in document pixels.
    void movePressed(const QPointF &documentPoint, Qt::KeyboardModifiers modifiers);
    /// The ramp line a progressive blur follows, dragged on the canvas before the filter is applied.
    void filterLineDragged(const QPointF &start, const QPointF &end);
    void moveDragged(const QPointF &documentPoint);
    void moveReleased();
    /// Brush strokes, in document pixels.
    void brushPressed(const QPointF &documentPoint);
    void brushDragged(const QPointF &documentPoint);
    void brushReleased();
    /// The brush keys: brackets size the brush, Shift brackets step its hardness, digits set opacity.
    void brushSizeStep(bool increase);
    void brushHardnessStep(bool increase);
    void opacityDigit(int digit);
    /// The eyedropper read this color from the flattened canvas.
    void colorPicked(const QColor &color);
    /// A gradient drag finished: its two ends, in document pixels.
    void gradientDrawn(const QPointF &from, const QPointF &to);
    /// A crop drag finished, in document pixels.
    void cropSelected(const QRectF &documentRect);
    /// Alt-clicking with the Clone Stamp set the source point, in document pixels.
    void cloneSampled(const QPointF &documentPoint);
    /// The Type tool was clicked: where the text should start, in document pixels.
    void textClicked(const QPointF &documentPoint);
    /// A double click while typing, which picks out the word under the pointer.
    void textDoubleClicked(const QPointF &documentPoint);
    /// A shape drag finished, in document pixels.
    void shapeDrawn(const QRectF &documentRect);
    /// The magic wand was clicked: the seed point, in document pixels.
    void wandClicked(const QPointF &documentPoint);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    /// The painting itself, timed by `paintEvent`.
    void paintCanvas(QPaintEvent *event);
    /// The stroke half of `drawShape`: the outline `shapeStrokeWidth()` wide, sampled the way a fill
    /// is, laid over `pixels` in `color`.
    void strokeShape(QImage &pixels, const QRectF &rect, comp::ShapeKind kind, const QColor &color,
                     const QImage *limit, double cornerRadius, bool smoothing) const;
    /// The widget rectangle the ants can touch: the outline's bounding box plus a small margin.
    QRect selectionAntsRect() const;

public:
    /// What painting actually cost, which is the only way to answer what a frame is worth for real:
    /// the median and worst paint duration, and the median gap between paints.
    struct PaintStats {
        int paints = 0;
        double medianMs = 0;
        double maxMs = 0;
        double medianIntervalMs = 0;
        /// The tail matters more than the median when judging a frame budget: one slow paint in a
        /// drag is what a person notices.
        double p95IntervalMs = 0;
        double maxIntervalMs = 0;
    };
    PaintStats paintStats() const;

    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;

private:
    QRectF documentRect() const;
    QPointF toDocument(const QPointF &widgetPoint) const;

    void clampOffset();

    QImage m_flattened;
    /// The last few hundred paint durations and the gaps between them, for `paintStats()`.
    QVector<double> m_paintDurations;
    QVector<double> m_paintIntervals;
    QElapsedTimer m_lastPaintClock;
    QImage m_strokeOverlay;
    QRect m_strokeOverlayRect;
    comp::DownsampleCache m_downsample;
    QSize m_documentSize;
    double m_zoom = 1.0;
    QPointF m_offset; // document top-left, in widget coordinates
    bool m_panning = false;
    bool m_spaceHeld = false;
    /// Where a zoom drag began and the direction it last showed, for the cursor that follows it.
    QPointF m_zoomDragOrigin;
    ZoomDrag m_zoomDrag = ZoomDrag::None;
    bool m_zoomOptionHeld = false;
    QPointF m_lastMouse;

    Tool m_tool = Tool::Pan;
    /// The Shape tool's choice and its stroke width in document pixels. Two pixels is the width a
    /// stroke starts at, so picking that style shows an outline at once instead of nothing.
    ShapeStyle m_shapeStyle = ShapeStyle::Fill;
    double m_shapeStrokeWidth = 2.0;
    bool m_selecting = false;
    bool m_painting = false;
    bool m_moving = false;
    bool m_filterLineVisible = false;
    QPointF m_filterLineStart;
    QPointF m_textCaretPoint;
    QRectF m_textSelectionRect;
    bool m_textCaretVisible = false;
    QPointF m_filterLineEnd;
    bool m_filterLineDragging = false;
    bool m_filterLineGrabStart = false;
    bool m_lassoing = false;
    QPolygonF m_lasso;
    QPolygonF m_polygon; // vertices added by clicks, finished with a double-click
    QPointF m_selectionStart;
    /// True when the drag started with Alt held, which pulls the marquee out from its middle. The
    /// state is taken at the press so the preview and the result cannot disagree.
    bool m_selectionFromCenter = false;
    QPointF m_selectionCurrent;
    QRectF m_selectionOutline;
    QVector<QPolygonF> m_selectionLoops;
    /// Marching ants: the dash phase in pixels, wrapped to the eight-pixel white/black cycle, and the
    /// timer that advances it - started by the selection setters only while an outline exists.
    QTimer *m_antsTimer = nullptr;
    int m_antsPhase = 0;

    QVector<GuideMark> m_guideMarks;
    bool m_showRulers = true;
    bool m_showGrid = false;
    bool m_showGuides = true;
    bool m_showPixelGrid = false;

    QRectF m_transformBox;
    bool m_transformShown = false;
    bool m_draggingHandle = false;
    int m_activeHandle = 0;

    /// Free Transform: the corners being dragged, the picture they warp, and the warp as it stands.
    bool m_distortActive = false;
    comp::FreeTransformCorners m_distortCorners;
    QImage m_distortSource;
    int m_distortHandle = -1;
    QImage m_distortPreview;

    bool m_draggingGuide = false;
    int m_guideIndex = -1;
    bool m_guideWasHorizontal = true;
    Qt::Orientation m_newGuideAxis = Qt::Horizontal;
};
