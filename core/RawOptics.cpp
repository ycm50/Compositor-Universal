#include "RawOptics.h"

#include "RawTables.h"

#include <algorithm>
#include <cmath>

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

/// The pixel's hue in degrees; zero for a pixel with no chroma.
double hueDegrees(double red, double green, double blue)
{
    const double highest = std::max({ red, green, blue });
    const double lowest = std::min({ red, green, blue });
    const double chroma = highest - lowest;
    if (chroma < 1e-6)
        return 0;
    double hue = 0;
    if (highest == red)
        hue = std::fmod((green - blue) / chroma, 6.0);
    else if (highest == green)
        hue = (blue - red) / chroma + 2.0;
    else
        hue = (red - green) / chroma + 4.0;
    hue *= 60.0;
    if (hue < 0)
        hue += 360.0;
    return hue;
}

bool hueInRange(double hue, double low, double high)
{
    if (low <= high)
        return hue >= low && hue <= high;
    return hue >= low || hue <= high;
}

/// One exposure table's color for an sRGB color, between its eight nearest entries.
void tableLookup(const quint8 *table, int size, const double in[3], double out[3])
{
    double fraction[3];
    int corner[3];
    for (int channel = 0; channel < 3; ++channel) {
        const double x = clamp01(in[channel]) * (size - 1);
        corner[channel] = x >= size - 1 ? size - 2 : int(x);
        fraction[channel] = x - corner[channel];
    }
    out[0] = out[1] = out[2] = 0;
    for (int cube = 0; cube < 8; ++cube) {
        const int dr = cube >> 2, dg = (cube >> 1) & 1, db = cube & 1;
        const double weight = (dr ? fraction[0] : 1 - fraction[0]) * (dg ? fraction[1] : 1 - fraction[1])
            * (db ? fraction[2] : 1 - fraction[2]);
        if (weight == 0)
            continue;
        const quint8 *entry = table
            + ((size_t(corner[0] + dr) * size + size_t(corner[1] + dg)) * size + size_t(corner[2] + db)) * 3;
        for (int channel = 0; channel < 3; ++channel)
            out[channel] += weight * entry[channel];
    }
    for (int channel = 0; channel < 3; ++channel)
        out[channel] /= 255.0;
}

} // namespace

bool rawOpticsActive(const RawOpticsSettings &settings)
{
    return settings.purpleAmount != 0 || settings.greenAmount != 0 || settings.vignetteAmount != 0
        || rawOpticsVignetteAmount(settings) != 0 || rawOpticsDistortionK(settings) != 0
        || settings.removeChromaticAberration;
}

double rawOpticsDistortionK(const RawOpticsSettings &settings)
{
    // The original's `distortionK`: the manual slider and the profile own amount, each through the
    // lens strength the Lens Correction filter uses, added together.
    constexpr double lensStrength = 0.35;
    const double manual = settings.manualDistortion / 100.0 * lensStrength;
    const double profile = settings.lensProfile ? settings.profileDistortion / 100.0 * lensStrength : 0.0;
    return manual + profile;
}

double rawOpticsVignetteAmount(const RawOpticsSettings &settings)
{
    // The original adds a fixed share of the profile falloff to the slider before the correction.
    const double profile = settings.lensProfile ? settings.profileVignetting / 100.0 * 35.0 : 0.0;
    return settings.vignetteAmount + profile;
}

QImage lensDistortion(const QImage &pixels, double k)
{
    if (pixels.isNull() || k == 0)
        return pixels;
    QImage source = pixels.format() == QImage::Format_RGBA8888_Premultiplied
        ? pixels
        : pixels.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const int width = source.width(), height = source.height();
    const double cx = width * 0.5, cy = height * 0.5;
    const double halfDiagonal = cx * cx + cy * cy;
    QImage warped(width, height, QImage::Format_RGBA8888_Premultiplied);
    warped.fill(Qt::transparent);
    for (int y = 0; y < height; ++y) {
        const double dy = y + 0.5 - cy;
        quint8 *out = warped.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const double dx = x + 0.5 - cx;
            const double scale = 1.0 - k * (dx * dx + dy * dy) / halfDiagonal;
            // Where this pixel reads from, in pixel-center coordinates.
            const double sampleX = cx + dx * scale - 0.5;
            const double sampleY = cy + dy * scale - 0.5;
            const double floorX = std::floor(sampleX), floorY = std::floor(sampleY);
            const double fx = sampleX - floorX, fy = sampleY - floorY;
            const int x0 = int(floorX), y0 = int(floorY);
            double sums[4] = { 0, 0, 0, 0 };
            for (int j = 0; j < 2; ++j) {
                const int row = y0 + j;
                if (row < 0 || row >= height)
                    continue;
                const double weightY = j ? fy : 1 - fy;
                if (weightY == 0)
                    continue;
                const quint8 *line = source.constScanLine(row);
                for (int i = 0; i < 2; ++i) {
                    const int column = x0 + i;
                    if (column < 0 || column >= width)
                        continue;
                    const double weight = weightY * (i ? fx : 1 - fx);
                    if (weight == 0)
                        continue;
                    const quint8 *pixel = line + column * 4;
                    for (int channel = 0; channel < 4; ++channel)
                        sums[channel] += weight * pixel[channel];
                }
            }
            for (int channel = 0; channel < 4; ++channel)
                out[x * 4 + channel] = quint8(std::clamp(std::lround(sums[channel]), 0L, 255L));
        }
    }
    return warped;
}

void chromaticShift(QImage &pixels, double strength)
{
    if (pixels.isNull() || strength <= 0 || pixels.format() != QImage::Format_RGBA8888_Premultiplied)
        return;
    const QImage source = pixels;
    const int width = source.width(), height = source.height();
    const double cx = width * 0.5, cy = height * 0.5;
    const double maxRadius = std::hypot(cx, cy);
    for (int y = 0; y < height; ++y) {
        quint8 *row = pixels.scanLine(y);
        const quint8 *sourceRow = source.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            quint8 *pixel = row + x * 4;
            const double alpha = pixel[3];
            if (alpha == 0)
                continue;
            const double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
            const double radial = std::hypot(dx, dy) / maxRadius;
            const double shift = strength * radial * radial * 2.5;
            const int redColumn = std::clamp(int(std::lround(x - shift)), 0, width - 1);
            const int blueColumn = std::clamp(int(std::lround(x + shift)), 0, width - 1);
            const quint8 *redPixel = sourceRow + redColumn * 4;
            const quint8 *bluePixel = sourceRow + blueColumn * 4;
            const double green = std::min(1.0, sourceRow[x * 4 + 1] / alpha);
            const double red = std::min(1.0, redPixel[0] / std::max(1.0, double(redPixel[3])));
            const double blue = std::min(1.0, bluePixel[2] / std::max(1.0, double(bluePixel[3])));
            pixel[0] = quint8(std::min(alpha, std::max(0.0, std::round(red * alpha))));
            pixel[1] = quint8(std::min(alpha, std::max(0.0, std::round(green * alpha))));
            pixel[2] = quint8(std::min(alpha, std::max(0.0, std::round(blue * alpha))));
        }
    }
}

void applyRawOptics(QImage &pixels, const RawOpticsSettings &settings)
{
    if (pixels.format() != QImage::Format_RGBA8888_Premultiplied || pixels.isNull())
        return;
    if (!rawOpticsActive(settings))
        return;
    // The original's order: the lens profile first, then the chromatic pass, then the pixel work.
    const double distortion = rawOpticsDistortionK(settings);
    if (distortion != 0)
        pixels = lensDistortion(pixels, distortion);
    if (settings.removeChromaticAberration)
        chromaticShift(pixels, 0.45);
    const int width = pixels.width(), height = pixels.height();
    const RawTables &tables = RawTables::shared();
    const double amount = rawOpticsVignetteAmount(settings);
    const bool correcting = amount != 0 && tables.valid();
    for (int y = 0; y < height; ++y) {
        quint8 *row = pixels.scanLine(y);
        for (int x = 0; x < width; ++x) {
            quint8 *pixel = row + x * 4;
            const double alpha = pixel[3];
            if (alpha == 0)
                continue;
            double red = std::min(1.0, pixel[0] / alpha);
            double green = std::min(1.0, pixel[1] / alpha);
            double blue = std::min(1.0, pixel[2] / alpha);

            // Defringe: pull the chosen hue range back toward the pixel's luminance.
            if (settings.purpleAmount > 0 || settings.greenAmount > 0) {
                const double hue = hueDegrees(red, green, blue);
                const double highest = std::max({ red, green, blue });
                const double lowest = std::min({ red, green, blue });
                const double chroma = highest - lowest;
                if (chroma >= 1e-6) {
                    const double saturation = chroma / highest;
                    double reduce = 0;
                    if (settings.purpleAmount > 0
                        && hueInRange(hue, settings.purpleHueLow, settings.purpleHueHigh))
                        reduce = std::max(reduce, double(settings.purpleAmount) / 100.0);
                    if (settings.greenAmount > 0 && hueInRange(hue, settings.greenHueLow, settings.greenHueHigh))
                        reduce = std::max(reduce, double(settings.greenAmount) / 100.0);
                    if (reduce > 0) {
                        const double luminance = rec709(red, green, blue);
                        const double factor = 1.0 - reduce * saturation;
                        red = clamp01(luminance + (red - luminance) * factor);
                        green = clamp01(luminance + (green - luminance) * factor);
                        blue = clamp01(luminance + (blue - luminance) * factor);
                    }
                }
            }

            // The lens falloff correction: a radial amount of stops, through the exposure tables.
            if (correcting) {
                const double dx = (double(x) + 0.5) - width / 2.0;
                const double dy = (double(y) + 0.5) - height / 2.0;
                const double distance = std::hypot(dx, dy) / std::hypot(width / 2.0, height / 2.0)
                    * (1 + (50.0 - settings.vignetteMidpoint) / 100.0);
                const double stops = (amount > 0 ? 1.0 : -1.0)
                    * std::pow(std::abs(amount) / 100.0, 1.15) * 1.98
                    * std::pow(distance, 4.3);
                const double position = std::clamp((stops + 5.0) / 0.5, 0.0, 20.0);
                const int index = position >= 20 ? 19 : int(position);
                const double fraction = position - index;
                const double color[3] = { red, green, blue };
                double low[3], high[3];
                const quint8 *first = tables.table(RawTables::kExposureTableStart + index);
                const quint8 *second = tables.table(RawTables::kExposureTableStart + index + 1);
                if (first && second) {
                    tableLookup(first, tables.size(), color, low);
                    tableLookup(second, tables.size(), color, high);
                    red = clamp01(low[0] + (high[0] - low[0]) * fraction);
                    green = clamp01(low[1] + (high[1] - low[1]) * fraction);
                    blue = clamp01(low[2] + (high[2] - low[2]) * fraction);
                }
            }

            const auto premultiply = [alpha](double value) {
                return quint8(std::min(alpha, std::max(0.0, std::round(clamp01(value) * alpha))));
            };
            pixel[0] = premultiply(red);
            pixel[1] = premultiply(green);
            pixel[2] = premultiply(blue);
        }
    }
}

} // namespace comp
