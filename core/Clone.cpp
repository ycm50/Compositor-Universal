#include "Clone.h"

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

/// One dab: every pixel it covers takes the source pixel's color, mixed in by the dab's coverage
/// and the brush's opacity — source-over, so a light dab lets the old color through.
void stampDab(QImage &pixels, const QImage &source, const QPointF &center, const QPointF &sourceCenter,
              const BrushSettings &settings, double scale, const QImage *limit)
{
    const double radius = std::max(0.5, settings.diameter * 0.5 / std::max(0.01, scale));
    const int left = int(std::floor(center.x() - radius)) - 1;
    const int right = int(std::ceil(center.x() + radius)) + 1;
    const int top = int(std::floor(center.y() - radius)) - 1;
    const int bottom = int(std::ceil(center.y() + radius)) + 1;
    const QPointF offset = sourceCenter - center;

    for (int y = std::max(0, top); y <= std::min(pixels.height() - 1, bottom); ++y) {
        uchar *line = pixels.scanLine(y);
        const int sourceY = int(std::lround(y + offset.y()));
        if (sourceY < 0 || sourceY >= source.height())
            continue;
        const uchar *sourceLine = source.constScanLine(sourceY);
        for (int x = std::max(0, left); x <= std::min(pixels.width() - 1, right); ++x) {
            const int sourceX = int(std::lround(x + offset.x()));
            if (sourceX < 0 || sourceX >= source.width())
                continue;
            const double dx = x + 0.5 - center.x();
            const double dy = y + 0.5 - center.y();
            double coverage = dabCoverage(std::sqrt(dx * dx + dy * dy), radius, settings.hardness) * settings.opacity;
            if (limit && !limit->isNull() && limit->rect().contains(x, y))
                coverage *= limit->constScanLine(y)[x] / 255.0;
            if (coverage <= 0)
                continue;

            const uchar *sampled = sourceLine + sourceX * 4;
            uchar *pixel = line + x * 4;
            const double destinationAlpha = pixel[3] / 255.0;
            const double sourceAlpha = (sampled[3] / 255.0) * coverage;
            const double outAlpha = sourceAlpha + destinationAlpha * (1 - sourceAlpha);
            if (outAlpha <= 0)
                continue;
            for (int channel = 0; channel < 3; ++channel) {
                const double mixed = (sampled[channel] / 255.0 * sourceAlpha
                                      + pixel[channel] / 255.0 * destinationAlpha * (1 - sourceAlpha))
                    / outAlpha;
                pixel[channel] = uchar(std::lround(std::clamp(mixed, 0.0, 1.0) * 255));
            }
            pixel[3] = uchar(std::lround(std::clamp(outAlpha, 0.0, 1.0) * 255));
        }
    }
}

} // namespace

void cloneDab(QImage &pixels, const QImage &source, const QPointF &center, const QPointF &sourceCenter,
              const BrushSettings &settings, double scale, const QImage *limit)
{
    if (pixels.isNull())
        return;
    if (pixels.format() != QImage::Format_RGBA8888)
        pixels = pixels.convertToFormat(QImage::Format_RGBA8888);
    stampDab(pixels, source, center, sourceCenter, settings, scale, limit);
}

void cloneStroke(QImage &pixels, const QImage &source, const QPointF &from, const QPointF &to,
                 const QPointF &offset, const BrushSettings &settings, double scale, const QImage *limit)
{
    if (pixels.isNull())
        return;
    const double step = std::max(1.0, settings.diameter * 0.25 / std::max(0.01, scale));
    const double dx = to.x() - from.x();
    const double dy = to.y() - from.y();
    const double length = std::sqrt(dx * dx + dy * dy);
    // The sample comes from `offset` away, so the whole stroke reads the same source region.
    if (length < step) {
        cloneDab(pixels, source, to, to + offset, settings, scale, limit);
        return;
    }
    for (double travelled = 0; travelled <= length; travelled += step) {
        const double t = travelled / length;
        const QPointF point(from.x() + dx * t, from.y() + dy * t);
        cloneDab(pixels, source, point, point + offset, settings, scale, limit);
    }
    cloneDab(pixels, source, to, to + offset, settings, scale, limit);
}

} // namespace comp
