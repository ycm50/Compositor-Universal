#include "PixelFilters.h"

#include "kernels/NoisePixels.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace comp {
namespace {

struct Plane {
    std::vector<float> values;
    float &at(int x, int y, int width) { return values[size_t(y) * size_t(width) + size_t(x)]; }
    float at(int x, int y, int width) const { return values[size_t(y) * size_t(width) + size_t(x)]; }
};

/// One axis of a separable Gaussian: the kernel's weights and how far it reaches.
std::vector<float> gaussianKernel(double sigma, int &radius)
{
    radius = std::max(1, int(std::ceil(sigma * 3.0)));
    std::vector<float> kernel(size_t(radius) * 2 + 1);
    const double twoSigmaSquared = 2.0 * sigma * sigma;
    double total = 0;
    for (int offset = -radius; offset <= radius; ++offset) {
        const double weight = std::exp(-(offset * offset) / twoSigmaSquared);
        kernel[size_t(offset + radius)] = float(weight);
        total += weight;
    }
    for (float &weight : kernel)
        weight = float(weight / total);
    return kernel;
}

} // namespace

void gaussianBlur(QImage &image, double sigma)
{
    if (sigma < 0.05)
        return;
    if (image.format() == QImage::Format_ARGB32_Premultiplied)
        image = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (image.format() != QImage::Format_RGBA8888_Premultiplied)
        return;
    const int width = image.width(), height = image.height();
    if (width <= 0 || height <= 0)
        return;

    int radius = 1;
    const std::vector<float> kernel = gaussianKernel(sigma, radius);
    std::vector<Plane> planes(4);
    for (Plane &plane : planes)
        plane.values.resize(size_t(width) * size_t(height));

    for (int y = 0; y < height; ++y) {
        const uchar *line = image.constScanLine(y);
        for (int x = 0; x < width; ++x) {
            for (int channel = 0; channel < 4; ++channel)
                planes[size_t(channel)].at(x, y, width) = line[x * 4 + channel];
        }
    }

    std::vector<Plane> horizontal(4);
    for (Plane &plane : horizontal)
        plane.values.resize(size_t(width) * size_t(height));
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            for (int channel = 0; channel < 4; ++channel) {
                const Plane &source = planes[size_t(channel)];
                float sum = 0;
                for (int offset = -radius; offset <= radius; ++offset) {
                    const int sample = std::clamp(x + offset, 0, width - 1);
                    sum += source.at(sample, y, width) * kernel[size_t(offset + radius)];
                }
                horizontal[size_t(channel)].at(x, y, width) = sum;
            }
        }
    }

    for (int y = 0; y < height; ++y) {
        uchar *line = image.scanLine(y);
        for (int x = 0; x < width; ++x) {
            for (int channel = 0; channel < 4; ++channel) {
                const Plane &source = horizontal[size_t(channel)];
                float sum = 0;
                for (int offset = -radius; offset <= radius; ++offset) {
                    const int sample = std::clamp(y + offset, 0, height - 1);
                    sum += source.at(x, sample, width) * kernel[size_t(offset + radius)];
                }
                line[x * 4 + channel] = uchar(std::clamp(sum + 0.5f, 0.0f, 255.0f));
            }
        }
    }
}

void motionBlur(QImage &image, double angleDegrees, double distance)
{
    if (distance < 1.0)
        return;
    if (image.format() == QImage::Format_ARGB32_Premultiplied)
        image = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (image.format() != QImage::Format_RGBA8888_Premultiplied)
        return;
    const int width = image.width(), height = image.height();
    if (width <= 0 || height <= 0)
        return;

    const double radians = angleDegrees * 3.14159265358979323846 / 180.0;
    const double dx = std::cos(radians), dy = std::sin(radians);
    const int steps = std::max(2, int(std::ceil(distance)) + 1);
    const double half = distance / 2.0;

    std::vector<float> source(size_t(width) * size_t(height) * 4);
    for (int y = 0; y < height; ++y) {
        const uchar *line = image.constScanLine(y);
        std::copy(line, line + width * 4, source.begin() + ptrdiff_t(size_t(y) * size_t(width) * 4));
    }

    const auto sample = [&](int x, int y, int channel) {
        const int sx = std::clamp(x, 0, width - 1), sy = std::clamp(y, 0, height - 1);
        return source[(size_t(sy) * size_t(width) + size_t(sx)) * 4 + size_t(channel)];
    };

    for (int y = 0; y < height; ++y) {
        uchar *line = image.scanLine(y);
        for (int x = 0; x < width; ++x) {
            for (int channel = 0; channel < 4; ++channel) {
                float sum = 0;
                for (int step = 0; step < steps; ++step) {
                    const double t = double(step) / double(steps - 1) * 2.0 - 1.0; // -1…1
                    const int sx = int(std::lround(x + dx * t * half));
                    const int sy = int(std::lround(y + dy * t * half));
                    sum += sample(sx, sy, channel);
                }
                line[x * 4 + channel] = uchar(std::clamp(sum / float(steps) + 0.5f, 0.0f, 255.0f));
            }
        }
    }
}

void gaussianBlurDeep(QImage &deep, double sigma)
{
    if (sigma < 0.05)
        return;
    if (deep.format() != QImage::Format_RGBA64_Premultiplied)
        deep = deep.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    const int width = deep.width(), height = deep.height();
    if (width <= 0 || height <= 0)
        return;

    int radius = 1;
    const std::vector<float> kernel = gaussianKernel(sigma, radius);
    std::vector<Plane> planes(4);
    for (Plane &plane : planes)
        plane.values.resize(size_t(width) * size_t(height));
    for (int y = 0; y < height; ++y) {
        const auto *line = reinterpret_cast<const quint16 *>(deep.constScanLine(y));
        for (int x = 0; x < width; ++x) {
            for (int channel = 0; channel < 4; ++channel)
                planes[size_t(channel)].at(x, y, width) = line[x * 4 + channel];
        }
    }

    std::vector<Plane> horizontal(4);
    for (Plane &plane : horizontal)
        plane.values.resize(size_t(width) * size_t(height));
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            for (int channel = 0; channel < 4; ++channel) {
                const Plane &source = planes[size_t(channel)];
                float sum = 0;
                for (int offset = -radius; offset <= radius; ++offset) {
                    const int sample = std::clamp(x + offset, 0, width - 1);
                    sum += source.at(sample, y, width) * kernel[size_t(offset + radius)];
                }
                horizontal[size_t(channel)].at(x, y, width) = sum;
            }
        }
    }

    for (int y = 0; y < height; ++y) {
        auto *line = reinterpret_cast<quint16 *>(deep.scanLine(y));
        for (int x = 0; x < width; ++x) {
            for (int channel = 0; channel < 4; ++channel) {
                const Plane &source = horizontal[size_t(channel)];
                float sum = 0;
                for (int offset = -radius; offset <= radius; ++offset) {
                    const int sample = std::clamp(y + offset, 0, height - 1);
                    sum += source.at(x, sample, width) * kernel[size_t(offset + radius)];
                }
                line[x * 4 + channel] = quint16(std::clamp(sum + 0.5f, 0.0f, 65535.0f));
            }
        }
    }
}

void motionBlurDeep(QImage &deep, double angleDegrees, double distance)
{
    if (distance < 1.0)
        return;
    if (deep.format() != QImage::Format_RGBA64_Premultiplied)
        deep = deep.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    const int width = deep.width(), height = deep.height();
    if (width <= 0 || height <= 0)
        return;

    const double radians = angleDegrees * 3.14159265358979323846 / 180.0;
    const double dx = std::cos(radians), dy = std::sin(radians);
    const int steps = std::max(2, int(std::ceil(distance)) + 1);
    const double half = distance / 2.0;

    std::vector<float> source(size_t(width) * size_t(height) * 4);
    for (int y = 0; y < height; ++y) {
        const auto *line = reinterpret_cast<const quint16 *>(deep.constScanLine(y));
        for (int i = 0; i < width * 4; ++i)
            source[size_t(y) * size_t(width) * 4 + size_t(i)] = line[i];
    }
    const auto sample = [&](int x, int y, int channel) {
        const int sx = std::clamp(x, 0, width - 1), sy = std::clamp(y, 0, height - 1);
        return source[(size_t(sy) * size_t(width) + size_t(sx)) * 4 + size_t(channel)];
    };

    for (int y = 0; y < height; ++y) {
        auto *line = reinterpret_cast<quint16 *>(deep.scanLine(y));
        for (int x = 0; x < width; ++x) {
            for (int channel = 0; channel < 4; ++channel) {
                float sum = 0;
                for (int step = 0; step < steps; ++step) {
                    const double t = double(step) / double(steps - 1) * 2.0 - 1.0; // -1…1
                    sum += sample(int(std::lround(x + dx * t * half)), int(std::lround(y + dy * t * half)), channel);
                }
                line[x * 4 + channel] = quint16(std::clamp(sum / float(steps) + 0.5f, 0.0f, 65535.0f));
            }
        }
    }
}
void addNoiseDeep(QImage &deep, double amount, bool gaussian, bool monochromatic, uint32_t seed,
                  qint64 originX, qint64 originY)
{
    if (amount <= 0)
        return;
    if (deep.format() != QImage::Format_RGBA64_Premultiplied)
        deep = deep.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    noise_add_at_deep(reinterpret_cast<uint16_t *>(deep.bits()), size_t(deep.width()), size_t(deep.height()),
                      size_t(deep.bytesPerLine()), float(amount), gaussian ? 1 : 0, monochromatic ? 1 : 0, seed,
                      originX, originY);
}
void addNoise(QImage &image, double amount, bool gaussian, bool monochromatic, uint32_t seed,
              qint64 originX, qint64 originY)
{
    if (amount <= 0)
        return;
    if (image.format() == QImage::Format_ARGB32_Premultiplied)
        image = image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (image.format() != QImage::Format_RGBA8888_Premultiplied)
        return;
    noise_add_at(image.bits(), size_t(image.width()), size_t(image.height()), size_t(image.bytesPerLine()),
                 float(amount), gaussian ? 1 : 0, monochromatic ? 1 : 0, seed, originX, originY);
}

} // namespace comp
