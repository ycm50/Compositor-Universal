#include "Adjustment.h"

#include "PixelFilters.h"
#include "kernels/AdjustPixels.h"
#include "kernels/LevelsPixels.h"

#include <QJsonArray>
#include <QJsonValue>

#include <algorithm>
#include <cmath>

namespace comp {
namespace {

constexpr double kPi = 3.14159265358979323846;

inline QString key(const char *name) { return QString::fromLatin1(name); }

double degreesForward(double from, double to)
{
    const double delta = std::fmod(to - from, 360.0);
    return delta < 0 ? delta + 360.0 : delta;
}

double readNumber(const QJsonObject &object, const char *name, double fallback)
{
    const QJsonValue value = object.value(key(name));
    return value.isDouble() ? value.toDouble() : fallback;
}

bool readBool(const QJsonObject &object, const char *name, bool fallback)
{
    const QJsonValue value = object.value(key(name));
    return value.isBool() ? value.toBool() : fallback;
}

std::optional<AdjustmentColor> readColor(const QJsonObject &object, const char *name)
{
    const QJsonValue value = object.value(key(name));
    if (!value.isObject())
        return std::nullopt;
    const QJsonObject color = value.toObject();
    AdjustmentColor result;
    result.red = readNumber(color, "red", 0);
    result.green = readNumber(color, "green", 0);
    result.blue = readNumber(color, "blue", 0);
    return result;
}

QJsonObject writeColor(const AdjustmentColor &color)
{
    QJsonObject object;
    object.insert(key("red"), color.red);
    object.insert(key("green"), color.green);
    object.insert(key("blue"), color.blue);
    return object;
}

void parseHSV(const QJsonObject &json, Adjustment &adjustment)
{
    adjustment.hasHSVSettings = true;
    adjustment.hsvRange = json.value(key("range")).toString(QStringLiteral("Master"));
    adjustment.colorize = readBool(json, "colorize", false);
    adjustment.invertRange = readBool(json, "invertRange", false);
    const QJsonObject adjustments = json.value(key("adjustments")).toObject();
    for (auto it = adjustments.begin(); it != adjustments.end(); ++it) {
        const QJsonObject entry = it.value().toObject();
        RangeAdjustment range;
        range.hue = readNumber(entry, "hue", 0);
        range.saturation = readNumber(entry, "saturation", 0);
        range.lightness = readNumber(entry, "lightness", 0);
        adjustment.hsvAdjustments.insert(it.key(), range);
    }
    const QJsonObject bands = json.value(key("bands")).toObject();
    for (auto it = bands.begin(); it != bands.end(); ++it) {
        const QJsonObject entry = it.value().toObject();
        HueBand band = HueBand::defaultFor(it.key());
        band.falloffStart = readNumber(entry, "falloffStart", band.falloffStart);
        band.rangeStart = readNumber(entry, "rangeStart", band.rangeStart);
        band.rangeEnd = readNumber(entry, "rangeEnd", band.rangeEnd);
        band.falloffEnd = readNumber(entry, "falloffEnd", band.falloffEnd);
        adjustment.hsvBands.insert(it.key(), band);
    }
}

// --- Hue/Saturation's HSL maths, as the original computes it -----------------------

struct HSL {
    double hue = 0; // degrees, 0…360
    double saturation = 0;
    double lightness = 0;
};

HSL toHSL(double red, double green, double blue)
{
    const double high = std::max({red, green, blue});
    const double low = std::min({red, green, blue});
    HSL result;
    result.lightness = (high + low) / 2;
    const double delta = high - low;
    if (delta <= 0)
        return result;
    const double denominator = 1 - std::abs(2 * result.lightness - 1);
    result.saturation = denominator > 0 ? delta / denominator : 0;
    double hue;
    if (high == red)
        hue = (green - blue) / delta;
    else if (high == green)
        hue = (blue - red) / delta + 2;
    else
        hue = (red - green) / delta + 4;
    hue *= 60;
    if (hue < 0)
        hue += 360;
    result.hue = hue;
    result.saturation = std::min(1.0, result.saturation);
    return result;
}

void toRGB(double hue, double saturation, double lightness, double &red, double &green, double &blue)
{
    if (saturation <= 0) {
        red = green = blue = lightness;
        return;
    }
    const double chroma = (1 - std::abs(2 * lightness - 1)) * saturation;
    const double sector = hue / 60;
    const double second = chroma * (1 - std::abs(std::fmod(sector, 2) - 1));
    const double base = lightness - chroma / 2;
    double r, g, b;
    switch (int(sector)) {
    case 0: r = chroma; g = second; b = 0; break;
    case 1: r = second; g = chroma; b = 0; break;
    case 2: r = 0; g = chroma; b = second; break;
    case 3: r = 0; g = second; b = chroma; break;
    case 4: r = second; g = 0; b = chroma; break;
    default: r = chroma; g = 0; b = second; break;
    }
    red = std::clamp(r + base, 0.0, 1.0);
    green = std::clamp(g + base, 0.0, 1.0);
    blue = std::clamp(b + base, 0.0, 1.0);
}

/// Photoshop's Saturation: multiplicative both ways, so neutral grays stay neutral.
double adjustedSaturation(double saturation, double amountPercent)
{
    const double amount = std::clamp(amountPercent / 100.0, -1.0, 1.0);
    if (amount <= 0)
        return std::max(0.0, saturation * (1 + amount));
    if (amount >= 1)
        return saturation > 0 ? 1.0 : 0.0;
    return std::min(1.0, saturation / (1 - amount));
}

double rangeWeight(const Adjustment &adjustment, const QString &rangeName, double hue)
{
    if (rangeName == QLatin1StringView("Master"))
        return 1;
    const HueBand band = adjustment.hsvBands.value(rangeName, HueBand::defaultFor(rangeName));
    const double weight = band.weight(hue);
    if (adjustment.invertRange && rangeName == adjustment.hsvRange)
        return 1 - weight;
    return weight;
}

struct HueResponse {
    double shift = 0;
    double saturation = 0;
    double lightness = 0;
};

QVector<HueResponse> hueResponses(const Adjustment &adjustment)
{
    QVector<HueResponse> table;
    table.reserve(362);
    // With no per-range settings the flattened trio is what applies, exactly as the original falls
    // back to it: one response for every hue. Without this a Hue/Saturation set only by its hue,
    // saturation and lightness did nothing at all.
    const bool flattened = !adjustment.hasHSVSettings || adjustment.hsvAdjustments.isEmpty();
    for (int degree = 0; degree <= 360; ++degree) {
        HueResponse response;
        if (flattened) {
            response.shift = adjustment.hue;
            response.saturation = adjustment.saturation;
            response.lightness = adjustment.lightness;
            table.push_back(response);
            continue;
        }
        for (auto it = adjustment.hsvAdjustments.constBegin(); it != adjustment.hsvAdjustments.constEnd(); ++it) {
            if (it.value() == RangeAdjustment())
                continue;
            const double weight = rangeWeight(adjustment, it.key(), degree);
            if (weight <= 0)
                continue;
            response.shift += it.value().hue * weight;
            response.saturation += it.value().saturation * weight;
            response.lightness += it.value().lightness * weight;
        }
        table.push_back(response);
    }
    return table;
}

void adjustHueSaturationColor(const Adjustment &adjustment, const QVector<HueResponse> &response, double red,
                              double green, double blue, double &outRed, double &outGreen, double &outBlue)
{
    HSL hsl = toHSL(red, green, blue);
    double lightnessAmount = 0;
    if (adjustment.colorize) {
        hsl.hue = std::fmod(adjustment.hue, 360.0);
        hsl.saturation = std::clamp(adjustment.saturation / 100.0, 0.0, 1.0);
        lightnessAmount = adjustment.lightness / 100.0;
    } else {
        const int index = std::clamp(int(std::lround(hsl.hue)), 0, int(response.size()) - 1);
        const HueResponse sampled = response[std::max(0, index)];
        lightnessAmount = sampled.lightness / 100.0;
        hsl.hue = std::fmod(hsl.hue + sampled.shift, 360.0);
        if (hsl.hue < 0)
            hsl.hue += 360;
        hsl.saturation = adjustedSaturation(hsl.saturation, sampled.saturation);
    }
    const double amount = std::clamp(lightnessAmount, -1.0, 1.0);
    hsl.lightness = amount >= 0 ? hsl.lightness + (1 - hsl.lightness) * amount
                                : hsl.lightness * (1 + amount);
    toRGB(hsl.hue, hsl.saturation, std::clamp(hsl.lightness, 0.0, 1.0), outRed, outGreen, outBlue);
}

/// The 33³ lookup the original builds, then `cube_apply` blends between its corners.
constexpr int kCubeDimension = kHueSaturationCubeDimension;

void buildHueSaturationCube(const Adjustment &adjustment, QVector<float> &cube)
{
    const QVector<HueResponse> response = hueResponses(adjustment);
    const int n = kCubeDimension;
    const double step = n - 1;
    cube.resize(n * n * n * 4);
    int index = 0;
    for (int blue = 0; blue < n; ++blue) {
        for (int green = 0; green < n; ++green) {
            for (int red = 0; red < n; ++red) {
                double r, g, b;
                adjustHueSaturationColor(adjustment, response, red / step, green / step, blue / step, r, g, b);
                cube[index] = float(r);
                cube[index + 1] = float(g);
                cube[index + 2] = float(b);
                cube[index + 3] = 1.0f;
                index += 4;
            }
        }
    }
}

// --- Curves -----------------------------------------------------------------------

double curveValue(const QVector<QPointF> &points, double x)
{
    const int count = points.size();
    if (count < 2)
        return x;
    int last = 0;
    for (int i = 0; i < count; ++i) {
        if (points[i].x() <= x)
            last = i;
    }
    const int i = std::clamp(last, 0, count - 2);
    QVector<double> slopes;
    slopes.reserve(count - 1);
    for (int j = 0; j + 1 < count; ++j) {
        const double dx = points[j + 1].x() - points[j].x();
        slopes.push_back(dx == 0 ? 0 : (points[j + 1].y() - points[j].y()) / dx);
    }
    const auto slope = [&](int j) {
        if (j == 0)
            return slopes.first();
        if (j == count - 1)
            return slopes.last();
        if (slopes[j - 1] * slopes[j] <= 0)
            return 0.0;
        return 2.0 / (1.0 / slopes[j - 1] + 1.0 / slopes[j]);
    };
    const double h = points[i + 1].x() - points[i].x();
    const double t = h == 0 ? 0 : std::clamp((x - points[i].x()) / h, 0.0, 1.0);
    const double y = (2 * t * t * t - 3 * t * t + 1) * points[i].y()
        + (t * t * t - 2 * t * t + t) * h * slope(i)
        + (-2 * t * t * t + 3 * t * t) * points[i + 1].y() + (t * t * t - t * t) * h * slope(i + 1);
    return std::clamp(y, 0.0, 255.0);
}

QVector<float> levelsTable(const Adjustment &adjustment)
{
    QVector<float> table;
    table.reserve(3 * 256);
    const int channels[3] = {1, 2, 3};
    for (int pass = 0; pass < 3; ++pass) {
        const LevelRange channel = adjustment.levelsRanges[channels[pass]].normalised();
        const LevelRange rgb = adjustment.levelsRanges[0].normalised();
        for (int value = 0; value <= 255; ++value) {
            const double first = channel.apply(value / 255.0);
            table.push_back(float(rgb.apply(first)));
        }
    }
    return table;
}

QVector<float> curvesTable(const Adjustment &adjustment)
{
    QVector<float> table;
    table.reserve(3 * 256);
    const QVector<QPointF> rgb = adjustment.curves.value(0);
    for (int channel = 1; channel <= 3; ++channel) {
        const QVector<QPointF> points = adjustment.curves.value(channel);
        for (int value = 0; value <= 255; ++value) {
            const double first = curveValue(points, value);
            table.push_back(float(curveValue(rgb, first) / 255.0));
        }
    }
    return table;
}

} // namespace

QVector<float> hueSaturationCube(const Adjustment &adjustment)
{
    QVector<float> cube;
    buildHueSaturationCube(adjustment, cube);
    return cube;
}
double curveValueAt(const Adjustment &adjustment, int channel, double value)
{
    if (channel < 0 || channel > 2)
        return value;
    // The table walks each channel's curve and then the RGB one, both in 0…255, so this asks the same
    // two questions of the same spline without rounding the value to eight bits first.
    const double x = std::clamp(value, 0.0, 1.0) * 255.0;
    const double first = curveValue(adjustment.curves.value(channel + 1), x);
    return curveValue(adjustment.curves.value(0), first) / 255.0;
}

QString adjustmentKindName(AdjustmentKind kind)
{
    switch (kind) {
    case AdjustmentKind::HueSaturation: return QStringLiteral("Hue/Saturation");
    case AdjustmentKind::Levels: return QStringLiteral("Levels");
    case AdjustmentKind::Curves: return QStringLiteral("Curves");
    case AdjustmentKind::Exposure: return QStringLiteral("Exposure");
    case AdjustmentKind::GradientMap: return QStringLiteral("Gradient Map");
    case AdjustmentKind::Grain: return QStringLiteral("Grain");
    case AdjustmentKind::Invert: return QStringLiteral("Invert");
    case AdjustmentKind::BlackWhite: return QStringLiteral("Black & White");
    case AdjustmentKind::ColorBalance: return QStringLiteral("Color Balance");
    case AdjustmentKind::GaussianBlur: return QStringLiteral("Gaussian Blur");
    case AdjustmentKind::MotionBlur: return QStringLiteral("Motion Blur");
    case AdjustmentKind::AddNoise: return QStringLiteral("Add Noise");
    }
    return QStringLiteral("Invert");
}

std::optional<AdjustmentKind> adjustmentKindFromName(QStringView name)
{
    if (name == QLatin1StringView("Hue/Saturation")) return AdjustmentKind::HueSaturation;
    if (name == QLatin1StringView("Levels")) return AdjustmentKind::Levels;
    if (name == QLatin1StringView("Curves")) return AdjustmentKind::Curves;
    if (name == QLatin1StringView("Exposure")) return AdjustmentKind::Exposure;
    if (name == QLatin1StringView("Gradient Map")) return AdjustmentKind::GradientMap;
    if (name == QLatin1StringView("Grain")) return AdjustmentKind::Grain;
    if (name == QLatin1StringView("Invert")) return AdjustmentKind::Invert;
    if (name == QLatin1StringView("Black & White")) return AdjustmentKind::BlackWhite;
    if (name == QLatin1StringView("Color Balance")) return AdjustmentKind::ColorBalance;
    if (name == QLatin1StringView("Gaussian Blur")) return AdjustmentKind::GaussianBlur;
    if (name == QLatin1StringView("Motion Blur")) return AdjustmentKind::MotionBlur;
    if (name == QLatin1StringView("Add Noise")) return AdjustmentKind::AddNoise;
    return std::nullopt;
}

// --- Settings ---------------------------------------------------------------------

LevelRange LevelRange::normalised() const
{
    const auto clamp = [](double value, double low, double high, double fallback) {
        return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
    };
    LevelRange result;
    result.black = clamp(black, 0, 254, 0);
    result.white = clamp(white, result.black + 1, 255, 255);
    result.gamma = clamp(gamma, 0.1, 9.99, 1);
    result.outputBlack = clamp(outputBlack, 0, 255, 0);
    result.outputWhite = clamp(outputWhite, 0, 255, 255);
    return result;
}

double LevelRange::apply(double value) const
{
    const LevelRange range = normalised();
    const double input = std::clamp((value * 255 - range.black) / (range.white - range.black), 0.0, 1.0);
    return (range.outputBlack + std::pow(input, 1 / range.gamma) * (range.outputWhite - range.outputBlack))
        / 255.0;
}

double LevelRange::appliedToHdr(double value) const
{
    const LevelRange range = normalised();
    // Only the black end is held: what is above the white point keeps going, scaled by where the
    // white point was put. Pulling output white down therefore halves a highlight rather than
    // flattening every value past white onto the same output.
    const double input = std::max(0.0, (value * 255 - range.black) / (range.white - range.black));
    return (range.outputBlack + std::pow(input, 1 / range.gamma) * (range.outputWhite - range.outputBlack))
        / 255.0;
}

HueBand HueBand::defaultFor(const QString &colorRange)
{
    if (colorRange == QLatin1StringView("Master"))
        return {0, 0, 360, 360};
    if (colorRange == QLatin1StringView("Reds"))
        return {315, 345, 15, 45};
    if (colorRange == QLatin1StringView("Yellows"))
        return {15, 45, 75, 105};
    if (colorRange == QLatin1StringView("Greens"))
        return {75, 105, 135, 165};
    if (colorRange == QLatin1StringView("Cyans"))
        return {135, 165, 195, 225};
    if (colorRange == QLatin1StringView("Blues"))
        return {195, 225, 255, 285};
    if (colorRange == QLatin1StringView("Magentas"))
        return {255, 285, 315, 345};
    return {0, 0, 360, 360};
}

double HueBand::weight(double hue) const
{
    const double span = degreesForward(falloffStart, falloffEnd);
    if (span <= 0)
        return 1;
    const double position = degreesForward(falloffStart, hue);
    if (position > span)
        return 0;
    const double rampIn = degreesForward(falloffStart, rangeStart);
    const double plateauEnd = degreesForward(falloffStart, rangeEnd);
    if (position < rampIn)
        return rampIn > 0 ? position / rampIn : 1;
    if (position <= plateauEnd)
        return 1;
    const double rampOut = span - plateauEnd;
    return rampOut > 0 ? (span - position) / rampOut : 1;
}

ExposureSettings ExposureSettings::normalised() const
{
    const auto clamp = [](double value, double low, double high, double fallback) {
        return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
    };
    return {clamp(exposure, -20, 20, 0), clamp(offset, -0.5, 0.5, 0), clamp(gamma, 0.01, 9.99, 1)};
}

QVector<float> ExposureSettings::table() const
{
    const ExposureSettings settings = normalised();
    const double scale = std::pow(2.0, settings.exposure);
    QVector<float> result;
    result.reserve(256);
    for (int index = 0; index <= 255; ++index) {
        const double encoded = index / 255.0;
        double linear = encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
        linear = std::pow(std::max(0.0, linear * scale + settings.offset), 1 / settings.gamma);
        const double output = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
        result.push_back(float(std::clamp(output, 0.0, 1.0)));
    }
    return result;
}

bool ColorBalanceSettings::isIdentity() const
{
    const double values[] = {shadowCyanRed, shadowMagentaGreen, shadowYellowBlue, midCyanRed,
                             midMagentaGreen, midYellowBlue, highlightCyanRed, highlightMagentaGreen,
                             highlightYellowBlue};
    for (double value : values) {
        if (value != 0)
            return false;
    }
    return true;
}

bool Adjustment::isValid() const
{
    if (!std::isfinite(hue) || std::abs(hue) > 360 || !std::isfinite(saturation) || std::abs(saturation) > 100
        || !std::isfinite(lightness) || std::abs(lightness) > 100)
        return false;
    if (levelsRanges.size() != 4)
        return false;
    for (const QVector<QPointF> &points : curves) {
        if (points.size() < 2 || points.size() > 32)
            return false;
    }
    return true;
}

std::optional<Adjustment> adjustmentFromJson(const QJsonObject &json)
{
    Adjustment adjustment;
    adjustment.raw = json;
    const QString kindName = json.value(key("kind")).toString();
    const auto kind = adjustmentKindFromName(kindName);
    if (!kind)
        return std::nullopt;
    adjustment.kind = *kind;

    adjustment.hue = readNumber(json, "hue", 0);
    adjustment.saturation = readNumber(json, "saturation", 0);
    adjustment.lightness = readNumber(json, "lightness", 0);
    adjustment.colorize = readBool(json, "colorize", false);
    if (const QJsonValue hsv = json.value(key("hsvSettings")); hsv.isObject())
        parseHSV(hsv.toObject(), adjustment);

    if (const QJsonObject levels = json.value(key("levels")).toObject(); !levels.isEmpty()) {
        const QJsonArray ranges = levels.value(key("ranges")).toArray();
        for (int i = 0; i < 4 && i < ranges.size(); ++i) {
            const QJsonObject entry = ranges.at(i).toObject();
            LevelRange range;
            range.black = readNumber(entry, "black", 0);
            range.gamma = readNumber(entry, "gamma", 1);
            range.white = readNumber(entry, "white", 255);
            range.outputBlack = readNumber(entry, "outputBlack", 0);
            range.outputWhite = readNumber(entry, "outputWhite", 255);
            adjustment.levelsRanges[i] = range;
        }
    }

    if (const QJsonObject curves = json.value(key("curves")).toObject(); !curves.isEmpty()) {
        const QJsonArray channels = curves.value(key("channels")).toArray();
        adjustment.curves.clear();
        for (const QJsonValue &channelValue : channels) {
            QVector<QPointF> points;
            for (const QJsonValue &pointValue : channelValue.toArray()) {
                const QJsonObject point = pointValue.toObject();
                points.push_back(QPointF(readNumber(point, "x", 0), readNumber(point, "y", 0)));
            }
            adjustment.curves.push_back(points);
        }
        while (adjustment.curves.size() < 4)
            adjustment.curves.push_back({{0, 0}, {255, 255}});
    }

    if (const QJsonObject exposure = json.value(key("exposureSettings")).toObject(); !exposure.isEmpty()) {
        adjustment.exposure.exposure = readNumber(exposure, "exposure", 0);
        adjustment.exposure.offset = readNumber(exposure, "offset", 0);
        adjustment.exposure.gamma = readNumber(exposure, "gamma", 1);
    }
    if (const QJsonObject gradient = json.value(key("gradientMapSettings")).toObject(); !gradient.isEmpty()) {
        if (const auto shadows = readColor(gradient, "shadows"))
            adjustment.gradientShadows = *shadows;
        if (const auto highlights = readColor(gradient, "highlights"))
            adjustment.gradientHighlights = *highlights;
        adjustment.gradientReversed = readBool(gradient, "reversed", false);
    }
    if (const QJsonObject grain = json.value(key("grainSettings")).toObject(); !grain.isEmpty()) {
        adjustment.grain.amount = readNumber(grain, "amount", 25);
        adjustment.grain.size = readNumber(grain, "size", 1.5);
        adjustment.grain.roughness = readNumber(grain, "roughness", 50);
        adjustment.grain.seed = uint32_t(grain.value(key("seed")).toDouble(0));
    }
    if (const QJsonObject blackWhite = json.value(key("blackWhiteSettings")).toObject(); !blackWhite.isEmpty()) {
        adjustment.blackWhite.reds = readNumber(blackWhite, "reds", 40);
        adjustment.blackWhite.yellows = readNumber(blackWhite, "yellows", 60);
        adjustment.blackWhite.greens = readNumber(blackWhite, "greens", 40);
        adjustment.blackWhite.cyans = readNumber(blackWhite, "cyans", 60);
        adjustment.blackWhite.blues = readNumber(blackWhite, "blues", 20);
        adjustment.blackWhite.magentas = readNumber(blackWhite, "magentas", 80);
        adjustment.blackWhite.tint = readBool(blackWhite, "tint", false);
        adjustment.blackWhite.tintHue = readNumber(blackWhite, "tintHue", 40);
        adjustment.blackWhite.tintSaturation = readNumber(blackWhite, "tintSaturation", 20);
    }
    if (const QJsonObject balance = json.value(key("colorBalanceSettings")).toObject(); !balance.isEmpty()) {
        adjustment.colorBalance.shadowCyanRed = readNumber(balance, "shadowCyanRed", 0);
        adjustment.colorBalance.shadowMagentaGreen = readNumber(balance, "shadowMagentaGreen", 0);
        adjustment.colorBalance.shadowYellowBlue = readNumber(balance, "shadowYellowBlue", 0);
        adjustment.colorBalance.midCyanRed = readNumber(balance, "midCyanRed", 0);
        adjustment.colorBalance.midMagentaGreen = readNumber(balance, "midMagentaGreen", 0);
        adjustment.colorBalance.midYellowBlue = readNumber(balance, "midYellowBlue", 0);
        adjustment.colorBalance.highlightCyanRed = readNumber(balance, "highlightCyanRed", 0);
        adjustment.colorBalance.highlightMagentaGreen = readNumber(balance, "highlightMagentaGreen", 0);
        adjustment.colorBalance.highlightYellowBlue = readNumber(balance, "highlightYellowBlue", 0);
        adjustment.colorBalance.preserveLuminosity = readBool(balance, "preserveLuminosity", true);
    }

    adjustment.blurRadius = readNumber(json, "blurRadius", 10);
    adjustment.motionAngle = readNumber(json, "motionAngle", 0);
    adjustment.motionDistance = readNumber(json, "motionDistance", 10);
    adjustment.noiseAmount = readNumber(json, "noiseAmount", 10);
    adjustment.noiseGaussian = readBool(json, "noiseGaussian", false);
    adjustment.noiseMonochromatic = readBool(json, "noiseMonochromatic", false);
    adjustment.noiseSeed = uint32_t(json.value(key("noiseSeed")).toDouble(0));
    return adjustment;
}

QJsonObject adjustmentToJson(const Adjustment &adjustment)
{
    QJsonObject json = adjustment.raw;
    json.insert(key("kind"), adjustmentKindName(adjustment.kind));
    json.insert(key("hue"), adjustment.hue);
    json.insert(key("saturation"), adjustment.saturation);
    json.insert(key("lightness"), adjustment.lightness);
    json.insert(key("colorize"), adjustment.colorize);

    QJsonArray ranges;
    for (const LevelRange &range : adjustment.levelsRanges) {
        QJsonObject entry;
        entry.insert(key("black"), range.black);
        entry.insert(key("gamma"), range.gamma);
        entry.insert(key("white"), range.white);
        entry.insert(key("outputBlack"), range.outputBlack);
        entry.insert(key("outputWhite"), range.outputWhite);
        ranges.append(entry);
    }
    QJsonObject levels;
    levels.insert(key("channel"), QStringLiteral("RGB"));
    levels.insert(key("ranges"), ranges);
    json.insert(key("levels"), levels);

    // Everything an adjustment can carry is written back, so a project keeps what the dialogs set
    // rather than only the handful of settings that happened to be needed first.
    if (adjustment.hasHSVSettings) {
        QJsonObject hsv;
        hsv.insert(key("range"), adjustment.hsvRange);
        hsv.insert(key("colorize"), adjustment.colorize);
        hsv.insert(key("invertRange"), adjustment.invertRange);
        QJsonObject bands;
        for (auto it = adjustment.hsvBands.constBegin(); it != adjustment.hsvBands.constEnd(); ++it) {
            QJsonObject entry;
            entry.insert(key("falloffStart"), it.value().falloffStart);
            entry.insert(key("rangeStart"), it.value().rangeStart);
            entry.insert(key("rangeEnd"), it.value().rangeEnd);
            entry.insert(key("falloffEnd"), it.value().falloffEnd);
            bands.insert(it.key(), entry);
        }
        hsv.insert(key("bands"), bands);
        QJsonObject adjustments;
        for (auto it = adjustment.hsvAdjustments.constBegin(); it != adjustment.hsvAdjustments.constEnd(); ++it) {
            QJsonObject entry;
            entry.insert(key("hue"), it.value().hue);
            entry.insert(key("saturation"), it.value().saturation);
            entry.insert(key("lightness"), it.value().lightness);
            adjustments.insert(it.key(), entry);
        }
        hsv.insert(key("adjustments"), adjustments);
        json.insert(key("hsvSettings"), hsv);
    }

    if (!adjustment.curves.isEmpty()) {
        QJsonObject curves;
        QJsonArray channels;
        for (const QVector<QPointF> &points : adjustment.curves) {
            QJsonArray channel;
            for (const QPointF &point : points) {
                QJsonObject entry;
                entry.insert(key("x"), point.x());
                entry.insert(key("y"), point.y());
                channel.append(entry);
            }
            channels.append(channel);
        }
        curves.insert(key("channels"), channels);
        json.insert(key("curves"), curves);
    }

    QJsonObject exposure;
    exposure.insert(key("exposure"), adjustment.exposure.exposure);
    exposure.insert(key("offset"), adjustment.exposure.offset);
    exposure.insert(key("gamma"), adjustment.exposure.gamma);
    json.insert(key("exposureSettings"), exposure);

    QJsonObject gradient;
    gradient.insert(key("shadows"), writeColor(adjustment.gradientShadows));
    gradient.insert(key("highlights"), writeColor(adjustment.gradientHighlights));
    gradient.insert(key("reversed"), adjustment.gradientReversed);
    json.insert(key("gradientMapSettings"), gradient);

    QJsonObject grain;
    grain.insert(key("amount"), adjustment.grain.amount);
    grain.insert(key("size"), adjustment.grain.size);
    grain.insert(key("roughness"), adjustment.grain.roughness);
    grain.insert(key("seed"), double(adjustment.grain.seed));
    json.insert(key("grainSettings"), grain);

    QJsonObject blackWhite;
    blackWhite.insert(key("reds"), adjustment.blackWhite.reds);
    blackWhite.insert(key("yellows"), adjustment.blackWhite.yellows);
    blackWhite.insert(key("greens"), adjustment.blackWhite.greens);
    blackWhite.insert(key("cyans"), adjustment.blackWhite.cyans);
    blackWhite.insert(key("blues"), adjustment.blackWhite.blues);
    blackWhite.insert(key("magentas"), adjustment.blackWhite.magentas);
    blackWhite.insert(key("tint"), adjustment.blackWhite.tint);
    blackWhite.insert(key("tintHue"), adjustment.blackWhite.tintHue);
    blackWhite.insert(key("tintSaturation"), adjustment.blackWhite.tintSaturation);
    json.insert(key("blackWhiteSettings"), blackWhite);

    QJsonObject balance;
    balance.insert(key("shadowCyanRed"), adjustment.colorBalance.shadowCyanRed);
    balance.insert(key("shadowMagentaGreen"), adjustment.colorBalance.shadowMagentaGreen);
    balance.insert(key("shadowYellowBlue"), adjustment.colorBalance.shadowYellowBlue);
    balance.insert(key("midCyanRed"), adjustment.colorBalance.midCyanRed);
    balance.insert(key("midMagentaGreen"), adjustment.colorBalance.midMagentaGreen);
    balance.insert(key("midYellowBlue"), adjustment.colorBalance.midYellowBlue);
    balance.insert(key("highlightCyanRed"), adjustment.colorBalance.highlightCyanRed);
    balance.insert(key("highlightMagentaGreen"), adjustment.colorBalance.highlightMagentaGreen);
    balance.insert(key("highlightYellowBlue"), adjustment.colorBalance.highlightYellowBlue);
    balance.insert(key("preserveLuminosity"), adjustment.colorBalance.preserveLuminosity);
    json.insert(key("colorBalanceSettings"), balance);

    json.insert(key("blurRadius"), adjustment.blurRadius);
    json.insert(key("motionAngle"), adjustment.motionAngle);
    json.insert(key("motionDistance"), adjustment.motionDistance);
    json.insert(key("noiseAmount"), adjustment.noiseAmount);
    json.insert(key("noiseGaussian"), adjustment.noiseGaussian);
    json.insert(key("noiseMonochromatic"), adjustment.noiseMonochromatic);
    json.insert(key("noiseSeed"), double(adjustment.noiseSeed));
    return json;
}

bool canApply(AdjustmentKind kind)
{
    // Every kind applies now; the switch stays so a future kind can say otherwise in one place.
    switch (kind) {
    case AdjustmentKind::HueSaturation:
    case AdjustmentKind::Levels:
    case AdjustmentKind::Curves:
    case AdjustmentKind::Exposure:
    case AdjustmentKind::GradientMap:
    case AdjustmentKind::Grain:
    case AdjustmentKind::Invert:
    case AdjustmentKind::BlackWhite:
    case AdjustmentKind::ColorBalance:
    case AdjustmentKind::GaussianBlur:
    case AdjustmentKind::MotionBlur:
    case AdjustmentKind::AddNoise:
        return true;
    }
    return false;
}

bool isIdentity(const Adjustment &adjustment)
{
    // Conservative on purpose: the compositor skips an adjustment layer outright when this says
    // true, so a kind whose settings are not provably inert must answer false and be applied.
    switch (adjustment.kind) {
    case AdjustmentKind::HueSaturation:
        // Colorize derives hue and saturation from its own settings, so it never leaves the
        // picture alone; the bands only act through their per-range adjustments.
        if (adjustment.colorize)
            return false;
        if (adjustment.hue != 0 || adjustment.saturation != 0 || adjustment.lightness != 0)
            return false;
        for (const RangeAdjustment &range : adjustment.hsvAdjustments) {
            if (range != RangeAdjustment())
                return false;
        }
        return true;
    case AdjustmentKind::Levels:
        if (adjustment.levelsRanges.size() != 4)
            return false;
        for (const LevelRange &range : adjustment.levelsRanges) {
            // `apply` works from the clamped range, so the clamped one is what decides.
            const LevelRange normalised = range.normalised();
            if (normalised.black != 0 || normalised.white != 255 || normalised.gamma != 1
                || normalised.outputBlack != 0 || normalised.outputWhite != 255)
                return false;
        }
        return true;
    case AdjustmentKind::Curves:
        // Fewer than two points maps every value to itself. Two or more are the identity only when
        // they run from (0, 0) to (255, 255) along y = x with no repeated x: the spline through
        // such points is that straight line. A curve that stops short flattens everything past its
        // last point, which is not the identity.
        for (const QVector<QPointF> &points : adjustment.curves) {
            if (points.size() < 2)
                continue;
            if (points.first() != QPointF(0, 0) || points.last() != QPointF(255, 255))
                return false;
            double previous = -1;
            for (const QPointF &point : points) {
                if (point.x() != point.y() || point.x() <= previous)
                    return false;
                previous = point.x();
            }
        }
        return true;
    case AdjustmentKind::Exposure: {
        // The table decodes sRGB, scales by 2^exposure, shifts, gamma-corrects and encodes again:
        // at zero exposure, zero offset and gamma 1 it maps every byte to itself.
        const ExposureSettings settings = adjustment.exposure.normalised();
        return settings.exposure == 0 && settings.offset == 0 && settings.gamma == 1;
    }
    case AdjustmentKind::Grain:
        // `applyAdjustment` returns without touching a pixel at a non-positive amount.
        return adjustment.grain.amount <= 0;
    case AdjustmentKind::ColorBalance:
        // The kernel is skipped at zero settings, so this is exactly what applying it does.
        return adjustment.colorBalance.isIdentity();
    case AdjustmentKind::GradientMap:
        // Never the identity: even black to white runs through luminance and writes that one level
        // to all three channels, so a colored pixel comes out gray.
        return false;
    case AdjustmentKind::Invert:
    case AdjustmentKind::BlackWhite:
        // Both always change every opaque pixel, whatever their settings.
        return false;
    case AdjustmentKind::GaussianBlur:
        // The radius is clamped to at least 0.1, so no setting skips the blur.
        return false;
    case AdjustmentKind::MotionBlur:
        // The distance is clamped to at least 1, so no setting skips the streak.
        return false;
    case AdjustmentKind::AddNoise:
        // The amount is clamped to at least 0.1, so no setting skips the noise.
        return false;
    }
    return false;
}

bool applyAdjustment(const Adjustment &adjustment, QImage &premultiplied, const AdjustmentContext &context)
{
    if (premultiplied.format() != QImage::Format_RGBA8888_Premultiplied)
        return false;
    const size_t count = size_t(premultiplied.width()) * size_t(premultiplied.height());
    auto *pixels = premultiplied.bits();
    const size_t stride = size_t(premultiplied.bytesPerLine());

    switch (adjustment.kind) {
    case AdjustmentKind::Invert: {
        for (size_t i = 0; i < count; ++i) {
            uint8_t *p = pixels + i * 4;
            const uint8_t alpha = p[3];
            p[0] = uint8_t(alpha - p[0]);
            p[1] = uint8_t(alpha - p[1]);
            p[2] = uint8_t(alpha - p[2]);
        }
        return true;
    }
    case AdjustmentKind::Levels: {
        const QVector<float> table = levelsTable(adjustment);
        levels_apply(pixels, count, table.constData());
        return true;
    }
    case AdjustmentKind::Exposure: {
        const QVector<float> single = adjustment.exposure.table();
        QVector<float> table;
        table.reserve(3 * 256);
        for (int pass = 0; pass < 3; ++pass)
            table.append(single);
        levels_apply(pixels, count, table.constData());
        return true;
    }
    case AdjustmentKind::Curves: {
        const QVector<float> table = curvesTable(adjustment);
        levels_apply(pixels, count, table.constData());
        return true;
    }
    case AdjustmentKind::GradientMap: {
        const bool reversed = adjustment.gradientReversed;
        const AdjustmentColor dark = reversed ? adjustment.gradientHighlights : adjustment.gradientShadows;
        const AdjustmentColor light = reversed ? adjustment.gradientShadows : adjustment.gradientHighlights;
        QVector<uint8_t> table(256 * 3);
        for (int index = 0; index <= 255; ++index) {
            const double t = index / 255.0;
            const auto channel = [t](double from, double to) {
                return uint8_t(std::clamp(std::lround((from + (to - from) * t) * 255.0), 0L, 255L));
            };
            table[index * 3 + 0] = channel(dark.red, light.red);
            table[index * 3 + 1] = channel(dark.green, light.green);
            table[index * 3 + 2] = channel(dark.blue, light.blue);
        }
        adjust_gradient_map(pixels, size_t(premultiplied.width()), size_t(premultiplied.height()), stride,
                            table.constData());
        return true;
    }
    case AdjustmentKind::BlackWhite: {
        const BlackWhiteSettings &settings = adjustment.blackWhite;
        const float weights[6] = {float(settings.reds / 100), float(settings.yellows / 100),
                                  float(settings.greens / 100), float(settings.cyans / 100),
                                  float(settings.blues / 100), float(settings.magentas / 100)};
        adjust_black_white(pixels, size_t(premultiplied.width()), size_t(premultiplied.height()), stride,
                           weights, settings.tint ? 1 : 0, settings.tintHue, settings.tintSaturation / 100.0);
        return true;
    }
    case AdjustmentKind::ColorBalance: {
        const ColorBalanceSettings &settings = adjustment.colorBalance;
        if (settings.isIdentity())
            return true;
        const float shadows[3] = {float(settings.shadowCyanRed / 100), float(settings.shadowMagentaGreen / 100),
                                  float(settings.shadowYellowBlue / 100)};
        const float midtones[3] = {float(settings.midCyanRed / 100), float(settings.midMagentaGreen / 100),
                                   float(settings.midYellowBlue / 100)};
        const float highlights[3] = {float(settings.highlightCyanRed / 100),
                                     float(settings.highlightMagentaGreen / 100),
                                     float(settings.highlightYellowBlue / 100)};
        adjust_color_balance(pixels, size_t(premultiplied.width()), size_t(premultiplied.height()), stride,
                             shadows, midtones, highlights, settings.preserveLuminosity ? 1 : 0);
        return true;
    }
    case AdjustmentKind::HueSaturation: {
        QVector<float> cube;
        buildHueSaturationCube(adjustment, cube);
        cube_apply(pixels, count, cube.constData(), kCubeDimension);
        return true;
    }
    case AdjustmentKind::Grain: {
        const GrainSettings &settings = adjustment.grain;
        if (settings.amount <= 0)
            return true;
        adjust_grain(pixels, size_t(premultiplied.width()), size_t(premultiplied.height()), stride,
                     settings.amount, settings.size, settings.roughness, settings.seed, context.documentOrigin.x(),
                     context.documentOrigin.y(), context.unitsPerPixel);
        return true;
    }
    case AdjustmentKind::GaussianBlur:
        gaussianBlur(premultiplied, std::clamp(adjustment.blurRadius, 0.1, 250.0));
        return true;
    case AdjustmentKind::MotionBlur:
        motionBlur(premultiplied, std::clamp(adjustment.motionAngle, -90.0, 90.0),
                   std::clamp(adjustment.motionDistance, 1.0, 2000.0));
        return true;
    case AdjustmentKind::AddNoise:
        addNoise(premultiplied, std::clamp(adjustment.noiseAmount, 0.1, 400.0), adjustment.noiseGaussian,
                 adjustment.noiseMonochromatic, adjustment.noiseSeed, qint64(context.documentOrigin.x()),
                 qint64(context.documentOrigin.y()));
        return true;
    }
    return false;
}

} // namespace comp
