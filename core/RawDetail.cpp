#include "RawDetail.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace comp {
namespace {

double clamp01(double value)
{
    return std::clamp(value, 0.0, 1.0);
}

double rec709(double red, double green, double blue)
{
    return 0.2126 * red + 0.7152 * green + 0.0722 * blue;
}

/// Sets the color's luminance to `target`, keeping its hue.
void scaleLuminance(double *red, double *green, double *blue, double target)
{
    const double current = rec709(*red, *green, *blue);
    if (std::abs(target - current) < 1e-8)
        return;
    if (current < 1e-8) {
        if (target > current)
            *red = *green = *blue = target;
        return;
    }
    const double gain = target / current;
    *red = clamp01(*red * gain);
    *green = clamp01(*green * gain);
    *blue = clamp01(*blue * gain);
}

int clampedIndex(int index, int size)
{
    return index < 0 ? 0 : index >= size ? size - 1 : index;
}

/// A plane blurred by a square window, edges repeating, `radius` either side.
void boxBlurPlane(const std::vector<float> &source, std::vector<float> &target, int width, int height, int radius)
{
    if (radius < 1) {
        target = source;
        return;
    }
    std::vector<float> temp(size_t(width) * size_t(height));
    const double window = radius * 2 + 1;
    for (int y = 0; y < height; ++y) {
        double sum = 0;
        for (int k = -radius; k <= radius; ++k)
            sum += source[size_t(y) * size_t(width) + size_t(clampedIndex(k, width))];
        for (int x = 0; x < width; ++x) {
            temp[size_t(y) * size_t(width) + size_t(x)] = float(sum / window);
            sum += source[size_t(y) * size_t(width) + size_t(clampedIndex(x + radius + 1, width))];
            sum -= source[size_t(y) * size_t(width) + size_t(clampedIndex(x - radius, width))];
        }
    }
    for (int x = 0; x < width; ++x) {
        double sum = 0;
        for (int k = -radius; k <= radius; ++k)
            sum += temp[size_t(clampedIndex(k, height)) * size_t(width) + size_t(x)];
        for (int y = 0; y < height; ++y) {
            target[size_t(y) * size_t(width) + size_t(x)] = float(sum / window);
            sum += temp[size_t(clampedIndex(y + radius + 1, height)) * size_t(width) + size_t(x)];
            sum -= temp[size_t(clampedIndex(y - radius, height)) * size_t(width) + size_t(x)];
        }
    }
}

int effectsRadius(double base, double scale)
{
    double radius = base * (scale > 0 ? scale : 1);
    radius = std::clamp(radius, 1.0, 64.0);
    return int(std::lround(radius));
}

/// The sharpening radius from its slider: half a pixel up to three, in proportion to the picture.
int detailRadius(double slider, double scale)
{
    const double base = 0.5 + (slider / 100.0) * 2.5;
    double radius = base * (scale > 0 ? scale : 1);
    radius = std::clamp(radius, 0.5, 64.0);
    return std::max(1, int(std::lround(radius)));
}

/// How much the luminance changes around a pixel: the mean of the differences to its eight
/// neighbours at `radius`.
float sharpenEdgeAt(const std::vector<float> &luma, int width, int height, int x, int y, int radius)
{
    if (radius < 1)
        radius = 1;
    const float center = luma[size_t(y) * size_t(width) + size_t(x)];
    float sum = 0;
    int count = 0;
    for (int dy = -radius; dy <= radius; dy += radius) {
        for (int dx = -radius; dx <= radius; dx += radius) {
            if (dx == 0 && dy == 0)
                continue;
            const int sx = x + dx, sy = y + dy;
            if (sx < 0 || sy < 0 || sx >= width || sy >= height)
                continue;
            sum += std::abs(luma[size_t(sy) * size_t(width) + size_t(sx)] - center);
            ++count;
        }
    }
    return count ? sum / float(count) : 0.0f;
}

} // namespace

bool rawDetailActive(const RawDetailSettings &settings)
{
    return settings.sharpenAmount != 0 || settings.noiseLuminance != 0 || settings.noiseColor != 0;
}

QImage sharpenMaskPreview(const QImage &pixels, const RawDetailSettings &settings)
{
    if (pixels.isNull())
        return QImage();
    const bool premultiplied = pixels.format() == QImage::Format_RGBA8888_Premultiplied;
    const QImage source = premultiplied || pixels.format() == QImage::Format_RGBA8888
        ? pixels
        : pixels.convertToFormat(QImage::Format_RGBA8888);
    const int width = source.width(), height = source.height();
    std::vector<float> luma(size_t(width) * size_t(height), 0.0f);
    for (int y = 0; y < height; ++y) {
        const quint8 *row = source.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            const quint8 *pixel = row + x * 4;
            if (pixel[3] == 0)
                continue;
            const double alpha = pixel[3];
            luma[size_t(y) * size_t(width) + size_t(x)] =
                float(rec709(std::min(1.0, pixel[0] / alpha), std::min(1.0, pixel[1] / alpha),
                             std::min(1.0, pixel[2] / alpha)));
        }
    }
    const int radius = detailRadius(settings.sharpenRadius, settings.scale);
    const double threshold = (settings.sharpenMasking / 100.0) * 0.35;
    const double boost = 0.5 + settings.sharpenDetail / 100.0;
    QImage preview(width, height, QImage::Format_RGBA8888);
    preview.fill(Qt::transparent);
    for (int y = 0; y < height; ++y) {
        const quint8 *row = source.constScanLine(y);
        quint8 *out = preview.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const quint8 *pixel = row + x * 4;
            const double alpha = pixel[3];
            if (alpha == 0)
                continue;
            const double edge = sharpenEdgeAt(luma, width, height, x, y, radius);
            const double mask = clamp01((edge * boost - threshold) / std::max(0.04, 0.35 - threshold * 0.5));
            const quint8 gray = quint8(std::lround(mask * 255.0));
            quint8 *target = out + x * 4;
            target[0] = gray;
            target[1] = gray;
            target[2] = gray;
            target[3] = quint8(alpha);
        }
    }
    return preview;
}
void applyRawDetail(QImage &pixels, const RawDetailSettings &settings)
{
    if (pixels.format() != QImage::Format_RGBA8888_Premultiplied || pixels.isNull())
        return;
    if (!rawDetailActive(settings))
        return;
    const int width = pixels.width(), height = pixels.height();
    const size_t count = size_t(width) * size_t(height);
    std::vector<float> luma(count, 0.0f), work(count, 0.0f);

    for (int y = 0; y < height; ++y) {
        const quint8 *row = pixels.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            const quint8 *pixel = row + x * 4;
            if (pixel[3] == 0)
                continue;
            const double alpha = pixel[3];
            luma[size_t(y) * size_t(width) + size_t(x)] =
                float(rec709(std::min(1.0, pixel[0] / alpha), std::min(1.0, pixel[1] / alpha),
                             std::min(1.0, pixel[2] / alpha)));
        }
    }

    // Luminance noise reduction: smooth the flatter areas and keep the textured ones.
    if (settings.noiseLuminance > 0) {
        const int radius = effectsRadius(1.0 + settings.noiseLuminance / 50.0, settings.scale);
        boxBlurPlane(luma, work, width, height, radius);
        const double strength = settings.noiseLuminance / 100.0;
        const double preserve = settings.noiseLuminanceDetail / 100.0;
        const double contrast = settings.noiseLuminanceContrast / 100.0;
        for (int y = 0; y < height; ++y) {
            quint8 *row = pixels.scanLine(y);
            for (int x = 0; x < width; ++x) {
                quint8 *pixel = row + x * 4;
                const double alpha = pixel[3];
                if (alpha == 0)
                    continue;
                const size_t index = size_t(y) * size_t(width) + size_t(x);
                const float edge = sharpenEdgeAt(luma, width, height, x, y, 1);
                const double local = strength * (1.0 - preserve * std::min(1.0, double(edge * 6.0)));
                const float blurred = work[index];
                double target = luma[index] * (1.0 - local) + blurred * local;
                if (contrast != 0)
                    target += contrast * 0.25 * (luma[index] - blurred);
                luma[index] = float(target);
                double red = std::min(1.0, pixel[0] / alpha);
                double green = std::min(1.0, pixel[1] / alpha);
                double blue = std::min(1.0, pixel[2] / alpha);
                scaleLuminance(&red, &green, &blue, target);
                const auto premultiply = [alpha](double value) {
                    return quint8(std::min(alpha, std::max(0.0, std::round(clamp01(value) * alpha))));
                };
                pixel[0] = premultiply(red);
                pixel[1] = premultiply(green);
                pixel[2] = premultiply(blue);
            }
        }
    }

    // Color noise reduction: blur the two color differences from brightness, then put them back over
    // the brightness unchanged, so the speckle goes and the picture's tones stay.
    if (settings.noiseColor > 0) {
        const double strength = settings.noiseColor / 100.0;
        const int radius =
            effectsRadius(1.5 + strength * 4.0 * (0.5 + settings.noiseColorSmoothness / 100.0), settings.scale);
        std::vector<float> red(count), blue(count), weight(count), redBlur(count), blueBlur(count), weightBlur(count);
        for (int y = 0; y < height; ++y) {
            const quint8 *row = pixels.constScanLine(y);
            for (int x = 0; x < width; ++x) {
                const quint8 *pixel = row + x * 4;
                const size_t index = size_t(y) * size_t(width) + size_t(x);
                const double alpha = pixel[3];
                if (alpha == 0) {
                    red[index] = blue[index] = weight[index] = 0;
                    continue;
                }
                const double redValue = std::min(1.0, pixel[0] / alpha);
                const double greenValue = std::min(1.0, pixel[1] / alpha);
                const double blueValue = std::min(1.0, pixel[2] / alpha);
                const double luminance = rec709(redValue, greenValue, blueValue);
                const double coverage = alpha / 255.0;
                red[index] = float((redValue - luminance) * coverage);
                blue[index] = float((blueValue - luminance) * coverage);
                weight[index] = float(coverage);
            }
        }
        boxBlurPlane(red, redBlur, width, height, radius);
        boxBlurPlane(blue, blueBlur, width, height, radius);
        boxBlurPlane(weight, weightBlur, width, height, radius);
        for (size_t index = 0; index < count; ++index) {
            if (weightBlur[index] > 1e-6f) {
                redBlur[index] /= weightBlur[index];
                blueBlur[index] /= weightBlur[index];
            }
        }
        const double preserve = settings.noiseColorDetail / 100.0;
        const int reach = radius;
        for (int y = 0; y < height; ++y) {
            quint8 *row = pixels.scanLine(y);
            const int up = y >= reach ? y - reach : 0;
            const int down = y + reach < height ? y + reach : height - 1;
            for (int x = 0; x < width; ++x) {
                quint8 *pixel = row + x * 4;
                const double alpha = pixel[3];
                if (alpha == 0)
                    continue;
                const size_t index = size_t(y) * size_t(width) + size_t(x);
                const int left = x >= reach ? x - reach : 0;
                const int right = x + reach < width ? x + reach : width - 1;
                const double dx = std::abs(redBlur[size_t(y) * size_t(width) + size_t(right)]
                                           - redBlur[size_t(y) * size_t(width) + size_t(left)])
                    + std::abs(blueBlur[size_t(y) * size_t(width) + size_t(right)]
                               - blueBlur[size_t(y) * size_t(width) + size_t(left)]);
                const double dy = std::abs(redBlur[size_t(down) * size_t(width) + size_t(x)]
                                           - redBlur[size_t(up) * size_t(width) + size_t(x)])
                    + std::abs(blueBlur[size_t(down) * size_t(width) + size_t(x)]
                               - blueBlur[size_t(up) * size_t(width) + size_t(x)]);
                const double local = strength * (1.0 - preserve * std::min(1.0, (dx + dy) * 3.0));
                double redValue = std::min(1.0, pixel[0] / alpha);
                double greenValue = std::min(1.0, pixel[1] / alpha);
                double blueValue = std::min(1.0, pixel[2] / alpha);
                const double luminance = rec709(redValue, greenValue, blueValue);
                const double redDiff = (redValue - luminance) + (redBlur[index] - (redValue - luminance)) * local;
                const double blueDiff = (blueValue - luminance) + (blueBlur[index] - (blueValue - luminance)) * local;
                redValue = luminance + redDiff;
                blueValue = luminance + blueDiff;
                // Green follows from the brightness kept and the new red and blue.
                greenValue = (luminance - 0.2126 * redValue - 0.0722 * blueValue) / 0.7152;
                const auto premultiply = [alpha](double value) {
                    return quint8(std::min(alpha, std::max(0.0, std::round(clamp01(value) * alpha))));
                };
                pixel[0] = premultiply(redValue);
                pixel[1] = premultiply(greenValue);
                pixel[2] = premultiply(blueValue);
            }
        }
    }

    // Sharpening: put back 1.9 × (0.5 + Detail) of what the blur took, kept to edges by Masking.
    if (settings.sharpenAmount > 0) {
        for (int y = 0; y < height; ++y) {
            const quint8 *row = pixels.constScanLine(y);
            for (int x = 0; x < width; ++x) {
                const quint8 *pixel = row + x * 4;
                if (pixel[3] == 0)
                    continue;
                const double alpha = pixel[3];
                luma[size_t(y) * size_t(width) + size_t(x)] =
                    float(rec709(std::min(1.0, pixel[0] / alpha), std::min(1.0, pixel[1] / alpha),
                                 std::min(1.0, pixel[2] / alpha)));
            }
        }
        const int radius = detailRadius(settings.sharpenRadius, settings.scale);
        boxBlurPlane(luma, work, width, height, radius);
        const double amount = settings.sharpenAmount / 100.0;
        const double detailMix = settings.sharpenDetail / 100.0;
        const double threshold = (settings.sharpenMasking / 100.0) * 0.35;
        for (int y = 0; y < height; ++y) {
            quint8 *row = pixels.scanLine(y);
            for (int x = 0; x < width; ++x) {
                quint8 *pixel = row + x * 4;
                const double alpha = pixel[3];
                if (alpha == 0)
                    continue;
                const size_t index = size_t(y) * size_t(width) + size_t(x);
                const float edge = sharpenEdgeAt(luma, width, height, x, y, radius);
                // Masking at 0 sharpens everywhere, as in Photoshop; raising it keeps to edges.
                const double mask = threshold > 0
                    ? clamp01((edge * (0.5 + detailMix) - threshold) / std::max(0.04, 0.35 - threshold * 0.5))
                    : 1;
                const double high = luma[index] - work[index];
                const double sharpened = clamp01(luma[index] + high * amount * mask * 1.9 * (0.5 + detailMix));
                double red = std::min(1.0, pixel[0] / alpha);
                double green = std::min(1.0, pixel[1] / alpha);
                double blue = std::min(1.0, pixel[2] / alpha);
                scaleLuminance(&red, &green, &blue, sharpened);
                const auto premultiply = [alpha](double value) {
                    return quint8(std::min(alpha, std::max(0.0, std::round(clamp01(value) * alpha))));
                };
                pixel[0] = premultiply(red);
                pixel[1] = premultiply(green);
                pixel[2] = premultiply(blue);
            }
        }
    }
}

} // namespace comp
