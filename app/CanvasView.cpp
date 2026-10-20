#include "CanvasView.h"

#include "Handles.h"
#include "Shapes.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {

constexpr double kMinZoom = 0.01;
constexpr double kMaxZoom = 64.0;

/// How often the marching ants step, how long one dash of the marquee is, the width of the cycle the
/// phase wraps at, and the margin a repaint of the outline adds for the line itself. A four-pixel
/// dash plus a four-pixel gap is an eight-pixel period, so the phase wraps at eight.
constexpr int kAntsIntervalMs = 120;
constexpr double kAntsDash = 4.0;
constexpr int kAntsCycle = 8;
constexpr double kAntsMargin = 4.0;

/// One pen of the marching ants: a four-pixel dash, a four-pixel gap, and the pattern slid `phase`
/// pixels along the path. The outline is drawn twice with it: white first, then black offset by half
/// a cycle, so the black dashes fill exactly the gaps the white ones leave.
///
/// This is how the phase reaches the dashes. `QPen::setDashOffset` starts the dash pattern that many
/// units into it instead of at its first dash, and Qt measures that offset along the stroked path, so
/// raising it by one every tick pulls every dash one pixel further back along the outline and the
/// marquee appears to crawl. The white pen takes `m_antsPhase` and the black one `m_antsPhase + 4`,
/// which keeps them on opposite halves of the same eight-pixel cycle - the white dash ends exactly
/// where the black one begins - so the white/black alternation survives the shift and the dashes stay
/// four pixels long and one pixel wide. The pattern is in pen-width units and the width stays 1, so
/// the numbers are pixels. `setDashPattern` must come before `setDashOffset`: setting a pen style
/// resets the offset to zero.
QPen selectionAntsPen(const QColor &color, int phase)
{
    QPen pen(color, 1);
    pen.setCapStyle(Qt::FlatCap);
    pen.setJoinStyle(Qt::MiterJoin);
    pen.setDashPattern({kAntsDash, kAntsDash});
    // The offset is wrapped to one period first, so the black pen's `phase + 4` can never point past
    // the end of the pattern; an offset one period further along draws exactly the same dashes.
    pen.setDashOffset(phase % kAntsCycle);
    return pen;
}

/// The index of the Free Transform corner within `radius` of `point`, in the order top left, top
/// right, bottom right, bottom left, which is the order the corners are stored in; -1 for a miss.
/// The nearest corner wins, so overlapping handles resolve to the one the pointer is closest to.
int distortHandleAt(const comp::FreeTransformCorners &corners, const QPointF &point, double radius)
{
    const QPointF places[] = {
        corners.topLeft, corners.topRight, corners.bottomRight, corners.bottomLeft,
    };
    int nearest = -1;
    double best = radius;
    for (int index = 0; index < 4; ++index) {
        const double distance = std::hypot(places[index].x() - point.x(), places[index].y() - point.y());
        if (distance <= best) {
            best = distance;
            nearest = index;
        }
    }
    return nearest;
}

/// How many samples each side of a pixel a shape's edge takes: four, which is the same 4 x 4 grid
/// `comp::fillShape` samples a fill on, so a stroke's edge antialiases the way a fill's does.
constexpr int kShapeSupersample = 4;
/// The samples one shape may take at once. A shape covering a whole document would otherwise ask for
/// sixteen times its own area, so the factor gives way until the render fits this budget.
constexpr qint64 kShapeSampleBudget = 64ll * 1024 * 1024;
/// The largest side Qt's raster paint device takes, in pixels: a supersampled edge may not cross it.
constexpr qint64 kMaxRasterSide = 32767;
/// The widest a stroke can be, in document pixels: past this a rectangle is nothing but its edge.
constexpr double kMaxShapeStrokeWidth = 1000.0;

} // namespace

CanvasView::CanvasView(QWidget *parent)
    : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setCursor(Qt::CrossCursor);
    setMinimumSize(320, 240);
    // Marching ants. The timer is created here but deliberately not started: the selection setters
    // start it when an outline appears and stop it when the last one goes, which keeps an idle canvas
    // quiet and leaves a headless run without a selection completely free of the animation.
    m_antsTimer = new QTimer(this);
    m_antsTimer->setInterval(kAntsIntervalMs);
    m_antsTimer->setTimerType(Qt::CoarseTimer);
    connect(m_antsTimer, &QTimer::timeout, this, [this] {
        // One pixel a tick around the eight-pixel cycle: the dashes crawl along the outline.
        m_antsPhase = (m_antsPhase + 1) % kAntsCycle;
        // Only the outline's own box is repainted - the picture underneath is neither redrawn nor
        // rescaled. With no outline there is nothing to animate, so no update is queued at all.
        const QRect region = selectionAntsRect();
        if (!region.isEmpty())
            update(region);
    });
}

void CanvasView::setPixelGrid(bool on)
{
    if (m_showPixelGrid == on)
        return;
    m_showPixelGrid = on;
    update();
}
void CanvasView::setDocument(const QImage &flattened, const QSize &documentSize)
{
    // Only a new document re-fits the view: a stroke redraws the same one many times a second, and
    // refitting there would move the picture under the hand.
    const bool newDocument = m_documentSize != documentSize || m_flattened.isNull();
    m_flattened = flattened;
    m_documentSize = documentSize;
    if (newDocument)
        fitToView();
    else
        update();
}

void CanvasView::clearDocument()
{
    m_flattened = QImage();
    m_documentSize = QSize();
    update();
}

void CanvasView::setFilterLine(bool visible, const QPointF &start, const QPointF &end)
{
    m_filterLineVisible = visible;
    m_filterLineStart = start;
    m_filterLineEnd = end;
    m_filterLineDragging = false;
    update();
}

QPointF CanvasView::viewPointFor(const QPointF &documentPoint) const
{
    const QRectF target = documentRect();
    return QPointF(target.left() + documentPoint.x() * m_zoom, target.top() + documentPoint.y() * m_zoom);
}

QRectF CanvasView::documentRect() const
{
    return QRectF(m_offset, QSizeF(m_documentSize.width() * m_zoom, m_documentSize.height() * m_zoom));
}

CanvasView::ZoomDrag CanvasView::zoomDragDirection(const QPointF &from, const QPointF &to, bool optionHeld,
                                                  ZoomDrag current)
{
    const double dx = to.x() - from.x();
    const double dy = to.y() - from.y();
    ZoomDrag direction = current;
    if (std::abs(dx) >= 1.0 || std::abs(dy) >= 1.0) {
        // The larger of the two movements decides, so a diagonal drag follows the way it was mostly
        // heading: up or right magnifies, down or left shrinks. Option flips the two, which is how the
        // original lets you change sides without letting go, and a drag that has not moved keeps the
        // cursor it already had.
        const bool mostlyVertical = std::abs(dy) > std::abs(dx);
        // Dragging toward the top or the right magnifies and toward the bottom or the left shrinks,
        // which is what the original does; a drag that has not moved keeps the cursor it had.
        const bool magnify = mostlyVertical ? dy < 0.0 : dx > 0.0;
        direction = (optionHeld ? !magnify : magnify) ? ZoomDrag::In : ZoomDrag::Out;
    }
    return direction;
}

Qt::CursorShape CanvasView::zoomDragCursor(ZoomDrag direction)
{
    switch (direction) {
    case ZoomDrag::In:
        return Qt::SizeVerCursor;
    case ZoomDrag::Out:
        return Qt::SizeBDiagCursor;
    case ZoomDrag::None:
        break;
    }
    return Qt::CrossCursor;
}
void CanvasView::setZoom(double zoom, const QPointF &anchor)
{
    const double next = std::clamp(zoom, kMinZoom, kMaxZoom);
    if (std::abs(next - m_zoom) < 1e-9)
        return;
    const QPointF pivot = anchor.x() >= 0 ? anchor : QPointF(width() / 2.0, height() / 2.0);
    // Keep the document point under the pivot where it is.
    const QPointF documentPoint((pivot.x() - m_offset.x()) / m_zoom, (pivot.y() - m_offset.y()) / m_zoom);
    m_zoom = next;
    m_offset = pivot - QPointF(documentPoint.x() * m_zoom, documentPoint.y() * m_zoom);
    clampOffset();
    update();
    emit zoomChanged(m_zoom);
}

void CanvasView::fitToView()
{
    if (m_documentSize.isEmpty() || width() <= 0 || height() <= 0) {
        m_zoom = 1.0;
        m_offset = QPointF(0, 0);
        update();
        return;
    }
    const double margin = 24.0;
    const double sx = (width() - margin * 2) / m_documentSize.width();
    const double sy = (height() - margin * 2) / m_documentSize.height();
    m_zoom = std::clamp(std::min(sx, sy), kMinZoom, kMaxZoom);
    m_offset = QPointF((width() - m_documentSize.width() * m_zoom) / 2.0,
                       (height() - m_documentSize.height() * m_zoom) / 2.0);
    update();
    emit zoomChanged(m_zoom);
}

void CanvasView::actualSize()
{
    setZoom(1.0);
    m_offset = QPointF((width() - m_documentSize.width()) / 2.0, (height() - m_documentSize.height()) / 2.0);
    update();
}

void CanvasView::centerOnDocument(const QPointF &documentPoint)
{
    m_offset = QPointF(width() / 2.0 - documentPoint.x() * m_zoom,
                       height() / 2.0 - documentPoint.y() * m_zoom);
    clampOffset();
    update();
}

QRectF CanvasView::visibleDocumentRect() const
{
    if (m_documentSize.isEmpty())
        return QRectF();
    const QRectF canvas = documentRect();
    const QRectF shown = canvas.intersected(QRectF(rect()));
    if (shown.isEmpty())
        return QRectF();
    // Back from widget space to document space, so the navigator can frame the same area.
    const QPointF topLeft = toDocument(shown.topLeft());
    const QPointF bottomRight = toDocument(shown.bottomRight());
    return QRectF(topLeft, bottomRight).normalized()
        .intersected(QRectF(QPointF(0, 0), QSizeF(m_documentSize)));
}

void CanvasView::clampOffset()
{
    if (m_documentSize.isEmpty())
        return;
    // The document may be dragged until a sliver of it is left in view.
    const double visible = 48.0;
    const double scaledWidth = m_documentSize.width() * m_zoom;
    const double scaledHeight = m_documentSize.height() * m_zoom;
    m_offset.setX(std::clamp(m_offset.x(), visible - scaledWidth, width() - visible));
    m_offset.setY(std::clamp(m_offset.y(), visible - scaledHeight, height() - visible));
}

static void drawRuler(QPainter &painter, const QRectF &target, const QRect &widget, bool horizontal,
                      double zoom, double step);

void CanvasView::setTextCaret(const QPointF &documentPoint, bool visible)
{
    m_textCaretPoint = documentPoint;
    m_textCaretVisible = visible;
    update();
}

void CanvasView::setTextSelection(const QRectF &documentRect)
{
    m_textSelectionRect = documentRect;
    update();
}

void CanvasView::paintEvent(QPaintEvent *event)
{
    // The paint itself, timed. A few hundred samples is enough to answer what a frame costs, and it
    // is the only honest number for that: the CLI timings are mostly startup and PNG encoding.
    QElapsedTimer clock;
    clock.start();
    paintCanvas(event);
    const double milliseconds = clock.nsecsElapsed() / 1000000.0;
    m_paintDurations.append(milliseconds);
    if (m_paintDurations.size() > 600)
        m_paintDurations.removeFirst();
    if (m_lastPaintClock.isValid()) {
        m_paintIntervals.append(m_lastPaintClock.nsecsElapsed() / 1000000.0);
        if (m_paintIntervals.size() > 600)
            m_paintIntervals.removeFirst();
    }
    m_lastPaintClock.restart();
}

CanvasView::PaintStats CanvasView::paintStats() const
{
    PaintStats stats;
    stats.paints = m_paintDurations.size();
    if (m_paintDurations.isEmpty())
        return stats;
    QVector<double> sorted = m_paintDurations;
    std::sort(sorted.begin(), sorted.end());
    stats.medianMs = sorted.at(sorted.size() / 2);
    stats.maxMs = sorted.last();
    if (!m_paintIntervals.isEmpty()) {
        QVector<double> gaps = m_paintIntervals;
        std::sort(gaps.begin(), gaps.end());
        stats.medianIntervalMs = gaps.at(gaps.size() / 2);
        stats.p95IntervalMs = gaps.at(std::min(int(gaps.size()) - 1, int(std::lround(gaps.size() * 0.95)) - 1));
        stats.maxIntervalMs = gaps.last();
    }
    return stats;
}
void CanvasView::paintCanvas(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), QColor(38, 38, 40));

    if (m_documentSize.isEmpty())
        return;
    const QRectF target = documentRect();
    painter.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 1.0);

    // The checkerboard: what the document's transparency reads as.
    const int square = 8;
    painter.save();
    painter.setClipRect(target);
    painter.fillRect(target, QColor(255, 255, 255));
    for (int y = 0; y * square < target.height(); ++y) {
        for (int x = 0; x * square < target.width(); ++x) {
            if ((x + y) % 2 == 0)
                continue;
            painter.fillRect(QRectF(target.x() + x * square, target.y() + y * square, square, square),
                             QColor(204, 204, 204));
        }
    }
    painter.restore();

    if (!m_flattened.isNull()) {
        // A large document drawn far out is drawn from a halved copy: shrinking it 8x in one step
        // would come out soft or grainy.
        QImage toDraw = m_flattened;
        if (m_zoom < 0.5) {
            const int level = comp::DownsampleCache::levelFor(m_zoom);
            if (level >= 1)
                toDraw = m_downsample.imageAt(m_flattened, level);
        }
        if (toDraw.size() != m_flattened.size())
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        // Only what the viewport shows is drawn. Zoomed into a large document most of the picture
        // lies outside the widget, and scaling and clipping it costs time for nothing. One target
        // pixel of slack keeps a scaled edge from showing a seam; the part drawn is expanded rather
        // than the source, so the source to target mapping stays exactly proportional.
        const QRectF viewport(rect());
        QRectF shown = target.intersected(viewport);
        if (!shown.isEmpty() && shown != target) {
            shown = shown.adjusted(-1, -1, 1, 1).intersected(target);
            if (target.width() > 0 && target.height() > 0) {
                const double sx = toDraw.width() / target.width();
                const double sy = toDraw.height() / target.height();
                const QRectF source((shown.x() - target.x()) * sx, (shown.y() - target.y()) * sy,
                                    shown.width() * sx, shown.height() * sy);

                painter.drawImage(shown, toDraw, source);
            }
        } else if (!shown.isEmpty()) {
            painter.drawImage(target, toDraw);
        }
    }

    // The grid, under everything else the canvas draws on top of the picture.
    if (m_showGrid) {
        painter.save();
        painter.setClipRect(target);
        painter.setPen(QPen(QColor(120, 160, 200, 90), 1));
        constexpr double cell = 50;
        for (double x = cell; x * m_zoom < target.width(); x += cell) {
            const double at = target.left() + x * m_zoom;
            painter.drawLine(QPointF(at, target.top()), QPointF(at, target.bottom()));
        }
        for (double y = cell; y * m_zoom < target.height(); y += cell) {
            const double at = target.top() + y * m_zoom;
            painter.drawLine(QPointF(target.left(), at), QPointF(target.right(), at));
        }
        painter.restore();
    }

    // The live stroke, drawn over the image so a patch shows the instant it is made.
    if (!m_strokeOverlay.isNull() && !m_strokeOverlayRect.isEmpty()) {
        painter.drawImage(documentRect(), m_strokeOverlay);
    }

    // Free Transform's warp, over the picture and under the canvas chrome. Its own pixel grid is the
    // destination frame the corners are stated in, so pixel (0, 0) stands on the document's origin
    // and its pixels are document pixels: that is what makes it line up with the handles below.
    if (m_distortActive && !m_distortPreview.isNull()) {
        painter.drawImage(QRectF(m_offset, QSizeF(m_distortPreview.width() * m_zoom,
                                                  m_distortPreview.height() * m_zoom)),
                          m_distortPreview);
    }

    // The pixel grid: one line per document pixel, only once they are far enough apart to read.
    if (m_showPixelGrid && m_zoom >= 4.0) {
        painter.save();
        painter.setClipRect(target);
        painter.setPen(QPen(QColor(40, 40, 40, 70), 1));
        const int firstX = int(std::floor((0 - m_offset.x()) / m_zoom));
        const int lastX = int(std::ceil((width() - m_offset.x()) / m_zoom));
        for (int x = std::max(0, firstX); x <= std::min(m_documentSize.width(), lastX); ++x) {
            const double at = m_offset.x() + x * m_zoom;
            painter.drawLine(QPointF(at, target.top()), QPointF(at, target.bottom()));
        }
        const int firstY = int(std::floor((0 - m_offset.y()) / m_zoom));
        const int lastY = int(std::ceil((height() - m_offset.y()) / m_zoom));
        for (int y = std::max(0, firstY); y <= std::min(m_documentSize.height(), lastY); ++y) {
            const double at = m_offset.y() + y * m_zoom;
            painter.drawLine(QPointF(target.left(), at), QPointF(target.right(), at));
        }
        painter.restore();
    }

    // Guides, in the blue a layout tool usually uses for them.
    if (m_showGuides && !m_guideMarks.isEmpty()) {
        painter.save();
        painter.setClipRect(rect());
        QPen guidePen(QColor(70, 170, 230, 210), 1);
        guidePen.setStyle(Qt::DashLine);
        painter.setPen(guidePen);
        for (const GuideMark &mark : std::as_const(m_guideMarks)) {
            if (mark.horizontal) {
                const double at = target.top() + mark.position * m_zoom;
                painter.drawLine(QPointF(target.left() - 12, at), QPointF(target.right() + 12, at));
        } else {
            const double at = target.left() + mark.position * m_zoom;
            painter.drawLine(QPointF(at, target.top() - 12), QPointF(at, target.bottom() + 12));
        }
        }
        painter.restore();
    }

    // The progressive blur's ramp line, with a handle at each end: dragging a handle moves that end.
    if (m_filterLineVisible) {
        painter.save();
        painter.setClipRect(rect());
        const QPointF from(target.left() + m_filterLineStart.x() * m_zoom,
                           target.top() + m_filterLineStart.y() * m_zoom);
        const QPointF to(target.left() + m_filterLineEnd.x() * m_zoom,
                         target.top() + m_filterLineEnd.y() * m_zoom);
        QPen linePen(QColor(250, 200, 60, 230), 2);
        linePen.setStyle(Qt::DashLine);
        painter.setPen(linePen);
        painter.drawLine(from, to);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(250, 200, 60, 230));
        painter.drawEllipse(from, 5.0, 5.0);
        painter.drawEllipse(to, 5.0, 5.0);
        painter.restore();
    }

    if (m_showRulers) {        // A tick every 50 document pixels, labelled every five: fine enough to place things by.
        const double step = m_zoom >= 2 ? 10 : m_zoom >= 0.5 ? 50 : 250;
        drawRuler(painter, target, rect(), true, m_zoom, step);
        drawRuler(painter, target, rect(), false, m_zoom, step);
    }
    painter.setPen(QColor(90, 90, 96));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(target.adjusted(-0.5, -0.5, 0, 0));

    // The marquee: the shape being dragged, then what is selected. A drag in progress is a plain
    // dashed outline (the drag itself repaints); the committed selection is the marching ants, whose
    // dash phase `m_antsPhase` the timer advances.
    const auto toWidget = [this](const QRectF &document) {
        return QRectF(m_offset + QPointF(document.x() * m_zoom, document.y() * m_zoom),
                      QSizeF(document.width() * m_zoom, document.height() * m_zoom));
    };
    QPen dragAnts(QColor(255, 255, 255), 1, Qt::DashLine);
    dragAnts.setDashPattern({4, 4});
    if (m_selecting && m_selectionStart != m_selectionCurrent) {
        const QRectF dragged = comp::marqueeRect(m_selectionStart, m_selectionCurrent, m_selectionFromCenter);
        painter.setPen(dragAnts);
        painter.drawRect(toWidget(dragged));
    } else if (m_polygon.size() >= 2) {
        // A polygonal lasso still being clicked out.
        painter.setPen(dragAnts);
        QPolygonF widgetPoints;
        for (const QPointF &point : std::as_const(m_polygon))
            widgetPoints << m_offset + QPointF(point.x() * m_zoom, point.y() * m_zoom);
        painter.drawPolyline(widgetPoints);
    } else if (!m_selectionLoops.isEmpty() || !m_selectionOutline.isEmpty()) {
        // The committed selection, drawn as two dashed passes sharing one phase: the white pen lays
        // down the white dashes and the black pen, offset half a cycle along the path, fills the gaps
        // between them. Both take the phase from `m_antsPhase`, so the whole marquee moves as one.
        const QPen whiteAnts = selectionAntsPen(Qt::white, m_antsPhase);
        const QPen blackAnts = selectionAntsPen(Qt::black, m_antsPhase + kAntsCycle / 2);
        // Typing happens straight on the canvas, so its marks go over the picture: the words the
        // person picked out first, then the caret that shows where the next character lands.
        if (!m_textSelectionRect.isEmpty()) {
            const QPointF topLeft = viewPointFor(m_textSelectionRect.topLeft());
            const QPointF bottomRight = viewPointFor(m_textSelectionRect.bottomRight());
            painter.fillRect(QRectF(topLeft, bottomRight).normalized(), QColor(70, 170, 230, 90));
        }
        if (m_textCaretVisible) {
            const QPointF caret = viewPointFor(m_textCaretPoint);
            const double height = std::max(8.0, 16.0 * m_zoom);
            painter.setPen(QPen(QColor(30, 30, 30), 1));
            painter.drawLine(QPointF(caret.x(), caret.y() - height), QPointF(caret.x(), caret.y()));
        }
        painter.save();
        painter.setBrush(Qt::NoBrush);
        if (!m_selectionLoops.isEmpty()) {
            for (const QPolygonF &loop : std::as_const(m_selectionLoops)) {
                QPolygonF widgetLoop;
                for (const QPointF &point : loop)
                    widgetLoop << m_offset + QPointF(point.x() * m_zoom, point.y() * m_zoom);
                if (widgetLoop.size() < 2)
                    continue;
                painter.setPen(whiteAnts);
                painter.drawPolygon(widgetLoop);
                painter.setPen(blackAnts);
                painter.drawPolygon(widgetLoop);
            }
        } else {
            // The bounding-box fallback, as the same kind of closed loop the ants walk.
            const QRectF box = toWidget(m_selectionOutline);
            painter.setPen(whiteAnts);
            painter.drawRect(box);
            painter.setPen(blackAnts);
            painter.drawRect(box);
        }
        painter.restore();
    }

    // The active layer's box, with its resize handles and the rotation handle above it.
    if (m_transformShown && !m_transformBox.isEmpty()) {
        const QRectF box = toWidget(m_transformBox);
        QPen edge(QColor(70, 170, 230), 1, Qt::DashLine);
        edge.setDashPattern({5, 3});
        painter.setPen(edge);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(box);

        // The rotation handle sits above the top edge, on a short stem.
        const QPointF rotateAt(box.center().x(), box.top() - 18);
        painter.setPen(QPen(QColor(70, 170, 230), 1));
        painter.drawLine(QPointF(box.center().x(), box.top()), rotateAt);
        painter.setBrush(QColor(250, 250, 250));
        painter.drawEllipse(rotateAt, 4, 4);

        painter.setBrush(QColor(250, 250, 250));
        const QPointF handles[] = {
            box.topLeft(), QPointF(box.center().x(), box.top()), box.topRight(),
            QPointF(box.right(), box.center().y()), box.bottomRight(),
            QPointF(box.center().x(), box.bottom()), box.bottomLeft(),
            QPointF(box.left(), box.center().y()),
        };
        for (const QPointF &at : handles)
            painter.drawRect(QRectF(at.x() - 3.5, at.y() - 3.5, 7, 7));
    }

    // Free Transform's four corners: the same square handles the resize box uses, joined by the quad
    // they describe, so dragging one reads as moving that corner of the picture.
    if (m_distortActive) {
        const QPointF corners[] = {
            m_distortCorners.topLeft, m_distortCorners.topRight,
            m_distortCorners.bottomRight, m_distortCorners.bottomLeft,
        };
        QPolygonF quad;
        for (const QPointF &corner : corners)
            quad << m_offset + QPointF(corner.x() * m_zoom, corner.y() * m_zoom);
        painter.save();
        painter.setPen(QPen(QColor(70, 170, 230), 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawPolygon(quad);
        painter.setBrush(QColor(250, 250, 250));
        for (const QPointF &corner : quad)
            painter.drawRect(QRectF(corner.x() - 3.5, corner.y() - 3.5, 7, 7));
        painter.restore();
    }
}

QPointF CanvasView::toDocument(const QPointF &widgetPoint) const
{
    if (m_zoom <= 0)
        return {};
    return QPointF((widgetPoint.x() - m_offset.x()) / m_zoom, (widgetPoint.y() - m_offset.y()) / m_zoom);
}

void CanvasView::setTool(Tool tool)
{
    m_tool = tool;
    switch (tool) {
    case Tool::Pan: setCursor(Qt::ArrowCursor); break;
    case Tool::Marquee: setCursor(Qt::CrossCursor); break;
    case Tool::Ellipse: setCursor(Qt::CrossCursor); break;
    case Tool::Lasso: setCursor(Qt::CrossCursor); break;
    case Tool::Polygon: setCursor(Qt::CrossCursor); break;
    case Tool::Move: setCursor(Qt::SizeAllCursor); break;
    case Tool::Wand: setCursor(Qt::CrossCursor); break;
    case Tool::Brush: setCursor(Qt::CrossCursor); break;
    case Tool::Heal: setCursor(Qt::CrossCursor); break;
    case Tool::Gradient: setCursor(Qt::CrossCursor); break;
    case Tool::Shape: setCursor(Qt::CrossCursor); break;
    case Tool::Type: setCursor(Qt::IBeamCursor); break;
    case Tool::Clone: setCursor(Qt::CrossCursor); break;
    case Tool::Crop: setCursor(Qt::CrossCursor); break;
    case Tool::Smudge: setCursor(Qt::CrossCursor); break;
    case Tool::Blur: setCursor(Qt::CrossCursor); break;
    case Tool::Eyedropper: setCursor(Qt::PointingHandCursor); break;
    case Tool::Zoom: setCursor(Qt::CrossCursor); break;
    }
}

void CanvasView::setShapeStyle(ShapeStyle style)
{
    // Nothing on the canvas shows the choice until a shape is drawn with it, so no repaint is asked
    // for here.
    m_shapeStyle = style;
}

void CanvasView::setShapeStrokeWidth(double width)
{
    if (!std::isfinite(width))
        return;
    m_shapeStrokeWidth = std::clamp(width, 0.0, kMaxShapeStrokeWidth);
}

void CanvasView::drawShape(QImage &pixels, const QRectF &rect, comp::ShapeKind kind, const QColor &color,
                           const QImage *limit, double cornerRadius, bool smoothing) const
{
    if (pixels.isNull() || rect.isEmpty())
        return;
    if (pixels.format() != QImage::Format_RGBA8888)
        pixels = pixels.convertToFormat(QImage::Format_RGBA8888);
    // A line has no inside, so it is stroked whatever the style says: filling it would leave
    // nothing to see.
    const bool line = kind == comp::ShapeKind::Line;
    // A fill is the core's own, untouched, so the default style still draws the pixels the Shape tool
    // always drew.
    if (!line && m_shapeStyle != ShapeStyle::Stroke)
        comp::fillShape(pixels, rect, kind, color, limit, cornerRadius, smoothing);
    // The stroke goes on afterwards: FillAndStroke is one filled shape with its outline over it, not
    // two half-covered edges meeting along the same outline.
    if ((line || m_shapeStyle != ShapeStyle::Fill) && m_shapeStrokeWidth > 0)
        strokeShape(pixels, rect, kind, color, limit, cornerRadius, smoothing);
}

void CanvasView::strokeShape(QImage &pixels, const QRectF &rect, comp::ShapeKind kind, const QColor &color,
                             const QImage *limit, double cornerRadius, bool smoothing) const
{
    const QRectF box = rect.normalized();
    // A stroke straddles the outline, so it reaches half its width outside the box; the extra pixel
    // is the antialiased edge itself.
    const double reach = m_shapeStrokeWidth / 2.0 + 1.0;
    const QRect bounds = box.adjusted(-reach, -reach, reach, reach).toAlignedRect().intersected(pixels.rect());
    if (bounds.isEmpty())
        return;

    // The supersampling a fill's coverage takes, applied to the stroked outline: the edge is sampled
    // on the same grid, so it antialiases the same way.
    const auto fits = [&bounds](int samples) {
        return qint64(bounds.width()) * samples <= kMaxRasterSide
            && qint64(bounds.height()) * samples <= kMaxRasterSide
            && qint64(bounds.width()) * bounds.height() * samples * samples <= kShapeSampleBudget;
    };
    int samples = kShapeSupersample;
    while (samples > 1 && !fits(samples))
        --samples;

    QImage mask(bounds.size() * samples, QImage::Format_Grayscale8);
    mask.fill(0);
    {
        QPainter painter(&mask);
        // Hard-edged samples rather than Qt's own edge softening: averaging them is the supersampling.
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.scale(samples, samples);
        painter.translate(-bounds.left(), -bounds.top());
        QPen pen(Qt::white, m_shapeStrokeWidth);
        pen.setCapStyle(Qt::FlatCap);
        pen.setJoinStyle(Qt::MiterJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(comp::shapePath(box, kind, cornerRadius, smoothing));
    }

    // The same outline in the shape's color: a hard edge leaves each sample either fully inside the
    // stroke or fully outside it, so counting them is the coverage.
    const int perPixel = samples * samples;
    const double sourceAlpha = color.alpha() / 255.0;
    QImage stroke(bounds.size(), QImage::Format_RGBA8888);
    stroke.fill(Qt::transparent);
    for (int y = 0; y < bounds.height(); ++y) {
        uchar *line = stroke.scanLine(y);
        for (int x = 0; x < bounds.width(); ++x) {
            int inside = 0;
            for (int row = 0; row < samples; ++row) {
                const uchar *maskLine = mask.constScanLine(y * samples + row);
                for (int column = 0; column < samples; ++column) {
                    if (maskLine[x * samples + column] != 0)
                        ++inside;
                }
            }
            if (inside <= 0)
                continue;
            double coverage = double(inside) / perPixel;
            const int documentX = bounds.left() + x;
            const int documentY = bounds.top() + y;
            if (limit && !limit->isNull() && limit->rect().contains(documentX, documentY))
                coverage *= limit->constScanLine(documentY)[documentX] / 255.0;
            const double alpha = sourceAlpha * coverage;
            if (alpha <= 0)
                continue;
            uchar *pixel = line + x * 4;
            pixel[0] = uchar(color.red());
            pixel[1] = uchar(color.green());
            pixel[2] = uchar(color.blue());
            pixel[3] = uchar(std::lround(std::clamp(alpha, 0.0, 1.0) * 255));
        }
    }

    // Source-over, the rule the fill itself blends by.
    QPainter painter(&pixels);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.drawImage(bounds.topLeft(), stroke);
}

void CanvasView::setSelectionOutline(const QRectF &documentRect)
{
    // Repaint where the outline was as well as where it is going, so an old edge never lingers.
    const QRect before = selectionAntsRect();
    m_selectionOutline = documentRect;
    // An outline that just appeared starts the animation. An empty one - with no loops to fall back
    // on - stops it, which is what keeps an idle canvas, and a headless run with no selection, from
    // ever waking up for it.
    if (!m_selectionOutline.isEmpty() || !m_selectionLoops.isEmpty()) {
        m_antsTimer->start();
    } else {
        m_antsTimer->stop();
        m_antsPhase = 0;
    }
    update(before.united(selectionAntsRect()));
}

void CanvasView::setSelectionLoops(const QVector<QPolygonF> &documentLoops)
{
    const QRect before = selectionAntsRect();
    m_selectionLoops = documentLoops;
    m_selectionOutline = QRectF();
    for (const QPolygonF &loop : documentLoops)
        m_selectionOutline = m_selectionOutline.isNull() ? loop.boundingRect()
                                                         : m_selectionOutline.united(loop.boundingRect());
    // Same rule as above: the ants run only while there is an outline to run around.
    if (!m_selectionLoops.isEmpty() || !m_selectionOutline.isEmpty()) {
        m_antsTimer->start();
    } else {
        m_antsTimer->stop();
        m_antsPhase = 0;
    }
    update(before.united(selectionAntsRect()));
}

QRect CanvasView::selectionAntsRect() const
{
    // The ants never leave the outline's own box, so this is the only area a tick repaints.
    if (m_selectionOutline.isEmpty())
        return QRect();
    const QRectF box(m_offset + QPointF(m_selectionOutline.x() * m_zoom, m_selectionOutline.y() * m_zoom),
                     QSizeF(m_selectionOutline.width() * m_zoom, m_selectionOutline.height() * m_zoom));
    // A margin for the one-pixel line and the half pixel its antialiased ends can spill into.
    return box.adjusted(-kAntsMargin, -kAntsMargin, kAntsMargin, kAntsMargin)
        .toAlignedRect()
        .intersected(rect());
}

Qt::Orientation CanvasView::newGuideAxis() const { return m_newGuideAxis; }

void CanvasView::setStrokeOverlay(const QImage &pixels, const QRect &documentRect)
{
    if (pixels.isNull() || documentRect.isEmpty())
        return;
    // One document-sized preview for the whole stroke: each dab writes only its own rectangle into
    // it, so a long stroke never copies the layer.
    if (m_strokeOverlay.size() != m_documentSize || m_strokeOverlay.format() != QImage::Format_RGBA8888_Premultiplied) {
        m_strokeOverlay = QImage(m_documentSize, QImage::Format_RGBA8888_Premultiplied);
        m_strokeOverlay.fill(Qt::transparent);
        m_strokeOverlayRect = QRect();
    }
    QPainter painter(&m_strokeOverlay);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.drawImage(documentRect.topLeft(), pixels);
    painter.end();
    m_strokeOverlayRect = m_strokeOverlayRect.united(documentRect);
    update();
}

void CanvasView::clearStrokeOverlay()
{
    if (m_strokeOverlay.isNull() && m_strokeOverlayRect.isNull())
        return;
    m_strokeOverlay = QImage();
    m_strokeOverlayRect = QRect();
    update();
}

void CanvasView::setTransformBox(const QRectF &documentBounds, bool shown)
{
    m_transformBox = documentBounds;
    m_transformShown = shown;
    update();
}

void CanvasView::beginDistort(const QImage &source, const QRectF &box)
{
    m_distortSource = source;
    // The untouched picture covers its own box, so the corners start on the box's: identity is the
    // picture where it already sits, and a drag from there is what warps it. A box that was never
    // filled in means the picture sits at the document's origin, which is the other sensible read.
    const QRectF area = box.isEmpty()
        ? QRectF(QPointF(0, 0), QSizeF(source.width(), source.height()))
        : box;
    m_distortCorners.topLeft = area.topLeft();
    m_distortCorners.topRight = QPointF(area.right(), area.top());
    m_distortCorners.bottomRight = area.bottomRight();
    m_distortCorners.bottomLeft = QPointF(area.left(), area.bottom());
    m_distortHandle = -1;
    m_distortActive = !m_distortSource.isNull();
    m_distortPreview = m_distortActive ? applyFreeTransform(m_distortSource, m_distortCorners) : QImage();
    update();
}

void CanvasView::moveDistortCorner(int index, const QPointF &documentPoint)
{
    if (!m_distortActive || index < 0 || index > 3)
        return;
    QPointF *corners[4] = { &m_distortCorners.topLeft, &m_distortCorners.topRight,
                            &m_distortCorners.bottomRight, &m_distortCorners.bottomLeft };
    *corners[index] = documentPoint;
    m_distortPreview = comp::applyFreeTransform(m_distortSource, m_distortCorners);
    update();
}
void CanvasView::endDistort()
{
    if (!m_distortActive && m_distortPreview.isNull())
        return;
    m_distortActive = false;
    m_distortHandle = -1;
    m_distortSource = QImage();
    m_distortPreview = QImage();
    m_distortCorners = comp::FreeTransformCorners();
    update();
}

QImage CanvasView::distortPreview() const
{
    // An ended distort has no preview to hand out: null is how the caller knows nothing is running.
    return m_distortActive ? m_distortPreview : QImage();
}

comp::FreeTransformCorners CanvasView::distortCorners() const
{
    return m_distortCorners;
}
void CanvasView::setGuideMarks(const QVector<GuideMark> &marks)
{
    m_guideMarks = marks;
    update();
}

void CanvasView::setOverlays(bool rulers, bool grid, bool guides)
{
    m_showRulers = rulers;
    m_showGrid = grid;
    m_showGuides = guides;
    update();
}

/// Ticks every `step` document pixels, labelled at every tenth.
static void drawRuler(QPainter &painter, const QRectF &target, const QRect &widget,
                      bool horizontal, double zoom, double step)
{
    constexpr int thickness = 18;
    const QRect strip = horizontal ? QRect(widget.left(), widget.top(), widget.width(), thickness)
                                   : QRect(widget.left(), widget.top(), thickness, widget.height());
    painter.fillRect(strip, QColor(46, 46, 50));
    painter.setPen(QColor(96, 96, 102));
    painter.drawLine(strip.bottomLeft(), strip.bottomRight());

    const double origin = horizontal ? target.left() : target.top();
    const double first = std::ceil(-(origin - (horizontal ? widget.left() : widget.top())) / (step * zoom));
    for (double index = first;; index += 1) {
        const double offset = origin + index * step * zoom;
        if (horizontal ? offset > target.right() + step * zoom : offset > target.bottom() + step * zoom)
            break;
        const int at = int(std::lround(offset));
        if (horizontal ? at < widget.left() || at > widget.right() : at < widget.top() || at > widget.bottom())
            continue;
        const bool labelled = int(index) % 5 == 0;
        painter.setPen(QColor(150, 150, 156));
        if (horizontal) {
            painter.drawLine(at, strip.bottom() - (labelled ? 9 : 4), at, strip.bottom());
            if (labelled)
                painter.drawText(QRectF(at + 2, strip.top(), 48, 12), Qt::AlignLeft | Qt::AlignVCenter,
                                 QString::number(int(index * step)));
        } else {
            painter.drawLine(strip.right() - (labelled ? 9 : 4), at, strip.right(), at);
            if (labelled) {
                painter.save();
                painter.translate(strip.left() + 2, at - 2);
                painter.rotate(-90);
                painter.drawText(QRectF(-48, 0, 48, 12), Qt::AlignRight | Qt::AlignVCenter,
                                 QString::number(int(index * step)));
                painter.restore();
            }
        }
    }
}
void CanvasView::clearSelectionOutline()
{
    const QRect before = selectionAntsRect();
    m_selectionOutline = QRectF();
    m_selectionLoops.clear();
    // Nothing left to animate: the timer must not tick on an idle canvas or a headless run.
    m_antsTimer->stop();
    m_antsPhase = 0;
    update(before);
}

void CanvasView::wheelEvent(QWheelEvent *event)
{
    const double steps = event->angleDelta().y() / 120.0;
    if (std::abs(steps) < 1e-6)
        return;
    setZoom(m_zoom * std::pow(1.2, steps), event->position());
    event->accept();
}

void CanvasView::mouseDoubleClickEvent(QMouseEvent *event)
{
    // While typing, a double click picks out the word under the pointer instead of dropping the
    // caret there: the two clicks of a double click would otherwise both land as new carets.
    if (event->button() == Qt::LeftButton && m_tool == Tool::Type) {
        emit textDoubleClicked(toDocument(event->position()));
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void CanvasView::mousePressEvent(QMouseEvent *event)
{
    // Free Transform owns the press while it runs: a corner starts a drag, and a click anywhere else
    // does nothing rather than falling through to a tool under the handles. The space bar and Option
    // still pan, so the canvas stays reachable.
    if (m_distortActive && event->button() == Qt::LeftButton && !m_spaceHeld
        && !(event->modifiers() & Qt::AltModifier)) {
        const double radius = 8.0 / std::max(0.05, m_zoom);
        m_distortHandle = distortHandleAt(m_distortCorners, toDocument(event->position()), radius);
        if (m_distortHandle >= 0)
            setCursor(Qt::SizeAllCursor);
        event->accept();
        return;
    }

    // A progressive blur's line is placed before the filter runs, so its handles answer first.
    if (m_filterLineVisible && event->button() == Qt::LeftButton) {
        const QPointF document = toDocument(event->position());
        const double reach = 10.0 / std::max(0.05, m_zoom);
        const double toStart = std::hypot(document.x() - m_filterLineStart.x(), document.y() - m_filterLineStart.y());
        const double toEnd = std::hypot(document.x() - m_filterLineEnd.x(), document.y() - m_filterLineEnd.y());
        if (toStart <= reach || toEnd <= reach) {
            m_filterLineDragging = true;
            m_filterLineGrabStart = toStart <= toEnd;
            setCursor(Qt::SizeAllCursor);
            event->accept();
            return;
        }
    }

    // Dragging an existing guide, or pulling a new one out of a ruler.
    if (event->button() == Qt::LeftButton && m_showGuides && !m_spaceHeld
        && !(event->modifiers() & Qt::AltModifier)) {
        const QPointF document = toDocument(event->position());
        int hit = -1;
        for (int index = 0; index < m_guideMarks.size(); ++index) {
            const GuideMark &mark = m_guideMarks.at(index);
            const double value = mark.horizontal ? document.y() : document.x();
            if (std::abs(value - mark.position) * m_zoom <= 4.0) {
                hit = index;
                break;
            }
        }
        if (hit >= 0) {
            m_draggingGuide = true;
            m_guideIndex = hit;
            m_guideWasHorizontal = m_guideMarks.at(hit).horizontal;
            emit guideDragged(hit, document, false);
            event->accept();
            return;
        }
        // Pulling from a ruler: the top strip makes a row, the left strip a column.
        const QRectF canvas = documentRect();
        if (event->position().y() < 18 && event->position().x() >= canvas.left()) {
            m_draggingGuide = true;
            m_guideIndex = -1;
            m_guideWasHorizontal = true;
            m_newGuideAxis = Qt::Horizontal;
            emit guideDragged(-1, document, true);
            event->accept();
            return;
        }
        if (event->position().x() < 18 && event->position().y() >= canvas.top()) {
            m_draggingGuide = true;
            m_guideIndex = -1;
            m_guideWasHorizontal = false;
            m_newGuideAxis = Qt::Vertical;
            emit guideDragged(-1, document, true);
            event->accept();
            return;
        }
    }
    // A handle on the active layer wins over every tool: that is what it is drawn for.
    if (m_transformShown && event->button() == Qt::LeftButton && !m_spaceHeld
        && !(event->modifiers() & Qt::AltModifier)) {
        const QPointF document = toDocument(event->position());
        const double radius = 8.0 / std::max(0.05, m_zoom);
        const comp::TransformHandle handle = comp::handleAt(m_transformBox, document, radius);
        if (handle != comp::TransformHandle::None) {
            m_draggingHandle = true;
            m_activeHandle = int(handle);
            emit transformPressed(m_activeHandle, document);
            event->accept();
            return;
        }
    }
    if (event->button() == Qt::MiddleButton
        || (event->button() == Qt::LeftButton && (m_spaceHeld
            // With the Move tool the option key drags a copy, so it is not a pan there; the space bar
            // and the middle button still pan.
            || ((event->modifiers() & Qt::AltModifier) && m_tool != Tool::Move)))) {
        m_panning = true;
        m_lastMouse = event->position();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    if ((m_tool == Tool::Marquee || m_tool == Tool::Ellipse) && event->button() == Qt::LeftButton) {
        m_selecting = true;
        m_selectionStart = toDocument(event->position());
        m_selectionCurrent = m_selectionStart;
        m_selectionFromCenter = event->modifiers().testFlag(Qt::AltModifier);
        event->accept();
        return;
    }
    if (m_tool == Tool::Lasso && event->button() == Qt::LeftButton) {
        m_lassoing = true;
        m_lasso.clear();
        m_lasso << toDocument(event->position());
        event->accept();
        return;
    }
    if (m_tool == Tool::Polygon && event->button() == Qt::LeftButton) {
        // Each click adds a vertex; a double-click closes the outline.
        m_polygon << toDocument(event->position());
        if (event->type() == QEvent::MouseButtonDblClick && m_polygon.size() >= 3) {
            emit lassoSelected(m_polygon, event->modifiers());
            m_polygon.clear();
        }
        update();
        event->accept();
        return;
    }
    if (m_tool == Tool::Move && event->button() == Qt::LeftButton) {
        m_moving = true;
        emit movePressed(toDocument(event->position()), event->modifiers());
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_tool == Tool::Clone && (event->modifiers() & Qt::AltModifier)) {
        emit cloneSampled(toDocument(event->position()));
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton
        && (m_tool == Tool::Brush || m_tool == Tool::Heal || m_tool == Tool::Clone
            || m_tool == Tool::Smudge || m_tool == Tool::Blur)) {
        m_painting = true;
        emit brushPressed(toDocument(event->position()));
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton
        && (m_tool == Tool::Gradient || m_tool == Tool::Shape || m_tool == Tool::Crop)) {
        m_selecting = true; // the same drag bookkeeping as a marquee, read as a gradient
        m_selectionStart = toDocument(event->position());
        m_selectionCurrent = m_selectionStart;
        m_selectionFromCenter = event->modifiers().testFlag(Qt::AltModifier);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_tool == Tool::Type) {
        emit textClicked(toDocument(event->position()));
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_tool == Tool::Wand) {
        emit wandClicked(toDocument(event->position()));
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_tool == Tool::Eyedropper) {
        const QPointF document = toDocument(event->position());
        const QPoint point(int(std::floor(document.x())), int(std::floor(document.y())));
        if (m_flattened.rect().contains(point))
            emit colorPicked(m_flattened.pixelColor(point));
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_tool == Tool::Zoom) {
        const bool zoomIn = !(event->modifiers() & Qt::ShiftModifier);
        setZoom(m_zoom * (zoomIn ? 1.5 : 1 / 1.5), event->position());
        // A drag then runs the zoom as a direction: up or right magnifies, down or left shrinks, and
        // holding Option swaps the two without letting go. The click above is the zero-length case.
        m_zoomDragOrigin = event->position();
        m_zoomOptionHeld = (event->modifiers() & Qt::AltModifier) != 0;
        m_zoomDrag = ZoomDrag::None;
        setCursor(zoomDragCursor(m_zoomDrag));
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void CanvasView::mouseMoveEvent(QMouseEvent *event)
{
    // Dragging one corner leaves the other three where they are and rewarps the picture from the
    // original pixels, so a drag never compounds into mush.
    if (m_distortActive && m_distortHandle >= 0 && (event->buttons() & Qt::LeftButton)) {
        const QPointF document = toDocument(event->position());
        switch (m_distortHandle) {
        case 0: m_distortCorners.topLeft = document; break;
        case 1: m_distortCorners.topRight = document; break;
        case 2: m_distortCorners.bottomRight = document; break;
        case 3: m_distortCorners.bottomLeft = document; break;
        default: break;
        }
        // A quad with no area gives no preview: the handle stays, the picture waits for a usable drag.
        m_distortPreview = applyFreeTransform(m_distortSource, m_distortCorners);
        update();
        event->accept();
        return;
    }
    if (m_filterLineDragging) {
        const QPointF document = toDocument(event->position());
        if (m_filterLineGrabStart)
            m_filterLineStart = document;
        else
            m_filterLineEnd = document;
        emit filterLineDragged(m_filterLineStart, m_filterLineEnd);
        update();
        event->accept();
        return;
    }
    if (m_draggingGuide) {
        emit guideMoved(toDocument(event->position()));
        event->accept();
        return;
    }
    if (m_draggingHandle) {
        emit transformDragged(toDocument(event->position()));
        event->accept();
        return;
    }
    if (m_panning) {
        const QPointF delta = event->position() - m_lastMouse;
        m_lastMouse = event->position();
        m_offset += delta;
        clampOffset();
        update();
        event->accept();
        return;
    }
    if (m_selecting) {
        m_selectionCurrent = toDocument(event->position());
        update();
        event->accept();
        return;
    }
    if (m_painting) {
        emit brushDragged(toDocument(event->position()));
        event->accept();
        return;
    }
    if (m_lassoing) {
        m_lasso << toDocument(event->position());
        update();
        event->accept();
        return;
    }
    if (m_moving) {
        emit moveDragged(toDocument(event->position()));
        event->accept();
        return;
    }
    if (m_tool == Tool::Zoom && event->buttons() & Qt::LeftButton) {
        // While the zoom drag runs, its direction owns the cursor; letting go hands it back.
        m_zoomOptionHeld = (event->modifiers() & Qt::AltModifier) != 0;
        const ZoomDrag direction =
            zoomDragDirection(m_zoomDragOrigin, event->position(), m_zoomOptionHeld, m_zoomDrag);
        if (direction != m_zoomDrag) {
            m_zoomDrag = direction;
            setCursor(zoomDragCursor(direction));
        }
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void CanvasView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_distortActive && m_distortHandle >= 0) {
        m_distortHandle = -1;
        setCursor(m_tool == Tool::Pan ? Qt::ArrowCursor : Qt::CrossCursor);
        update();
        event->accept();
        return;
    }
    if (m_tool == Tool::Zoom) {
        m_zoomDrag = ZoomDrag::None;
        m_zoomOptionHeld = false;
        setCursor(Qt::CrossCursor);
        update();
        event->accept();
        return;
    }
    if (m_filterLineDragging) {
        m_filterLineDragging = false;
        setCursor(Qt::ArrowCursor);
        event->accept();
        return;
    }
    if (m_draggingGuide) {
        m_draggingGuide = false;
        // Back onto a ruler means "put it away".
        const QPointF position = event->position();
        const bool droppedOnRuler = position.y() < 18 || position.x() < 18;
        emit guideReleased(m_guideIndex, toDocument(position), droppedOnRuler);
        event->accept();
        return;
    }
    if (m_draggingHandle) {
        m_draggingHandle = false;
        emit transformReleased();
        event->accept();
        return;
    }
    if (m_panning) {
        m_panning = false;
        setCursor(m_spaceHeld ? Qt::OpenHandCursor : (m_tool == Tool::Pan ? Qt::ArrowCursor : Qt::CrossCursor));
        event->accept();
        return;
    }
    if (m_selecting) {
        m_selecting = false;
        m_selectionCurrent = toDocument(event->position());
        const QRectF selected = comp::marqueeRect(m_selectionStart, m_selectionCurrent, m_selectionFromCenter);
        if (m_tool == Tool::Gradient) {
            if (QLineF(m_selectionStart, m_selectionCurrent).length() >= 1)
                emit gradientDrawn(m_selectionStart, m_selectionCurrent);
            update();
            event->accept();
            return;
        }
        if (m_tool == Tool::Crop) {
            if (selected.width() >= 1 && selected.height() >= 1)
                emit cropSelected(selected);
            update();
            event->accept();
            return;
        }
        if (m_tool == Tool::Shape) {
            // The two modifiers the Shape tool answers to, as Photoshop does: shift makes it square
            // (a circle for an ellipse), and the option key draws out from where the drag started
            // rather than from its corner.
            QRectF shape = selected;
            if (event->modifiers() & Qt::ShiftModifier) {
                const double side = std::max(shape.width(), shape.height());
                shape.setWidth(side);
                shape.setHeight(side);
                if (m_selectionCurrent.x() < m_selectionStart.x())
                    shape.moveLeft(m_selectionStart.x() - side);
                if (m_selectionCurrent.y() < m_selectionStart.y())
                    shape.moveTop(m_selectionStart.y() - side);
            }
            if (event->modifiers() & Qt::AltModifier)
                shape = QRectF(m_selectionStart - QPointF(shape.width(), shape.height()),
                               m_selectionStart + QPointF(shape.width(), shape.height()));
            if (shape.width() >= 1 && shape.height() >= 1)
                emit shapeDrawn(shape);
            update();
            event->accept();
            return;
        }
        if (selected.width() >= 1 && selected.height() >= 1) {
            if (m_tool == Tool::Ellipse)
                emit ellipseSelected(selected, event->modifiers());
            else
                emit marqueeSelected(selected, event->modifiers());
        }
        update();
        event->accept();
        return;
    }
    if (m_lassoing) {
        m_lassoing = false;
        m_lasso << toDocument(event->position());
        if (m_lasso.size() >= 3)
            emit lassoSelected(m_lasso, event->modifiers());
        update();
        event->accept();
        return;
    }
    if (m_moving) {
        m_moving = false;
        emit moveReleased();
        event->accept();
        return;
    }
    if (m_painting) {
        m_painting = false;
        emit brushReleased();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void CanvasView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    clampOffset();
}

void CanvasView::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spaceHeld = true;
        if (!m_panning)
            setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        emit selectionCleared();
        event->accept();
        return;
    }
    // The brush keys act from the canvas: brackets size the brush, Shift steps its hardness by
    // quarters, and the digits set the opacity. The character is what is matched rather than a key
    // code, because a key code depends on the keyboard layout the machine happens to have active.
    const QString typed = event->text();
    if (typed == QLatin1String("[") || typed == QLatin1String("]")) {
        const bool increase = typed == QLatin1String("]");
        if (event->modifiers() & Qt::ShiftModifier)
            emit brushHardnessStep(increase);
        else
            emit brushSizeStep(increase);
        event->accept();
        return;
    }
    if (!typed.isEmpty() && typed.at(0).isDigit()) {
        emit opacityDigit(typed.at(0).digitValue());
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void CanvasView::keyReleaseEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spaceHeld = false;
        if (!m_panning)
            setCursor(Qt::CrossCursor);
        event->accept();
        return;
    }
    QWidget::keyReleaseEvent(event);
}
