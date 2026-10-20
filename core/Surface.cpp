#include "Surface.h"

#include "PixelFilters.h"

#include <QList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

namespace comp {

QImage makeStraightImage(QSize size)
{
    QImage image(size, QImage::Format_RGBA8888);
    image.fill(Qt::transparent);
    return image;
}

QImage makePremultipliedImage(QSize size)
{
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    return image;
}

QImage whitenPremultiplied(const QImage &image)
{
    QImage result = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < result.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(result.scanLine(y));
        for (int x = 0; x < result.width(); ++x) {
            const int alpha = qAlpha(line[x]);
            line[x] = qRgba(alpha, alpha, alpha, alpha);
        }
    }
    return result;
}

QImage toStraight(const QImage &premultiplied)
{
    return premultiplied.convertToFormat(QImage::Format_RGBA8888);
}

QImage toPremultiplied(const QImage &straight)
{
    return straight.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

QImage coverageFromAlpha(const QImage &premultiplied)
{
    const QImage source = premultiplied.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage gray(source.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < source.height(); ++y) {
        const auto *line = reinterpret_cast<const QRgb *>(source.constScanLine(y));
        auto *out = gray.scanLine(y);
        for (int x = 0; x < source.width(); ++x)
            out[x] = static_cast<uchar>(qAlpha(line[x]));
    }
    return gray;
}

void multiplyAlphaInPlace(QImage &premultiplied, const QImage &coverage)
{
    if (coverage.size() != premultiplied.size())
        return;
    const QImage mask = coverage.format() == QImage::Format_Grayscale8
        ? coverage
        : coverage.convertToFormat(QImage::Format_Grayscale8);
    const int height = premultiplied.height();
    const int width = premultiplied.width();
    // Detaching is not thread safe: when the surface is shared with something else — a cached layer
    // surface is — the first scanLine on a worker would copy the whole picture, and several workers
    // would do it at the same time. Do it once, here, before any worker runs.
    premultiplied.detach();
    parallelForRows(height, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            auto *line = reinterpret_cast<QRgb *>(premultiplied.scanLine(y));
            const uchar *maskLine = mask.constScanLine(y);
            // Opaque runs at either end cost a compare to step over and nothing to leave out, while
            // the per-pixel test below pays for every pixel of them. A mask that covers the whole
            // picture, and one whose border is untouched, both end up here.
            int first = 0;
            while (first < width && maskLine[first] == 255)
                ++first;
            int last = width;
            while (last > first && maskLine[last - 1] == 255)
                --last;
            for (int x = first; x < last; ++x) {
                const int cover = maskLine[x];
                if (cover == 255)
                    continue;
                const QRgb pixel = line[x];
                if (cover == 0) {
                    line[x] = 0;
                    continue;
                }
                const auto scale = [cover](int channel) {
                    return (channel * cover + 127) / 255;
                };
                line[x] = qRgba(scale(qRed(pixel)), scale(qGreen(pixel)), scale(qBlue(pixel)),
                                scale(qAlpha(pixel)));
            }
        }
    });
}

QImage to16BitStraight(const QImage &straightRGBA8888)
{
    if (straightRGBA8888.isNull())
        return {};
    const QImage source = straightRGBA8888.format() == QImage::Format_RGBA8888
        ? straightRGBA8888
        : straightRGBA8888.convertToFormat(QImage::Format_RGBA8888);
    QImage wide(source.size(), QImage::Format_RGBA64);
    for (int y = 0; y < source.height(); ++y) {
        const uchar *in = source.constScanLine(y);
        // RGBA64 is one 16-bit channel after another, in R, G, B, A order, native endian.
        quint16 *out = reinterpret_cast<quint16 *>(wide.scanLine(y));
        for (int x = 0; x < source.width(); ++x) {
            for (int channel = 0; channel < 4; ++channel)
                out[x * 4 + channel] = quint16(in[x * 4 + channel] * 257);
        }
    }
    return wide;
}
void parallelForRows(int height, const std::function<void(int y0, int y1)> &body)
{
    if (height <= 0)
        return;
    const unsigned hardware = std::thread::hardware_concurrency();
    const int threads = static_cast<int>(std::clamp(hardware == 0 ? 1u : hardware, 1u, 16u));
    // Below this, handing rows to other threads costs more than it saves.
    if (threads == 1 || height < 64) {
        body(0, height);
        return;
    }
    std::vector<std::thread> workers;
    workers.reserve(static_cast<size_t>(threads));
    const int chunk = (height + threads - 1) / threads;
    for (int index = 1; index < threads; ++index) {
        const int y0 = index * chunk;
        if (y0 >= height)
            break;
        const int y1 = std::min(height, y0 + chunk);
        workers.emplace_back([&body, y0, y1] { body(y0, y1); });
    }
    body(0, std::min(height, chunk));
    for (std::thread &worker : workers)
        worker.join();
}

QImage blurGray(const QImage &coverage, double sigma)
{
    const QImage gray = coverage.format() == QImage::Format_Grayscale8
        ? coverage
        : coverage.convertToFormat(QImage::Format_Grayscale8);
    if (sigma <= 0.05)
        return gray;
    // A gray coverage is blurred as the alpha of a white surface, which resamples correctly.
    QImage white(gray.size(), QImage::Format_RGBA8888_Premultiplied);
    for (int y = 0; y < gray.height(); ++y) {
        const uchar *line = gray.constScanLine(y);
        uchar *out = white.scanLine(y);
        for (int x = 0; x < gray.width(); ++x) {
            const uchar value = line[x];
            out[x * 4 + 0] = value;
            out[x * 4 + 1] = value;
            out[x * 4 + 2] = value;
            out[x * 4 + 3] = value;
        }
    }
    gaussianBlur(white, sigma);
    return coverageFromAlpha(white);
}

namespace {

/// Two sliding-window passes over a grayscale image, taking the largest (or smallest) value
/// within `reach` each way, so a wide reach costs what a narrow one does.
QImage extremeGray(const QImage &coverage, int reach, bool smallest)
{
    const QImage gray = coverage.format() == QImage::Format_Grayscale8
        ? coverage
        : coverage.convertToFormat(QImage::Format_Grayscale8);
    const int width = gray.width(), height = gray.height();
    if (width <= 0 || height <= 0)
        return gray;
    const int radius = std::max(0, reach);
    QVector<float> source(width * height), pass(width * height), result(width * height);
    for (int y = 0; y < height; ++y) {
        const uchar *line = gray.constScanLine(y);
        for (int x = 0; x < width; ++x)
            source[y * width + x] = line[x];
    }
    QVector<int> queue(std::max(width, height), 0);
    const auto sweep = [&](const float *input, float *output, int lines, int count, int lineStep,
                           int elementStep) {
        for (int line = 0; line < lines; ++line) {
            const int base = line * lineStep;
            int head = 0, tail = 0, next = 0;
            for (int center = 0; center < count; ++center) {
                while (next <= std::min(count - 1, center + radius)) {
                    const float value = input[base + next * elementStep];
                    while (tail > head) {
                        const float previous = input[base + queue[tail - 1] * elementStep];
                        if (smallest ? previous < value : previous > value)
                            break;
                        --tail;
                    }
                    queue[tail] = next;
                    ++tail;
                    ++next;
                }
                while (head < tail && queue[head] < center - radius)
                    ++head;
                const bool outside = center < radius || center + radius >= count;
                const float value = input[base + queue[head] * elementStep];
                output[base + center * elementStep] = (smallest && outside) ? 0.0f : value;
            }
        }
    };
    sweep(source.constData(), pass.data(), height, width, width, 1);
    sweep(pass.constData(), result.data(), width, height, 1, width);

    QImage out(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        uchar *line = out.scanLine(y);
        for (int x = 0; x < width; ++x)
            line[x] = uchar(std::clamp(result[y * width + x] + 0.5f, 0.0f, 255.0f));
    }
    return out;
}

} // namespace

QImage growGray(const QImage &coverage, int reach)
{
    return extremeGray(coverage, reach, false);
}

QImage shrinkGray(const QImage &coverage, int reach)
{
    return extremeGray(coverage, reach, true);
}

} // namespace comp