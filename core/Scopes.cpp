#include "Scopes.h"

#include "Histogram.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace comp {
namespace {

double clamp01(double value)
{
    return std::clamp(value, 0.0, 1.0);
}

/// The pixel's channels, straight rather than premultiplied, and the coverage it counts by.
struct Sample {
    double red = 0, green = 0, blue = 0;
    double coverage = 0;
};

Sample sampleAt(const QImage &image, const quint8 *pixel, bool premultiplied, const quint8 *maskLine, int x)
{
    Sample sample;
    const double alpha = pixel[3];
    if (alpha == 0)
        return sample;
    if (premultiplied) {
        sample.red = std::min(1.0, pixel[0] / alpha);
        sample.green = std::min(1.0, pixel[1] / alpha);
        sample.blue = std::min(1.0, pixel[2] / alpha);
    } else {
        sample.red = pixel[0] / 255.0;
        sample.green = pixel[1] / 255.0;
        sample.blue = pixel[2] / 255.0;
    }
    sample.coverage = alpha / 255.0;
    if (maskLine)
        sample.coverage *= maskLine[x] / 255.0;
    return sample;
}

int levelOf(double channel)
{
    return std::clamp(int(std::lround(clamp01(channel) * 255.0)), 0, 255);
}

} // namespace

quint32 WaveformScope::at(const QVector<quint32> &channel, int column, int level) const
{
    if (column < 0 || column >= columns || level < 0 || level > 255)
        return 0;
    const int index = column * 256 + level;
    return index < channel.size() ? channel.at(index) : 0;
}

WaveformScope waveformScope(const QImage &image, int columns, const QImage *mask)
{
    WaveformScope scope;
    if (image.isNull() || columns <= 0)
        return scope;
    scope.columns = columns;
    scope.red = QVector<quint32>(columns * 256, 0);
    scope.green = QVector<quint32>(columns * 256, 0);
    scope.blue = QVector<quint32>(columns * 256, 0);

    const bool premultiplied = image.format() == QImage::Format_RGBA8888_Premultiplied;
    const int width = image.width(), height = image.height();
    for (int y = 0; y < height; ++y) {
        const quint8 *row = image.constScanLine(y);
        const quint8 *maskLine = mask && !mask->isNull() && y < mask->height() ? mask->constScanLine(y) : nullptr;
        for (int x = 0; x < width; ++x) {
            const quint8 *pixel = row + x * 4;
            if (pixel[3] == 0)
                continue;
            const Sample sample = sampleAt(image, pixel, premultiplied, maskLine, x);
            if (sample.coverage <= 0)
                continue;
            const int column = std::clamp(int((qint64(x) * columns) / width), 0, columns - 1);
            const auto count = [&](QVector<quint32> &channel, double value) {
                channel[column * 256 + levelOf(value)] += quint32(std::max(1.0, static_cast<double>(std::lround(sample.coverage))));
            };
            count(scope.red, sample.red);
            count(scope.green, sample.green);
            count(scope.blue, sample.blue);
            ++scope.total;
        }
    }
    return scope;
}

WaveformColumns waveformColumns(const QImage &image, int columns)
{
    WaveformColumns result;
    const WaveformScope scope = waveformScope(image, columns);
    if (scope.columns <= 0)
        return result;
    result.columns = scope.columns;
    result.total = scope.total;
    result.slices.reserve(scope.columns);
    for (int column = 0; column < scope.columns; ++column) {
        WaveformColumn slice;
        double red = 0, green = 0, blue = 0;
        quint32 counted = 0;
        for (int level = 0; level < 256; ++level) {
            const int index = column * 256 + level;
            slice.red[size_t(level)] = scope.red.at(index);
            slice.green[size_t(level)] = scope.green.at(index);
            slice.blue[size_t(level)] = scope.blue.at(index);
            red += double(level) * slice.red[size_t(level)];
            green += double(level) * slice.green[size_t(level)];
            blue += double(level) * slice.blue[size_t(level)];
            counted += slice.red[size_t(level)];
        }
        slice.total = counted;
        if (counted > 0) {
            slice.redMean = red / counted;
            slice.greenMean = green / counted;
            slice.blueMean = blue / counted;
        }
        result.slices.append(slice);
    }
    return result;
}

quint32 VectorScope::at(int x, int y) const
{
    if (x < 0 || y < 0 || x >= size || y >= size)
        return 0;
    const int index = y * size + x;
    return index < cells.size() ? cells.at(index) : 0;
}

VectorScope vectorScope(const QImage &image, int size, const QImage *mask)
{
    VectorScope scope;
    if (image.isNull() || size < 2)
        return scope;
    scope.size = size;
    scope.cells = QVector<quint32>(size * size, 0);

    const bool premultiplied = image.format() == QImage::Format_RGBA8888_Premultiplied;
    const int width = image.width(), height = image.height();
    const double radius = size / 2.0 - 0.5;
    for (int y = 0; y < height; ++y) {
        const quint8 *row = image.constScanLine(y);
        const quint8 *maskLine = mask && !mask->isNull() && y < mask->height() ? mask->constScanLine(y) : nullptr;
        for (int x = 0; x < width; ++x) {
            const quint8 *pixel = row + x * 4;
            if (pixel[3] == 0)
                continue;
            const Sample sample = sampleAt(image, pixel, premultiplied, maskLine, x);
            if (sample.coverage <= 0)
                continue;
            // Hue around the circle, saturation out from the middle: gray sits in the centre.
            const double highest = std::max({ sample.red, sample.green, sample.blue });
            const double lowest = std::min({ sample.red, sample.green, sample.blue });
            const double chroma = highest - lowest;
            const double saturation = highest > 0 ? clamp01(chroma / highest) : 0.0;
            double hue = 0;
            if (chroma > 1e-9) {
                if (highest == sample.red)
                    hue = std::fmod((sample.green - sample.blue) / chroma, 6.0);
                else if (highest == sample.green)
                    hue = (sample.blue - sample.red) / chroma + 2.0;
                else
                    hue = (sample.red - sample.green) / chroma + 4.0;
                hue *= 60.0;
                if (hue < 0)
                    hue += 360.0;
            }
            const double angle = hue * 3.14159265358979323846 / 180.0;
            const double cx = size / 2.0, cy = size / 2.0;
            const int cellX = std::clamp(int(std::lround(cx + std::cos(angle) * saturation * radius)), 0, size - 1);
            const int cellY = std::clamp(int(std::lround(cy - std::sin(angle) * saturation * radius)), 0, size - 1);
            scope.cells[cellY * size + cellX] += quint32(std::max(1.0, static_cast<double>(std::lround(sample.coverage))));
            ++scope.total;
        }
    }
    return scope;
}

VectorScopeCloud vectorScopeCloud(const QImage &image, int maxSamples)
{
    VectorScopeCloud cloud;
    if (image.isNull() || maxSamples <= 0)
        return cloud;
    const QImage source = image.convertToFormat(QImage::Format_RGBA8888);
    const qint64 pixels = qint64(source.width()) * source.height();
    if (pixels <= 0)
        return cloud;
    cloud.total = quint32(std::min<qint64>(pixels, std::numeric_limits<quint32>::max()));

    // One sample every `stride` pixels, so a small cloud still spreads over the whole picture
    // instead of describing its first rows.
    const qint64 stride = std::max<qint64>(1, (pixels + maxSamples - 1) / maxSamples);
    const int width = source.width();
    for (qint64 index = 0; index < pixels; index += stride) {
        const int x = int(index % width);
        const int y = int(index / width);
        const quint8 *pixel = source.constScanLine(y) + x * 4;
        if (pixel[3] == 0)
            continue;
        // BT.601 chroma against the luma, so gray is the origin and full red is (-0.1687, 0.5).
        const double red = pixel[0] / 255.0;
        const double green = pixel[1] / 255.0;
        const double blue = pixel[2] / 255.0;
        VectorScopePoint point;
        point.u = 0.5 * blue - 0.168736 * red - 0.331264 * green;
        point.v = 0.5 * red - 0.418688 * green - 0.081312 * blue;
        point.coverage = pixel[3] / 255.0;
        cloud.points.append(point);
    }
    return cloud;
}

HistogramSummary histogramSummary(const QImage &image, double clipThreshold)
{
    HistogramSummary summary;
    if (image.isNull())
        return summary;
    const Histogram histogram = histogramOf(image);
    summary.red = histogram.red;
    summary.green = histogram.green;
    summary.blue = histogram.blue;
    summary.total = histogram.total;
    if (histogram.total > 0) {
        double red = 0, green = 0, blue = 0;
        for (int bin = 0; bin < 256; ++bin) {
            red += double(bin) * histogram.red[size_t(bin)];
            green += double(bin) * histogram.green[size_t(bin)];
            blue += double(bin) * histogram.blue[size_t(bin)];
        }
        summary.redMean = red / histogram.total;
        summary.greenMean = green / histogram.total;
        summary.blueMean = blue / histogram.total;
    }

    // The same ends `clippingWarning` marks: any channel at or above the high one is a blown
    // highlight, any channel at or below its mirror is a crushed shadow.
    const int high = std::clamp(int(std::lround(clamp01(clipThreshold) * 255.0)), 1, 255);
    const int low = 255 - high;
    const QImage source = image.convertToFormat(QImage::Format_RGBA8888);
    for (int y = 0; y < source.height(); ++y) {
        const quint8 *row = source.constScanLine(y);
        for (int x = 0; x < source.width(); ++x) {
            const quint8 *pixel = row + x * 4;
            if (pixel[3] == 0)
                continue;
            const int highest = std::max({ pixel[0], pixel[1], pixel[2] });
            const int lowest = std::min({ pixel[0], pixel[1], pixel[2] });
            if (highest >= high)
                ++summary.nearWhite;
            else if (lowest <= low)
                ++summary.nearBlack;
        }
    }
    return summary;
}

QImage clippingWarning(const QImage &image, double threshold)
{
    if (image.isNull())
        return image;
    QImage marked = image.convertToFormat(QImage::Format_RGBA8888);
    const int high = std::clamp(int(std::lround(clamp01(threshold) * 255.0)), 1, 255);
    const int low = 255 - high;
    for (int y = 0; y < marked.height(); ++y) {
        quint8 *row = marked.scanLine(y);
        for (int x = 0; x < marked.width(); ++x) {
            quint8 *pixel = row + x * 4;
            const quint8 alpha = pixel[3];
            if (alpha == 0)
                continue;
            const int highest = std::max({ pixel[0], pixel[1], pixel[2] });
            const int lowest = std::min({ pixel[0], pixel[1], pixel[2] });
            if (highest >= high) {
                // Near white: red, the color a highlight warning uses.
                pixel[0] = 255;
                pixel[1] = 40;
                pixel[2] = 40;
            } else if (lowest <= low) {
                // Near black: blue, the color a shadow warning uses.
                pixel[0] = 40;
                pixel[1] = 70;
                pixel[2] = 255;
            }
        }
    }
    return marked;
}
} // namespace comp
