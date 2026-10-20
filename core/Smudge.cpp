#include "Smudge.h"

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

struct Bounds {
    int left, top, right, bottom;
    double radius;
};

Bounds dabBounds(const QImage &pixels, const QPointF &center, double diameter, double scale)
{
    const double radius = std::max(0.5, diameter * 0.5 / std::max(0.01, scale));
    Bounds bounds;
    bounds.radius = radius;
    bounds.left = std::max(0, int(std::floor(center.x() - radius)) - 1);
    bounds.right = std::min(pixels.width() - 1, int(std::ceil(center.x() + radius)) + 1);
    bounds.top = std::max(0, int(std::floor(center.y() - radius)) - 1);
    bounds.bottom = std::min(pixels.height() - 1, int(std::ceil(center.y() + radius)) + 1);
    return bounds;
}

} // namespace

void smudgeDab(QImage &pixels, const QPointF &center, const BrushSettings &settings, double strength, double scale,
               const QImage *limit)
{
    if (pixels.isNull())
        return;
    if (pixels.format() != QImage::Format_RGBA8888)
        pixels = pixels.convertToFormat(QImage::Format_RGBA8888);

    const Bounds bounds = dabBounds(pixels, center, settings.diameter, scale);
    if (bounds.left > bounds.right || bounds.top > bounds.bottom)
        return;

    // The color under the brush before this dab: what the smear pulls everything toward.
    double sums[4] = {0, 0, 0, 0};
    double weight = 0;
    for (int y = bounds.top; y <= bounds.bottom; ++y) {
        const uchar *line = pixels.constScanLine(y);
        for (int x = bounds.left; x <= bounds.right; ++x) {
            const double dx = x + 0.5 - center.x();
            const double dy = y + 0.5 - center.y();
            const double shared =
                dabCoverage(std::sqrt(dx * dx + dy * dy), bounds.radius, settings.hardness);
            if (shared <= 0)
                continue;
            for (int channel = 0; channel < 4; ++channel)
                sums[channel] += line[x * 4 + channel] * shared;
            weight += shared;
        }
    }
    if (weight <= 0)
        return;
    const double carried[4] = {sums[0] / weight, sums[1] / weight, sums[2] / weight, sums[3] / weight};

    const double pull = std::clamp(strength, 0.0, 1.0) * settings.opacity;
    for (int y = bounds.top; y <= bounds.bottom; ++y) {
        uchar *line = pixels.scanLine(y);
        for (int x = bounds.left; x <= bounds.right; ++x) {
            const double dx = x + 0.5 - center.x();
            const double dy = y + 0.5 - center.y();
            double coverage = dabCoverage(std::sqrt(dx * dx + dy * dy), bounds.radius, settings.hardness)
                * pull;
            if (limit && !limit->isNull() && limit->rect().contains(x, y))
                coverage *= limit->constScanLine(y)[x] / 255.0;
            if (coverage <= 0)
                continue;
            uchar *pixel = line + x * 4;
            for (int channel = 0; channel < 4; ++channel) {
                const double value = pixel[channel] + (carried[channel] - pixel[channel]) * coverage;
                pixel[channel] = uchar(std::lround(std::clamp(value, 0.0, 255.0)));
            }
        }
    }
}

void smudgeStroke(QImage &pixels, const QPointF &from, const QPointF &to, const BrushSettings &settings,
                  double strength, double scale, const QImage *limit)
{
    if (pixels.isNull())
        return;
    const double step = std::max(1.0, settings.diameter * 0.2 / std::max(0.01, scale));
    const double dx = to.x() - from.x();
    const double dy = to.y() - from.y();
    const double length = std::sqrt(dx * dx + dy * dy);
    if (length < step) {
        smudgeDab(pixels, to, settings, strength, scale, limit);
        return;
    }
    for (double travelled = 0; travelled <= length; travelled += step) {
        const double t = travelled / length;
        smudgeDab(pixels, QPointF(from.x() + dx * t, from.y() + dy * t), settings, strength, scale, limit);
    }
}

} // namespace comp
