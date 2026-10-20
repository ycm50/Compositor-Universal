#include "Gradient.h"

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

/// The sorted stops, so a gradient drawn with its handles reversed still looks right.
QVector<GradientStop> orderedStops(const GradientSettings &settings)
{
    QVector<GradientStop> stops = settings.stops;
    if (stops.isEmpty())
        stops = {{0.0, QColor(0, 0, 0)}, {1.0, QColor(255, 255, 255)}};
    std::stable_sort(stops.begin(), stops.end(),
                     [](const GradientStop &first, const GradientStop &second) {
                         return first.position < second.position;
                     });
    return stops;
}

QColor colorAt(const QVector<GradientStop> &stops, double t)
{
    t = std::clamp(t, 0.0, 1.0);
    if (stops.size() == 1)
        return stops.first().color;
    if (t <= stops.first().position)
        return stops.first().color;
    if (t >= stops.last().position)
        return stops.last().color;
    for (int index = 1; index < stops.size(); ++index) {
        const GradientStop &next = stops.at(index);
        if (t > next.position)
            continue;
        const GradientStop &previous = stops.at(index - 1);
        const double span = next.position - previous.position;
        const double share = span > 0 ? (t - previous.position) / span : 0;
        const QColor a = previous.color;
        const QColor b = next.color;
        const auto mix = [share](int low, int high) {
            return int(std::lround(low + (high - low) * share));
        };
        return QColor(mix(a.red(), b.red()), mix(a.green(), b.green()), mix(a.blue(), b.blue()),
                      mix(a.alpha(), b.alpha()));
    }
    return stops.last().color;
}

/// Where a point falls along the gradient: 0 at `from`, 1 at `to`.
double positionAt(const QPointF &point, const QPointF &from, const QPointF &to, GradientKind kind)
{
    const QPointF span = to - from;
    const double length2 = span.x() * span.x() + span.y() * span.y();
    if (length2 <= 0)
        return 0;
    if (kind == GradientKind::Radial) {
        const QPointF delta = point - from;
        return std::sqrt(delta.x() * delta.x() + delta.y() * delta.y()) / std::sqrt(length2);
    }
    return ((point.x() - from.x()) * span.x() + (point.y() - from.y()) * span.y()) / length2;
}

} // namespace

QImage renderGradient(QSize size, const QPointF &from, const QPointF &to, const GradientSettings &settings)
{
    if (size.isEmpty())
        return {};
    const QVector<GradientStop> stops = orderedStops(settings);
    const double opacity = std::clamp(settings.opacity, 0.0, 1.0);
    QImage image(size, QImage::Format_RGBA8888);
    for (int y = 0; y < size.height(); ++y) {
        uchar *line = image.scanLine(y);
        for (int x = 0; x < size.width(); ++x) {
            const QColor color = colorAt(stops, positionAt(QPointF(x + 0.5, y + 0.5), from, to, settings.kind));
            line[x * 4 + 0] = uchar(color.red());
            line[x * 4 + 1] = uchar(color.green());
            line[x * 4 + 2] = uchar(color.blue());
            line[x * 4 + 3] = uchar(std::lround(color.alpha() * opacity));
        }
    }
    return image;
}

void fillGradient(QImage &pixels, const QPointF &from, const QPointF &to, const GradientSettings &settings,
                  const QImage *limit)
{
    if (pixels.isNull())
        return;
    if (pixels.format() != QImage::Format_RGBA8888)
        pixels = pixels.convertToFormat(QImage::Format_RGBA8888);
    const QVector<GradientStop> stops = orderedStops(settings);
    const double opacity = std::clamp(settings.opacity, 0.0, 1.0);

    for (int y = 0; y < pixels.height(); ++y) {
        uchar *line = pixels.scanLine(y);
        for (int x = 0; x < pixels.width(); ++x) {
            double coverage = 1;
            if (limit && !limit->isNull() && limit->rect().contains(x, y))
                coverage = limit->constScanLine(y)[x] / 255.0;
            if (coverage <= 0)
                continue;
            const QColor source =
                colorAt(stops, positionAt(QPointF(x + 0.5, y + 0.5), from, to, settings.kind));
            const double sourceAlpha = (source.alpha() / 255.0) * coverage * opacity;
            if (sourceAlpha <= 0)
                continue;

            uchar *pixel = line + x * 4;
            const double destinationAlpha = pixel[3] / 255.0;
            const double outAlpha = sourceAlpha + destinationAlpha * (1 - sourceAlpha);
            if (outAlpha <= 0)
                continue;
            // Straight-alpha source-over: the colors mix in proportion to what survives.
            const int sourceChannels[3] = {source.red(), source.green(), source.blue()};
            for (int channel = 0; channel < 3; ++channel) {
                const double destination = pixel[channel] / 255.0;
                const double mixed = (sourceChannels[channel] / 255.0 * sourceAlpha
                                      + destination * destinationAlpha * (1 - sourceAlpha))
                    / outAlpha;
                pixel[channel] = uchar(std::lround(std::clamp(mixed, 0.0, 1.0) * 255));
            }
            pixel[3] = uchar(std::lround(std::clamp(outAlpha, 0.0, 1.0) * 255));
        }
    }
}

} // namespace comp
