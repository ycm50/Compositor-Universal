#include "BlurBrush.h"

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

/// The source's rectangle, softened by `radius`: two box passes each way, which gives a smooth
/// falloff rather than a plateau. Averaging happens in premultiplied terms so soft edges stay right.
QImage softened(const QImage &source, const QRect &box, double radius)
{
    const int reach = std::max(1, int(std::ceil(radius)));
    const QRect grown = box.adjusted(-reach, -reach, reach, reach).intersected(source.rect());
    if (grown.isEmpty())
        return QImage();
    QImage patch = source.copy(grown).convertToFormat(QImage::Format_RGBA8888);
    const auto pass = [reach](const QImage &from, bool horizontal) {
        QImage out(from.size(), QImage::Format_RGBA8888);
        const int width = from.width(), height = from.height();
        for (int y = 0; y < height; ++y) {
            uchar *line = out.scanLine(y);
            for (int x = 0; x < width; ++x) {
                double sum[4] = { 0, 0, 0, 0 };
                int count = 0;
                for (int k = -reach; k <= reach; ++k) {
                    const int sx = horizontal ? std::clamp(x + k, 0, width - 1) : x;
                    const int sy = horizontal ? y : std::clamp(y + k, 0, height - 1);
                    const uchar *pixel = from.constScanLine(sy) + sx * 4;
                    const double alpha = pixel[3] / 255.0;
                    for (int channel = 0; channel < 3; ++channel)
                        sum[channel] += pixel[channel] * alpha;
                    sum[3] += pixel[3];
                    ++count;
                }
                const double alpha = count > 0 ? sum[3] / (count * 255.0) : 0.0;
                for (int channel = 0; channel < 3; ++channel) {
                    const double value = alpha > 0 && count > 0 ? sum[channel] / count / alpha : 0.0;
                    line[x * 4 + channel] = uchar(std::clamp(value + 0.5, 0.0, 255.0));
                }
                line[x * 4 + 3] = uchar(std::clamp(alpha * 255.0 + 0.5, 0.0, 255.0));
            }
        }
        return out;
    };
    for (int round = 0; round < 2; ++round) {
        patch = pass(patch, true);
        patch = pass(patch, false);
    }
    return patch;
}

/// One dab of the blur, reading what to soften from `source`.
void dabAt(QImage &pixels, const QImage &source, const QPointF &center, const BrushSettings &settings,
           double radius, double strength, double scale, const QImage *limit)
{
    const double brushRadius = settings.diameter / 2.0 / std::max(1e-6, scale);
    const int left = std::max(0, int(std::floor(center.x() - brushRadius)));
    const int top = std::max(0, int(std::floor(center.y() - brushRadius)));
    const int right = std::min(pixels.width() - 1, int(std::ceil(center.x() + brushRadius)));
    const int bottom = std::min(pixels.height() - 1, int(std::ceil(center.y() + brushRadius)));
    if (right < left || bottom < top)
        return;
    const QRect box(left, top, right - left + 1, bottom - top + 1);
    const QImage patch = softened(source, box, radius);
    if (patch.isNull())
        return;
    const int reach = std::max(1, int(std::ceil(radius)));
    const QRect grown = box.adjusted(-reach, -reach, reach, reach).intersected(source.rect());
    const double hardness = std::clamp(settings.hardness, 0.0, 1.0);
    for (int y = box.top(); y <= box.bottom(); ++y) {
        for (int x = box.left(); x <= box.right(); ++x) {
            const double dx = x + 0.5 - center.x(), dy = y + 0.5 - center.y();
            double coverage = dabCoverage(std::hypot(dx, dy), brushRadius, hardness) * strength;
            if (coverage <= 0)
                continue;
            if (limit && !limit->isNull() && limit->rect().contains(x, y))
                coverage *= limit->constScanLine(y)[x] / 255.0;
            if (coverage <= 0)
                continue;
            const uchar *blurred = patch.constScanLine(y - grown.top()) + (x - grown.left()) * 4;
            uchar *pixel = pixels.scanLine(y) + x * 4;
            for (int channel = 0; channel < 4; ++channel) {
                const double value = pixel[channel] + (double(blurred[channel]) - pixel[channel]) * coverage;
                pixel[channel] = uchar(std::clamp(value + 0.5, 0.0, 255.0));
            }
        }
    }
}

} // namespace

void blurDab(QImage &pixels, const QImage &source, const QPointF &center, const BrushSettings &settings,
             double radius, double strength, double scale, const QImage *limit)
{
    if (pixels.format() != QImage::Format_RGBA8888 || source.isNull() || source.size() != pixels.size())
        return;
    if (settings.diameter <= 0 || radius <= 0 || strength <= 0)
        return;
    dabAt(pixels, source, center, settings, radius, strength, scale, limit);
}

void blurStroke(QImage &pixels, const QImage &source, const QPointF &from, const QPointF &to,
                const BrushSettings &settings, double radius, double strength, double scale, const QImage *limit)
{
    if (pixels.format() != QImage::Format_RGBA8888 || source.isNull() || source.size() != pixels.size())
        return;
    if (settings.diameter <= 0 || radius <= 0 || strength <= 0)
        return;
    const QPointF delta = to - from;
    const double distance = std::hypot(delta.x(), delta.y());
    const double spacing = std::max(1.0, settings.diameter * 0.25 / std::max(1e-6, scale));
    if (distance < spacing) {
        dabAt(pixels, source, to, settings, radius, strength, scale, limit);
        return;
    }
    const int steps = std::max(1, int(std::ceil(distance / spacing)));
    for (int step = 1; step <= steps; ++step) {
        const double t = double(step) / double(steps);
        dabAt(pixels, source, from + delta * t, settings, radius, strength, scale, limit);
    }
}

} // namespace comp
