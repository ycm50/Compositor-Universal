#include "RawEffects.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace comp {
namespace {

double clamp01(double value)
{
    return std::clamp(value, 0.0, 1.0);
}

double decodeSrgb(double value)
{
    return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

double encodeSrgb(double value)
{
    value = clamp01(value);
    return value <= 0.0031308 ? value * 12.92 : 1.055 * std::pow(value, 1.0 / 2.4) - 0.055;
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

/// The edge-aware smoothing Texture and Clarity read their detail from.
void guidedFilterPlane(const std::vector<float> &source, std::vector<float> &target, int width, int height, int radius,
                       float epsilon)
{
    const size_t count = size_t(width) * size_t(height);
    std::vector<float> mean(count), square(count), first(count), second(count);
    boxBlurPlane(source, mean, width, height, radius);
    for (size_t index = 0; index < count; ++index)
        first[index] = source[index] * source[index];
    boxBlurPlane(first, square, width, height, radius);
    for (size_t index = 0; index < count; ++index) {
        const float variance = square[index] - mean[index] * mean[index];
        first[index] = variance / (variance + epsilon);
        second[index] = mean[index] - first[index] * mean[index];
    }
    std::vector<float> smoothA(count), smoothB(count);
    boxBlurPlane(first, smoothA, width, height, radius);
    boxBlurPlane(second, smoothB, width, height, radius);
    target.resize(count);
    for (size_t index = 0; index < count; ++index)
        target[index] = smoothA[index] * source[index] + smoothB[index];
}

int effectsRadius(double base, double scale)
{
    double radius = base * (scale > 0 ? scale : 1);
    radius = std::clamp(radius, 1.0, 64.0);
    return int(std::lround(radius));
}

quint32 mix32(quint32 value)
{
    value ^= value >> 16;
    value *= 0x7feb352dU;
    value ^= value >> 15;
    value *= 0x846ca68bU;
    value ^= value >> 16;
    return value;
}

/// A value in −1…1 for a lattice point, fixed by the point and the seed.
float lattice(qint64 x, qint64 y, quint32 seed)
{
    const quint32 hashed = mix32(quint32(x) * 0x9E3779B1U ^ mix32(quint32(y) * 0x85EBCA77U ^ seed));
    return float(hashed & 0xFFFFU) / 65535.0f + float(hashed >> 16) / 65535.0f - 1.0f;
}

float grainField(double u, double v, double scale, quint32 seed)
{
    const double cellX = std::floor(u / scale), cellY = std::floor(v / scale);
    float tx = float(u / scale - cellX), ty = float(v / scale - cellY);
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    const qint64 ix = qint64(cellX), iy = qint64(cellY);
    const float n00 = lattice(ix, iy, seed), n10 = lattice(ix + 1, iy, seed);
    const float n01 = lattice(ix, iy + 1, seed), n11 = lattice(ix + 1, iy + 1, seed);
    const float top = n00 + (n10 - n00) * tx, bottom = n01 + (n11 - n01) * tx;
    // Blending neighbours narrows the spread; this restores roughly its original range.
    return (top + (bottom - top) * ty) * 1.6f;
}

/// The vignette's mask at a point: an ellipse fitted to the frame at Roundness 0, toward a rectangle
/// below it.
double vignetteMaskAt(double px, double py, double width, double height, double midpoint, double roundness,
                      double feather)
{
    const double nx = px / width * 2.0 - 1.0;
    const double ny = py / height * 2.0 - 1.0;
    const double square = std::max(std::abs(nx), std::abs(ny));
    const double circle = std::hypot(nx, ny) / std::sqrt(2.0);
    const double shape = (1.0 - roundness / 100.0) * 0.5;
    const double dist = circle + (square - circle) * shape;
    const double start = (midpoint / 100.0) * 0.85;
    double soft = feather / 100.0;
    if (soft < 0.05)
        soft = 0.05;
    const double t = clamp01((dist - start) / soft);
    return t * t * (3.0 - 2.0 * t);
}

/// The haze color: the mean of the brightest one percent of pixels by luminance.
void hazeColor(const QImage &pixels, double haze[3])
{
    double histogram[256] = { 0 };
    for (int y = 0; y < pixels.height(); ++y) {
        const quint8 *row = pixels.constScanLine(y);
        for (int x = 0; x < pixels.width(); ++x) {
            const quint8 *pixel = row + x * 4;
            if (pixel[3] == 0)
                continue;
            const double alpha = pixel[3];
            const double red = std::min(1.0, pixel[0] / alpha);
            const double green = std::min(1.0, pixel[1] / alpha);
            const double blue = std::min(1.0, pixel[2] / alpha);
            const int level = std::clamp(int(std::lround(rec709(red, green, blue) * 255.0)), 0, 255);
            histogram[level] += 1;
        }
    }
    double total = 0;
    for (double value : histogram)
        total += value;
    if (total <= 0) {
        haze[0] = haze[1] = haze[2] = 1;
        return;
    }
    double wanted = std::max(1.0, total * 0.01);
    int cutoff = 255;
    double counted = 0;
    for (int level = 255; level >= 0; --level) {
        counted += histogram[level];
        cutoff = level;
        if (counted >= wanted)
            break;
    }
    double sums[3] = { 0, 0, 0 };
    double seen = 0;
    for (int y = 0; y < pixels.height(); ++y) {
        const quint8 *row = pixels.constScanLine(y);
        for (int x = 0; x < pixels.width(); ++x) {
            const quint8 *pixel = row + x * 4;
            if (pixel[3] == 0)
                continue;
            const double alpha = pixel[3];
            const double red = std::min(1.0, pixel[0] / alpha);
            const double green = std::min(1.0, pixel[1] / alpha);
            const double blue = std::min(1.0, pixel[2] / alpha);
            const int level = std::clamp(int(std::lround(rec709(red, green, blue) * 255.0)), 0, 255);
            if (level < cutoff)
                continue;
            sums[0] += red;
            sums[1] += green;
            sums[2] += blue;
            seen += 1;
        }
    }
    for (int channel = 0; channel < 3; ++channel)
        haze[channel] = seen > 0 ? sums[channel] / seen : 1.0;
}

void applyDehaze(double *red, double *green, double *blue, double amount, const double haze[3])
{
    const double strength = amount / 100.0;
    double color[3] = { *red, *green, *blue };
    if (strength < 0) {
        const double veil = 0.3 * std::pow(-strength, 1.3);
        for (int channel = 0; channel < 3; ++channel)
            color[channel] = color[channel] * (1 - veil) + haze[channel] * veil;
    } else {
        double darkest = 1;
        for (int channel = 0; channel < 3; ++channel)
            darkest = std::min(darkest, color[channel] / std::max(haze[channel], 1e-3));
        const double transmission = std::max(0.5, 1 - 0.7 * strength * darkest);
        for (int channel = 0; channel < 3; ++channel)
            color[channel] = (color[channel] - haze[channel]) / transmission + haze[channel];
    }
    *red = clamp01(color[0]);
    *green = clamp01(color[1]);
    *blue = clamp01(color[2]);
}

} // namespace

bool rawEffectsActive(const RawEffectSettings &settings)
{
    return settings.texture != 0 || settings.clarity != 0 || settings.dehaze != 0 || settings.glow > 0
        || settings.vignette != 0 || settings.grainAmount > 0;
}

void applyRawEffects(QImage &pixels, const RawEffectSettings &settings)
{
    if (pixels.format() != QImage::Format_RGBA8888_Premultiplied || pixels.isNull())
        return;
    if (!rawEffectsActive(settings))
        return;
    const int width = pixels.width(), height = pixels.height();
    const size_t count = size_t(width) * size_t(height);
    const double side = double(std::max(width, height));

    // The luminance plane Texture, Clarity and Glow read, and what they read from it.
    std::vector<float> luma(count, 0.0f), fine, coarse, glowPlane;
    const bool wantsPlanes = settings.texture != 0 || settings.clarity != 0 || settings.glow > 0;
    if (wantsPlanes) {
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
        // Radii in proportion to the picture, as fitted to Photoshop on 1456-pixel-wide photos.
        if (settings.texture != 0)
            guidedFilterPlane(luma, fine, width, height, int(std::max(1.0, std::round(side * 8 / 1456))), 0.01f);
        if (settings.clarity != 0)
            guidedFilterPlane(luma, coarse, width, height, int(std::max(2.0, std::round(side * 32 / 1456))), 0.01f);
        if (settings.glow > 0) {
            const double spread = settings.glowSpread / 100.0;
            const double base = settings.glowStyle == 1 ? 2.0 : 5.0;
            const double widened = std::max(1.0, base * (1.0 + spread));
            const int radius = effectsRadius(widened, settings.scale);
            const float threshold = float(0.55 + 0.4 * (settings.glowRange / 100.0));
            float denominator = 1.0f - threshold;
            if (denominator < 0.05f)
                denominator = 0.05f;
            std::vector<float> source(count);
            for (size_t index = 0; index < count; ++index)
                source[index] = std::clamp((luma[index] - threshold) / denominator, 0.0f, 1.0f);
            boxBlurPlane(source, glowPlane, width, height, radius);
        }
    }

    double haze[3] = { 1, 1, 1 };
    if (settings.dehaze != 0)
        hazeColor(pixels, haze);
    const double warmth = settings.glowWarmth / 100.0;
    double glowRed, glowGreen, glowBlue, glowGain;
    if (settings.glowStyle == 2) {
        // Halation's fringe is red; warmth pushes it further that way.
        glowRed = 1;
        glowGreen = 0.35 - 0.3 * warmth;
        glowBlue = 0.2 - 0.2 * warmth;
        glowGain = 1;
    } else {
        glowRed = 0.75 + 0.25 * warmth;
        glowGreen = 0.6 + 0.2 * warmth;
        glowBlue = 0.75 - 0.6 * warmth;
        glowGain = settings.glowStyle == 1 ? 1.4 : 1;
    }

    for (int y = 0; y < height; ++y) {
        quint8 *row = pixels.scanLine(y);
        for (int x = 0; x < width; ++x) {
            quint8 *pixel = row + x * 4;
            const double alpha = pixel[3];
            if (alpha == 0)
                continue;
            const size_t index = size_t(y) * size_t(width) + size_t(x);
            double red = std::min(1.0, pixel[0] / alpha);
            double green = std::min(1.0, pixel[1] / alpha);
            double blue = std::min(1.0, pixel[2] / alpha);
            if (!fine.empty() || !coarse.empty()) {
                const double tone = rec709(red, green, blue);
                double detail = 0;
                if (!fine.empty())
                    detail += (settings.texture / 100.0) * (settings.texture > 0 ? 0.6 : 0.5) * (tone - fine[index]);
                if (!coarse.empty())
                    detail += (settings.clarity / 100.0) * (settings.clarity > 0 ? 0.85 : 0.5) * (tone - coarse[index]);
                if (detail != 0)
                    scaleLuminance(&red, &green, &blue, clamp01(tone + detail));
            }
            if (settings.dehaze != 0)
                applyDehaze(&red, &green, &blue, settings.dehaze, haze);
            if (!glowPlane.empty() && settings.glow > 0) {
                const double add = glowPlane[index] * (settings.glow / 100.0) * glowGain;
                red = clamp01(red + add * glowRed);
                green = clamp01(green + add * glowGreen);
                blue = clamp01(blue + add * glowBlue);
            }
            // The vignette, in whichever style it is set to.
            if (settings.vignette != 0) {
                const double mask = vignetteMaskAt(x + 0.5, y + 0.5, width, height, settings.vignetteMidpoint + 5.9,
                                                   std::min(100.0, 100.0 + settings.vignetteRoundness),
                                                   settings.vignetteFeather);
                const double effect = (settings.vignette / 100.0) * mask;
                if (settings.vignetteStyle == 0 && mask > 0) {
                    // Highlight Priority, in linear light: darkening is a gain eased off bright pixels,
                    // lightening blends toward white.
                    double linear[3] = { decodeSrgb(red), decodeSrgb(green), decodeSrgb(blue) };
                    const double bright = clamp01((rec709(red, green, blue) - 0.45) / 0.55);
                    if (settings.vignette < 0) {
                        const double ease = (1.0 - 0.3 * bright)
                            * (1.0 - (settings.vignetteHighlights / 100.0) * bright);
                        const double gain =
                            std::exp(-5.8 * std::pow(-settings.vignette / 100.0, 1.43) * mask * ease);
                        for (double &channel : linear)
                            channel *= gain;
                    } else {
                        const double amount = settings.vignette / 100.0;
                        const double toward = std::pow(amount, 0.85) * std::pow(mask, 1 + 1.5 * (1 - amount));
                        for (double &channel : linear)
                            channel += (1.0 - channel) * toward;
                    }
                    red = encodeSrgb(linear[0]);
                    green = encodeSrgb(linear[1]);
                    blue = encodeSrgb(linear[2]);
                } else if (effect < 0) {
                    const double factor = 1.0 + effect;
                    red *= factor;
                    green *= factor;
                    blue *= factor;
                } else if (effect > 0) {
                    red = red + (1.0 - red) * effect;
                    green = green + (1.0 - green) * effect;
                    blue = blue + (1.0 - blue) * effect;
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

    // The grain last, seeded so the pattern stays still while the panel is open.
    if (settings.grainAmount > 0) {
        const double size = settings.grainSize > 0 ? settings.grainSize : 1;
        const float strength = float(settings.grainAmount > 100 ? 1.0 : settings.grainAmount / 100.0) * 0.35f * 255.0f;
        const float rough = float(std::clamp(settings.grainRoughness, 0.0f, 100.0f) / 100.0f);
        const quint32 fineSeed = mix32(settings.grainSeed ^ 0xA511E9B3U);
        const double detailSize = std::max(0.5, size * 0.35);
        const double unitsPerPixel = settings.scale > 0 ? 1.0 / settings.scale : 1.0;
        for (int y = 0; y < height; ++y) {
            quint8 *row = pixels.scanLine(y);
            const double v = (double(y) + 0.5) * unitsPerPixel;
            for (int x = 0; x < width; ++x) {
                quint8 *pixel = row + x * 4;
                const quint8 alpha = pixel[3];
                if (alpha == 0)
                    continue;
                const double u = (double(x) + 0.5) * unitsPerPixel;
                const float smooth = grainField(u, v, size, settings.grainSeed);
                const float fineNoise = grainField(u, v, detailSize, fineSeed);
                const float noise = smooth + (fineNoise - smooth) * rough;
                const float unpremultiply = alpha == 255 ? 1.0f : 255.0f / float(alpha);
                const float red = pixel[0] * unpremultiply, green = pixel[1] * unpremultiply,
                            blue = pixel[2] * unpremultiply;
                const float level = std::min(1.0f, (0.2126f * red + 0.7152f * green + 0.0722f * blue) / 255.0f);
                // Film grain shows most in the midtones.
                const float delta = noise * strength * (0.4f + 2.4f * level * (1.0f - level));
                const float coverage = float(alpha) / 255.0f;
                const auto clamp255 = [](float value) { return value < 0 ? 0.0f : value > 255.0f ? 255.0f : value; };
                pixel[0] = quint8(clamp255(red + delta) * coverage + 0.5f);
                pixel[1] = quint8(clamp255(green + delta) * coverage + 0.5f);
                pixel[2] = quint8(clamp255(blue + delta) * coverage + 0.5f);
            }
        }
    }
}

} // namespace comp
