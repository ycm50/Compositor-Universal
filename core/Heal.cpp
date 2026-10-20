#include "Heal.h"

#include "kernels/HealPixels.h"
#include "kernels/PatchPixels.h"

#include <cstring>
#include <vector>

namespace comp {
namespace {

QImage asPremultiplied(const QImage &image)
{
    if (image.format() == QImage::Format_RGBA8888_Premultiplied)
        return image;
    return image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
}

/// The kernels take no stride for the mask, so it travels packed.
std::vector<uint8_t> packedMask(const QImage &coverage, QSize size)
{
    std::vector<uint8_t> packed(size_t(size.width()) * size_t(size.height()), 0);
    if (coverage.isNull())
        return packed;
    const QImage gray = coverage.format() == QImage::Format_Grayscale8
        ? coverage
        : coverage.convertToFormat(QImage::Format_Grayscale8);
    if (gray.size() != size)
        return packed;
    for (int y = 0; y < size.height(); ++y)
        std::memcpy(packed.data() + size_t(y) * size_t(size.width()), gray.constScanLine(y), size_t(size.width()));
    return packed;
}

} // namespace

bool spotHeal(QImage &pixels, const QImage &coverage, double opacity, HealMode mode, quint32 seed, QString *reason)
{
    if (pixels.isNull()) {
        if (reason)
            *reason = QStringLiteral("There are no pixels to heal.");
        return false;
    }
    if (coverage.isNull()) {
        if (reason)
            *reason = QStringLiteral("Nothing is marked to heal.");
        return false;
    }
    if (pixels.format() != QImage::Format_RGBA8888_Premultiplied)
        pixels = asPremultiplied(pixels);

    const std::vector<uint8_t> mask = packedMask(coverage, pixels.size());
    const int result = spot_heal(reinterpret_cast<uint8_t *>(pixels.bits()), mask.data(), size_t(pixels.width()),
                                 size_t(pixels.height()), size_t(pixels.bytesPerLine()),
                                 float(qBound(0.0, opacity, 1.0)), int(mode), seed);
    if (result != 0) {
        if (reason)
            *reason = QStringLiteral("The heal ran out of memory.");
        return false;
    }
    return true;
}

bool contentAwareFill(QImage &pixels, const QImage &coverage, quint32 seed, QString *reason)
{
    if (pixels.isNull() || coverage.isNull()) {
        if (reason)
            *reason = QStringLiteral("Nothing to fill.");
        return false;
    }
    if (pixels.format() != QImage::Format_RGBA8888_Premultiplied)
        pixels = asPremultiplied(pixels);

    const std::vector<uint8_t> mask = packedMask(coverage, pixels.size());
    const int result = patch_fill(reinterpret_cast<uint8_t *>(pixels.bits()), size_t(pixels.bytesPerLine()),
                                  mask.data(), size_t(pixels.width()), pixels.width(), pixels.height(), seed);
    if (result != 1) {
        if (reason)
            *reason = result == 0 ? QStringLiteral("There is no image around the hole to fill it from.")
                                  : QStringLiteral("The fill ran out of memory.");
        return false;
    }
    return true;
}

} // namespace comp
