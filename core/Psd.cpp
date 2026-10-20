#include "ColorConvert.h"
#include "Psd.h"

#include "EngineData.h"
#include "PsdAdjustments.h"
#include "PsdDescriptor.h"
#include "PsdText.h"
#include "PsdVector.h"
#include "Shapes.h"
#include "Text.h"

#include "kernels/Inflate.h"

#include "Project.h"

#include <QFile>
#include <QHash>
#include <QImage>
#include <QMap>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

namespace comp {
namespace {

constexpr int kMaxSide = Manifest::kMaxSide;
constexpr qint64 kMaxPixels = 100'000'000;

/// A big-endian cursor that never reads past the end: failures set `ok` false and every later
/// read keeps returning zeros, so one check at the end covers a whole record.
class Cursor {
public:
    explicit Cursor(const QByteArray &data) : m_data(data) {}

    bool ok() const { return m_ok; }
    qint64 offset() const { return m_offset; }
    void seek(qint64 offset)
    {
        if (offset < 0 || offset > m_data.size()) {
            m_ok = false;
            return;
        }
        m_offset = offset;
    }
    bool need(qint64 count) const { return m_ok && count >= 0 && m_offset + count <= m_data.size(); }
    bool skip(qint64 count)
    {
        if (!need(count)) {
            m_ok = false;
            return false;
        }
        m_offset += count;
        return true;
    }
    quint8 u8()
    {
        if (!need(1)) {
            m_ok = false;
            return 0;
        }
        return quint8(m_data.at(int(m_offset++)));
    }
    quint16 u16()
    {
        if (!need(2)) {
            m_ok = false;
            return 0;
        }
        const auto *p = reinterpret_cast<const uchar *>(m_data.constData() + m_offset);
        m_offset += 2;
        return quint16(p[0]) << 8 | quint16(p[1]);
    }
    qint16 i16() { return qint16(u16()); }
    quint32 u32()
    {
        if (!need(4)) {
            m_ok = false;
            return 0;
        }
        const auto *p = reinterpret_cast<const uchar *>(m_data.constData() + m_offset);
        m_offset += 4;
        return quint32(p[0]) << 24 | quint32(p[1]) << 16 | quint32(p[2]) << 8 | quint32(p[3]);
    }
    qint32 i32() { return qint32(u32()); }
    quint64 u64()
    {
        if (!need(8)) {
            m_ok = false;
            return 0;
        }
        const auto *p = reinterpret_cast<const uchar *>(m_data.constData() + m_offset);
        m_offset += 8;
        quint64 value = 0;
        for (int i = 0; i < 8; ++i)
            value = (value << 8) | quint64(p[i]);
        return value;
    }
    QByteArray bytes(qint64 count)
    {
        if (!need(count)) {
            m_ok = false;
            return {};
        }
        const QByteArray result = m_data.mid(int(m_offset), int(count));
        m_offset += count;
        return result;
    }
    QByteArray string(qint64 count) { return bytes(count); }

private:
    const QByteArray &m_data;
    qint64 m_offset = 0;
    bool m_ok = true;
};

struct Channel {
    int id = 0;
    qint64 length = 0;
};

struct PsdLayer {
    QString name;
    QRect bounds;
    QRect maskBounds;
    int opacity = 255;
    int fill = 255;
    bool clipping = false;
    bool hidden = false;
    QByteArray blendKey = QByteArrayLiteral("norm");
    QHash<QByteArray, QByteArray> extra;
    bool hasMask = false;
    int maskDefault = 255;
    bool maskDisabled = false;
    bool maskLinked = true;
    bool maskFromRender = false;
    /// Set when the record carries a smart object's placed data (`SoLd`/`SoLE`, or `PlLd`/`plLd` on
    /// an older placed layer): its rendered appearance is already in the layer's own channels.
    bool smartObject = false;
    /// The identifier that ties that placed data to its source file in the document's linked-layer
    /// blocks, when the record writes one.
    QByteArray smartSource;
    int section = -1; // 1 or 2 close a folder, 3 opens one
    /// Set when cropping to the pixel budget left this layer with no pixels at all: it is kept in
    /// the stack rather than dropped, which is what the original does.
    bool croppedAway = false;
    QImage image;
    QImage mask;
};

const QSet<QByteArray> &largeAdditionalInfoKeys()
{
    static const QSet<QByteArray> keys = {
        QByteArrayLiteral("LMsk"), QByteArrayLiteral("Lr16"), QByteArrayLiteral("Lr32"),
        QByteArrayLiteral("Layr"), QByteArrayLiteral("Mt16"), QByteArrayLiteral("Mt32"),
        QByteArrayLiteral("Mtrn"), QByteArrayLiteral("Alph"), QByteArrayLiteral("FMsk"),
        QByteArrayLiteral("lnk2"), QByteArrayLiteral("FEid"), QByteArrayLiteral("FXid"),
        QByteArrayLiteral("PxSD"),
    };
    return keys;
}

QString unicodeName(const QByteArray &data)
{
    if (data.size() < 4)
        return {};
    const auto *p = reinterpret_cast<const uchar *>(data.constData());
    const quint32 count = quint32(p[0]) << 24 | quint32(p[1]) << 16 | quint32(p[2]) << 8 | quint32(p[3]);
    if (count == 0 || qint64(data.size()) < 4 + qint64(count) * 2)
        return {};
    QString name;
    name.reserve(int(count));
    for (quint32 i = 0; i < count; ++i) {
        const quint16 unit = quint16(p[4 + i * 2]) << 8 | quint16(p[5 + i * 2]);
        name.append(QChar(unit));
    }
    return name.trimmed();
}

/// PackBits, the layer channels' compression 1.
QByteArray unpackPackBits(const QByteArray &data, int width, int height, bool largeDocument, bool *ok)
{
    *ok = true;
    const auto *p = reinterpret_cast<const uchar *>(data.constData());
    qint64 offset = 0;
    const qint64 size = data.size();
    QVector<qint64> counts(height, 0);
    for (int row = 0; row < height; ++row) {
        if (largeDocument) {
            if (offset + 4 > size) {
                *ok = false;
                return {};
            }
            counts[row] = qint64(quint32(p[offset]) << 24 | quint32(p[offset + 1]) << 16
                                 | quint32(p[offset + 2]) << 8 | quint32(p[offset + 3]));
            offset += 4;
        } else {
            if (offset + 2 > size) {
                *ok = false;
                return {};
            }
            counts[row] = qint64(quint16(p[offset]) << 8 | quint16(p[offset + 1]));
            offset += 2;
        }
    }
    QByteArray plane(width * height, Qt::Uninitialized);
    for (int row = 0; row < height; ++row) {
        const qint64 end = offset + counts[row];
        if (end > size) {
            *ok = false;
            return {};
        }
        int written = 0;
        char *out = plane.data() + qint64(row) * width;
        while (written < width) {
            if (offset >= end) {
                *ok = false;
                return {};
            }
            const auto n = qint8(p[offset++]);
            if (n >= 0) {
                const int count = int(n) + 1;
                if (written + count > width || offset + count > end) {
                    *ok = false;
                    return {};
                }
                std::memcpy(out + written, p + offset, size_t(count));
                offset += count;
                written += count;
            } else if (n != -128) {
                const int count = 1 - int(n);
                if (written + count > width || offset >= end) {
                    *ok = false;
                    return {};
                }
                std::memset(out + written, p[offset], size_t(count));
                ++offset;
                written += count;
            }
        }
        offset = end;
    }
    return plane;
}

/// ZIP (2) and ZIP-with-prediction (3): zlib first, then the per-row delta for method 3.
QByteArray inflatePlane(int compression, int width, int height, QByteArray data, bool *ok)
{
    const qint64 size = qint64(width) * height;
    if (data.size() < 6)
        return {};
    // ZIP with prediction stores the row length before the stream.
    int rowBytes = width;
    if (compression == 3) {
        if (data.size() < 8)
            return {};
        rowBytes = (uchar(data.at(0)) << 8) | uchar(data.at(1));
        data.remove(0, 2);
        if (rowBytes <= 0)
            return {};
    }
    QByteArray plane;
    plane.resize(int(size));
    const int result = inflate_bytes(reinterpret_cast<const uint8_t *>(data.constData()), size_t(data.size()),
                                     reinterpret_cast<uint8_t *>(plane.data()), size_t(size), 0);
    if (result != 1) {
        *ok = false;
        return {};
    }
    if (compression == 3) {
        // Undo the delta between neighbouring pixels, row by row.
        for (int y = 0; y < height; ++y) {
            uchar *row = reinterpret_cast<uchar *>(plane.data()) + qint64(y) * width;
            for (int x = 1; x < width; ++x)
                row[x] = uchar(row[x] + row[x - 1]);
        }
    }
    *ok = true;
    return plane;
}

QByteArray decodePlane(int compression, int width, int height, int depth, const QByteArray &data, bool largeDocument, bool *ok)
{
    *ok = false;
    if (width <= 0 || height <= 0)
        return {};
    // A 16-bit channel holds two big-endian bytes a pixel, a 32-bit one four (a big-endian
    // IEEE-754 float). The run-length and zip readers work on bytes, so they are given the wider
    // row and the result is stepped down afterwards: for 16-bit the high byte is the 8-bit value,
    // which is how PSD viewers reduce 16-bit channels to 8. A 32-bit sample is a linear float while
    // the document canvas is 8-bit and nonlinear, so it is mapped straight to 0..255
    // (`value * 255`, rounded and clamped) instead of going through a color-managed conversion.
    const int bytesPerSample = depth == 16 ? 2 : depth == 32 ? 4 : 1;
    const qint64 rowBytes = qint64(width) * bytesPerSample;
    const qint64 expected = rowBytes * height;
    QByteArray plane;
    if (compression == 0) {
        if (data.size() < expected)
            return {};
        plane = data.left(int(expected));
        *ok = true;
    } else if (compression == 1) {
        plane = unpackPackBits(data, int(rowBytes), height, largeDocument, ok);
    } else if (compression == 2 || compression == 3) {
        plane = inflatePlane(compression, int(rowBytes), height, data, ok);
    } else {
        return {};
    }
    if (!*ok)
        return plane;
    if (bytesPerSample == 1)
        return plane;
    const qint64 pixels = qint64(width) * height;
    QByteArray reduced(int(pixels), Qt::Uninitialized);
    if (bytesPerSample == 2) {
        for (qint64 index = 0; index < pixels; ++index)
            reduced[int(index)] = plane.at(int(index * 2));
        return reduced;
    }
    // 32-bit: assemble each big-endian sample with shifts, then copy the bits into a float so no
    // signed shift or type punning is involved. NaN and infinity have no 8-bit level and go to 0.
    const auto *samples = reinterpret_cast<const uchar *>(plane.constData());
    for (qint64 index = 0; index < pixels; ++index) {
        const uchar *sample = samples + index * 4;
        const quint32 bits = quint32(sample[0]) << 24 | quint32(sample[1]) << 16
            | quint32(sample[2]) << 8 | quint32(sample[3]);
        float value = 0;
        std::memcpy(&value, &bits, sizeof(value));
        const double scaled = std::isfinite(value) ? double(value) * 255.0 : 0.0;
        reduced[int(index)] = uchar(std::lround(std::clamp(scaled, 0.0, 255.0)));
    }
    return reduced;
}

QImage rgbaImage(int width, int height, const QByteArray &red, const QByteArray &green, const QByteArray &blue,
                 const QByteArray &alpha)
{
    QImage image(width, height, QImage::Format_RGBA8888);
    const auto redAt = [&](int index) { return red.isEmpty() ? uchar(0) : uchar(red.at(index)); };
    const auto greenAt = [&](int index) { return green.isEmpty() ? uchar(0) : uchar(green.at(index)); };
    const auto blueAt = [&](int index) { return blue.isEmpty() ? uchar(0) : uchar(blue.at(index)); };
    const auto alphaAt = [&](int index) { return alpha.isEmpty() ? uchar(255) : uchar(alpha.at(index)); };
    for (int y = 0; y < height; ++y) {
        uchar *line = image.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const int index = y * width + x;
            line[x * 4 + 0] = redAt(index);
            line[x * 4 + 1] = greenAt(index);
            line[x * 4 + 2] = blueAt(index);
            line[x * 4 + 3] = alphaAt(index);
        }
    }
    return image;
}

/// A CMYK layer, converted without any profile. PSD stores ink amounts inverted, so a stored sample
/// is already the amount of light that gets through each plate, and the naive conversion is the
/// product of the colour plate and the black plate. That matches the naive black generation the
/// export side gives its hand written CMYK TIFF, so the two directions agree instead of one of them
/// pretending to be color managed.
QImage cmykImage(int width, int height, const QByteArray &cyan, const QByteArray &magenta,
                 const QByteArray &yellow, const QByteArray &black, const QByteArray &alpha)
{
    QImage image(width, height, QImage::Format_RGBA8888);
    const auto at = [](const QByteArray &plane, int index, uchar fallback) {
        return plane.isEmpty() ? fallback : uchar(plane.at(index));
    };
    for (int y = 0; y < height; ++y) {
        uchar *line = image.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const int index = y * width + x;
            const int through = at(black, index, 255);
            const auto plate = [through](uchar value) { return uchar(int(value) * through / 255); };
            line[x * 4 + 0] = plate(at(cyan, index, 255));
            line[x * 4 + 1] = plate(at(magenta, index, 255));
            line[x * 4 + 2] = plate(at(yellow, index, 255));
            line[x * 4 + 3] = at(alpha, index, 255);
        }
    }
    return image;
}

QImage grayImage(int width, int height, const QByteArray &gray)
{
    QImage image(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y)
        std::memcpy(image.scanLine(y), gray.constData() + qint64(y) * width, size_t(width));
    return image;
}

/// An indexed picture: each byte is an entry in the file's 256-entry palette, which the color mode
/// data section holds as red, green and blue for every entry. A file without a usable palette (some
/// writers leave the section empty) is read as a grayscale picture of the same index values instead,
/// which is what its bytes most nearly mean.
QImage indexedImage(int width, int height, const QByteArray &indices, const QByteArray &palette,
                    const QByteArray &alpha)
{
    QImage image(width, height, QImage::Format_RGBA8888);
    const bool hasPalette = palette.size() >= 768;
    for (int y = 0; y < height; ++y) {
        uchar *line = image.scanLine(y);
        for (int x = 0; x < width; ++x) {
            const int at = y * width + x;
            const int value = at < indices.size() ? int(uchar(indices.at(at))) : 0;
            uchar *pixel = line + x * 4;
            if (hasPalette) {
                pixel[0] = uchar(palette.at(value * 3));
                pixel[1] = uchar(palette.at(value * 3 + 1));
                pixel[2] = uchar(palette.at(value * 3 + 2));
            } else {
                pixel[0] = pixel[1] = pixel[2] = uchar(value);
            }
            pixel[3] = at < alpha.size() ? uchar(alpha.at(at)) : uchar(255);
        }
    }
    return image;
}

/// The identifier a smart object's placed data gives its source: `SoLd`/`SoLE` keep it as the `Idnt`
/// text of their descriptor, and `PlLd`/`plLd` keep it as a Pascal string after the version.
QByteArray smartObjectIdentifier(const QByteArray &key, const QByteArray &payload)
{
    if (key == QByteArrayLiteral("PlLd") || key == QByteArrayLiteral("plLd")) {
        if (payload.size() < 10)
            return {};
        const int length = uchar(payload.at(8));
        if (length <= 0 || payload.size() < 9 + length)
            return {};
        return payload.mid(9, length).trimmed();
    }
    // `soLD`, the placed data's own version, then the descriptor that names the source.
    PhotoDescriptor descriptor;
    int offset = 8;
    if (!readDescriptor(payload, offset, true, &descriptor))
        return {};
    const auto identifier = descriptor.string(QStringLiteral("Idnt"));
    return identifier ? identifier->toUtf8().trimmed() : QByteArray();
}

/// Names of the smart objects whose original file travels inside the PSD, keyed by the identifier
/// their placed data names. Photoshop keeps those originals in the document's linked-layer blocks
/// (`lnk2`, or `lnkD` on older files) that follow the layer info; an entry is length-prefixed and
/// its kind is `liFD` when the bytes are embedded. `lnkE` holds paths to files outside the
/// document, which have nothing here to import, so those entries are left out.
QHash<QByteArray, QString> embeddedSmartSources(const QByteArray &bytes, qint64 start, bool isPSB)
{
    QHash<QByteArray, QString> sources;
    Cursor cursor(bytes);
    cursor.seek(start);
    if (!cursor.ok())
        return sources;
    cursor.skip(qint64(cursor.u32())); // the global layer mask info
    while (cursor.ok() && cursor.offset() + 12 <= bytes.size()) {
        const QByteArray signature = cursor.string(4);
        if (signature != QByteArrayLiteral("8BIM") && signature != QByteArrayLiteral("8B64"))
            break;
        const QByteArray key = cursor.string(4);
        const bool wide = signature == QByteArrayLiteral("8B64")
            || (isPSB && largeAdditionalInfoKeys().contains(key));
        const qint64 length = qint64(wide ? cursor.u64() : quint64(cursor.u32()));
        if (!cursor.ok() || length < 0 || cursor.offset() + length > bytes.size())
            break;
        const QByteArray payload = cursor.bytes(length);
        if (length % 2 == 1)
            cursor.skip(1);
        if (key != QByteArrayLiteral("lnk2") && key != QByteArrayLiteral("lnkD"))
            continue;
        Cursor entry(payload);
        while (entry.ok() && entry.offset() + 8 <= payload.size()) {
            const qint64 entryLength = qint64(entry.u64());
            if (entryLength < 16 || entry.offset() + entryLength > payload.size())
                break;
            const QByteArray record = entry.bytes(entryLength);
            // Kind, version, the identifier, the name as UTF-16, then the type codes, the size and a
            // flag; only the identifier and the name are wanted here.
            if (record.left(4) != QByteArrayLiteral("liFD"))
                continue;
            Cursor fields(record);
            fields.skip(8);
            const int identifierLength = fields.u8();
            const QByteArray identifier = fields.bytes(identifierLength).trimmed();
            const qint64 nameUnits = qint64(fields.u32());
            QString name;
            if (nameUnits > 0 && nameUnits <= 4096) {
                const QByteArray units = fields.bytes(nameUnits * 2);
                for (qint64 index = 0; index < nameUnits; ++index) {
                    const quint16 unit = quint16(uchar(units.at(int(index * 2)))) << 8
                        | quint16(uchar(units.at(int(index * 2 + 1))));
                    if (unit == 0)
                        break;
                    name.append(QChar(unit));
                }
            }
            if (fields.ok() && !identifier.isEmpty())
                sources.insert(identifier, name);
        }
    }
    return sources;
}

/// One raw layer record, before its channels are read. The channel table comes back through
/// `channels`, because the data is read after every record has been.
bool readRecord(Cursor &cursor, bool isPSB, PsdLayer &layer, QVector<Channel> &channels)
{
    const qint32 top = cursor.i32(), left = cursor.i32(), bottom = cursor.i32(), right = cursor.i32();
    layer.bounds = QRect(QPoint(left, top), QPoint(right, bottom)).normalized();
    const int channelCount = cursor.u16();
    if (channelCount > 56)
        return false;
    channels.clear();
    channels.reserve(channelCount);
    for (int i = 0; i < channelCount; ++i) {
        Channel channel;
        channel.id = cursor.i16();
        channel.length = isPSB ? qint64(cursor.u64()) : qint64(cursor.u32());
        channels.push_back(channel);
    }
    if (cursor.string(4) != QByteArrayLiteral("8BIM"))
        return false;
    layer.blendKey = cursor.string(4);
    layer.opacity = cursor.u8();
    layer.clipping = cursor.u8() != 0;
    const quint8 flags = cursor.u8();
    layer.hidden = (flags & 2) != 0;
    cursor.skip(1);
    const qint64 extraLength = qint64(cursor.u32());
    const qint64 extraEnd = cursor.offset() + extraLength;
    const qint64 maskLength = qint64(cursor.u32());
    const qint64 maskEnd = cursor.offset() + maskLength;
    if (maskLength >= 20) {
        layer.hasMask = true;
        const qint32 maskTop = cursor.i32(), maskLeft = cursor.i32();
        const qint32 maskBottom = cursor.i32(), maskRight = cursor.i32();
        layer.maskBounds = QRect(QPoint(maskLeft, maskTop), QPoint(maskRight, maskBottom)).normalized();
        layer.maskDefault = cursor.u8();
        const quint8 maskFlags = cursor.u8();
        layer.maskDisabled = (maskFlags & 2) != 0;
        layer.maskLinked = (maskFlags & 1) == 0;
        layer.maskFromRender = (maskFlags & 8) != 0;
    }
    cursor.seek(maskEnd);
    const qint64 ranges = qint64(cursor.u32());
    cursor.skip(ranges);
    const int nameCount = cursor.u8();
    const QByteArray nameBytes = cursor.bytes(nameCount);
    layer.name = QString::fromLatin1(nameBytes);
    const int namePad = (4 - ((nameCount + 1) % 4)) % 4;
    cursor.skip(namePad);
    while (cursor.ok() && cursor.offset() + 12 <= extraEnd) {
        const QByteArray signature = cursor.string(4);
        if (signature != QByteArrayLiteral("8BIM") && signature != QByteArrayLiteral("8B64"))
            break;
        const QByteArray key = cursor.string(4);
        qint64 length = 0;
        if (signature == QByteArrayLiteral("8B64") || (isPSB && largeAdditionalInfoKeys().contains(key))) {
            if (cursor.offset() + 8 > extraEnd)
                break;
            length = qint64(cursor.u64());
        } else {
            length = qint64(cursor.u32());
        }
        const QByteArray payload = cursor.bytes(length);
        if (!cursor.ok())
            return false;
        if (length % 2 == 1)
            cursor.skip(1);
        layer.extra.insert(key, payload);
        if (key == QByteArrayLiteral("luni")) {
            const QString unicode = unicodeName(payload);
            if (!unicode.isEmpty())
                layer.name = unicode;
        }
        if (key == QByteArrayLiteral("iOpa") && !payload.isEmpty())
            layer.fill = quint8(payload.at(0));
        if ((key == QByteArrayLiteral("lsct") || key == QByteArrayLiteral("lsdk")) && payload.size() >= 4) {
            const auto *p = reinterpret_cast<const uchar *>(payload.constData());
            layer.section = int(quint32(p[0]) << 24 | quint32(p[1]) << 16 | quint32(p[2]) << 8 | quint32(p[3]));
        }
        if (key == QByteArrayLiteral("SoLd") || key == QByteArrayLiteral("SoLE")) {
            layer.smartObject = true;
            const QByteArray identifier = smartObjectIdentifier(key, payload);
            if (!identifier.isEmpty())
                layer.smartSource = identifier;
        } else if (key == QByteArrayLiteral("PlLd") || key == QByteArrayLiteral("plLd")) {
            layer.smartObject = true;
            if (layer.smartSource.isEmpty())
                layer.smartSource = smartObjectIdentifier(key, payload);
        }
    }
    cursor.seek(extraEnd);
    return cursor.ok();
}

} // namespace

/// A plane's `rect` taken out of a `fullWidth`-wide plane, row by row. An empty rectangle gives an
/// empty plane, which is how a layer entirely off the canvas comes through.
static QByteArray slicePlane(const QByteArray &plane, int fullWidth, QRect rect)
{
    if (rect.isEmpty() || fullWidth <= 0 || rect.width() <= 0 || rect.height() <= 0)
        return QByteArray();
    QByteArray out;
    out.reserve(qint64(rect.width()) * rect.height());
    for (int row = 0; row < rect.height(); ++row) {
        const qint64 from = qint64(rect.y() + row) * fullWidth + rect.x();
        if (from < 0 || from + rect.width() > plane.size())
            return QByteArray();
        out.append(plane.constData() + from, rect.width());
    }
    return out;
}

namespace {

/// Reads the descriptor a `TySh` block holds, past the transform and the text version.
bool readTypeDescriptor(const QByteArray &block, PhotoDescriptor *out)
{
    Cursor cursor(block);
    if (cursor.u16() != 1)
        return false;
    for (int index = 0; index < 6; ++index)
        cursor.u64();
    cursor.u16(); // the text version, which the reader has never used
    int offset = int(cursor.offset());
    return cursor.ok() && readDescriptor(block, offset, true, out);
}

/// Maps every index of the engine's raw string to the cleaned string the record keeps: `\r` and
/// `\r\n` each become one `\n`, and trailing breaks are dropped, as the text reader does. False when
/// the cleaned string is not the record's, so the indices could not be trusted.
bool normalizedPositions(const QString &raw, const QString &text, QVector<int> *positions)
{
    QVector<int> map(raw.size() + 1, 0);
    QString cleaned;
    cleaned.reserve(raw.size());
    for (int index = 0; index < raw.size(); ++index) {
        map[index] = int(cleaned.size());
        const QChar unit = raw.at(index);
        if (unit == QLatin1Char('\r')) {
            cleaned.append(QLatin1Char('\n'));
            if (index + 1 < raw.size() && raw.at(index + 1) == QLatin1Char('\n')) {
                ++index;
                map[index] = int(cleaned.size());
            }
        } else {
            cleaned.append(unit);
        }
    }
    map[raw.size()] = int(cleaned.size());
    while (cleaned.endsWith(QLatin1Char('\n')))
        cleaned.chop(1);
    for (int &position : map)
        position = std::min(position, int(cleaned.size()));
    if (cleaned != text)
        return false;
    *positions = map;
    return true;
}

/// A run's fill color, read the way the first run's is: three channels, 0…1 or 0…255.
std::optional<QColor> engineFillColor(const EngineValue *sheet)
{
    const EngineValue *fill = sheet->walk({ "FillColor", "Values" });
    if (!fill)
        return std::nullopt;
    QVector<double> channels;
    for (const EngineValue &channel : fill->elements()) {
        if (channel.isNumber())
            channels.push_back(channel.number());
    }
    if (channels.size() < 3)
        return std::nullopt;
    const double scale =
        channels.at(0) > 1.0 || channels.at(1) > 1.0 || channels.at(2) > 1.0 ? 255.0 : 1.0;
    return QColor::fromRgbF(std::clamp(channels.at(0) / scale, 0.0, 1.0),
                            std::clamp(channels.at(1) / scale, 0.0, 1.0),
                            std::clamp(channels.at(2) / scale, 0.0, 1.0));
}

/// The family a run's font index names in the engine's font set.
QString engineFontName(const EngineValue &engine, const EngineValue *sheet)
{
    const EngineValue *fonts = engine.arrayAt({ "ResourceDict", "FontSet" });
    const int index = int(std::lround(sheet->numberAt({ "Font" }).value_or(-1)));
    if (!fonts || index < 0 || index >= fonts->elements().size())
        return {};
    const auto name = fonts->elements().at(index).stringAt({ "Name" });
    return name ? *name : QString();
}

/// Whether a run says anything this model cannot hold: tracking, leading, the two scales, or faux
/// bold and italic. Those stay at the layer's own style, so a run that differs only there is worth
/// reporting.
bool hasUnheldStyle(const EngineValue *sheet, const EngineValue *first)
{
    const auto number = [](const EngineValue *value, const char *key, double fallback) {
        return value->numberAt({ key }).value_or(fallback);
    };
    const auto boolean = [](const EngineValue *value, const char *key, bool fallback) {
        return value->booleanAt({ key }).value_or(fallback);
    };
    return std::abs(number(sheet, "Tracking", 0) - number(first, "Tracking", 0)) > 0.001
        || std::abs(number(sheet, "Leading", 0) - number(first, "Leading", 0)) > 0.001
        || boolean(sheet, "AutoLeading", true) != boolean(first, "AutoLeading", true)
        || std::abs(number(sheet, "HorizontalScale", 1) - number(first, "HorizontalScale", 1)) > 0.001
        || std::abs(number(sheet, "VerticalScale", 1) - number(first, "VerticalScale", 1)) > 0.001
        || boolean(sheet, "FauxBold", false) != boolean(first, "FauxBold", false)
        || boolean(sheet, "FauxItalic", false) != boolean(first, "FauxItalic", false);
}

/// How the character runs of an engine dictionary came through.
struct EngineRunImport {
    /// How many stretches got their own style in the record.
    int added = 0;
    /// More than one run was written, but its boundaries or its string could not be read.
    bool unreadable = false;
    /// A run differed in something the record has no field for.
    bool partial = false;
};

/// Fills `text.runs` from the engine dictionary's character runs. The first run is already the
/// layer's own style; each later run becomes a `TextRun` over its characters where its color, family
/// or size differs. Font sizes are points scaled by `pixelScale`, as the first run's is.
///
/// Read per run: `RunLengthArray` (UTF-16 code units), `StyleSheetData`'s `Font`, `FontSize` and
/// `FillColor`, and `ResourceDict`'s `FontSet` names. Ignored per run: tracking, leading, the two
/// scales, faux bold and italic (the record's `TextRun` has no field for those), and paragraph-run
/// properties such as justification (the layer keeps one alignment).
EngineRunImport importEngineRuns(TextLayerRecord &text, const QByteArray &block, double pixelScale)
{
    EngineRunImport result;
    PhotoDescriptor type;
    if (!readTypeDescriptor(block, &type))
        return result;
    const auto bytes = type.data(QStringLiteral("EngineData"));
    if (!bytes)
        return result;
    const auto parsed = parseEngineData(*bytes);
    if (!parsed)
        return result;
    const EngineValue &engine = *parsed;
    const EngineValue *styleRun = engine.walk({ "EngineDict", "StyleRun" });
    if (!styleRun)
        return result;
    const EngineValue *runs = styleRun->arrayAt({ "RunArray" });
    if (!runs || runs->elements().size() <= 1)
        return result;
    const EngineValue *lengths = styleRun->arrayAt({ "RunLengthArray" });
    if (!lengths || lengths->elements().size() != runs->elements().size()) {
        result.unreadable = true;
        return result;
    }

    // Run lengths count the engine's own string; the record keeps its cleaned form.
    QString raw;
    if (const auto editor = engine.stringAt({ "EngineDict", "Editor", "Text" }))
        raw = *editor;
    else if (const auto content = type.string(QStringLiteral("Txt ")))
        raw = *content;
    else
        return result;
    QVector<int> positions;
    if (!normalizedPositions(raw, text.text, &positions)) {
        result.unreadable = true;
        return result;
    }

    const EngineValue *first = runs->elements().first().walk({ "StyleSheet", "StyleSheetData" });
    if (!first)
        first = &runs->elements().first();

    qint64 start = 0;
    for (int index = 0; index < runs->elements().size(); ++index) {
        const EngineValue &length = lengths->elements().at(index);
        if (!length.isNumber()) {
            result.unreadable = true;
            return result;
        }
        const double count = length.number();
        if (!(count >= 0) || count > 1e9) {
            result.unreadable = true;
            return result;
        }
        const qint64 end = start + qint64(std::llround(count));
        if (index > 0 && start < raw.size()) {
            const EngineValue *sheet = runs->elements().at(index).walk({ "StyleSheet", "StyleSheetData" });
            if (!sheet)
                sheet = &runs->elements().at(index);
            if (hasUnheldStyle(sheet, first))
                result.partial = true;
            const int from = positions.at(int(std::clamp<qint64>(start, 0, raw.size())));
            const int to = positions.at(int(std::clamp<qint64>(end, 0, raw.size())));
            TextRun run;
            run.start = from;
            run.length = std::max(0, to - from);
            if (run.length > 0) {
                if (const auto color = engineFillColor(sheet); color && color->rgb() != text.color.rgb())
                    run.color = color;
                if (const QString family = engineFontName(engine, sheet);
                    !family.isEmpty() && family != text.fontFamily)
                    run.fontFamily = family;
                if (const auto points = sheet->numberAt({ "FontSize" }); points && *points > 0) {
                    const double size = std::clamp(*points * pixelScale, 1.0, 2000.0);
                    if (std::abs(size - text.pointSize) > 0.01)
                        run.pointSize = size;
                }
                if (run.color || run.fontFamily || run.pointSize) {
                    text.runs.push_back(run);
                    ++result.added;
                }
            }
        }
        start = end;
        if (start >= raw.size())
            break;
    }
    return result;
}

} // namespace

std::optional<BlendMode> blendModeFromPsdKey(const QByteArray &key)
{
    static const QHash<QByteArray, BlendMode> modes = {
        {QByteArrayLiteral("norm"), BlendMode::Normal},
        {QByteArrayLiteral("mul "), BlendMode::Multiply},
        {QByteArrayLiteral("scrn"), BlendMode::Screen},
        {QByteArrayLiteral("over"), BlendMode::Overlay},
        {QByteArrayLiteral("sLit"), BlendMode::SoftLight},
        {QByteArrayLiteral("dark"), BlendMode::Darken},
        {QByteArrayLiteral("lite"), BlendMode::Lighten},
        {QByteArrayLiteral("diff"), BlendMode::Difference},
        {QByteArrayLiteral("div "), BlendMode::ColorDodge},
        {QByteArrayLiteral("idiv"), BlendMode::ColorBurn},
        {QByteArrayLiteral("hue "), BlendMode::Hue},
        {QByteArrayLiteral("sat "), BlendMode::Saturation},
        {QByteArrayLiteral("colr"), BlendMode::Color},
        {QByteArrayLiteral("lum "), BlendMode::Luminosity},
        {QByteArrayLiteral("lbrn"), BlendMode::LinearBurn},
        {QByteArrayLiteral("lddg"), BlendMode::LinearDodge},
        {QByteArrayLiteral("hLit"), BlendMode::HardLight},
        {QByteArrayLiteral("vLit"), BlendMode::VividLight},
        {QByteArrayLiteral("lLit"), BlendMode::LinearLight},
        {QByteArrayLiteral("pLit"), BlendMode::PinLight},
        {QByteArrayLiteral("hMix"), BlendMode::HardMix},
        {QByteArrayLiteral("smud"), BlendMode::Exclusion},
        {QByteArrayLiteral("fsub"), BlendMode::Subtract},
        {QByteArrayLiteral("fdiv"), BlendMode::Divide},
    };
    const auto found = modes.constFind(key);
    if (found == modes.constEnd())
        return std::nullopt;
    return *found;
}

bool looksLikePsd(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    return file.read(4) == QByteArrayLiteral("8BPS");
}

std::optional<Project> importPsd(const QString &path, QString *error, QStringList *notes, qint64 pixelBudget)
{
    const auto fail = [error](const QString &message) -> std::optional<Project> {
        if (error)
            *error = message;
        return std::nullopt;
    };
    const auto note = [notes](const QString &message) {
        if (notes && !notes->contains(message))
            notes->append(message);
    };
    // How many layer pixels this import may hold: the caller's budget when it gave one, never more
    // than the format itself allows.
    const qint64 budget = pixelBudget > 0 ? std::min(pixelBudget, kMaxPixels) : kMaxPixels;
    bool cropping = false;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("That file could not be read."));
    if (file.size() > qint64(2) * 1024 * 1024 * 1024)
        return fail(QStringLiteral("This PSD is larger than 2 GB."));
    const QByteArray bytes = file.readAll();
    file.close();

    Cursor cursor(bytes);
    if (cursor.string(4) != QByteArrayLiteral("8BPS"))
        return fail(QStringLiteral("This is not a Photoshop file."));
    const int version = cursor.u16();
    if (version != 1 && version != 2)
        return fail(QStringLiteral("This PSD uses an unknown version (%1).").arg(version));
    const bool isPSB = version == 2;
    cursor.skip(6);
    cursor.u16(); // channel count
    const int canvasHeight = int(cursor.u32());
    const int canvasWidth = int(cursor.u32());
    const int depth = cursor.u16();
    const int mode = cursor.u16();
    if (canvasWidth < 1 || canvasHeight < 1 || canvasWidth > kMaxSide || canvasHeight > kMaxSide
        || qint64(canvasWidth) * canvasHeight > kMaxPixels) {
        return fail(QStringLiteral("The PSD's canvas is larger than this build supports."));
    }
    if (depth != 8 && depth != 16 && depth != 32)
        return fail(QStringLiteral("Only 8-, 16- and 32-bit PSD files can be opened; this one is %1-bit.").arg(depth));
    // Grayscale, indexed and CMYK are read as well as RGB. Lab, duotone and multichannel are not,
    // and the message says which one came in.
    if (mode != 1 && mode != 2 && mode != 3 && mode != 4)
        return fail(QStringLiteral("Only grayscale, indexed, RGB and CMYK PSD files can be opened; "
                                   "this one uses color mode %1.")
                        .arg(mode));

    // The color mode data section holds the palette of an indexed file and nothing this reader uses
    // otherwise, so it is kept for mode 2 and ignored for the rest.
    const qint64 colorModeLength = qint64(cursor.u32());
    const QByteArray palette = colorModeLength > 0 ? cursor.bytes(colorModeLength) : QByteArray();
    const qint64 resourcesLength = qint64(cursor.u32());
    const qint64 resourcesEnd = cursor.offset() + resourcesLength;
    double resolution = 72;
    // Resource 1039 is the ICC profile the file's colors were picked in. Keeping it means the
    // reader can convert to sRGB rather than reading the numbers as if they already were.
    QByteArray embeddedProfile;
    while (cursor.ok() && cursor.offset() + 12 <= resourcesEnd) {
        if (cursor.string(4) != QByteArrayLiteral("8BIM"))
            break;
        const int id = cursor.u16();
        const int nameLength = cursor.u8();
        cursor.skip(nameLength);
        if ((nameLength + 1) % 2 == 1)
            cursor.skip(1);
        const qint64 length = qint64(cursor.u32());
        const qint64 dataStart = cursor.offset();
        if (id == 1005 && length >= 4) {
            const double value = double(cursor.u32()) / 65536.0;
            if (std::isfinite(value) && value >= 1)
                resolution = std::min(9600.0, std::max(1.0, value));
        } else if (id == 1039 && length > 0) {
            embeddedProfile = cursor.bytes(length);
        }
        cursor.seek(dataStart + length);
        if (length % 2 == 1)
            cursor.skip(1);
    }
    cursor.seek(resourcesEnd);

    Project project;
    project.path = path;
    Manifest &manifest = project.manifest;
    manifest.format = QStringLiteral("com.compositor.project");
    manifest.version = Manifest::kCurrentVersion;
    manifest.colorSpace = QStringLiteral("sRGB");
    manifest.resolution = resolution;
    manifest.documentID = QUuid::createUuid();
    manifest.width = canvasWidth;
    manifest.height = canvasHeight;

    const qint64 layerSection = isPSB ? qint64(cursor.u64()) : qint64(cursor.u32());
    if (!cursor.ok())
        return fail(QStringLiteral("The PSD's layer section is damaged."));
    const qint64 layerSectionEnd = cursor.offset() + layerSection;
    if (layerSection < 4) {
        manifest.layers.clear();
        return project;
    }
    // The layer info length, kept so the linked-layer blocks after it can be found.
    const qint64 layerInfoLength = isPSB ? qint64(cursor.u64()) : qint64(cursor.u32());
    const qint64 layerInfoEnd = cursor.offset() + layerInfoLength;
    const qint16 rawCount = cursor.i16();
    const int count = std::abs(int(rawCount));
    if (count > 10'000)
        return fail(QStringLiteral("The PSD has more than 10,000 layers."));

    QVector<PsdLayer> layers;
    QVector<QVector<Channel>> channelTables;
    layers.reserve(count);
    channelTables.reserve(count);
    for (int i = 0; i < count; ++i) {
        PsdLayer layer;
        QVector<Channel> channels;
        if (!readRecord(cursor, isPSB, layer, channels))
            return fail(QStringLiteral("A layer record in the PSD is damaged."));
        layers.push_back(layer);
        channelTables.push_back(channels);
    }

    qint64 totalPixels = 0;
    qint64 croppedPixels = 0;
    bool hasSmartObject = false;
    const QRect canvasRect(0, 0, canvasWidth, canvasHeight);
    for (const PsdLayer &layer : layers) {
        if (layer.smartObject)
            hasSmartObject = true;
        const QRect bounds = layer.bounds;
        if (bounds.width() > 0 && bounds.height() > 0) {
            totalPixels += qint64(bounds.width()) * bounds.height();
            const QRect visible = bounds.intersected(canvasRect);
            croppedPixels += qint64(std::max(0, visible.width())) * std::max(0, visible.height());
        }
        if (layer.hasMask && layer.maskBounds.width() > 0 && layer.maskBounds.height() > 0) {
            totalPixels += qint64(layer.maskBounds.width()) * layer.maskBounds.height();
            const QRect visible = layer.maskBounds.intersected(canvasRect);
            croppedPixels += qint64(std::max(0, visible.width())) * std::max(0, visible.height());
        }
    }
    if (totalPixels > budget) {
        // Overhanging pixels are the first thing to go: a layer only needs the part that lands on the
        // canvas. If even that does not fit, the file is refused rather than half-imported.
        if (croppedPixels > budget)
            return fail(QStringLiteral("The PSD's layers add up to more pixels than this import can hold."));
        cropping = true;
        note(QStringLiteral("The PSD's layers overhang the canvas; they were cropped to it to fit the "
                            "import's pixel budget."));
    }

    // Channels follow the records, in the same order.
    for (int layerIndexValue = 0; layerIndexValue < layers.size(); ++layerIndexValue) {
        PsdLayer &layer = layers[layerIndexValue];
        const QVector<Channel> &channels = channelTables[layerIndexValue];

        QHash<int, QByteArray> planes;
        for (const Channel &channel : channels) {
            const qint64 start = cursor.offset();
            // -1 is alpha, 0..2 are the RGB plates (and the first three CMYK plates), 3 is the CMYK
            // black plate, and -2 is the layer's own mask.
            const bool wanted = channel.id >= -2 && channel.id <= 3;
            if (wanted && channel.length >= 2) {
                const int compression = cursor.u16();
                const QByteArray payload = cursor.bytes(channel.length - 2);
                const bool isMask = channel.id == -2;
                const QRect bounds = isMask ? layer.maskBounds : layer.bounds;
                bool decoded = false;
                QByteArray plane = decodePlane(compression, bounds.width(), bounds.height(), depth, payload, isPSB, &decoded);
                if (decoded)
                    planes.insert(channel.id, plane);
                else
                    note(QStringLiteral("A layer channel could not be read and was skipped."));
            }
            cursor.seek(start + std::max<qint64>(0, channel.length));
        }
        // Over the pixel budget, the overhanging pixels go rather than the layer: what lands on the
        // canvas is kept, and a layer entirely off it keeps none but stays in the stack.
        if (cropping) {
            const QRect visible = layer.bounds.intersected(canvasRect);
            if (visible != layer.bounds) {
                // `visible` is in canvas coordinates; the planes are the layer's own, so the
                // rectangle is moved to the layer before it is cut out of them.
                const QRect inLayer = visible.translated(-layer.bounds.topLeft());
                for (int channelId : { 0, 1, 2, -1 }) {
                    if (planes.contains(channelId))
                        planes[channelId] = slicePlane(planes.value(channelId), layer.bounds.width(), inLayer);
                }
                layer.croppedAway = visible.isEmpty();
                layer.bounds = visible;
                note(QStringLiteral("Layer “%1”: Cropped to the canvas — the layer overhangs it and the "
                                    "import ran out of pixel budget.")
                         .arg(layer.name));
            }
            if (layer.hasMask && !layer.maskFromRender && !layer.maskBounds.isEmpty()) {
                const QRect maskVisible = layer.maskBounds.intersected(canvasRect);
                if (maskVisible != layer.maskBounds) {
                    const QRect maskInLayer = maskVisible.translated(-layer.maskBounds.topLeft());
                    if (planes.contains(-2))
                        planes[-2] = slicePlane(planes.value(-2), layer.maskBounds.width(), maskInLayer);
                    layer.maskBounds = maskVisible;
                }
            }
        }
        const int width = layer.bounds.width(), height = layer.bounds.height();
        if (layer.hasMask && !layer.maskFromRender && layer.maskBounds.width() > 0
            && layer.maskBounds.height() > 0) {
            const QByteArray gray = planes.value(-2);
            const qint64 expected = qint64(layer.maskBounds.width()) * layer.maskBounds.height();
            if (gray.size() >= expected)
                layer.mask = grayImage(layer.maskBounds.width(), layer.maskBounds.height(), gray);
        }
        // Grayscale and indexed files carry a single channel per layer, so they are assembled before
        // the three-channel test: the gray value is copied into all three colors.
        if (width > 0 && height > 0 && (mode == 1 || mode == 2) && planes.contains(0)) {
            if (mode == 2)
                layer.image = indexedImage(width, height, planes.value(0), palette, planes.value(-1));
            else
                layer.image = rgbaImage(width, height, planes.value(0), planes.value(0),
                                        planes.value(0), planes.value(-1));
        } else if (width > 0 && height > 0 && planes.contains(0) && planes.contains(1)
                   && planes.contains(2)) {
            if (mode == 4)
                layer.image = cmykImage(width, height, planes.value(0), planes.value(1), planes.value(2),
                                        planes.value(3), planes.value(-1));
            else
                layer.image = rgbaImage(width, height, planes.value(0), planes.value(1), planes.value(2),
                                        planes.value(-1));
        }
        // A file that carries its own profile is converted to sRGB once its pixels are assembled;
        // a build without lcms2 says so rather than pretending the numbers were already sRGB.
        if (!embeddedProfile.isEmpty() && !layer.image.isNull()
            && !comp::convertToSrgb(layer.image, embeddedProfile))
            note(QStringLiteral("The embedded color profile could not be applied; colors were read "
                                "as sRGB."));
        if (layer.image.isNull() && width > 0 && height > 0
            && layer.extra.contains(QByteArrayLiteral("TySh"))) {
            note(QStringLiteral("Text layers came in as pixels."));
        } else if (layer.image.isNull() && width > 0 && height > 0 && !layer.section) {
            note(QStringLiteral("Layers with no pixels of their own (vector shapes and smart objects) were skipped."));
        }
    }
    cursor.seek(layerSectionEnd);

    // The blocks that follow the layer info say which smart objects carry their original file, so
    // the notes below can tell that file from a link that points outside the document.
    QHash<QByteArray, QString> embeddedSources;
    if (hasSmartObject)
        embeddedSources = embeddedSmartSources(bytes, layerInfoEnd, isPSB);

    // Records come out children-first (Photoshop closes a group after its contents); the manifest
    // wants a folder followed by its contents, so the tree is walked from the roots.
    struct Node {
        QUuid id;
        QUuid parent;
        bool isGroup = false;
        int raw = -1;
    };
    QVector<Node> nodes;
    QVector<QUuid> open;
    QHash<QUuid, QVector<int>> children;
    QVector<int> roots;
    QHash<QUuid, QUuid> lastByParent; // the nearest layer below that is not itself clipped
    QHash<QUuid, QUuid> clipBase;
    for (int i = 0; i < layers.size(); ++i) {
        PsdLayer &layer = layers[i];
        if (layer.section == 3) {
            open.push_back(QUuid::createUuid());
            continue;
        }
        const bool isGroup = layer.section == 1 || layer.section == 2;
        Node node;
        if (isGroup)
            node.id = open.isEmpty() ? QUuid::createUuid() : open.takeLast();
        else
            node.id = QUuid::createUuid();
        node.isGroup = isGroup;
        node.raw = i;
        node.parent = open.isEmpty() ? QUuid() : open.last();

        if (!isGroup && !layer.maskFromRender) {
            // Photoshop's clipping flag means "clipped to the layer below"; it belongs to the
            // nearest layer under it that is not clipped itself.
            const QUuid base = lastByParent.value(node.parent);
            if (layer.clipping && !base.isNull())
                clipBase.insert(node.id, base);
            else
                lastByParent.insert(node.parent, node.id);
        }

        if (node.parent.isNull())
            roots.push_back(int(nodes.size()));
        else
            children[node.parent].push_back(int(nodes.size()));
        nodes.push_back(node);
    }

    QHash<QUuid, int> nodeIndex;
    for (int i = 0; i < nodes.size(); ++i)
        nodeIndex.insert(nodes[i].id, i);

    std::function<void(int)> emitNode = [&](int nodeIndexValue) {
        const Node &node = nodes[nodeIndexValue];
        LayerRecord record;
        record.id = node.id;
        record.parentID = node.parent;
        record.isGroup = node.isGroup;
        if (node.isGroup) {
            record.name = layers[node.raw].name.isEmpty() ? QStringLiteral("Group") : layers[node.raw].name;
            record.transform.origin = QPointF(0, 0);
            record.transform.size = QSizeF(canvasWidth, canvasHeight);
            record.visible = !layers[node.raw].hidden;
            record.opacity = layers[node.raw].opacity / 255.0;
            record.blendMode = BlendMode::Normal; // folders pass through
        } else {
            const PsdLayer &layer = layers[node.raw];
            record.name = layer.name.isEmpty() ? QStringLiteral("Layer") : layer.name;
            record.transform.origin = QPointF(layer.bounds.left(), layer.bounds.top());
            record.transform.size = QSizeF(std::max(1, layer.bounds.width()), std::max(1, layer.bounds.height()));
            record.visible = !layer.hidden;
            record.opacity = (layer.opacity / 255.0) * (layer.fill / 255.0);
            record.blendMode = blendModeFromPsdKey(layer.blendKey).value_or(BlendMode::Normal);
            // A blend this build does not have comes in as normal, and says so rather than quietly
            // changing how the layer looks. Soft Light and the other supported keys pass silently.
            if (!blendModeFromPsdKey(layer.blendKey)) {
                const QString key = QString::fromLatin1(layer.blendKey).trimmed();
                note(key.isEmpty() ? QStringLiteral("A layer's blend mode was not recognized, so it "
                                                    "imported as Normal.")
                                   : QStringLiteral("The blend mode “%1” has no match here, so the layer "
                                                    "imported as Normal.").arg(key));
            }

            // An adjustment layer carries no pixels: its settings live in one of the additional
            // info blocks. Read those, and give the layer the canvas to work on.
            bool isAdjustment = false;
            if (layer.image.isNull()) {
                for (const char *key : {"levl", "curv", "hue2", "hue "}) {
                    const auto block = layer.extra.constFind(QByteArray(key));
                    if (block == layer.extra.constEnd())
                        continue;
                    const std::optional<Adjustment> parsed = adjustmentFromPsdBlock(QByteArray(key), block.value());
                    if (!parsed)
                        continue;
                    record.passthrough.insert(QStringLiteral("adjustment"), adjustmentToJson(*parsed));
                    record.transform.origin = QPointF(0, 0);
                    record.transform.size = QSizeF(canvasWidth, canvasHeight);
                    record.imageFile.clear();
                    isAdjustment = true;
                    if (notes)
                        notes->append(QStringLiteral("An adjustment layer (%1) was imported.")
                                          .arg(adjustmentKindName(parsed->kind)));
                    break;
                }
            }

            // A shape layer: a vector mask and a fill make it a shape this build can keep live, so it
            // is drawn again rather than only kept as the pixels the file has.
            bool isShape = false;
            if (hasPsdVectorMask(layer.extra)) {
                if (const auto live = psdLiveShape(layer.extra, QSize(canvasWidth, canvasHeight), budget)) {
                    const QSize size(std::max(1, int(std::lround(live->bounds.width()))),
                                     std::max(1, int(std::lround(live->bounds.height()))));
                    const QImage drawn = renderShape(live->style, size);
                    if (!drawn.isNull()) {
                        record.shape = live->style;
                        record.transform.origin = live->bounds.topLeft();
                        record.transform.size = QSizeF(drawn.size());
                        record.imageFile = uuidString(record.id) + QStringLiteral(".png");
                        project.images.insert(record.id, drawn);
                        project.shapeHashes.insert(record.id, shapeImageHash(drawn));
                        isShape = true;
                        if (notes) {
                            notes->append(QStringLiteral("A shape layer came in as a live shape, so it is "
                                                         "drawn again when it is scaled."));
                            for (const QString &remark : live->notes)
                                notes->append(remark);
                        }
                    }
                }
            }

            // A shape whose path is not a live shape this build keeps is drawn from that path, so the
            // layer is the shape the file describes rather than the pixels it happened to store.
            if (!isShape && hasPsdVectorMask(layer.extra)) {
                if (const auto drawn = psdRasterShape(layer.extra, QSize(canvasWidth, canvasHeight), budget)) {
                    record.transform.origin = drawn->bounds.topLeft();
                    record.transform.size = QSizeF(drawn->pixels.size());
                    record.imageFile = uuidString(record.id) + QStringLiteral(".png");
                    project.images.insert(record.id, drawn->pixels);
                    isShape = true;
                    if (notes)
                        notes->append(QStringLiteral("A shape was drawn from its vector path."));
                }
            }

            // A type layer: the `TySh` block holds the string its pixels were drawn from, so the
            // layer can come in editable rather than as the picture of a string.
            bool isText = false;
            for (const char *key : {"TySh", "tySh", "txt2"}) {
                const auto block = layer.extra.constFind(QByteArray(key));
                if (block == layer.extra.constEnd())
                    continue;
                const auto parsed = parsePhotoshopText(block.value());
                if (!parsed)
                    continue;
                TextLayerRecord text;
                text.text = parsed->text;
                text.fontFamily = parsed->fontName;
                text.pointSize = parsed->fontSize;
                text.color = parsed->color;
                text.alignment = parsed->alignment;
                text.letterSpacing = parsed->tracking;
                // The engine's leading is in points; the record keeps a multiple of the line height.
                if (parsed->leading > 0 && parsed->fontSize > 0)
                    text.lineSpacing = std::clamp(parsed->leading / parsed->fontSize, 0.5, 5.0);
                if (parsed->frame)
                    text.frame = parsed->frame->size();
                // The engine dictionary's further character runs become the record's own runs, so a
                // stretch with another color, family or size keeps it.
                const EngineRunImport styled = importEngineRuns(text, block.value(), parsed->pixelScale);
                if (styled.added > 0)
                    note(QStringLiteral("Per-character text styles (color, font and size) were imported."));
                if (styled.unreadable)
                    note(QStringLiteral("Text styles beyond the first run could not be read, so the text "
                                        "keeps the first run's style."));
                if (styled.partial)
                    note(QStringLiteral("Per-character tracking, leading, scale, bold and italic were not "
                                        "imported."));
                record.text = text;
                const QImage drawn = renderTextLayer(text);
                record.transform.origin = parsed->anchor;
                record.transform.size = QSizeF(std::max(1, drawn.width()), std::max(1, drawn.height()));
                record.imageFile = uuidString(record.id) + QStringLiteral(".png");
                project.images.insert(record.id, drawn);
                isText = true;
                note(QStringLiteral("Editable Photoshop text was imported: the string can be retyped."));
                break;
            }

            // A smart object's rendered appearance is already in the layer's own channels, so the
            // pixels below come in like any layer's. Only the original file is left behind, and it is
            // never opened: a smart object is not imported as a document inside this one.
            if (layer.smartObject && !layer.image.isNull()) {
                note(QStringLiteral("Smart object imported as a rasterized layer."));
                if (const auto source = embeddedSources.constFind(layer.smartSource);
                    source != embeddedSources.constEnd()) {
                    note(source.value().isEmpty()
                             ? QStringLiteral("The smart object's embedded source file was not imported.")
                             : QStringLiteral("The smart object's embedded source file “%1” was not "
                                              "imported.").arg(source.value()));
                }
            }

            if (!layer.image.isNull()) {
                record.imageFile = uuidString(record.id) + QStringLiteral(".png");
                project.images.insert(record.id, layer.image);
            } else if (!isAdjustment && !isText && !isShape && !layer.croppedAway) {
                // Nothing to draw: keep the layer out rather than adding an empty one. A layer the
                // pixel budget cropped away is kept, though: it is still part of the document.
                for (int child : children.value(node.id))
                    emitNode(child);
                return;
            }
            if (!layer.mask.isNull()) {
                record.maskFile = uuidString(record.id) + QStringLiteral(".mask.png");
                record.maskEnabled = !layer.maskDisabled;
                record.maskLinked = layer.maskLinked;
                project.masks.insert(record.id, layer.mask);
                if (!layer.maskLinked && layer.maskBounds != layer.bounds) {
                    Transform placement;
                    placement.origin = QPointF(layer.maskBounds.left(), layer.maskBounds.top());
                    placement.size = QSizeF(std::max(1, layer.maskBounds.width()),
                                            std::max(1, layer.maskBounds.height()));
                    record.maskPlacement = placement;
                }
            }
            if (const auto base = clipBase.constFind(node.id); base != clipBase.constEnd()) {
                if (base->isNull() || !nodeIndex.contains(*base)) {
                    note(QStringLiteral("A clipping mask found no layer below it and was released."));
                } else {
                    record.maskSourceID = *base;
                }
            }
        }
        manifest.layers.push_back(record);
        for (int child : children.value(node.id))
            emitNode(child);
    };
    for (int root : roots)
        emitNode(root);

    if (manifest.layers.isEmpty())
        note(QStringLiteral("The PSD holds no layers this build can draw."));
    if (manifest.layers.size() > 10'000)
        return fail(QStringLiteral("The PSD has more than 10,000 layers."));

    QString validationError;
    if (!validateManifest(manifest, &validationError))
        return fail(validationError);
    return project;
}

} // namespace comp
