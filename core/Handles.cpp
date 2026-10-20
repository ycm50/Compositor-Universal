#include "Handles.h"

#include "Layers.h"

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

/// How far above the top edge the rotation handle sits, in document pixels.
double rotateOffset(const QRectF &bounds)
{
    return std::max(18.0, bounds.height() * 0.08);
}

} // namespace

TransformHandle handleAt(const QRectF &bounds, const QPointF &point, double radius)
{
    if (bounds.isEmpty())
        return TransformHandle::None;
    struct Candidate {
        TransformHandle handle;
        QPointF at;
    };
    const QPointF centre = bounds.center();
    const Candidate candidates[] = {
        {TransformHandle::TopLeft, bounds.topLeft()},
        {TransformHandle::Top, QPointF(centre.x(), bounds.top())},
        {TransformHandle::TopRight, bounds.topRight()},
        {TransformHandle::Right, QPointF(bounds.right(), centre.y())},
        {TransformHandle::BottomRight, bounds.bottomRight()},
        {TransformHandle::Bottom, QPointF(centre.x(), bounds.bottom())},
        {TransformHandle::BottomLeft, bounds.bottomLeft()},
        {TransformHandle::Left, QPointF(bounds.left(), centre.y())},
        {TransformHandle::Rotate, QPointF(centre.x(), bounds.top() - rotateOffset(bounds))},
    };
    // The rotation handle is checked first, so it wins where it overlaps a corner.
    TransformHandle best = TransformHandle::None;
    double bestDistance = radius;
    for (const Candidate &candidate : candidates) {
        const double dx = point.x() - candidate.at.x();
        const double dy = point.y() - candidate.at.y();
        const double distance = std::sqrt(dx * dx + dy * dy);
        if (distance <= bestDistance) {
            best = candidate.handle;
            bestDistance = distance;
        }
    }
    return best;
}

QRectF resizeBounds(const QRectF &bounds, TransformHandle handle, const QPointF &delta, double minimum)
{
    QRectF result = bounds;
    const bool movesLeft = handle == TransformHandle::TopLeft || handle == TransformHandle::Left
        || handle == TransformHandle::BottomLeft;
    const bool movesRight = handle == TransformHandle::TopRight || handle == TransformHandle::Right
        || handle == TransformHandle::BottomRight;
    const bool movesTop = handle == TransformHandle::TopLeft || handle == TransformHandle::Top
        || handle == TransformHandle::TopRight;
    const bool movesBottom = handle == TransformHandle::BottomLeft || handle == TransformHandle::Bottom
        || handle == TransformHandle::BottomRight;

    if (movesLeft)
        result.setLeft(std::min(result.left() + delta.x(), result.right() - minimum));
    if (movesRight)
        result.setRight(std::max(result.right() + delta.x(), result.left() + minimum));
    if (movesTop)
        result.setTop(std::min(result.top() + delta.y(), result.bottom() - minimum));
    if (movesBottom)
        result.setBottom(std::max(result.bottom() + delta.y(), result.top() + minimum));
    return result.normalized();
}

namespace {

/// True when any pixel is not fully transparent. A blank layer is transparent throughout, which is
/// what tells it apart from one that has been painted or imported.
bool hasPixels(const QImage &image)
{
    if (image.isNull())
        return false;
    const QImage straight = image.format() == QImage::Format_RGBA8888 ? image : image.convertToFormat(QImage::Format_RGBA8888);
    for (int y = 0; y < straight.height(); ++y) {
        const uchar *row = straight.constScanLine(y);
        for (int x = 0; x < straight.width(); ++x) {
            if (row[x * 4 + 3] != 0)
                return true;
        }
    }
    return false;
}

} // namespace

bool autoSelectForPress(bool autoSelectOn, bool commandHeld)
{
    return commandHeld ? !autoSelectOn : autoSelectOn;
}
bool canTransform(const Project &project, const QUuid &id)
{
    const auto index = layerIndex(project.manifest);
    const int at = index.value(id, -1);
    if (at < 0)
        return false;
    if (project.manifest.layers[at].isGroup)
        return false;
    return hasPixels(project.images.value(id));
}

std::optional<QUuid> layerAtPoint(const Project &project, const QPointF &documentPoint)
{
    // Bottom to top, so the last one that contains the point is the one in front.
    const OrderResult order = resolveOrder(project.manifest);
    for (auto it = order.drawn.crbegin(); it != order.drawn.crend(); ++it) {
        const int at = layerIndex(project.manifest).value(*it, -1);
        if (at < 0)
            continue;
        const LayerRecord &layer = project.manifest.layers[at];
        if (!layer.transform.contains(documentPoint))
            continue;
        if (!hasPixels(project.images.value(layer.id)))
            continue;
        return layer.id;
    }
    return std::nullopt;
}
double rotationFor(const QPointF &center, const QPointF &from, const QPointF &to)
{
    const double before = std::atan2(from.y() - center.y(), from.x() - center.x());
    const double after = std::atan2(to.y() - center.y(), to.x() - center.x());
    constexpr double kPi = 3.14159265358979323846;
    double degrees = (after - before) * 180.0 / kPi;
    while (degrees <= -180)
        degrees += 360;
    while (degrees > 180)
        degrees -= 360;
    return degrees;
}

} // namespace comp
