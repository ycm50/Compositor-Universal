#include "PsdAdjustments.h"

#include <algorithm>

namespace comp {
namespace {

quint16 u16At(const QByteArray &data, int offset)
{
    if (offset < 0 || offset + 1 >= data.size())
        return 0;
    const auto *bytes = reinterpret_cast<const uchar *>(data.constData());
    return quint16(bytes[offset] << 8 | bytes[offset + 1]);
}

qint16 i16At(const QByteArray &data, int offset)
{
    return qint16(u16At(data, offset));
}

/// Degrees, wrapped into 0…359 the way Photoshop keeps its hue bands.
double degrees(const QByteArray &data, int offset)
{
    double value = double(i16At(data, offset));
    value = std::fmod(value, 360.0);
    if (value < 0)
        value += 360.0;
    return value;
}

/// 'levl': a version, then for RGB, red, green and blue a record of input black, input white,
/// output black, output white and gamma in hundredths (100 is 1.00), padded to 29 records.
std::optional<Adjustment> levels(const QByteArray &data)
{
    if (data.size() < 292)
        return std::nullopt;
    Adjustment adjustment;
    adjustment.kind = AdjustmentKind::Levels;
    for (int channel = 0; channel < 4; ++channel) {
        const int base = 2 + channel * 10;
        LevelRange range;
        range.black = double(u16At(data, base));
        range.white = double(u16At(data, base + 2));
        range.outputBlack = double(u16At(data, base + 4));
        range.outputWhite = double(u16At(data, base + 6));
        range.gamma = double(u16At(data, base + 8)) / 100.0;
        adjustment.levelsRanges[channel] = range.normalised();
    }
    return adjustment;
}

/// 'curv': a version, then per channel a list of (output, input) pairs. Photoshop writes a leading
/// zero byte on some versions, which is skipped here.
std::optional<Adjustment> curves(const QByteArray &data)
{
    if (data.size() < 5)
        return std::nullopt;
    int offset = 0;
    if (data.at(0) == 0)
        offset += 1;
    if (offset + 2 > data.size())
        return std::nullopt;
    const quint16 version = u16At(data, offset);
    offset += 2;
    if (version != 1 && version != 4)
        return std::nullopt;
    const int count = int(u16At(data, offset));
    offset += 2;

    Adjustment adjustment;
    adjustment.kind = AdjustmentKind::Curves;
    for (int channel = 0; channel < std::min(4, count); ++channel) {
        if (offset + 2 > data.size())
            return std::nullopt;
        const int points = int(u16At(data, offset));
        offset += 2;
        QVector<QPointF> curve;
        for (int point = 0; point < points; ++point) {
            if (offset + 4 > data.size())
                return std::nullopt;
            const double output = double(u16At(data, offset));
            const double input = double(u16At(data, offset + 2));
            offset += 4;
            curve.append(QPointF(std::clamp(input, 0.0, 255.0), std::clamp(output, 0.0, 255.0)));
        }
        if (curve.size() < 2)
            continue;
        std::sort(curve.begin(), curve.end(),
                  [](const QPointF &left, const QPointF &right) { return left.x() < right.x(); });
        if (curve.first().x() != 0)
            curve.prepend(QPointF(0, curve.first().y()));
        if (curve.last().x() != 255)
            curve.append(QPointF(255, curve.last().y()));
        if (adjustment.curves.size() <= channel)
            adjustment.curves.resize(channel + 1);
        adjustment.curves[channel] = curve;
    }
    if (adjustment.curves.isEmpty())
        return std::nullopt;
    return adjustment;
}

/// 'hue2': a version, the Colorize switch and a pad byte, the Colorize values, the Master's, then
/// for Reds through Magentas the band and its values.
std::optional<Adjustment> hue(const QByteArray &data)
{
    if (data.size() < 16)
        return std::nullopt;
    const bool colorize = data.at(2) != 0;
    Adjustment adjustment;
    adjustment.kind = AdjustmentKind::HueSaturation;
    adjustment.hasHSVSettings = true;
    adjustment.colorize = colorize;

    const auto values = [&data](int offset) {
        RangeAdjustment range;
        range.hue = double(i16At(data, offset));
        range.saturation = double(i16At(data, offset + 2));
        range.lightness = double(i16At(data, offset + 4));
        return range;
    };

    // Colorize has values of its own; otherwise the Master's apply.
    const RangeAdjustment master = values(colorize ? 4 : 10);
    adjustment.hsvAdjustments.insert(QStringLiteral("Master"), master);
    adjustment.hue = master.hue;
    adjustment.saturation = master.saturation;
    adjustment.lightness = master.lightness;
    if (colorize)
        return adjustment;

    static const char *const ranges[6] = {"Reds", "Yellows", "Greens", "Cyans", "Blues", "Magentas"};
    int offset = 16;
    for (const char *name : ranges) {
        if (offset + 14 > data.size())
            break;
        HueBand band;
        band.falloffStart = degrees(data, offset);
        band.rangeStart = degrees(data, offset + 2);
        band.rangeEnd = degrees(data, offset + 4);
        band.falloffEnd = degrees(data, offset + 6);
        adjustment.hsvBands.insert(QString::fromLatin1(name), band);
        adjustment.hsvAdjustments.insert(QString::fromLatin1(name), values(offset + 8));
        offset += 14;
    }
    return adjustment;
}

} // namespace

std::optional<Adjustment> adjustmentFromPsdBlock(const QByteArray &key, const QByteArray &payload)
{
    if (key == QByteArrayLiteral("levl"))
        return levels(payload);
    if (key == QByteArrayLiteral("curv"))
        return curves(payload);
    if (key == QByteArrayLiteral("hue2") || key == QByteArrayLiteral("hue "))
        return hue(payload);
    return std::nullopt;
}

} // namespace comp
