#pragma once
//
// A tiny synthetic DNG, for exercising the raw path without shipping a camera file.
//
// It is a baseline little-endian TIFF: the raw pixels are 16-bit CFA samples in one strip, with the
// tags the reader needs (photometric CFA, CFA pattern, black and white levels, as-shot neutral).

#include <QByteArray>
#include <QVector>

#include <algorithm>

namespace dngfixture {

struct Entry {
    quint16 tag = 0;
    quint16 type = 0;
    quint32 count = 0;
    QByteArray bytes;
};

inline void put16(QByteArray &out, quint16 value)
{
    out.append(char(value & 0xff));
    out.append(char((value >> 8) & 0xff));
}

inline void put32(QByteArray &out, quint32 value)
{
    put16(out, quint16(value & 0xffff));
    put16(out, quint16((value >> 16) & 0xffff));
}

/// `samples` is `width * height` CFA values, row-major, RGGB from the top left.
inline QByteArray makeSyntheticDng(int width, int height, const QVector<quint16> &samples)
{
    QVector<Entry> entries;
    const auto shorts = [](quint16 tag, const QVector<quint16> &values) {
        Entry entry;
        entry.tag = tag;
        entry.type = 3;
        entry.count = quint32(values.size());
        for (quint16 value : values)
            put16(entry.bytes, value);
        return entry;
    };
    const auto longs = [](quint16 tag, const QVector<quint32> &values) {
        Entry entry;
        entry.tag = tag;
        entry.type = 4;
        entry.count = quint32(values.size());
        for (quint32 value : values)
            put32(entry.bytes, value);
        return entry;
    };

    entries.push_back(longs(256, { quint32(width) }));            // ImageWidth
    entries.push_back(longs(257, { quint32(height) }));           // ImageLength
    entries.push_back(shorts(258, { 16 }));                       // BitsPerSample
    entries.push_back(shorts(259, { 1 }));                        // Compression: none
    entries.push_back(shorts(262, { 32803 }));                    // Photometric: CFA
    entries.push_back(longs(273, { 0 }));                         // StripOffsets, patched
    entries.push_back(shorts(277, { 1 }));                        // SamplesPerPixel
    entries.push_back(longs(278, { quint32(height) }));           // RowsPerStrip
    entries.push_back(longs(279, { quint32(width * height * 2) })); // StripByteCounts
    entries.push_back(shorts(33421, { 2, 2 }));                   // CFARepeatPatternDim
    {
        Entry pattern;
        pattern.tag = 33422;                                      // CFAPattern: RGGB
        pattern.type = 1;
        pattern.count = 4;
        pattern.bytes = QByteArray("\x00\x01\x01\x02", 4);
        entries.push_back(pattern);
    }
    entries.push_back(longs(50714, { 0 }));                       // BlackLevel
    entries.push_back(longs(50717, { 65535 }));                   // WhiteLevel
    {
        Entry neutral;                                            // AsShotNeutral: neutral grey
        neutral.tag = 50728;
        neutral.type = 5;
        neutral.count = 3;
        for (int i = 0; i < 3; ++i) {
            put32(neutral.bytes, 1);
            put32(neutral.bytes, 1);
        }
        entries.push_back(neutral);
    }
    std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) { return a.tag < b.tag; });

    const int ifdOffset = 8;
    // The IFD is counted before the offsets are known, and the value area follows it.
    const int ifdSize = 2 + int(entries.size()) * 12 + 4;
    int valueArea = ifdOffset + ifdSize;
    QVector<QByteArray> stored(entries.size());
    QVector<int> offsets(entries.size(), -1);
    for (int i = 0; i < entries.size(); ++i) {
        if (entries[i].bytes.size() <= 4) {
            stored[i] = entries[i].bytes.leftJustified(4, '\0');
        } else {
            stored[i] = entries[i].bytes;
            offsets[i] = valueArea;
            valueArea += int(entries[i].bytes.size());
            if (valueArea % 2 != 0)
                ++valueArea; // keep the pixel data even-aligned
        }
    }
    const int pixelOffset = valueArea;

    QByteArray out;
    out.append("II");
    put16(out, 42);
    put32(out, quint32(ifdOffset));
    put16(out, quint16(entries.size()));
    for (int i = 0; i < entries.size(); ++i) {
        put16(out, entries[i].tag);
        put16(out, entries[i].type);
        put32(out, entries[i].count);
        if (entries[i].tag == 273)
            put32(out, quint32(pixelOffset));
        else if (offsets[i] >= 0)
            put32(out, quint32(offsets[i]));
        else
            out.append(stored[i].left(4));
    }
    put32(out, 0); // no next IFD
    for (int i = 0; i < entries.size(); ++i) {
        if (offsets[i] < 0)
            continue;
        while (out.size() < offsets[i])
            out.append('\0');
        out.append(stored[i]);
    }
    while (out.size() < pixelOffset)
        out.append('\0');
    for (quint16 sample : samples)
        put16(out, sample);
    return out;
}

} // namespace dngfixture
