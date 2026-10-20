#include "Exr.h"

#include "kernels/DeepPixels.h"

#include <QFile>
#include <QDataStream>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace comp {
namespace {

constexpr quint32 kMagic = 0x01312F76u;

/// IEEE 754 half precision from a 32-bit float, rounded to nearest even. Colors are 0…1 for an
/// eight-bit source, so the subnormal range only matters for near-black.
quint16 toHalf(float value)
{
    quint32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const quint32 sign = (bits >> 16) & 0x8000u;
    int exponent = int((bits >> 23) & 0xFF) - 127;
    quint32 mantissa = bits & 0x7FFFFFu;

    if (((bits >> 23) & 0xFF) == 0xFF) // infinity or NaN
        return quint16(sign | 0x7C00u);
    if (exponent > 15) // too large for half
        return quint16(sign | 0x7C00u);
    if (exponent < -24) // rounds to zero
        return quint16(sign);

    if (exponent < -14) {
        const quint32 shifted = (mantissa | 0x800000u) >> (quint32)(-exponent - 14);
        quint32 rounded = (shifted + 0x1000u) >> 13;
        if (rounded > 0x3FFu)
            rounded = 0x3FFu;
        return quint16(sign | rounded);
    }

    quint32 rounded = (mantissa + 0x1000u) >> 13;
    if (rounded == 0x400u) {
        rounded = 0;
        ++exponent;
        if (exponent > 15)
            return quint16(sign | 0x7C00u);
    }
    return quint16(sign | quint32((exponent + 15) << 10) | rounded);
}

void writeString(QDataStream &stream, const char *text)
{
    while (*text != '\0')
        stream << quint8(*text++);
    stream << quint8(0);
}

void writeAttribute(QDataStream &stream, const char *name, const char *type, const QByteArray &payload)
{
    writeString(stream, name);
    writeString(stream, type);
    stream << qint32(payload.size());
    for (const char byte : payload)
        stream << quint8(byte);
}

/// Writes half-float RGBA at `Format_RGBA16FPx4_Premultiplied`, one uncompressed scanline a block.
bool writeHalfImage(const QImage &half, const QString &path, QString *reason)
{
    const int width = half.width();
    const int height = half.height();
    if (width <= 0 || height <= 0) {
        if (reason)
            *reason = QStringLiteral("There is nothing to write.");
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (reason)
            *reason = QStringLiteral("The file could not be opened for writing.");
        return false;
    }
    QDataStream stream(&file);
    stream.setByteOrder(QDataStream::LittleEndian);

    stream << kMagic << quint32(2);

    // channels: A, B, G, R (the spec wants them sorted), pixel type 1 is half.
    QByteArray channels;
    {
        QDataStream channelStream(&channels, QIODevice::WriteOnly);
        channelStream.setByteOrder(QDataStream::LittleEndian);
        for (const char *name : {"A", "B", "G", "R"}) {
            while (*name != '\0')
                channelStream << quint8(*name++);
            channelStream << quint8(0);
            channelStream << qint32(1);          // HALF
            channelStream << quint8(0);          // pLinear
            channelStream << quint8(0) << quint8(0) << quint8(0);
            channelStream << qint32(1) << qint32(1);
        }
        channelStream << quint8(0); // the list ends with an empty channel name
    }
    writeAttribute(stream, "channels", "chlist", channels);
    writeAttribute(stream, "compression", "compression", QByteArray(1, '\0'));

    QByteArray box;
    {
        QDataStream boxStream(&box, QIODevice::WriteOnly);
        boxStream.setByteOrder(QDataStream::LittleEndian);
        boxStream << qint32(0) << qint32(0) << qint32(width - 1) << qint32(height - 1);
    }
    writeAttribute(stream, "dataWindow", "box2i", box);
    writeAttribute(stream, "displayWindow", "box2i", box);
    writeAttribute(stream, "lineOrder", "lineOrder", QByteArray(1, '\0'));

    QByteArray aspect;
    {
        QDataStream aspectStream(&aspect, QIODevice::WriteOnly);
        aspectStream.setByteOrder(QDataStream::LittleEndian);
        aspectStream << float(1.0f);
    }
    writeAttribute(stream, "pixelAspectRatio", "float", aspect);

    QByteArray windowCentre;
    {
        QDataStream centreStream(&windowCentre, QIODevice::WriteOnly);
        centreStream.setByteOrder(QDataStream::LittleEndian);
        centreStream << float(0.0f) << float(0.0f);
    }
    writeAttribute(stream, "screenWindowCenter", "v2f", windowCentre);

    QByteArray windowWidth;
    {
        QDataStream widthStream(&windowWidth, QIODevice::WriteOnly);
        widthStream.setByteOrder(QDataStream::LittleEndian);
        widthStream << float(1.0f);
    }
    writeAttribute(stream, "screenWindowWidth", "float", windowWidth);

    stream << quint8(0); // end of the header

    const qint64 tableStart = file.pos();
    const qint64 dataStart = tableStart + qint64(height) * 8;
    const qint64 rowBytes = qint64(width) * 4 * 2 + 8;
    for (int y = 0; y < height; ++y)
        stream << quint64(dataStart + qint64(y) * rowBytes);

    // The pixels, one row per block, channels in the header's order (A, B, G, R).
    const int order[4] = { 3, 2, 1, 0 };
    for (int y = 0; y < height; ++y) {
        const auto *line = reinterpret_cast<const quint16 *>(half.constScanLine(y));
        stream << qint32(y) << qint32(width * 4 * 2);
        for (const int channel : order) {
            for (int x = 0; x < width; ++x)
                stream << quint16(line[x * 4 + channel]);
        }
    }
    file.close();
    return true;
}

/// Reads little-endian values out of a byte array, without assuming anything about alignment.
struct Cursor {
    const QByteArray &bytes;
    qsizetype at = 0;

    bool need(qsizetype count) const { return at >= 0 && at + count <= bytes.size(); }
    quint32 u32()
    {
        if (!need(4))
            return 0;
        const auto *p = reinterpret_cast<const uchar *>(bytes.constData() + at);
        at += 4;
        return quint32(p[0]) | (quint32(p[1]) << 8) | (quint32(p[2]) << 16) | (quint32(p[3]) << 24);
    }
    qint32 i32() { return qint32(u32()); }
    quint64 u64()
    {
        const quint64 low = u32();
        return low | (quint64(u32()) << 32);
    }
    quint8 u8()
    {
        if (!need(1))
            return 0;
        return quint8(bytes.at(at++));
    }
    /// A null-terminated string; `ok` says whether it was terminated at all.
    QByteArray text(bool *ok = nullptr)
    {
        QByteArray out;
        while (at < bytes.size()) {
            const char byte = bytes.at(at++);
            if (byte == '\0') {
                if (ok)
                    *ok = true;
                return out;
            }
            out.append(byte);
        }
        if (ok)
            *ok = false;
        return out;
    }
};

} // namespace

bool looksLikeExr(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray head = file.read(4);
    if (head.size() < 4)
        return false;
    const auto *p = reinterpret_cast<const uchar *>(head.constData());
    const quint32 magic = quint32(p[0]) | (quint32(p[1]) << 8) | (quint32(p[2]) << 16) | (quint32(p[3]) << 24);
    return magic == kMagic;
}

std::optional<ExrImage> readExr(const QString &path, QString *reason)
{
    const auto fail = [reason](const QString &message) -> std::optional<ExrImage> {
        if (reason)
            *reason = message;
        return std::nullopt;
    };
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("That file could not be read."));
    const QByteArray bytes = file.readAll();
    Cursor cursor{ bytes };

    if (cursor.u32() != kMagic)
        return fail(QStringLiteral("That file is not an OpenEXR image."));
    const quint32 version = cursor.u32();
    if ((version & 0xFFu) != 2)
        return fail(QStringLiteral("Only version 2 EXR files are read."));

    // The header: attributes until an empty name.
    struct Channel {
        QByteArray name;
        int type = 1; // 0 uint, 1 half, 2 float
    };
    QVector<Channel> channels;
    int compression = 0;
    int width = 0;
    int height = 0;
    while (true) {
        bool terminated = false;
        const QByteArray name = cursor.text(&terminated);
        if (!terminated)
            return fail(QStringLiteral("That EXR ends inside its header."));
        if (name.isEmpty())
            break;
        const QByteArray type = cursor.text();
        const qint32 size = cursor.i32();
        if (size < 0 || !cursor.need(size))
            return fail(QStringLiteral("That EXR has a damaged header."));
        const qsizetype payloadAt = cursor.at;
        if (name == QByteArrayLiteral("channels")) {
            Cursor list{ bytes };
            list.at = payloadAt;
            while (true) {
                bool channelTerminated = false;
                const QByteArray channelName = list.text(&channelTerminated);
                if (!channelTerminated || channelName.isEmpty())
                    break;
                Channel channel;
                channel.name = channelName;
                channel.type = int(list.i32());
                list.u8();                       // pLinear
                list.u8(); list.u8(); list.u8(); // reserved
                list.i32();                      // xSampling
                list.i32();                      // ySampling
                channels.push_back(channel);
            }
        } else if (name == QByteArrayLiteral("compression")) {
            Cursor value{ bytes };
            value.at = payloadAt;
            compression = int(value.u8());
        } else if (name == QByteArrayLiteral("dataWindow")) {
            Cursor value{ bytes };
            value.at = payloadAt;
            const int xMin = value.i32(), yMin = value.i32(), xMax = value.i32(), yMax = value.i32();
            width = xMax - xMin + 1;
            height = yMax - yMin + 1;
        }
        cursor.at = payloadAt + size;
    }
    if (width <= 0 || height <= 0)
        return fail(QStringLiteral("That EXR has no image window this build can read."));
    if (channels.isEmpty())
        return fail(QStringLiteral("That EXR holds no channels."));
    if (compression != 0)
        return fail(QStringLiteral("That EXR is compressed; only uncompressed files are read yet."));

    // One offset per scanline when uncompressed. The header's closing byte was read as the empty
    // attribute name that ended the loop above, so the cursor is already past it.
    QVector<quint64> offsets;
    offsets.reserve(height);
    for (int y = 0; y < height; ++y)
        offsets.push_back(cursor.u64());

    // Where each of R, G, B and A sits in the plane list, or -1 when the file does not carry it.
    const auto channelIndex = [&channels](char letter) {
        for (int i = 0; i < channels.size(); ++i) {
            if (channels[i].name.size() == 1 && channels[i].name.at(0) == letter)
                return i;
        }
        return -1;
    };
    const int redAt = channelIndex('R'), greenAt = channelIndex('G'), blueAt = channelIndex('B');
    const int alphaAt = channelIndex('A');

    // The pixels are written straight into the image that is returned: handing the same picture to a
    // second QImage first would share its buffer, and the first write would detach the two.
    ExrImage image;
    image.pixels = QImage(width, height, QImage::Format_RGBA16FPx4_Premultiplied);
    if (image.pixels.isNull())
        return fail(QStringLiteral("That EXR is too large to read."));
    QImage &result = image.pixels;

    for (int y = 0; y < height; ++y) {
        Cursor block{ bytes };
        block.at = qsizetype(offsets.at(y));
        block.i32(); // the block's y
        block.i32(); // how many bytes the block holds
        qsizetype planeAt = block.at;
        auto *out = reinterpret_cast<quint16 *>(result.scanLine(y));
        for (int channel = 0; channel < channels.size(); ++channel) {
            const int stride = channels[channel].type == 1 ? 2 : 4;
            const qsizetype planeSize = qsizetype(width) * stride;
            if (planeAt + planeSize > bytes.size())
                return fail(QStringLiteral("That EXR ends inside its pixels."));
            const int target = channel == redAt ? 0 : channel == greenAt ? 1 : channel == blueAt ? 2
                : channel == alphaAt ? 3 : -1;
            if (target >= 0) {
                for (int x = 0; x < width; ++x) {
                    const auto *source = reinterpret_cast<const uchar *>(bytes.constData()) + planeAt + x * stride;
                    float value = 0.0f;
                    if (channels[channel].type == 1) {
                        const quint16 bits = quint16(source[0]) | quint16(quint16(source[1]) << 8);
                        value = deep_half_value(bits);
                    } else {
                        const quint32 bits = quint32(source[0]) | (quint32(source[1]) << 8)
                            | (quint32(source[2]) << 16) | (quint32(source[3]) << 24);
                        if (channels[channel].type == 2) {
                            std::memcpy(&value, &bits, sizeof(value));
                        } else {
                            value = float(bits);
                        }
                    }
                    out[x * 4 + target] = deep_half_bits(value);
                    if (target < 3 && value > 1.0f && value < INFINITY)
                        image.hasHighlights = true;
                }
            }
            planeAt += planeSize;
        }
        // A file without an alpha channel is opaque.
        if (alphaAt < 0) {
            for (int x = 0; x < width; ++x)
                out[x * 4 + 3] = deep_half_bits(1.0f);
        }
    }
    return image;
}

bool writeExr(const QImage &straight, const QString &path, QString *reason)
{
    if (straight.isNull()) {
        if (reason)
            *reason = QStringLiteral("There is nothing to write.");
        return false;
    }
    const QImage source = straight.format() == QImage::Format_RGBA8888
        ? straight
        : straight.convertToFormat(QImage::Format_RGBA8888);
    // Eight-bit values become halves as they are: the file holds what the canvas shows.
    QImage half(source.size(), QImage::Format_RGBA16FPx4_Premultiplied);
    for (int y = 0; y < source.height(); ++y) {
        const uchar *line = source.constScanLine(y);
        auto *out = reinterpret_cast<quint16 *>(half.scanLine(y));
        for (int x = 0; x < source.width() * 4; ++x)
            out[x] = toHalf(line[x] / 255.0f);
    }
    return writeHalfImage(half, path, reason);
}

bool writeExrHalf(const QImage &halfFloats, const QString &path, QString *reason)
{
    if (halfFloats.isNull()) {
        if (reason)
            *reason = QStringLiteral("There is nothing to write.");
        return false;
    }
    const QImage half = halfFloats.format() == QImage::Format_RGBA16FPx4_Premultiplied
        ? halfFloats
        : halfFloats.convertToFormat(QImage::Format_RGBA16FPx4_Premultiplied);
    return writeHalfImage(half, path, reason);
}

} // namespace comp
