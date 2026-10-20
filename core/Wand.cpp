#include "Wand.h"

#include "Surface.h"
#include "kernels/WandPixels.h"

#include <QPolygonF>

#include <cstdlib>
#include <cstring>
#include <vector>

namespace comp {
namespace {

/// The kernel wants premultiplied RGBA in the documented byte order.
QImage asWandInput(const QImage &image)
{
    if (image.format() == QImage::Format_RGBA8888_Premultiplied)
        return image;
    if (image.format() == QImage::Format_RGBA8888)
        return image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    if (image.format() == QImage::Format_ARGB32_Premultiplied)
        return image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    return image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
}

/// The wand kernels take no stride for the mask: it must be width * height bytes, packed, so a
/// padded QImage row (Grayscale8 rounds to 4 bytes) cannot be handed over directly.
QImage packedToMask(const std::vector<uint8_t> &packed, QSize size)
{
    QImage mask(size, QImage::Format_Grayscale8);
    for (int y = 0; y < size.height(); ++y) {
        std::memcpy(mask.scanLine(y), packed.data() + size_t(y) * size_t(size.width()), size_t(size.width()));
    }
    return mask;
}
} // namespace

QImage colorRangeMask(const QImage &premultiplied, const QVector<QColor> &include,
                      const QVector<QColor> &exclude, int fuzziness, bool invert)
{
    QImage input = asWandInput(premultiplied);
    if (input.isNull())
        return {};

    QByteArray included;
    included.reserve(include.size() * 3);
    for (const QColor &color : include) {
        included.append(char(color.red()));
        included.append(char(color.green()));
        included.append(char(color.blue()));
    }
    QByteArray excluded;
    excluded.reserve(exclude.size() * 3);
    for (const QColor &color : exclude) {
        excluded.append(char(color.red()));
        excluded.append(char(color.green()));
        excluded.append(char(color.blue()));
    }

    std::vector<uint8_t> packed(size_t(input.width()) * size_t(input.height()), 0);
    color_range_mask(reinterpret_cast<const uint8_t *>(input.constBits()), size_t(input.width()),
                     size_t(input.height()), size_t(input.bytesPerLine()),
                     reinterpret_cast<const uint8_t *>(included.constData()), int(include.size()),
                     reinterpret_cast<const uint8_t *>(excluded.constData()), int(exclude.size()),
                     qBound(0, fuzziness, 255), invert ? 1 : 0, packed.data());
    return packedToMask(packed, input.size());
}

QVector<QPolygonF> outlineLoops(const QImage &coverage, bool *tooDetailed)
{
    if (tooDetailed)
        *tooDetailed = false;
    if (coverage.isNull())
        return {};
    const QImage mask = coverage.format() == QImage::Format_Grayscale8
        ? coverage
        : coverage.convertToFormat(QImage::Format_Grayscale8);

    int32_t *points = nullptr;
    int32_t *loops = nullptr;
    size_t pointCount = 0;
    size_t loopCount = 0;
    std::vector<uint8_t> packed(size_t(mask.width()) * size_t(mask.height()), 0);
    for (int y = 0; y < mask.height(); ++y)
        std::memcpy(packed.data() + size_t(y) * size_t(mask.width()), mask.constScanLine(y), size_t(mask.width()));
    const int result = wand_trace(packed.data(), size_t(mask.width()), size_t(mask.height()), &points, &pointCount,
                                  &loops, &loopCount);
    if (result != 0) {
        if (tooDetailed && result == -2)
            *tooDetailed = true;
        std::free(points);
        std::free(loops);
        return {};
    }

    QVector<QPolygonF> result_loops;
    result_loops.reserve(int(loopCount));
    size_t at = 0;
    for (size_t loop = 0; loop < loopCount; ++loop) {
        const int corners = int(loops[loop]);
        QPolygonF polygon;
        polygon.reserve(corners);
        for (int corner = 0; corner < corners; ++corner, ++at)
            polygon << QPointF(double(points[at * 2]), double(points[at * 2 + 1]));
        result_loops.push_back(polygon);
    }
    std::free(points);
    std::free(loops);
    return result_loops;
}

Selection wandSelection(const QImage &premultiplied, QPoint seed, int tolerance, int radius, bool contiguous)
{
    QImage input = asWandInput(premultiplied);
    if (input.isNull() || seed.x() < 0 || seed.y() < 0 || seed.x() >= input.width()
        || seed.y() >= input.height()) {
        return Selection::none();
    }

    std::vector<uint8_t> packed(size_t(input.width()) * size_t(input.height()), 0);
    wand_mask(reinterpret_cast<const uint8_t *>(input.constBits()), size_t(input.width()), size_t(input.height()),
              size_t(input.bytesPerLine()), size_t(seed.x()), size_t(seed.y()), size_t(std::max(0, radius)),
              qBound(0, tolerance, 255), contiguous ? 1 : 0, packed.data());
    return Selection::fromCoverage(packedToMask(packed, input.size()));
}

} // namespace comp
