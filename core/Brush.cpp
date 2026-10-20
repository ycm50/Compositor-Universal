#include "Brush.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace comp {

double steppedHardness(double hardness, bool increase)
{
    const double quarters = std::clamp(hardness, 0.0, 1.0) * 4.0;
    // Stepping up lands on the next quarter above where it is, stepping down on the next below, so
    // 0.8 goes to 1 upward and to 0.75 downward.
    const double stepped = increase ? std::floor(quarters + 1e-6) + 1.0 : std::ceil(quarters - 1e-6) - 1.0;
    return std::clamp(stepped / 4.0, 0.0, 1.0);
}

double steppedDiameter(double diameter, bool increase)
{
    const double current = std::max(1.0, diameter);
    if (increase)
        return std::max(current + 1.0, current * 1.25);
    return std::max(1.0, std::min(current - 1.0, current / 1.25));
}

double opacityFromDigits(int first, int second)
{
    const int a = std::clamp(first, 0, 9);
    if (second < 0)
        return a == 0 ? 1.0 : a / 10.0;
    const int b = std::clamp(second, 0, 9);
    return (a * 10 + b) / 100.0;
}

double dabCoverage(double distance, double radius, double hardness)
{
    if (radius <= 0)
        return 0;
    const double normalised = distance / radius;
    if (normalised >= 1.0)
        return 0;
    const double core = std::clamp(hardness, 0.0, 1.0);
    if (normalised <= core)
        return 1.0;
    if (core >= 1.0)
        return 1.0;
    // A smoothstep between the core and the rim: the same shape a soft brush leaves, and a
    // hard one keeps its edge because the core reaches the rim.
    const double t = (normalised - core) / (1.0 - core);
    return 1.0 - t * t * (3.0 - 2.0 * t);
}

namespace {

/// One pixel painted with `coverage`: the source-over blend in straight alpha, which is what a dab
/// and a stroke both use.
inline void blendPixel(uchar *pixel, double coverage, const double mix[3], bool erase)
{
    const double alpha = pixel[3] / 255.0;
    if (erase) {
        // Erasing takes coverage away and leaves the color alone.
        pixel[3] = uchar(std::clamp(alpha * (1.0 - coverage) * 255.0 + 0.5, 0.0, 255.0));
        return;
    }
    const double outAlpha = coverage + alpha * (1.0 - coverage);
    if (outAlpha <= 0)
        return;
    for (int channel = 0; channel < 3; ++channel) {
        const double existing = pixel[channel] / 255.0;
        const double value = (mix[channel] * coverage + existing * alpha * (1.0 - coverage)) / outAlpha;
        pixel[channel] = uchar(std::clamp(value * 255.0 + 0.5, 0.0, 255.0));
    }
    pixel[3] = uchar(std::clamp(outAlpha * 255.0 + 0.5, 0.0, 255.0));
}

} // namespace

void paintDab(QImage &pixels, const QPointF &center, const BrushSettings &settings, double scale, const QImage *limit)
{
    if (settings.diameter <= 0 || settings.opacity <= 0)
        return;
    // The dab blends in straight alpha: pass a straight image (the live stroke keeps its patches
    // straight for exactly this reason).
    if (pixels.format() != QImage::Format_RGBA8888 || settings.diameter <= 0 || settings.opacity <= 0)
        return;
    const double radius = settings.diameter / 2.0 / std::max(1e-6, scale);
    if (radius <= 0)
        return;
    const int left = std::max(0, int(std::floor(center.x() - radius)));
    const int top = std::max(0, int(std::floor(center.y() - radius)));
    const int right = std::min(pixels.width() - 1, int(std::ceil(center.x() + radius)));
    const int bottom = std::min(pixels.height() - 1, int(std::ceil(center.y() + radius)));
    if (right < left || bottom < top)
        return;

    const double opacity = std::clamp(settings.opacity, 0.0, 1.0);
    const double red = settings.color.redF(), green = settings.color.greenF(), blue = settings.color.blueF();
    const double mix[3] = { red, green, blue };
    const double hardness = std::clamp(settings.hardness, 0.0, 1.0);

    for (int y = top; y <= bottom; ++y) {
        uchar *line = pixels.scanLine(y);
        for (int x = left; x <= right; ++x) {
            const double dx = x + 0.5 - center.x(), dy = y + 0.5 - center.y();
            double coverage = dabCoverage(std::sqrt(dx * dx + dy * dy), radius, hardness) * opacity;
            if (coverage <= 0)
                continue;
            if (limit && !limit->isNull() && limit->rect().contains(x, y))
                coverage *= limit->constScanLine(y)[x] / 255.0;
            if (coverage <= 0)
                continue;
            uchar *pixel = line + x * 4;
            blendPixel(pixel, coverage, mix, settings.erase);
        }
    }
}

namespace {

/// A point on the Catmull-Rom curve through four samples, which is what turns sparse mouse samples
/// into the curve the hand drew rather than the straight chords between them.
QPointF catmullRom(const QPointF &p0, const QPointF &p1, const QPointF &p2, const QPointF &p3, double t)
{
    const double t2 = t * t, t3 = t2 * t;
    const auto blend = [&](double a0, double a1, double a2, double a3) {
        return 0.5 * ((2 * a1) + (-a0 + a2) * t + (2 * a0 - 5 * a1 + 4 * a2 - a3) * t2
                      + (-a0 + 3 * a1 - 3 * a2 + a3) * t3);
    };
    return QPointF(blend(p0.x(), p1.x(), p2.x(), p3.x()), blend(p0.y(), p1.y(), p2.y(), p3.y()));
}

/// Paints the brush along a connected line: every point within the radius of it, blended in one pass.
void paintCapsule(QImage &pixels, const QVector<QPointF> &line, const BrushSettings &settings, double scale,
                  const QImage *limit)
{
    if (line.size() < 2 || settings.diameter <= 0 || settings.opacity <= 0)
        return;
    // The stroke blends in straight alpha, like the dab, so it takes a straight image.
    if (pixels.format() != QImage::Format_RGBA8888)
        return;
    const double radius = settings.diameter / 2.0 / std::max(1e-6, scale);
    if (radius <= 0)
        return;
    const double opacity = std::clamp(settings.opacity, 0.0, 1.0);
    const double hardness = std::clamp(settings.hardness, 0.0, 1.0);

    const int reach = int(std::ceil(radius)) + 1;
    // The box the whole line needs, worked out from the coordinates themselves: a rectangle between
    // two identical points is empty, and an empty rectangle is not what a union wants.
    double minX = line.first().x(), maxX = minX, minY = line.first().y(), maxY = minY;
    for (const QPointF &point : line) {
        minX = std::min(minX, point.x());
        maxX = std::max(maxX, point.x());
        minY = std::min(minY, point.y());
        maxY = std::max(maxY, point.y());
    }
    const QRect box = QRect(int(std::floor(minX)) - reach, int(std::floor(minY)) - reach,
                            int(std::ceil(maxX)) - int(std::floor(minX)) + reach * 2 + 1,
                            int(std::ceil(maxY)) - int(std::floor(minY)) + reach * 2 + 1)
                          .intersected(QRect(QPoint(0, 0), pixels.size()));
    if (box.isEmpty())
        return;

    // The stroke's coverage is worked out once over its own box and blended in a single pass: dabs
    // stamped one after another are each rounded to eight bits and pile up between their centres,
    // which scallops a soft stroke.
    std::vector<float> coverage(size_t(box.width()) * size_t(box.height()), 0.0f);
    for (int index = 1; index < line.size(); ++index) {
        const QPointF from = line.at(index - 1), to = line.at(index);
        const QPointF delta = to - from;
        const double lengthSquared = delta.x() * delta.x() + delta.y() * delta.y();
        if (lengthSquared <= 0)
            continue;
        const QRect segment =
            QRectF(from, to).normalized().toAlignedRect().adjusted(-reach, -reach, reach, reach).intersected(box);
        for (int y = segment.top(); y <= segment.bottom(); ++y) {
            for (int x = segment.left(); x <= segment.right(); ++x) {
                const double px = x + 0.5 - from.x(), py = y + 0.5 - from.y();
                const double along = std::clamp((px * delta.x() + py * delta.y()) / lengthSquared, 0.0, 1.0);
                const double dx = px - delta.x() * along, dy = py - delta.y() * along;
                double dab = dabCoverage(std::hypot(dx, dy), radius, hardness) * opacity;
                if (limit && !limit->isNull() && limit->rect().contains(x, y))
                    dab *= limit->constScanLine(y)[x] / 255.0;
                float &slot = coverage[size_t(y - box.top()) * size_t(box.width()) + size_t(x - box.left())];
                slot = std::max(slot, float(dab));
            }
        }
    }

    const double red = settings.color.redF(), green = settings.color.greenF(), blue = settings.color.blueF();
    const double mix[3] = { red, green, blue };
    for (int y = box.top(); y <= box.bottom(); ++y) {
        uchar *line = pixels.scanLine(y);
        for (int x = box.left(); x <= box.right(); ++x) {
            const double dab = coverage[size_t(y - box.top()) * size_t(box.width()) + size_t(x - box.left())];
            if (dab <= 0)
                continue;
            uchar *pixel = line + x * 4;
            blendPixel(pixel, dab, mix, settings.erase);
        }
    }
}

} // namespace

void paintStroke(QImage &pixels, const QPointF &from, const QPointF &to, const BrushSettings &settings,
                 double scale, const QImage *limit)
{
    if (pixels.format() != QImage::Format_RGBA8888 || settings.diameter <= 0 || settings.opacity <= 0)
        return;
    const double radius = settings.diameter / 2.0 / std::max(1e-6, scale);
    if (radius <= 0)
        return;
    const QPointF delta = to - from;
    const double distance = std::hypot(delta.x(), delta.y());
    // A quarter of the brush's diameter between dabs keeps the stroke solid without spending
    // dabs on top of each other.
    const double spacing = std::max(1.0, settings.diameter * 0.25 / std::max(1e-6, scale));
    if (distance < spacing) {
        // A press that does not move still leaves one dab.
        if (distance <= 0.0)
            paintDab(pixels, to, settings, scale, limit);
        return;
    }
    paintCapsule(pixels, QVector<QPointF>{ from, to }, settings, scale, limit);
}

void paintStrokePath(QImage &pixels, const QVector<QPointF> &points, const BrushSettings &settings, double scale,
                     const QImage *limit)
{
    if (points.isEmpty())
        return;
    if (points.size() == 1) {
        paintDab(pixels, points.first(), settings, scale, limit);
        return;
    }
    const double radius = settings.diameter / 2.0 / std::max(1e-6, scale);
    // The curve through the samples, sampled finely enough that it stays smooth at this radius.
    QVector<QPointF> line;
    line.push_back(points.first());
    for (int index = 0; index + 1 < points.size(); ++index) {
        const QPointF p0 = index > 0 ? points.at(index - 1) : points.at(index);
        const QPointF p1 = points.at(index);
        const QPointF p2 = points.at(index + 1);
        const QPointF p3 = index + 2 < points.size() ? points.at(index + 2) : p2;
        const double span = std::hypot(p2.x() - p1.x(), p2.y() - p1.y());
        const int steps = std::max(2, int(std::ceil(span / std::max(1.0, radius * 0.5))));
        for (int step = 1; step <= steps; ++step)
            line.push_back(catmullRom(p0, p1, p2, p3, double(step) / double(steps)));
    }
    paintCapsule(pixels, line, settings, scale, limit);
}

void paintStrokeSpan(QImage &pixels, const QPointF &p0, const QPointF &p1, const QPointF &p2, const QPointF &p3,
                     const BrushSettings &settings, double scale, const QImage *limit)
{
    const double radius = settings.diameter / 2.0 / std::max(1e-6, scale);
    const double span = std::hypot(p2.x() - p1.x(), p2.y() - p1.y());
    if (span <= 0.0) {
        paintDab(pixels, p2, settings, scale, limit);
        return;
    }
    const int steps = std::max(2, int(std::ceil(span / std::max(1.0, radius * 0.5))));
    QVector<QPointF> line;
    line.push_back(p1);
    for (int step = 1; step <= steps; ++step)
        line.push_back(catmullRom(p0, p1, p2, p3, double(step) / double(steps)));
    paintCapsule(pixels, line, settings, scale, limit);
}

} // namespace comp
