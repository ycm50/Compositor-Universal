#include "Curve.h"

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

double clamp01(double value)
{
    return std::clamp(value, 0.0, 1.0);
}

} // namespace

CurveTable curveTable(const QVector<QPointF> &points)
{
    CurveTable table{};
    for (int index = 0; index < 256; ++index)
        table[size_t(index)] = quint8(index);

    // Sorted, deduplicated by x, and never outside the square.
    QVector<QPointF> sorted;
    for (const QPointF &point : points)
        sorted.append(QPointF(clamp01(point.x()), clamp01(point.y())));
    std::sort(sorted.begin(), sorted.end(), [](const QPointF &left, const QPointF &right) {
        return left.x() < right.x();
    });
    QVector<QPointF> kept;
    for (const QPointF &point : sorted) {
        if (!kept.isEmpty() && std::abs(kept.last().x() - point.x()) < 1e-6)
            kept.last() = point;
        else
            kept.append(point);
    }
    if (kept.size() < 2) {
        // The ends are pinned: black stays black and white stays white.
        if (kept.isEmpty())
            return table;
        for (int index = 0; index < 256; ++index)
            table[size_t(index)] = quint8(std::lround(clamp01(kept.first().y()) * 255.0));
        return table;
    }

    // The ends cannot be dragged: a curve always starts at black and finishes at white, as Camera
    // Raw's does, so a point at either end is pulled to it and one is added where it is missing.
    if (kept.first().x() <= 1e-6)
        kept.first().setY(0.0);
    else
        kept.prepend(QPointF(0, 0));
    if (kept.last().x() >= 1.0 - 1e-6)
        kept.last().setY(1.0);
    else
        kept.append(QPointF(1, 1));

    const int count = kept.size();
    QVector<double> slope(count - 1);
    for (int index = 0; index < count - 1; ++index) {
        const double span = kept.at(index + 1).x() - kept.at(index).x();
        slope[index] = span > 0 ? (kept.at(index + 1).y() - kept.at(index).y()) / span : 0.0;
    }
    // The monotone tangents: the average of the slopes either side, pulled back where that average
    // would turn the curve around.
    QVector<double> tangent(count);
    tangent[0] = slope.first();
    tangent[count - 1] = slope.last();
    for (int index = 1; index < count - 1; ++index) {
        if (slope[index - 1] * slope[index] <= 0)
            tangent[index] = 0;
        else
            tangent[index] = (slope[index - 1] + slope[index]) / 2.0;
    }
    for (int index = 0; index < count - 1; ++index) {
        if (slope[index] == 0) {
            tangent[index] = 0;
            tangent[index + 1] = 0;
            continue;
        }
        const double a = tangent[index] / slope[index];
        const double b = tangent[index + 1] / slope[index];
        const double length = a * a + b * b;
        if (length > 9.0) {
            const double scale = 3.0 / std::sqrt(length);
            tangent[index] = scale * a * slope[index];
            tangent[index + 1] = scale * b * slope[index];
        }
    }

    for (int step = 0; step < 256; ++step) {
        const double x = clamp01(step / 255.0);
        // The segment the step falls in, and where along it.
        int segment = 0;
        while (segment < count - 2 && x > kept.at(segment + 1).x())
            ++segment;
        const QPointF low = kept.at(segment), high = kept.at(segment + 1);
        const double span = high.x() - low.x();
        double value = 0;
        if (span <= 0) {
            value = high.y();
        } else {
            const double t = clamp01((x - low.x()) / span);
            const double t2 = t * t, t3 = t2 * t;
            const double h00 = 2 * t3 - 3 * t2 + 1;
            const double h10 = t3 - 2 * t2 + t;
            const double h01 = -2 * t3 + 3 * t2;
            const double h11 = t3 - t2;
            value = h00 * low.y() + h10 * tangent[segment] * span + h01 * high.y()
                + h11 * tangent[segment + 1] * span;
        }
        table[size_t(step)] = quint8(std::lround(clamp01(value) * 255.0));
    }
    return table;
}

void applyCurve(QImage &pixels, const CurveTable &table)
{
    if (pixels.isNull())
        return;
    const bool premultiplied = pixels.format() == QImage::Format_RGBA8888_Premultiplied;
    if (!premultiplied && pixels.format() != QImage::Format_RGBA8888)
        return;
    for (int y = 0; y < pixels.height(); ++y) {
        quint8 *row = pixels.scanLine(y);
        for (int x = 0; x < pixels.width(); ++x) {
            quint8 *pixel = row + x * 4;
            const quint8 alpha = pixel[3];
            if (alpha == 0)
                continue;
            if (premultiplied) {
                // The curve reads straight color, so the premultiplied bytes come undone first.
                const auto straight = [alpha](quint8 value) {
                    return quint8(std::min(255.0, static_cast<double>(std::lround(value * 255.0 / alpha))));
                };
                const quint8 red = table[straight(pixel[0])];
                const quint8 green = table[straight(pixel[1])];
                const quint8 blue = table[straight(pixel[2])];
                const auto back = [alpha](quint8 value) {
                    return quint8(std::min(double(alpha), static_cast<double>(std::lround(value * (alpha / 255.0)))));
                };
                pixel[0] = back(red);
                pixel[1] = back(green);
                pixel[2] = back(blue);
            } else {
                pixel[0] = table[pixel[0]];
                pixel[1] = table[pixel[1]];
                pixel[2] = table[pixel[2]];
            }
        }
    }
}

QVector<QPointF> curvePresetPoints(CurvePreset preset)
{
    switch (preset) {
    case CurvePreset::Linear:
        return { QPointF(0, 0), QPointF(1, 1) };
    case CurvePreset::MediumContrast:
        return { QPointF(0, 0), QPointF(0.25, 0.20), QPointF(0.75, 0.80), QPointF(1, 1) };
    case CurvePreset::StrongContrast:
        return { QPointF(0, 0), QPointF(0.25, 0.16), QPointF(0.75, 0.84), QPointF(1, 1) };
    }
    return { QPointF(0, 0), QPointF(1, 1) };
}

} // namespace comp
