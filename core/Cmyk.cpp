#include "Cmyk.h"

#include <QFile>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace comp {
namespace {

void put16(std::vector<uchar> &out, quint16 value)
{
    out.push_back(uchar(value & 0xFF));
    out.push_back(uchar((value >> 8) & 0xFF));
}

void put32(std::vector<uchar> &out, quint32 value)
{
    out.push_back(uchar(value & 0xFF));
    out.push_back(uchar((value >> 8) & 0xFF));
    out.push_back(uchar((value >> 16) & 0xFF));
    out.push_back(uchar((value >> 24) & 0xFF));
}

/// One CMYK sample from straight RGB: K is the least ink, and each of C/M/Y is that channel's
/// remaining ink over K. Alpha is composited onto white first, since CMYK has no transparency.
void toCmyk(uchar red, uchar green, uchar blue, uchar alpha, uchar out[4])
{
    const double a = alpha / 255.0;
    const double r = (red * a + 255.0 * (1.0 - a)) / 255.0;
    const double g = (green * a + 255.0 * (1.0 - a)) / 255.0;
    const double b = (blue * a + 255.0 * (1.0 - a)) / 255.0;
    const double k = 1.0 - std::max({r, g, b});
    if (k >= 1.0) {
        out[0] = out[1] = out[2] = 0;
        out[3] = 255;
        return;
    }
    const double scale = 1.0 / (1.0 - k);
    out[0] = uchar(std::lround((1.0 - r - k) * scale * 255.0));
    out[1] = uchar(std::lround((1.0 - g - k) * scale * 255.0));
    out[2] = uchar(std::lround((1.0 - b - k) * scale * 255.0));
    out[3] = uchar(std::lround(k * 255.0));
}

} // namespace

bool writeCmykTiff(const QImage &straight, const QString &path, QString *reason)
{
    if (straight.isNull()) {
        if (reason)
            *reason = QStringLiteral("There is nothing to write.");
        return false;
    }
    const QImage source = straight.format() == QImage::Format_RGBA8888
        ? straight
        : straight.convertToFormat(QImage::Format_RGBA8888);
    const quint32 width = quint32(source.width());
    const quint32 height = quint32(source.height());

    // The pixels: four 8-bit channels a pixel, one strip.
    std::vector<uchar> pixels;
    pixels.reserve(size_t(width) * size_t(height) * 4);
    for (quint32 y = 0; y < height; ++y) {
        const uchar *line = source.constScanLine(int(y));
        for (quint32 x = 0; x < width; ++x) {
            uchar cmyk[4];
            toCmyk(line[x * 4 + 0], line[x * 4 + 1], line[x * 4 + 2], line[x * 4 + 3], cmyk);
            pixels.insert(pixels.end(), cmyk, cmyk + 4);
        }
    }

    // The TIFF: header, the tag table, the out-of-line values, then the strip.
    const quint32 stripOffset = 8;
    const quint16 tagCount = 13;
    const quint32 ifdSize = 2 + quint32(tagCount) * 12 + 4;
    const quint32 ifdOffset = stripOffset + quint32(pixels.size());
    quint32 extraOffset = ifdOffset + ifdSize;

    std::vector<uchar> out;
    out.reserve(size_t(ifdOffset) + size_t(ifdSize) + 64);
    // A little-endian TIFF.
    out.push_back('I');
    out.push_back('I');
    put16(out, 42);
    put32(out, ifdOffset);
    out.insert(out.end(), pixels.begin(), pixels.end());

    put16(out, tagCount);
    const auto tag = [&out](quint16 id, quint16 type, quint32 count, quint32 value) {
        put16(out, id);
        put16(out, type);
        put32(out, count);
        put32(out, value);
    };
    // 256 width, 257 height, 258 bits per sample (out of line), 259 = no compression,
    // 262 = 5 (CMYK), 273 strip offsets, 277 samples per pixel, 278 rows per strip,
    // 279 strip byte counts, 284 = 1 (chunky), 332 = 1 (CMYK ink set), 282/283 resolution.
    tag(256, 4, 1, width);
    tag(257, 4, 1, height);
    const quint32 bitsOffset = extraOffset;
    extraOffset += 8;
    tag(258, 3, 4, bitsOffset);
    tag(259, 3, 1, 1);
    tag(262, 3, 1, 5);
    tag(273, 4, 1, stripOffset);
    tag(277, 3, 1, 4);
    tag(278, 4, 1, height);
    tag(279, 4, 1, quint32(pixels.size()));
    const quint32 resolutionOffset = extraOffset;
    extraOffset += 16;
    tag(282, 5, 1, resolutionOffset);      // XResolution
    tag(283, 5, 1, resolutionOffset + 8);  // YResolution
    tag(284, 3, 1, 1);
    tag(332, 3, 1, 1);                     // InkSet: CMYK
    put32(out, 0); // no more directories

    // Out-of-line values: four 8-bit samples, then two 72-dpi rationals.
    put16(out, 8);
    put16(out, 8);
    put16(out, 8);
    put16(out, 8);
    put32(out, 72);
    put32(out, 1);
    put32(out, 72);
    put32(out, 1);

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (reason)
            *reason = QStringLiteral("The file could not be opened for writing.");
        return false;
    }
    file.write(reinterpret_cast<const char *>(out.data()), qint64(out.size()));
    file.close();
    return true;
}

} // namespace comp
