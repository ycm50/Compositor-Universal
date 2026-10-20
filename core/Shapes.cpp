#include "Shapes.h"

#include <QPainter>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

/// How much of the pixel at (x, y) the shape covers, by sampling it 4 × 4.
double coverageAt(const QRectF &rect, ShapeKind kind, int x, int y, double cornerRadius)
{
    constexpr int samples = 4;
    // Half the shorter side is as round as a rectangle gets: any more and it is a pill.
    const double radius = std::min(cornerRadius, std::min(rect.width(), rect.height()) / 2.0);
    int inside = 0;
    for (int row = 0; row < samples; ++row) {
        for (int column = 0; column < samples; ++column) {
            const double px = x + (column + 0.5) / samples;
            const double py = y + (row + 0.5) / samples;
            if (kind == ShapeKind::Rectangle) {
                if (rect.contains(px, py))
                    ++inside;
                continue;
            }
            if (kind == ShapeKind::RoundedRectangle) {
                if (!rect.contains(px, py))
                    continue;
                if (radius <= 0) {
                    ++inside;
                    continue;
                }
                // The point is inside when it is within the radius of the nearest point of the
                // rectangle drawn in by the radius: the straight middle, with round corners.
                const double cx = std::clamp(px, rect.left() + radius, rect.right() - radius);
                const double cy = std::clamp(py, rect.top() + radius, rect.bottom() - radius);
                const double dx = px - cx, dy = py - cy;
                if (dx * dx + dy * dy <= radius * radius)
                    ++inside;
                continue;
            }
            // The ellipse inscribed in the rect.
            const double rx = rect.width() * 0.5;
            const double ry = rect.height() * 0.5;
            if (rx <= 0 || ry <= 0)
                continue;
            const double dx = (px - (rect.left() + rx)) / rx;
            const double dy = (py - (rect.top() + ry)) / ry;
            if (dx * dx + dy * dy <= 1.0)
                ++inside;
        }
    }
    return double(inside) / (samples * samples);
}

} // namespace

QPainterPath shapePath(const QRectF &rect, ShapeKind kind, double cornerRadius, bool smoothing)
{
    QPainterPath path;
    const QRectF box = rect.normalized();
    if (kind == ShapeKind::Line) {
        // The drag's diagonal: the box says how far the line reaches, not how thick it is.
        path.moveTo(box.topLeft());
        path.lineTo(box.bottomRight());
        return path;
    }
    if (kind == ShapeKind::Ellipse) {
        path.addEllipse(box);
        return path;
    }
    // Half the shorter side is as round as a rectangle gets: any more and it is a pill.
    const double radius = std::clamp(cornerRadius, 0.0, std::min(box.width(), box.height()) / 2.0);
    if (radius <= 0) {
        path.addRect(box);
        return path;
    }
    // The smoothing a corner has room for: 60% at most, backing off as opposite corners approach.
    const double amount = smoothing
        ? std::min(0.6, std::max(0.0, std::min(box.width(), box.height()) / (2 * radius) - 1.0))
        : 0.0;
    if (amount <= 0) {
        path.addRoundedRect(box, radius, radius);
        return path;
    }

    // Figma's cubic–arc–cubic corner at 60% smoothing, from the original: the straight part of each
    // edge stops `reach` from the corner, then two cubics meet a circular arc between them.
    // https://www.figma.com/blog/desperately-seeking-squircles/
    const double reach = (1 + amount) * radius;
    const double angle = amount * M_PI / 4;
    const double tangent = radius * std::tan(angle / 2);
    const double c = tangent * std::cos(angle);
    const double d = tangent * std::sin(angle);
    const double arcLength = radius * std::sqrt(2.0) * std::sin((1 - amount) * M_PI / 4);
    const double b = (reach - arcLength - c - d) / 3;
    const double a = 2 * b;

    // Clockwise from the top right, each corner in its own frame: x runs along the edge the corner
    // came from and y along the edge it leaves by.
    const QPointF corners[4] = { QPointF(box.right(), box.top()), QPointF(box.right(), box.bottom()),
                                 QPointF(box.left(), box.bottom()), QPointF(box.left(), box.top()) };
    for (int index = 0; index < 4; ++index) {
        const double rotation = index * M_PI / 2;
        const double cosRotation = std::cos(rotation), sinRotation = std::sin(rotation);
        const QPointF corner = corners[index];
        const auto point = [&](double x, double y) {
            return QPointF(corner.x() + x * cosRotation - y * sinRotation,
                           corner.y() + x * sinRotation + y * cosRotation);
        };
        if (index == 0)
            path.moveTo(point(-reach, 0));
        else
            path.lineTo(point(-reach, 0));
        path.cubicTo(point(-reach + a, 0), point(-reach + a + b, 0), point(-reach + a + b + c, d));
        // The circular stretch of the corner, as a cubic of the usual one-third rule: the arc runs
        // counter-clockwise from `-90 + angle` to `-angle` around the corner's own center.
        const double arcFrom = -M_PI / 2 + angle;
        const double arcTo = -angle;
        const double arcK = 4.0 / 3.0 * std::tan((arcTo - arcFrom) / 4.0);
        const auto onArc = [&](double at) {
            return QPointF(-radius + radius * std::cos(at), radius + radius * std::sin(at));
        };
        const auto tangentAt = [&](double at) { return QPointF(-std::sin(at), std::cos(at)); };
        const QPointF arcStart = onArc(arcFrom), arcEnd = onArc(arcTo);
        const QPointF firstControl = arcStart + tangentAt(arcFrom) * (arcK * radius);
        const QPointF secondControl = arcEnd - tangentAt(arcTo) * (arcK * radius);
        path.cubicTo(point(firstControl.x(), firstControl.y()), point(secondControl.x(), secondControl.y()),
                     point(arcEnd.x(), arcEnd.y()));
        path.cubicTo(point(0, reach - a - b), point(0, reach - a), point(0, reach));
    }
    path.closeSubpath();
    return path;
}

void fillShape(QImage &pixels, const QRectF &rect, ShapeKind kind, const QColor &color, const QImage *limit,
               double cornerRadius, bool smoothing)
{
    if (pixels.isNull() || rect.isEmpty())
        return;
    if (pixels.format() != QImage::Format_RGBA8888)
        pixels = pixels.convertToFormat(QImage::Format_RGBA8888);
    // A line has no inside: it is drawn by stroking it, so filling one paints nothing at all.
    if (kind == ShapeKind::Line)
        return;
    const QRect bounds = rect.normalized().toAlignedRect().intersected(pixels.rect());
    if (bounds.isEmpty())
        return;

    // A continuously rounded rectangle is worked out as a path and rasterized with antialiasing; the
    // other shapes sample their own outline, which is what their snapshots were taken with.
    QImage coverage;
    const bool continuous = kind != ShapeKind::Ellipse && smoothing && cornerRadius > 0
        && std::min(rect.normalized().width(), rect.normalized().height()) > 2 * std::clamp(
               cornerRadius, 0.0, std::min(rect.normalized().width(), rect.normalized().height()) / 2.0);
    if (continuous) {
        coverage = QImage(bounds.size(), QImage::Format_Grayscale8);
        coverage.fill(0);
        QPainter painter(&coverage);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setBrush(Qt::white);
        painter.setPen(Qt::NoPen);
        painter.drawPath(shapePath(rect, kind, cornerRadius, true).translated(-QPointF(bounds.topLeft())));
        painter.end();
    }
    const auto coverageAtPixel = [&](int x, int y) {
        if (continuous)
            return coverage.constScanLine(y - bounds.top())[x - bounds.left()] / 255.0;
        return coverageAt(rect, kind, x, y, cornerRadius);
    };

    const double sourceAlpha = color.alpha() / 255.0;
    for (int y = bounds.top(); y <= bounds.bottom(); ++y) {
        uchar *line = pixels.scanLine(y);
        for (int x = bounds.left(); x <= bounds.right(); ++x) {
            double shape = coverageAtPixel(x, y);
            if (shape <= 0)
                continue;
            if (limit && !limit->isNull() && limit->rect().contains(x, y))
                shape *= limit->constScanLine(y)[x] / 255.0;
            const double alpha = sourceAlpha * shape;
            if (alpha <= 0)
                continue;

            uchar *pixel = line + x * 4;
            const double destinationAlpha = pixel[3] / 255.0;
            const double outAlpha = alpha + destinationAlpha * (1 - alpha);
            if (outAlpha <= 0)
                continue;
            const int channels[3] = {color.red(), color.green(), color.blue()};
            for (int channel = 0; channel < 3; ++channel) {
                const double destination = pixel[channel] / 255.0;
                const double mixed =
                    (channels[channel] / 255.0 * alpha + destination * destinationAlpha * (1 - alpha)) / outAlpha;
                pixel[channel] = uchar(std::lround(std::clamp(mixed, 0.0, 1.0) * 255));
            }
            pixel[3] = uchar(std::lround(std::clamp(outAlpha, 0.0, 1.0) * 255));
        }
    }
}

QImage renderShape(const ShapeStyle &style, QSize size)
{
    if (size.width() < 1 || size.height() < 1)
        return {};
    QImage pixels(size, QImage::Format_RGBA8888);
    pixels.fill(Qt::transparent);
    const QRectF box(0, 0, size.width(), size.height());
    const ShapeKind kind = style.cornerRadius > 0 && style.kind == ShapeKind::Rectangle ? ShapeKind::RoundedRectangle
                                                                                       : style.kind;
    fillShape(pixels, box, kind, style.color, nullptr, style.cornerRadius, style.smoothing);
    return pixels;
}

QImage renderShapePreview(const ShapeStyle &style, QSize size, int maxDimension)
{
    if (size.width() < 1 || size.height() < 1)
        return {};
    const int longest = std::max(size.width(), size.height());
    if (longest <= maxDimension)
        return renderShape(style, size);
    const double factor = double(maxDimension) / double(longest);
    ShapeStyle scaled = style;
    scaled.cornerRadius *= factor;
    return renderShape(scaled, QSize(std::max(1, int(std::lround(size.width() * factor))),
                                     std::max(1, int(std::lround(size.height() * factor)))));
}

quint64 shapeImageHash(const QImage &image)
{
    if (image.isNull())
        return 0;
    quint64 hash = 1469598103934665603ull; // the FNV offset basis
    for (int y = 0; y < image.height(); ++y) {
        const uchar *line = image.constScanLine(y);
        for (int x = 0; x < image.width() * 4; ++x) {
            hash ^= line[x];
            hash *= 1099511628211ull; // the FNV prime
        }
    }
    return hash;
}

bool shapeIsLive(const Project &project, QUuid layerID)
{
    const int at = layerIndex(project.manifest).value(layerID, -1);
    if (at < 0 || !project.manifest.layers.at(at).shape)
        return false;
    return project.shapeHashes.value(layerID, 0) == shapeImageHash(project.images.value(layerID));
}

bool refreshShapeLayer(Project &project, QUuid layerID)
{
    const int at = layerIndex(project.manifest).value(layerID, -1);
    if (at < 0 || !shapeIsLive(project, layerID))
        return false;
    LayerRecord &layer = project.manifest.layers[at];
    const QSize size(std::max(1, int(std::lround(layer.transform.size.width()))),
                     std::max(1, int(std::lround(layer.transform.size.height()))));
    const QImage pixels = renderShape(*layer.shape, size);
    if (pixels.isNull())
        return false;
    layer.imageFile = uuidString(layer.id) + QStringLiteral(".png");
    project.images.insert(layer.id, pixels);
    project.shapeHashes.insert(layer.id, shapeImageHash(pixels));
    return true;
}
} // namespace comp
